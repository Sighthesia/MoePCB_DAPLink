#!/usr/bin/env python3
"""监视 DAPLink 是否在复位/掉电重连。

重新枚举（总线地址或设备号变化）就是一次复位或掉电重上电。这条线上
H1.1(5V) 和 H1.3(3V3) 都经磁珠从 USB 取电，外部目标若从这里供电而电流
超过 USB 口和磁珠能给的，板子就会反复掉电——表现出来就是 SWD 永远不应答，
因为每次都在复位后的窗口里。

用法：
    python3 firmware/tools/daplink_watch.py --seconds 300
    python3 firmware/tools/daplink_watch.py --seconds 300 --probe   # 顺带周期性 DAP_Info
"""

import argparse
import os
import select
import subprocess
import sys
import time

VID, PID = 0x1A86, 0x8019
REPORT = 64


def find_daplink_hidraw():
    for name in sorted(os.listdir("/sys/class/hidraw")):
        try:
            uevent = open(f"/sys/class/hidraw/{name}/device/uevent").read()
        except OSError:
            continue
        for line in uevent.splitlines():
            if line.startswith("HID_ID="):
                _, vendor, product = line.split("=", 1)[1].split(":")
                if (int(vendor, 16), int(product, 16)) == (VID, PID):
                    return f"/dev/{name}"
    return None


def usb_identity():
    """DAPLink 在总线上的身份。地址一变就是一次重新枚举。"""
    out = subprocess.run(["lsusb"], stdout=subprocess.PIPE).stdout.decode(errors="replace")
    for line in out.splitlines():
        if f"{VID:04x}:{PID:04x}" in line.lower():
            parts = line.split()
            return f"Bus {parts[1]} Device {parts[5]}"
    return None


def dap_info(path, timeout=1.0):
    try:
        fd = os.open(path, os.O_RDWR)
    except OSError as exc:
        return f"打不开 {path}（{exc.strerror}）"
    try:
        os.write(fd, b"\x00" + bytes([0x00, 0xF0]) + b"\x00" * (REPORT - 2))
        ready, _, _ = select.select([fd], [], [], timeout)
        if not ready:
            return "超时无响应"
        data = os.read(fd, REPORT)
        if data and data[0] == 0x00 and len(data) >= 4:
            return f"OK 能力位 0x{int.from_bytes(data[2:4], 'little'):04x}"
        return f"异常响应 {data[:6].hex() if data else '空'}"
    finally:
        os.close(fd)


def main():
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--seconds", type=float, default=300, help="监视多少秒")
    parser.add_argument("--interval", type=float, default=5.0, help="轮询间隔秒")
    parser.add_argument("--probe", action="store_true",
                        help="每轮顺带做一次 DAP_Info，能看出卡死还是掉线")
    args = parser.parse_args()

    deadline = time.monotonic() + args.seconds
    last = None
    seen = []
    drops = 0
    round_no = 0
    print(f"监视 {args.seconds:g} 秒，每 {args.interval:g} 秒一次\n", flush=True)

    while time.monotonic() < deadline:
        round_no += 1
        now = usb_identity()
        hid = find_daplink_hidraw()
        stamp = time.strftime("%H:%M:%S")
        if now is None:
            drops += 1
            print(f"[{stamp}] 第{round_no:>3}轮: 不在总线上", flush=True)
        elif now != last:
            seen.append(now)
            note = f"地址变了（第{len(seen)}次出现）" if last else "首次出现"
            extra = f"  DAP_Info: {dap_info(hid)}" if hid else "  无 hidraw 节点"
            print(f"[{stamp}] 第{round_no:>3}轮: {now}  {note}{extra}", flush=True)
            last = now
        elif args.probe and hid:
            print(f"[{stamp}] 第{round_no:>3}轮: {now}  DAP_Info: {dap_info(hid)}", flush=True)
        time.sleep(args.interval)

    print(f"\n监视结束：{args.seconds:g} 秒内共 {round_no} 轮，"
          f"不在总线上 {drops} 次，出现过的地址 {len(seen)} 个：{seen}")
    if drops:
        print("=> 板子在掉电或复位。检查 H1 是不是在给外部目标供电，"
              "以及 USB 口和磁珠（F2/F4）能不能给得起。")
    elif len(seen) > 1:
        print("=> 出现过重新枚举：至少掉过一次。")
    else:
        print("=> 全程稳定，没有掉线或复位。")


if __name__ == "__main__":
    main()
