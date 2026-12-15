"""Build two fixed-peer images. A Studio record selects devices, not rights."""
import argparse
import json
import re
import subprocess
from pathlib import Path


def identity(value):
    if not isinstance(value, str) or not re.fullmatch(r"(?:moepcb:)?[0-9a-fA-F]{12}", value):
        raise ValueError("expected a full six-byte factory ID")
    raw = value.removeprefix("moepcb:").upper()
    if raw in {"0"*12, "F"*12, "0123456789AB"}:
        raise ValueError("invalid factory ID")
    return raw


def partner_from_store(path, central):
    pairs = json.loads(path.read_text(encoding="utf-8"))["pairs"]
    key = "moepcb:" + identity(central).lower()
    peer = pairs[key]
    if pairs.get(peer) != key or peer == key or peer != "moepcb:" + identity(peer).lower():
        raise ValueError("expected a symmetric Studio pair")
    return identity(peer)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--central", required=True, type=identity)
    other = parser.add_mutually_exclusive_group(required=True)
    other.add_argument("--vcp", type=identity)
    other.add_argument("--pairs", type=Path)
    args = parser.parse_args()
    central = args.central
    vcp = args.vcp or partner_from_store(args.pairs, central)
    if central == vcp:
        parser.error("partner cannot be the local board")
    root = Path(__file__).resolve().parents[1]
    for board, peer, role in ((central, vcp, "ble-central"), (vcp, central, "vcp")):
        target = "usb-dap-native-runtime-" + role
        subprocess.run(["make", "-C", str(root), "FIXED_PEER=" + peer, target], check=True)
        image = root / "build" / ("partner-" + peer) / ("cirno_" + target.replace("-", "_") + ".bin")
        print(f"{board} <- {image}", flush=True)


if __name__ == "__main__":
    main()
