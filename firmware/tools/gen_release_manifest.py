#!/usr/bin/env python3
"""Generate manifest.json for GitHub-hosted MoePCB firmware and official presets.

Blog/web hosts stay free of .bin and .json blobs (matching MyBlogSource's
"firmware and project files stay out of the blog site" rule). This script
reads the built binaries in firmware/build/ and presets in presets/, computes
exact sizes, IEEE CRC-32, and SHA-256, and writes a manifest.json ready to be
published on a `release` branch or GitHub Pages.
"""

import argparse
import datetime
import hashlib
import json
import os
import subprocess
import sys
import zlib

REPO_ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
DEFAULT_RAW_BASE = (
    "https://raw.githubusercontent.com/Sighthesia/MoePCB_DAPLink/release"
)
DEFAULT_RELEASE_PAGE = (
    "https://github.com/Sighthesia/MoePCB_DAPLink/releases/latest"
)


def git_version():
    try:
        out = subprocess.check_output(
            ["git", "-C", REPO_ROOT, "describe", "--always", "--dirty"],
            text=True,
            stderr=subprocess.DEVNULL,
        ).strip()
        return out or "dev"
    except Exception:
        return "dev"


def file_hashes(path):
    with open(path, "rb") as fh:
        data = fh.read()
    crc = zlib.crc32(data) & 0xFFFFFFFF
    sha = hashlib.sha256(data).hexdigest()
    return len(data), f"0x{crc:08X}", sha


def build_manifest(build_dir, presets_dir, base_url, version):
    base = base_url.rstrip("/")
    firmware = []

    candidates = [
        ("cirno-app-vcp", "cirno", "app_ota", "cirno_app_vcp.bin", "Cirno App (Web/BLE OTA)"),
        ("cirno-factory-vcp", "cirno", "factory_isp", "cirno_factory_vcp.bin", "Cirno Factory (首次 ISP 烧录)"),
        ("reimu-app-vcp", "reimu", "app_ota", "reimu_app_vcp.bin", "Reimu App (Web/BLE OTA)"),
        ("reimu-factory-vcp", "reimu", "factory_isp", "reimu_factory_vcp.bin", "Reimu Factory (首次 ISP 烧录)"),
    ]
    for fid, board, kind, filename, label in candidates:
        full = os.path.join(build_dir, filename)
        if not os.path.isfile(full):
            continue
        size, crc32, sha256 = file_hashes(full)
        firmware.append(
            {
                "id": fid,
                "board": board,
                "kind": kind,
                "label": label,
                "version": version,
                "filename": filename,
                "size": size,
                "crc32": crc32,
                "sha256": sha256,
                "url": f"{base}/firmware/{filename}" if base else f"./firmware/{filename}",
            }
        )

    presets = []
    if os.path.isdir(presets_dir):
        for name in sorted(os.listdir(presets_dir)):
            if not name.endswith(".json"):
                continue
            full = os.path.join(presets_dir, name)
            with open(full, "r", encoding="utf-8") as fh:
                obj = json.load(fh)
            if obj.get("schema") != "moepcb-config/v1":
                sys.exit(f"invalid preset schema in {full}")
            presets.append(
                {
                    "id": os.path.splitext(name)[0],
                    "board": obj.get("board", "cirno"),
                    "name": obj.get("preset", os.path.splitext(name)[0]),
                    "url": f"{base}/presets/{name}" if base else f"./presets/{name}",
                }
            )

    return {
        "schema": "moepcb-manifest/v1",
        "repo": "https://github.com/Sighthesia/MoePCB_DAPLink",
        "releasePage": DEFAULT_RELEASE_PAGE,
        "updatedAt": datetime.datetime.now(datetime.timezone.utc)
        .isoformat()
        .replace("+00:00", "Z"),
        "version": version,
        "firmware": firmware,
        "presets": presets,
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--build-dir",
        default=os.path.join(REPO_ROOT, "firmware", "build"),
        help="directory containing compiled *_app_vcp.bin / *_factory_vcp.bin",
    )
    parser.add_argument(
        "--presets-dir",
        default=os.path.join(REPO_ROOT, "presets"),
        help="directory containing official moepcb-config/v1 JSON presets",
    )
    parser.add_argument(
        "--base-url",
        default=DEFAULT_RAW_BASE,
        help="public CORS-enabled base URL (e.g. raw.githubusercontent.com or GitHub Pages)",
    )
    parser.add_argument("--version", default=None, help="override firmware version label")
    parser.add_argument(
        "-o", "--output", default="-", help="output path ('-' for stdout)"
    )
    args = parser.parse_args()

    manifest = build_manifest(
        args.build_dir,
        args.presets_dir,
        args.base_url,
        args.version or git_version(),
    )
    text = json.dumps(manifest, ensure_ascii=False, indent=2) + "\n"
    if args.output == "-":
        sys.stdout.write(text)
    else:
        os.makedirs(os.path.dirname(os.path.abspath(args.output)), exist_ok=True)
        with open(args.output, "w", encoding="utf-8") as fh:
            fh.write(text)
        print(f"wrote {args.output} ({len(manifest['firmware'])} firmware, {len(manifest['presets'])} presets)")


if __name__ == "__main__":
    main()
