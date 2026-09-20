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

## 硬件关键信息

- 主控：CH32V208WBU6（QFN-68），青稞 V4C 核，RV32IMAC，128K Flash + 64K RAM
- 晶振：32 MHz（X1），HSE 频率在 SDK 中由 `CH32V20x_D8W` 宏自动选择
- USB：PB6=D-、PB7=D+（经 R17/R18 串联），非默认 PA11/PA12（这两个引脚接了 AT2401C 射频芯片）
- SWD 输出：`CLK_O`=U2.36、`DIO_O`=U2.38、`DIR_O`=U2.18（电平转换器方向控制，非复位）
- DAPLink 主用 ARM 芯片，不走 WCH 专用 RISC-V 调试协议
- 烧录：优先用 USB ISP（wchisp），但芯片需先进入 bootloader；BOOT0 按键 + 上拉，BOOT1 下拉

## PCB 工艺图层

`pcb_art_to_dxf.py` 用 CIELAB 色彩聚类区分 4 个物理层，参数在文件头部集中配置；输出固定为 10×10 cm 以内（`TARGET_MAX_DIM_MM = 98`，留 2 mm 余量）。修改图案处理逻辑时保持缩放/平移基准不变（以 Edge_Cuts 包络框为准）。

## 验证状态

- 编译通过：`reimu_gpio_test.hex/bin`（2284 bytes，PA0 输出 2Hz 方波），尚未上板验证
- 编译通过：`reimu_dap.hex/bin`（当前 BIN 约 9 KiB），包含 USB HID CMSIS-DAP 命令处理；USB ISR 使用 GCC 兼容的裸入口并以 `mret` 返回；尚未上板验证 USB 枚举或 SWD 通信
- 实机确认：`reimu_usb_dap_native.bin` 可枚举 VID `0x1A86`、PID `0x8019`，产品 `CH32V20x`，序列号 `0123456789`
- `usb-dap-native-runtime` 复用该已验证镜像的 USBFS 驱动、描述符、端点 DMA 和 ISR；EP1 OUT 使用 4 槽请求环，主循环执行 `DAP_ExecuteCommand`，EP2 IN 受 busy 状态保护，并支持 HID `SET_REPORT`/`GET_REPORT`；但实机烧录后无法识别，需用 `usb-dap-debug-a/b/c/d` 二分定位（a=钩子+BSS，b=仅 Setup，c=仅 Service，d=链接 DAP 核心但不执行）
- 网表引脚已核对：USB PB6/PB7；QFN-68 的 SWD 输出为 U2.36=PB13、U2.38=PB15；U2.18=`DIR_O` 暂不驱动；BOOT 按键 U7/U9、WS2812 灯带 DI=U2.48
- 未安装烧录工具（wchisp/wlink/probe-rs），首次烧录仍需用户手动操作
