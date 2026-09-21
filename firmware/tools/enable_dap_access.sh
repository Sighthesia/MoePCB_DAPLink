#!/usr/bin/env bash
# 为非 root 用户开放 ReimuMoePCB DAPLink（CH32V208, 1a86:8019）的访问权限。
#
# 背景：运行态的 1a86:8019 是 USB HID 类设备，会被内核 usbhid 驱动接管，
# 生成的 /dev/hidrawN 节点权限是 crw------- root root。openocd / pyocd /
# hidapi 都读 hidraw，所以非 root 用户会报"找不到探头"。
# （对比：bootloader 的 4348:55e0 有 /usr/lib/udev/rules.d/50-wchisp.rules 开 0666。）
#
# 用法（只需一次）：
#   sudo firmware/tools/enable_dap_access.sh
set -euo pipefail

RULE=/etc/udev/rules.d/51-reimu-daplink.rules
cat > "$RULE" <<'EOF'
# ReimuMoePCB_DAPLink: CH32V208WBU6 CMSIS-DAP over USB HID (1a86:8019)
SUBSYSTEM=="usb", ATTR{idVendor}=="1a86", ATTR{idProduct}=="8019", MODE:="0666"
KERNEL=="hidraw*", SUBSYSTEM=="hidraw", ATTRS{idVendor}=="1a86", ATTRS{idProduct}=="8019", MODE:="0666"
EOF

udevadm control --reload-rules
udevadm trigger --subsystem-match=usb --attr-match=idVendor=1a86
udevadm trigger --subsystem-match=hidraw

echo "--- 已写入 $RULE ---"
cat "$RULE"
echo
echo "--- 当前 hidraw 节点权限 ---"
found=0
for h in /sys/class/hidraw/hidraw*; do
    [ -e "$h" ] || continue
    if grep -q "1A86:00008019" "$h/device/uevent" 2>/dev/null; then
        ls -l "/dev/$(basename "$h")" 2>/dev/null || true
        found=1
    fi
done
[ "$found" = 0 ] && echo "(未找到 1a86:8019 的 hidraw 节点，板子可能没插)"
echo
echo "--- 若权限仍显示 crw------- root root，重插一次 USB 即可 ---"
