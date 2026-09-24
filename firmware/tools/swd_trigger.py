#!/usr/bin/env python3
"""Generate repeatable SWD activity for a logic-analyzer capture.

Start sigrok-cli first, then run for example:

    python3 firmware/tools/swd_trigger.py --count 20

The script uses Linux hidraw's 65-byte write format: a zero Report ID
followed by one 64-byte CMSIS-DAP packet. It does not control target reset.
"""

import argparse
import os
import select
import sys
import time


VID = 0x1A86
PID = 0x8019
REPORT_SIZE = 64
DEFAULT_CLOCK = 1_000_000


def find_hidraw():
    """Return the hidraw node for the ReimuMoePCB DAPLink."""
    base = "/sys/class/hidraw"
    if not os.path.isdir(base):
        return None

    for name in sorted(os.listdir(base)):
        try:
            uevent = open(os.path.join(base, name, "device", "uevent")).read()
        except OSError:
            continue
        for line in uevent.splitlines():
            if not line.startswith("HID_ID="):
                continue
            _, vendor, product = line.split("=", 1)[1].split(":")
            if int(vendor, 16) == VID and int(product, 16) == PID:
                return f"/dev/{name}"
    return None


class DapHid:
    def __init__(self, path, timeout):
        self.fd = os.open(path, os.O_RDWR)
        self.timeout = timeout

    def close(self):
        os.close(self.fd)

    def command(self, request):
        if len(request) > REPORT_SIZE:
            raise ValueError(f"CMSIS-DAP request is {len(request)} bytes")

        packet = bytes(request).ljust(REPORT_SIZE, b"\x00")
        os.write(self.fd, b"\x00" + packet)
        ready, _, _ = select.select([self.fd], [], [], self.timeout)
        if not ready:
            return None
        return os.read(self.fd, REPORT_SIZE)


def send(dap, request, label, verbose):
    response = dap.command(request)
    if verbose:
        result = "TIMEOUT" if response is None else response.hex()
        print(f"  {label:<24} {bytes(request).hex():<24} -> {result}", flush=True)
    return response


def trigger_round(dap, clock, sequence_bits, verbose):
    # Select SWD and configure the probe clock.
    send(dap, [0x02, 0x01], "DAP_Connect(SWD)", verbose)
    send(dap, [0x11, *clock.to_bytes(4, "little")], "DAP_SWJ_Clock", verbose)
    send(dap, [0x13, 0x00], "DAP_SWD_Configure", verbose)

    # Long all-one SWJ sequence creates a clear local SWCLK burst.
    sequence_bytes = (sequence_bits + 7) // 8
    send(
        dap,
        [0x12, sequence_bits & 0xFF] + ([0xFF] * sequence_bytes),
        f"SWJ_Sequence({sequence_bits} bits)",
        verbose,
    )

    # Valid CMSIS-DAP Transfer request: index=0, count=1, DP IDCODE read.
    response = send(dap, [0x05, 0x00, 0x01, 0x02], "DP IDCODE read", verbose)

    # One SWD input sequence produces turnaround and sampling clocks even
    # without a target attached.
    send(dap, [0x1D, 0x01, 0x00], "SWD_Sequence(8 input bits)", verbose)
    send(dap, [0x03], "DAP_Disconnect", verbose)
    return response


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--dev", help="hidraw node, for example /dev/hidraw1")
    parser.add_argument("--count", type=int, default=10, help="number of trigger rounds")
    parser.add_argument("--interval", type=float, default=0.2, help="seconds between rounds")
    parser.add_argument("--clock", type=int, default=DEFAULT_CLOCK, help="SWD clock in Hz")
    parser.add_argument("--sequence-bits", type=int, default=255, help="SWJ burst length")
    parser.add_argument("--delay", type=float, default=0.0, help="delay before the first round")
    parser.add_argument("--timeout", type=float, default=1.5, help="HID response timeout")
    parser.add_argument("--once", action="store_true", help="send one round")
    parser.add_argument("-q", "--quiet", action="store_true", help="only print round summaries")
    args = parser.parse_args()

    if args.count < 1 or args.clock < 1 or not 1 <= args.sequence_bits <= 255:
        parser.error("count/clock must be positive and sequence-bits must be 1..255")

    path = args.dev or find_hidraw()
    if not path:
        sys.exit("未找到 1a86:8019 hidraw 节点，请确认 DAPLink 已连接。")

    count = 1 if args.once else args.count
    print(f"hidraw={path}, rounds={count}, clock={args.clock} Hz", flush=True)
    if args.delay:
        print(f"waiting {args.delay:g} seconds before first round", flush=True)
        time.sleep(args.delay)

    dap = DapHid(path, args.timeout)
    try:
        for index in range(count):
            if not args.quiet:
                print(f"== round {index + 1}/{count} ==", flush=True)
            response = trigger_round(dap, args.clock, args.sequence_bits, not args.quiet)
            ack = "?"
            if response is not None and len(response) >= 3:
                ack = f"0x{response[2]:02x}"
            print(f"round {index + 1}: DP response ACK/status={ack}", flush=True)
            if index + 1 < count:
                time.sleep(args.interval)
    except KeyboardInterrupt:
        print("\n捕获触发已停止。", file=sys.stderr)
    finally:
        dap.close()


if __name__ == "__main__":
    main()
