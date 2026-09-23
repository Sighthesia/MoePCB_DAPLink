# AGENTS.md

ReimuMoePCB：CH32V208WBU6 艺术图案 PCB 调试器（目标成为 ARM 芯片的 CMSIS-DAP/DAPLink）。当前状态：PCB 网表 + 图案转 DXF 脚本 + CMSIS-DAP（USB HID）固件 + 最小 GPIO 测试固件，均未上板验证。

## 仓库结构

- `pcb_art_to_dxf.py` + `input_file_0.jpeg` → 生成 `Reimu_ArtPCB_10x10cm.dxf`（多层 DXF，用于嘉立创打样）
- `Netlist_FS_2026-09-17.txt`：网表（EasyEDA 导出），引脚事实来源
- `firmware/`：CH32V208 固件（Makefile + 官方 ch32v20x SDK）
  - `firmware/dap/`：USB HID + DAP 胶水层（基于 SDK CompatibilityHID 示例改）
  - `firmware/dap/usb_hid_probe_*`：原生 CompatibilityHID USB 枚举对照固件
  - `firmware/dap/usb_dap_native_runtime_*`：复用原生 USBFS、接入 CMSIS-DAP 请求队列的运行时隔离固件
  - `firmware/cmsis_dap/`：ARM CMSIS-DAP 核心副本（Apache-2.0，含 DAP_config.h 板级配置）

## 固件构建

SDK 不在仓库内，构建时需要外部克隆（Makefile 的 `SDK_DIR` 默认指向 `../vendor/ch32v20x`，`check-sdk` 会校验 commit 是否为固定版本）：

```bash
# 1. 获取 SDK（固定 revision）
git clone https://github.com/openwch/ch32v20x ../vendor/ch32v20x

# 2. 构建（产出到 firmware/build/*.hex / *.bin / *.elf）
make SDK_DIR=../vendor/ch32v20x CROSS_COMPILE=riscv-none-embed- all

# 2b. 构建 CMSIS-DAP 固件（firmware/build/reimu_dap.hex/bin）
make SDK_DIR=../vendor/ch32v20x CROSS_COMPILE=riscv-none-embed- daplink

# 2c. 构建原生 USB HID 枚举对照固件（firmware/build/reimu_usb_hid_probe.hex/bin）
make SDK_DIR=../vendor/ch32v20x CROSS_COMPILE=riscv-none-embed- usb-hid-probe

# 2d. 构建包含 DAP 核心但跳过 DAP_Setup 的枚举隔离固件
make SDK_DIR=../vendor/ch32v20x CROSS_COMPILE=riscv-none-embed- usb-dap-isolation

# 2e. 使用已验证原生 CompatibilityHID 驱动，仅加入 CMSIS-DAP 核心
make SDK_DIR=../vendor/ch32v20x CROSS_COMPILE=riscv-none-embed- usb-dap-native

# 2f 使用已验证原生 USBFS 驱动，并启用 EP1/EP2 CMSIS-DAP 运行时队列
make SDK_DIR=../vendor/ch32v20x CROSS_COMPILE=riscv-none-embed- usb-dap-native-runtime

# 2g. 枚举回归二分调试固件（与 runtime 同源码，仅关闭部分行为）
#  a=钩子+BSS（无 Setup、无 Service）；b=仅 Setup；c=仅 Service；d=链接 DAP 核心但不执行
make SDK_DIR=../vendor/ch32v20x CROSS_COMPILE=riscv-none-embed- usb-dap-debug-a usb-dap-debug-b usb-dap-debug-c usb-dap-debug-d

# 3. 语法检查（无需链接）
make SDK_DIR=../vendor/ch32v20x check
```

- 当前本机没有 `riscv-none-embed-` 工具链，需要临时用 PlatformIO 的 ESP 工具链：`CROSS_COMPILE=/home/Sighthesia/.platformio/packages/toolchain-riscv32-esp/bin/riscv32-esp-elf-`
- 固件必须定义 `CH32V20x_D8W`（CH32V208 专用宏），否则默认编译为 CH32V203_D6
- SDK 头文件 `ch32v20x.h` 的默认芯片宏是 `CH32V20x_D6`，编译选项必须显式覆盖

### ⚠️ 链接脚本陷阱：`.sdata2` 孤儿节导致 `.data` 载地址非对齐（USB 静默）

