#!/usr/bin/env python3
"""selftest_vcp_loopback.py - prove vcp_loopback.py can report PASS.

Why this exists
---------------
vcp_loopback.py returned "0 of 64 bytes" against the real probe. A tester that
has only ever printed FAIL has not been shown to work: the same silence comes
from a broken script (wrong termios, a select() that never fires, a read that
discards the reply) as from a device that never transmits. The project's first
rule is that an instrument has to be shown to give a correct result on the side
known to work before its readings mean anything.

So this builds a virtual null-modem with pty, echoes one end into the other, and
points the real script at it. Everything the script touches -- tty path, termios
raw 8N1, VTIME reads, select(), the payload pattern, the comparison -- is the
same code path it uses against /dev/ttyACM*, so a PASS here means the harness is
sound and the probe's silence is the probe's.

A negative control runs too: with the echo removed, the script must report FAIL.
A checker that passes when the data is absent is no better than one that fails
when it is present.

    python3 firmware/tools/selftest_vcp_loopback.py
"""

import os
import pty
import re
import subprocess
import sys
import termios
import threading
import time

HERE = os.path.dirname(os.path.abspath(__file__))
SCRIPT = os.path.join(HERE, "vcp_loopback.py")


def run_against(link_path, rounds, expect):
    """Run the real script against link_path with an echo thread running or not."""
    master_fd, slave_fd = pty.openpty()
    slave_name = os.ttyname(slave_fd)

    stop = threading.Event()

    def echo_loop():
        # 115200 8N1 raw on the far end, then copy bytes through until told to stop.
        try:
            attrs = termios.tcgetattr(slave_fd)
            attrs[0] = attrs[1] = attrs[3] = 0
            attrs[2] = (attrs[2] | termios.CS8) & ~(termios.PARENB | termios.CSTOPB)
            attrs[4] = attrs[5] = termios.B115200
            termios.tcsetattr(slave_fd, termios.TCSANOW, attrs)
        except Exception:
            pass
        while not stop.is_set():
            try:
                data = os.read(master_fd, 4096)
            except OSError:
                return
            if not data:
                return
            try:
                os.write(master_fd, data)
            except OSError:
                return

    thread = None
    if expect == "PASS":
        thread = threading.Thread(target=echo_loop, daemon=True)
        thread.start()
        time.sleep(0.2)

    try:
        proc = subprocess.run(
            [sys.executable, SCRIPT, "--device", slave_name,
             "--rounds", str(rounds), "--bytes", "64", "--timeout", "2.0"],
            capture_output=True, text=True, timeout=90,
        )
    finally:
        stop.set()
        if thread:
            thread.join(timeout=2)
        for fd in (master_fd, slave_fd):
            try:
                os.close(fd)
            except OSError:
                pass

    out = proc.stdout + proc.stderr
    verdict = "PASS" if proc.returncode == 0 else "FAIL"
    print("--- 期望 %s，脚本报告 %s（退出码 %d）" % (expect, verdict, proc.returncode))
    for line in out.strip().splitlines():
        print("    " + line)
    print("    verdict match: %s"
          % ("YES" if verdict == expect else "NO"))
    return verdict == expect


def main():
    print("阳性对照：虚拟空调制解调器回环，脚本应报 PASS")
    ok_pass = run_against(None, rounds=5, expect="PASS")
    print("")
    print("阴性对照：不回环，脚本应报 FAIL（否则这台仪器毫无判别力）")
    ok_fail = run_against(None, rounds=2, expect="FAIL")

    print("")
    if ok_pass and ok_fail:
        print("PASS  vcp_loopback.py 的判读可信：能报 PASS，也能报 FAIL")
        return 0
    if not ok_pass:
        print("FAIL  脚本在已知能通的一侧都报 FAIL —— 它的 FAIL 不说明设备有问题")
    if not ok_fail:
        print("FAIL  脚本在已知不通的一侧报 PASS —— 它没有判别力")
    return 1


if __name__ == "__main__":
    sys.exit(main())