"""Exercise the actual firmware C loader/converter. Python is test-only."""
from pathlib import Path
import hashlib
import struct
import subprocess
import tempfile
import zlib
from PIL import Image

project = Path(__file__).resolve().parents[1]
root = project.parents[1]
component = root / "components/image_loader"
signature = b"\x89PNG\r\n\x1a\n"
checks = 0


def chunk(kind, data):
    return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))


def png(w, h, raw, depth=8, color=2, interlace=0, extra=b""):
    ihdr = struct.pack(">IIBBBBB", w, h, depth, color, 0, 0, interlace)
    return signature + chunk(b"IHDR", ihdr) + extra + chunk(b"IDAT", zlib.compress(raw)) + chunk(b"IEND", b"")


def luma(image):
    out = bytearray()
    rgba = image.convert("RGBA")
    pixels = rgba.get_flattened_data() if hasattr(rgba,"get_flattened_data") else rgba.getdata()
    for r, g, b, a in pixels:
        v = (77*r + 150*g + 29*b + 128) >> 8
        out.append((v*a + 255*(255-a) + 127)//255)
    return bytes(out)


with tempfile.TemporaryDirectory(prefix="deepstoa-images-") as work:
    work = Path(work)
    exe = work / "decode.exe"
    common = ["gcc", "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror"]
    subprocess.run(common + ["-DSTBI_NO_SIMD", "-I", str(component / "include"),
        str(component / "image_loader.c"), str(project / "tests/decode_file.c"),
        "-o", str(exe)], check=True)
    converter = work / "converter.exe"
    subprocess.run(common + ["-I", str(project / "main"), str(project / "main/png_to_epd.c"),
        str(project / "tests/test_png_to_epd.c"), "-o", str(converter)], check=True)
    subprocess.run([str(converter)], check=True, timeout=10)

    def run(path, size=(480, 800), expected=0, reference=None, tolerance=0):
        global checks
        output = work / "decoded.l8"
        result = subprocess.run([str(exe), str(path), str(output), *map(str, size)],
            capture_output=True, text=True, timeout=30)
        assert result.returncode == expected, (path.name, result.returncode, expected, result.stdout, result.stderr)
        info = list(map(int, result.stdout.split()))
        if not expected:
            pixels = output.read_bytes()
            assert len(pixels) == size[0]*size[1]
            assert info[1:3] == list(size)
            if reference is not None:
                assert len(reference) == len(pixels)
                deltas = [abs(a-b) for a, b in zip(pixels, reference)]
                delta = max(deltas)
                assert delta <= tolerance, (path.name, "pixel delta", delta,
                    "mean", sum(deltas)/len(deltas), "count>4", sum(x>4 for x in deltas))
        checks += 1
        return info

    pattern = Image.new("RGBA", (480, 800))
    pattern.putdata([((x*3+y)%256, (y*7)%256, (x+y*2)%256, (x*11+y)%256)
        for y in range(800) for x in range(480)])
    for mode in ("RGBA", "RGB", "L", "LA", "1", "P"):
        image = pattern.convert(mode)
        path = work / (mode+".png")
        image.save(path)
        run(path, reference=luma(image))
    indexed = pattern.convert("RGB").quantize(colors=16)
    path = work / "palette_alpha.PNG"
    indexed.save(path, transparency=bytes(range(0, 256, 16)))
    with Image.open(path) as im:
        run(path, reference=luma(im))
    for progressive in (False, True):
        for mode in ("RGB", "L", "CMYK"):
            path = work / f"jpeg_{mode}_{progressive}.JPEG"
            pattern.convert(mode).save(path, quality=92, progressive=progressive, subsampling=0)
            with Image.open(path) as im:
                run(path, reference=luma(im), tolerance=4)
    # Actual content determines the decoder; a misleading suffix cannot select it.
    disguised = work / "really_jpeg.png"
    disguised.write_bytes((work / "jpeg_RGB_False.JPEG").read_bytes())
    assert run(disguised)[3] == 2

    # Independently generate RGB16 and Adam7, including tiny empty passes.
    for size in ((1, 1), (3, 5), (19, 17), (480, 800)):
        w, h = size
        image = Image.new("RGB", size)
        image.putdata([((x*13+y)%256, (x+y*7)%256, (x*3+y*5)%256)
            for y in range(h) for x in range(w)])
        raw = bytearray()
        for ox, oy, sx, sy in ((0,0,8,8),(4,0,8,8),(0,4,4,8),(2,0,4,4),(0,2,2,4),(1,0,2,2),(0,1,1,2)):
            if ox>=w or oy>=h:
                continue
            for y in range(oy, h, sy):
                raw.append(0)
                for x in range(ox, w, sx):
                    raw.extend(image.getpixel((x,y)))
        path = work / f"adam7_{w}_{h}.png"
        path.write_bytes(png(w, h, raw, interlace=1))
        run(path, size, reference=luma(image))
    path = work / "rgb16.png"
    image16 = Image.new("RGB", (8, 8))
    image16.putdata([((i*17)%256, (i*31)%256, (i*7)%256) for i in range(64)])
    raw = b"".join(b"\0" + b"".join(struct.pack(">HHH", *(v*257 for v in image16.getpixel((x,y))))
        for x in range(8)) for y in range(8))
    path.write_bytes(png(8, 8, raw, depth=16, extra=chunk(b"bKGD", b"\0\0\0\0\0\0")))
    run(path, (8,8), reference=luma(image16))

    # Wrong dimensions are rejected before pixel decoding, even if IDAT is broken.
    for w, h in ((800,480), (479,800), (480,799), (1632,2720), (0,800), (0xffffffff,800)):
        path = work / f"wrong_{w}_{h}.png"
        path.write_bytes(signature + chunk(b"IHDR", struct.pack(">IIBBBBB",w,h,8,2,0,0,0)) + chunk(b"IEND",b""))
        info = run(path, expected=3)
        assert info[1:3] == [w, h]
    for size in ((800,480), (1632,2720)):
        bad_jpg = work / f"wrong_{size[0]}.jpg"
        Image.new("RGB",size).save(bad_jpg)
        info = run(bad_jpg, expected=3)
        assert info[1:3] == list(size)
    for path in sorted((root / "assets/wallpaper").glob("*.png")):
        before = hashlib.sha256(path.read_bytes()).hexdigest()
        run(path, expected=3)
        assert hashlib.sha256(path.read_bytes()).hexdigest() == before

    good = (work / "RGB.png").read_bytes()
    corrupt = bytearray(good)
    corrupt[40] ^= 1
    variants = {
        "bad_crc": bytes(corrupt), "truncated": good[:-6], "trailing": good+b"extra",
        "animated": good[:33]+chunk(b"acTL",struct.pack(">II",1,0))+good[33:],
        "unknown_critical": good[:33]+chunk(b"ABCD",b"")+good[33:],
    }
    for name, data in variants.items():
        path = work / (name+".png")
        path.write_bytes(data)
        run(path, expected=2)
    path = work / "truncated.jpg"
    path.write_bytes(disguised.read_bytes()[:-10])
    run(path, expected=2)
    path = work / "unsupported.png"
    Image.new("RGB",(480,800)).save(path, format="GIF")
    run(path, expected=2)
    path = work / "oversize.png"
    with path.open("wb") as f:
        f.seek(4*1024*1024)
        f.write(b"\0")
    run(path, expected=4)
    run(work / "missing.png", expected=1)
    path = work / "inflate_limit.png"
    path.write_bytes(png(480,800,b"\0"*(8*1024*1024)))
    run(path, expected=5)
    print(f"PASS: {checks} PNG/JPEG cases: whole-image decode, alpha, progressive, dimensions, integrity and allocation limits")