GCC 的 RISC-V 后端默认把 **≤8 字节的 `const` 数组**放进 `.sdata2` 节（RISC-V 小数据，默认阈值 8 字节，无需 `-msmall-data-limit`）。本仓库会命中它的有：

- `cmsis_dap/DAP.c` 的 `static const char DAP_FW_Ver[] = "1.3.0"`（6 字节）
- `dap/usb_hid_probe_device.c` 用的 USB 字符串描述符 `MyLangDescr`（4 字节）

`Link.ld` 原先没有 `.sdata2` 输出节，ld 把它当**孤儿节**塞到 `.text` 尾部。`MyLangDescr` 是 4 字节、恰好保持对齐；一旦链入 DAP 核心，多出的 6 字节 `DAP_FW_Ver` 就把紧随其后的 `.data` 载地址挤成 `≡2 (mod 4)`。而 `startup_ch32v20x_D8W.S` 的 `.data` 拷贝循环是 `lw`/`sw` 4 字节步进，**对 flash 做非对齐字读取**；更糟的是该循环跑在 `csrw mtvec` 之前，异常直接送进 ROM 默认陷阱处理，CPU 永久挂死 → USB 完全静默、无任何枚举节点。

**修复**：`Link.ld` 的 `.text` 输出节显式收编 `*(.sdata2 .sdata2.*)`，`.bss` 收编 `*(.sbss2 .sbss2.*)`，并加 `ASSERT((_data_lma & 3) == 0, ...)` 让此类回归在链接期直接报错。

**排查方法**（一句话）：`grep -E "^\.data.*load address" build/*.map`，地址必须 4 字节对齐。本次 13 个 debug 镜像与该结论 100% 吻合（对齐的全部能枚举，非对齐的全部静默），且与镜像尺寸、DAP 是否执行、HSE/HSI 时钟源均无关。

## 硬件关键信息

- 主控：CH32V208WBU6（QFN-68），青稞 V4C 核，RV32IMAC，128K Flash + 64K RAM
- 晶振：32 MHz（X1），HSE 频率在 SDK 中由 `CH32V20x_D8W` 宏自动选择
- USB：PB6=D-、PB7=D+（经 R17/R18 串联），非默认 PA11/PA12（这两个引脚接了 AT2401C 射频芯片）
- SWD 输出：新网表 `Netlist_ReimuMoePCB_DAPLink_2026-09-23.txt` 中 `CLK_O`=U2.21/PA5、`DIO_O`=U2.23/PA7；未连接目标复位输出，U2.8/NRST 是主控复位
- DAPLink 主用 ARM 芯片，不走 WCH 专用 RISC-V 调试协议
- 烧录：优先用 USB ISP（wchisp），但芯片需先进入 bootloader；BOOT0 按键 + 上拉，BOOT1 下拉

## PCB 工艺图层

`pcb_art_to_dxf.py` 用 CIELAB 色彩聚类区分 4 个物理层，参数在文件头部集中配置；输出固定为 10×10 cm 以内（`TARGET_MAX_DIM_MM = 98`，留 2 mm 余量）。修改图案处理逻辑时保持缩放/平移基准不变（以 Edge_Cuts 包络框为准）。

## 验证状态

