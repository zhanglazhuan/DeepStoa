"""Optional PC-only helper: export 480x800 PNGs for copying to SD. Never run by CMake."""
import argparse
from pathlib import Path
from PIL import Image, ImageOps

WIDTH, HEIGHT = 480, 800


def prepare(source: Path, output: Path) -> None:
    files = sorted(p for p in source.iterdir() if p.is_file() and p.suffix.lower() in (".png", ".jpg", ".jpeg"))
    if not files:
        raise SystemExit(f"No PNG/JPEG files in {source}")
    names = set()
    for path in files:
        name = path.stem + ".png"
        if name.casefold() in names:
            raise SystemExit(f"Duplicate output filename: {name}")
        if path.resolve() == (output / name).resolve():
            raise SystemExit("Choose a separate output folder to preserve originals")
        names.add(name.casefold())
    output.mkdir(parents=True, exist_ok=True)
    for path in files:
        with Image.open(path) as original:
            image = ImageOps.exif_transpose(original).convert("RGBA")
            source_size = image.size
            image.thumbnail((WIDTH, HEIGHT), Image.Resampling.LANCZOS)
            canvas = Image.new("RGBA", (WIDTH, HEIGHT), "white")
            canvas.alpha_composite(image, ((WIDTH-image.width)//2, (HEIGHT-image.height)//2))
            target = output / (path.stem + ".png")
            canvas.convert("RGB").save(target, format="PNG", optimize=True)
        print(f"{path.name}: {source_size[0]}x{source_size[1]} -> {target} (480x800 PNG)")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    prepare(args.source, args.output)
