#!/usr/bin/env python3
"""Generate manifest.json for Grace GitHub Releases dual-node OTA updates."""

from __future__ import annotations

import argparse
import hashlib
import json
import re
import urllib.parse
from pathlib import Path

SEMVER_RE = re.compile(r"^[0-9]+\.[0-9]+\.[0-9]+(-[0-9A-Za-z.-]+)?$")
REPO_RE = re.compile(r"^[A-Za-z0-9_.-]+/[A-Za-z0-9_.-]+$")
ALLOWED_TARGETS = frozenset({
    "esp32_wroom_node_a",
    "esp32s3_node_a",
    "esp32s3_node_b",
    "esp32s3_all_in_one",
    "esp32s3_lb_base",
})


def build_manifest(version: str, tag: str, repo: str, dist_dir: Path) -> dict:
    clean_ver = version.lstrip("vV").strip()
    if not SEMVER_RE.match(clean_ver):
        raise ValueError(f"Invalid semver version: {version!r}")
    if not REPO_RE.match(repo):
        raise ValueError(f"Invalid GitHub repo: {repo!r}")
    encoded_tag = urllib.parse.quote(tag.strip(), safe="")
    if not encoded_tag:
        raise ValueError("Tag cannot be empty")

    targets: dict[str, dict] = {}
    for bin_path in sorted(dist_dir.glob("*.bin")):
        target_name = bin_path.stem
        if target_name not in ALLOWED_TARGETS:
            continue
        data = bin_path.read_bytes()
        if not data:
            raise ValueError(f"Empty firmware binary: {bin_path}")
        sha256_hex = hashlib.sha256(data).hexdigest()
        targets[target_name] = {
            "url": f"https://github.com/{repo}/releases/download/{encoded_tag}/{bin_path.name}",
            "sha256": sha256_hex,
            "size": len(data),
        }
    return {
        "version": clean_ver,
        "tag": tag.strip(),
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
    parser.add_argument(
        "--require-all",
        action="store_true",
        help="Fail unless every target in ALLOWED_TARGETS is present",
    )
    args = parser.parse_args()

    dist_dir = Path(args.dist_dir)
    manifest = build_manifest(args.version, args.tag, args.repo, dist_dir)
    if not manifest["targets"]:
        raise SystemExit(f"No valid .bin files found in {dist_dir}")
    if args.require_all:
        missing = sorted(ALLOWED_TARGETS - set(manifest["targets"]))
        if missing:
            raise SystemExit(f"Missing required firmware targets: {', '.join(missing)}")

    out_path = Path(args.out) if args.out else (dist_dir / "manifest.json")
    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
    print(f"Wrote {out_path} with {len(manifest['targets'])} target(s).")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
