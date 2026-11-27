"""Package standalone OTA test builds using the production release tooling."""
import argparse
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "tools"))
from package_ota_release import package as shared_package


def package(build_dir, output_dir, repo, tag):
    return shared_package(build_dir, output_dir, repo, tag,
                          expected_project="deepstoa_t_ota", asset_name="t_ota.bin")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build-dir", type=Path, default=Path(__file__).resolve().parents[1] / "build")
    parser.add_argument("--out-dir", type=Path)
    parser.add_argument("--repo", default="zhanglazhuan/DeepStoa")
    parser.add_argument("--tag", required=True)
    args = parser.parse_args()
    output = args.out_dir or Path(__file__).resolve().parents[1] / "dist" / args.tag
    try:
        result = package(args.build_dir, output, args.repo, args.tag)
    except (ValueError, KeyError, OSError) as error:
        parser.exit(1, f"Packaging failed: {error}\n")
    print(f"Prepared v{result['version']}: {result['size']} bytes -> {output}")
    print("Attachments: t_ota.bin, manifest.json, SHA256SUMS.txt (not uploaded)")