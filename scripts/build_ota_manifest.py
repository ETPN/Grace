#!/usr/bin/env python3
"""Generate manifest.json for Grace GitHub Releases dual-node OTA updates."""

from __future__ import annotations

import argparse
import hashlib
import json
from pathlib import Path


def build_manifest(version: str, tag: str, repo: str, dist_dir: Path) -> dict:
    targets: dict[str, dict] = {}
    for bin_path in sorted(dist_dir.glob("*.bin")):
        target_name = bin_path.stem
        data = bin_path.read_bytes()
        sha256_hex = hashlib.sha256(data).hexdigest()
        targets[target_name] = {
            "url": f"https://github.com/{repo}/releases/download/{tag}/{bin_path.name}",
            "sha256": sha256_hex,
            "size": len(data),
        }
    return {
        "version": version.lstrip("vV"),
        "tag": tag,
        "repo": repo,
        "targets": targets,
    }


def main() -> int:
    parser = argparse.ArgumentParser(description="Build Grace OTA manifest.json")
    parser.add_argument("--version", required=True, help="Semantic version (e.g. 0.2.0)")
    parser.add_argument("--tag", required=True, help="GitHub release tag (e.g. v0.2.0)")
    parser.add_argument("--repo", default="ETPN/Grace", help="GitHub owner/repo")
    parser.add_argument("--dist-dir", required=True, help="Directory containing <target>.bin files")
    parser.add_argument("--out", default="", help="Output manifest.json path (default: <dist-dir>/manifest.json)")
    args = parser.parse_args()

    dist_dir = Path(args.dist_dir)
    manifest = build_manifest(args.version, args.tag, args.repo, dist_dir)
    if not manifest["targets"]:
        raise SystemExit(f"No .bin files found in {dist_dir}")

    out_path = Path(args.out) if args.out else (dist_dir / "manifest.json")
    out_path.write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
    print(f"Wrote {out_path} with {len(manifest['targets'])} target(s).")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