- 编译通过：`reimu_gpio_test.hex/bin`（PA0 输出 2Hz 方波），尚未上板验证
- 编译通过：`reimu_dap.hex/bin`，包含 USB HID CMSIS-DAP 命令处理；USB ISR 使用 GCC 兼容的裸入口并以 `mret` 返回；尚未上板验证 USB 枚举或 SWD 通信
- 实机确认：`reimu_usb_dap_native.bin` 可枚举 VID `0x1A86`、PID `0x8019`，产品 `CH32V20x`，序列号 `0123456789`
- `usb-dap-native-runtime` 复用该已验证镜像的 USBFS 驱动、描述符、端点 DMA 和 ISR；EP1 OUT 使用 4 槽请求环，主循环执行 `DAP_ExecuteCommand`，EP2 IN 受 busy 状态保护，并支持 HID `SET_REPORT`/`GET_REPORT`
- **已定位并修复 `usb-dap-native-runtime` 无法枚举的根因**：不是 DAP 代码、镜像尺寸、RAM 布局或时钟源，而是 `.sdata2` 孤儿节把 `.data` 载地址挤成非 4 字节对齐，startup 的 `lw`/`sw` 拷贝对 flash 做非对齐访问，在 `csrw mtvec` 之前就陷入异常。详见上文「链接脚本陷阱」。修复后 17 个目标全部链接通过且 `.data` 载地址对齐；待上板复测 `usb-dap-native-runtime`
- **实机确认（2026-09-21）**：`reimu_usb_dap_native_runtime.bin`（10240 字节，11 个 flash 扇区）烧录后**枚举成功**，VID/PID `0x1A86:0x8019`、产品 `CH32V20x`、序列号 `0123456789`，HID 接口 0 带 EP1 OUT(0x01)/EP2 IN(0x82) 两个 64 字节中断端点，与已验证的原生镜像身份一致。根因诊断得到闭环验证
- **烧录注意事项**：`wchisp` 与 CH32V208 bootloader 的握手是「一次会话」制——每次 USB 复位后只能成功执行一个操作（probe/flash 都算）。若遇到 `Operation timed out`，需先用 pyusb 做 `libusb_reset_device()` 再**直接** flash（中间不要插 probe）。`50-wchisp.rules` 只给 `4348:55e0` 开了 0666，运行态的 `1a86:8019` 是 HID 类、hidraw 节点归 root，非 root 用户无法访问
- **主机侧 hidraw 帧格式陷阱（曾误判为固件吞零）**：Linux 内核把 hidraw `write` 的首字节当 Report ID。本设备报告描述符无编号报告（ID 恒 0x00），主机每次必须写 65 字节 `[0x00, 64B DAP包]`，内核剥掉首字节后再发往设备；若直接写 64 字节且 DAP 命令号恰为 `0x00`（DAP_Info），首字节会被剥掉、设备看到错位命令（`[00,10,…]`→按 `SWJ_Pins` 回 `10a2`，`[00,F0]`→按无效命令回 `FF`）。libusb 纯中断传输（绕过 HID）已证明固件端协议完全正确（`[00,F0]`→`00 02 11 00`）。读侧设备发短包（实际响应长度），hidraw 直接返回实际字节。`firmware/tools/dap_probe.py` 已按 65 字节封装；pyOCD/OpenOCD 经 hidapi 自动处理，无需担心。
- **SWD 实测进展（2026-09-22）**：`DAP_Info` 7/7、`Connect`/`SWJ_*` 全对；`DAP_SWD_Sequence` 帧为 `[1D, 序列数N, info, data…]`（漏 N 会执行垃圾序列卡死，已踩坑）。对 STM32F103 的 IDCODE 读数始终 `ACK=0b111`（三种序列×两种时钟×复位保持×BOOT0=1 锁死均静默）。DIO_O 对地短接回环使响应变为 `05 00 00`，证明 tristate 释放+采样链路正常，固件 SWD 引擎无问题；线缆电压跟随正常、目标已上电 → 怀疑目标芯片硬件故障，待换片验证。
- pyOCD 认不出：产品字符串 `CH32V20x` 不含 `CMSIS-DAP`，且 `1a86:8019` 不在其已知列表（仅 `1a86:8011` WCH-Link）。改产品字符串需重烧录（用户按 BOOT 进 bootloader），待定；OpenOCD 按 VID:PID 直连不受影响。
- 网表引脚已核对：USB PB6/PB7；QFN-68 的 SWD 输出为 U2.21=PA5（CLK_O）、U2.23=PA7（DIO_O）；目标复位未接出，U2.8=NRST 是主控复位；BOOT 按键 U7/U9；WS2812 左路 DI=U2.36/PB13（5 颗），右路 DI=U2.16/PA2（7 颗）
- 未安装烧录工具（wchisp/wlink/probe-rs），首次烧录仍需用户手动操作

## 架构参考

- [prosper00/CH32V305-DAPLink-HS](https://github.com/prosper00/CH32V305-DAPLink-HS)（WCH-LinkE 的 CH32V305 USB2.0 HS DAPLink 固件，CherryUSB + CherryDAP）：可作后续架构演进参考，例如用 CherryUSB 的 `port/ch32/usb_dc_usbfs.c` 替换 WCH CompatibilityHID 驱动、或改用 WinUSB bulk 端点替代 HID。本次 USB 静默问题与 USB 协议栈选择无关，靠 `Link.ld` 修复即可，暂不需要引入该栈。
