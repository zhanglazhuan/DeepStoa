"""Generate GitHub Release attachments from a built DeepStoa application."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import struct
from datetime import datetime, timezone


def package(build_dir, output_dir, repo, tag, *, expected_project="DeepStoa",
            asset_name="DeepStoa.bin", changelog="", min_battery=30, mandatory=False):
    if not re.fullmatch(r"[A-Za-z0-9_.-]+/[A-Za-z0-9_.-]+", repo):
        raise ValueError("repo must be owner/repository")
    if not re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9._-]*", tag):
        raise ValueError("tag must contain letters, digits, dots, underscores or hyphens")
    description = json.loads((build_dir / "project_description.json").read_text(encoding="utf-8"))
    version = description["project_version"]
    if not re.fullmatch(r"\d+\.\d+\.\d+", version) or any(int(p) > 65535 for p in version.split(".")):
        raise ValueError("project version must be numeric x.y.z (each part <= 65535)")
    if description["project_name"] != expected_project or description["target"] != "esp32s3":
        raise ValueError(f"expected the ESP32-S3 {expected_project} application")
    if not re.fullmatch(r"[A-Za-z0-9_.-]+\.bin", asset_name):
        raise ValueError("asset name must be a simple .bin filename")
    if len(changelog.encode("utf-8")) >= 512 or not 1 <= min_battery <= 100:
        raise ValueError("changelog must be under 512 UTF-8 bytes; min_battery must be 1-100")
    binary = (build_dir / description["app_bin"]).read_bytes()
    if not 288 <= len(binary) <= 0x300000 or binary[0] != 0xE9:
        raise ValueError("invalid application image or image exceeds 3 MiB slot")
    if struct.unpack_from("<I", binary, 32)[0] != 0xABCD5432:
        raise ValueError("missing ESP application descriptor")
    image_version = binary[48:80].split(b"\0", 1)[0].decode("ascii")
    image_project = binary[80:112].split(b"\0", 1)[0].decode("ascii")
    if image_version != version or image_project != description["project_name"]:
        raise ValueError("binary descriptor does not match project_description.json; rebuild first")
    digest = hashlib.sha256(binary).hexdigest()
    manifest = {
        "version": version, "project": expected_project, "board": "deepstoa-v1.1", "chip": "esp32s3",
        "url": f"https://github.com/{repo}/releases/download/{tag}/{asset_name}",
        "size": len(binary), "sha256": digest,
        "date": datetime.now(timezone.utc).date().isoformat(), "changelog": changelog,
        "min_battery": min_battery, "mandatory": bool(mandatory),
    }
    output_dir.mkdir(parents=True, exist_ok=True)
    (output_dir / asset_name).write_bytes(binary)
    (output_dir / "manifest.json").write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
    (output_dir / "SHA256SUMS.txt").write_text(f"{digest}  {asset_name}\n", encoding="ascii")
    return manifest


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build-dir", type=Path, default=Path(__file__).resolve().parents[1] / "build")
    parser.add_argument("--out-dir", type=Path)
    parser.add_argument("--repo", default="zhanglazhuan/DeepStoa")
    parser.add_argument("--tag", required=True)
    parser.add_argument("--changelog-file", type=Path)
    parser.add_argument("--min-battery", type=int, default=30)
    parser.add_argument("--mandatory", action="store_true")
    args = parser.parse_args()
    output = args.out_dir or Path(__file__).resolve().parents[1] / "dist/ota" / args.tag
    try:
        changelog = args.changelog_file.read_text(encoding="utf-8") if args.changelog_file else ""
        result = package(args.build_dir, output, args.repo, args.tag,
                         changelog=changelog, min_battery=args.min_battery, mandatory=args.mandatory)
    except (ValueError, KeyError, OSError) as error:
        parser.exit(1, f"Packaging failed: {error}\n")
    print(f"Prepared v{result['version']}: {result['size']} bytes -> {output}")
    print("Attachments: DeepStoa.bin, manifest.json, SHA256SUMS.txt (not uploaded)")
