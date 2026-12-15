# 实验日志（追加式）

> 只追加，不改写历史行。当前状态见 `docs/CURRENT_STATE.md`。
> 每行是一次**可复现**的实验。失败与暂态也要记，并标注是否已被后续推翻。

---

## 2026-10-31 断电记忆「完全不生效」——四个独立的错，其中两个是我自己造的

用户报告：断电记忆没有实现，连「记忆开关」本身都无法记忆。

这条线索的正确读法是「有多层故障」，不是「某一处写错」。逐个查证后确认了**四个**彼此独立的错，
其中第 3 和第 4 条是**排查过程中我自己引入的误判**。

### 1. 地址写在了错误的窗口（真 bug）

`CIRNO_CONFIG_FLASH_ADDR` 原为 `0x0003F000`——即**执行时**该字节所在的地址（`Link_ble.ld` 的
`FLASH ORIGIN = 0`）。但 flash 编程控制器的 `FLASH->ADDR` 接受的是 **`0x0800_0000` 别名段**：

```
ch32v20x.h 中紧挨 FLASH_BASE 的注释（原文）：
    #define FLASH_BASE ((uint32_t)0x08000000)
        // FLASH base address in the alias region
```

WCH 每一个写 flash 的例程都用别名段：`FLASH_Program/main.c` 擦 `0x08008000` 与 `0x08020000`，
IAP 例程把校准字存 `0x08038000-4`。手册 2.3 存储器映射表也标 `0x08000000` 为
"Aliased to Flash or system memory depending on BOOT pins"，CodeFlash 480 KB 覆盖
`0x08000000..0x08077FFF`（`ValidAddrEnd = FLASH_BASE + 0x78000`），所以 `0x0803F000` 合法。

**关键坑**：把 0 基地址写进 `FLASH->ADDR` **不报错**，状态码照常返回成功，而那一页根本没动。
所以 `Config_Store_Save()` 一直返回“成功”，现场表现就是“记不住”。

### 2. 触摸改的图案/亮度从不落盘（真 bug）

`touch_input.c` 直接调 `LED_Animation_NextPattern()` / `LED_Animation_AddBrightness()`，
完全不知道 `panel_key.c` 存在。菜单只保存它自己那四项，于是用户整场切图案、调亮度全部丢失。

修法：`panel_key.c` 每轮**轮询**动画层的图案/亮度并与上次比对，谁改的都能抓到；
写入延迟 `PANEL_KEY_SAVE_DELAY_MS`（1.5 s），避免连按 4 档亮度擦 4 次页。

### 3. `lights_touch` 加载了记录却从不应用（真 bug）

`lights_touch_main.c` 调了 `Panel_Key_Init()`（加载），但**没有** `Panel_Key_ApplySettings()`（应用）。
两个纯灯效镜像读了记忆然后扔掉。

### 4. 记忆开关关不掉（真 bug，逻辑陷阱）

```c
if (settings.remember_enabled != 0U) { SaveSettings(); }
```

读作“只有用户要求记住时才写”。但**关掉记忆时** `remember_enabled` 刚刚被改成 0，
条件为假 → **“关闭记忆”这个动作是唯一一个永远不写的**。于是下次上电仍是开，用户无法关掉。

正确的问题不是“现在开着吗”，而是“存的和要的是不是还不一样”——两个方向都必须写。

### 5. ⚠️ 我自己造的误判 A：把 `FLASH_COMPLETE` 读成了 `TIMEOUT`

```c
typedef enum {
    FLASH_BUSY = 1, FLASH_ERROR_PG, FLASH_ERROR_WRP,
    FLASH_COMPLETE,     // = 4
    FLASH_TIMEOUT,      // = 5
}
```

我写的诊断工具按 **0 基**建表，于是把 `4`（成功）打印成 `TIMEOUT`。我在整整一轮里相信了这个读数，
并据此加了一段“擦写时关中断”的代码去修一个**不存在的**故障。

真正终结它的是新增的 `0x19` 命令（读 `FLASH->STATR`/`CTLR`）：

```
等待前 STATR=0x00  BSY=0
等待后 STATR=0x00  BSY=0        ← 芯片明确空闲
WaitForLastOperation 返回 = 4   ← 而 4 就是 COMPLETE
```

BSY 为 0 却报“忙等超时”在物理上不可能，除非状态码编号被误读——确实是。
修正读数后同一块板子：`erase=4 [COMPLETE] program=4 [COMPLETE] => 成功`。

关中断代码**保留**了：它本身是正确做法（BLE 中断向量与库代码都在被擦的 flash 里，
WCH 的 IAP 例程也 `NVIC_DisableIRQ`），代价为零，只是它不是病因。

### 6. 真 bug：结构体 padding 污染 CRC

`cirno_config_t` 在 `reserved` 前有 **2 字节编译器填充**（6 个 `uint8` 结束于 offset 18，
后面的 `uint32` 需 4 字节对齐）。`Config_Store_Defaults()` 逐字段赋值、**不清填充**，
而 CRC 覆盖 `sizeof()` 整块 → **填充是栈垃圾**（板上实测 `0x7F64`）→ 每次 CRC 都不同。

后果：`Save()` 的“内容相同就跳过擦除”永不成立，每次保存都真擦一页；且一个构建写的记录
可能通不过另一个构建的校验。

修法：`Defaults()` 先整块字节清零。实测连写三次，页面字节完全一致。

### 7. ⚠️ 我自己造的误判 B：板上跑的是老固件

排查到一半用 `ID_DAP_Info(4)` 问版本，答 `2.1.2`——即**所有改动之前的默认串**。
用户报告的“断电记忆没实现”测的是一个**不含这些代码的镜像**。

`wchisp` 的 `Verify OK` 只证明“写入的字节与文件一致”，**不证明这个文件是刚编的**。

修法：`DAP_FW_VER` 改为从 `build/fw_version.h` 取 git commit——**生成 header 而不是 `-D`**，
因为 make 不追踪 `CPPFLAGS`，`-D` 会在 checkout 后静默保留旧 commit（这条在修的过程中又踩了一次：
HEAD 是 `12adef6` 而镜像里是 `9f2bc79`）。
主机侧 `firmware/tools/fw_version.py`，**每次烧录后先跑它**。

### 结论与纪律

- **断电记忆现在确认工作**：菜单写入 → CRC 匹配 → 拔插 USB 后保持 → 重烧固件后仍存活
  （`wchisp` 只擦 code flash，配置页在应用区末尾未被覆盖）。
- 教训 1（已有纪律的再验证）：**「设备行为不符合预期」先问“板上跑的是哪个构建”**。
  版本自报现在是一条命令。
- 教训 2（新）：**工具的读数也要先验证**。状态码枚举 0 基/1 基读错，会让“成功”看起来像“失败”，
  并因此去修不存在的 bug。凡是要靠某个数值下结论，先用一条已知成功/已知失败的操作校准那个数值。
- 教训 3（新）：**CRC 覆盖 `sizeof(struct)` 时，结构体必须整块初始化**。逐字段赋值在存在
  padding 时会让校验和依赖栈内容。

| # | 实验 | 结果 | 状态 |
|---|---|---|---|
| 1 | `config_diag.py --write` 三次 | `erase=4 program=4`（COMPLETE），页面字节三次一致 | ✅ 通过 |
| 2 | 菜单双击切记忆项 → 读页 | `remember_enabled=1`，`crc=0x91239F6C` 匹配 | ✅ 通过 |
| 3 | 拔插 USB → 读页 | 记录完整保持 | ✅ 通过 |
| 4 | 重新烧录固件 → 读页 | 记录仍存活 | ✅ 通过 |

---

## 2026-10-04

条件：STM32H750VBT6 target，探针 `1a86:8019` / `0123456789` 与 Horco `faed:4873` / `88cc9289` 先后单独接入，示波器 SDS824X HD（`192.168.10.2:5025`，10x 探头）在第二轮之后接入并保持接入。全部 pyocd `0.45.1` / OpenOCD `0.12.0`，100 kHz。

| # | 实验 | 工具/命令要点 | 结果 | 状态 |
|---|---|---|---|---|
| 1 | Horco 基线 20 轮 | `pyocd cmd -u 88cc9289 -t stm32h750xx -f 100000 -M attach -c "readdp 0x00" -c "read32 0x5C001000"` | **20/20**，DPIDR 唯一值 `{0x6BA02477}`，DBGMCU 唯一值 `{0x20036450}` | ✅ 有效基线 |
| 2 | 本探针对照 20 轮 | 同上，`-u 0123456789` | **0/20**，全部 `No ACK`，无任何读数产生 | ⚠️ **历史暂态，已被 #3 推翻，不是当前诊断** |
| 3 | 本探针恢复后 20 轮复核 | 同 #2 | **20/20** `0x6BA02477` / `0x20036450` | ✅ 当前结论 |
| 4 | 示波器抓取期间 3 次单轮 | 每次触发前先截图后导 CSV | 3/3 读出同值 | ✅ |
| 5 | 通道归属判定 | 2 ms/div，CSV 5 ms 窗口 | C1 126 上升沿 / 9.4380 µs / 离散度 1.00% / 占空比 50.7%；C2 仅 3 上升沿 → **C1=SWCLK, C2=SWDIO** | ✅ 实测，推翻旧文档「CH2=clk」 |
| 6 | 时钟突发结构 | 同 #5 | 线复位 **51 高 / 16 低 / 51 高**，拆 3 个 USB 包；请求相位 8 时钟 | ✅ |
| 7 | OpenOCD `init` + examination ×5 | `openocd -d4 ... -c "adapter serial 0123456789" ... -c "init" -c "shutdown"` | **5/5**，`ap2`/`cpu0` 双 `examine-end`，8 断点 4 监视点，0 Error/0 Warning | ✅ 推翻旧结论 |
| 8 | OpenOCD `program` 烧录 | 上述命令改末段为 `-c "program <ELF> verify reset exit"` | **PASS**：`Programming Started` → `Verified OK` → `Resetting Target`，RC=0 | ✅ 推翻「openocd 写不进 flash」 |
| 9 | pyOCD 默认烧录 | `pyocd load -O connect_mode=attach --probe 0123456789 --target stm32h750xx --freq 100000 <ELF>` | `Erased 0 bytes (0 sectors), programmed 0 bytes (0 pages), identical 82944 bytes (81 pages)` | ⚠️ **仅校验，未写入** |
| 10 | pyOCD 强制擦写 | 上一条加 `-e chip` | **PASS**：`Erased chip, programmed 82944 bytes (81 pages), identical 0 bytes (0 pages) at 2.05 kB/s` | ✅ 当前结论 |

### 附注

- **#2 与 #3 之间未做任何 A/B。** 唯一物理变化是示波器探头接入 SWD 线。原因未定位，**不得据此声称固件或硬件根因**。待做实验：拔掉探头重跑 20 轮。
- #9 与历史文档里的 `identical 82944 bytes (81 pages) at 7.05 kB/s` 同型，说明**当年记为「烧录校验通过」的那次运行同样从未写入任何字节**。
- 目标固件在 2026-10-03 之后被换过：旧样本 reset 向量 `0x08013e59`，当前 `0x0800F761`。
- #5/#6 的 CSV 覆盖受 MCP 导出限制（5M/50M 点的 1/4~1/10），换时基前先算窗口，别把空档当空帧。

---

## 历史（2026-09-29 ~ 10-04 早期）

排障过程见 `docs/ARCHIVE/2026-09-29_to_10-04_swd-troubleshooting.md`。
**那些结论已被本文件 2026-10-04 的实验推翻，不可作为当前结论引用。**
## 2026-10-08 pyOCD 速率重测（正确单位，VCP 镜像 @ 6d02f72）

- 起因：发现 pyocd `-f` 单位是 Hz，历史 `-f 1`/`-f 10` 实际跑 1Hz/10Hz（示波器实测 SWCLK 1.11Hz）。
- `pyocd cmd -M attach` 全档通过：1/5/10/50/100/1000kHz 下 `readdp 0x00=0x6ba02477`，
  `read32 0x5C001000=0x20036450`，共 12 次读全部一次通过。
- 未解释：同台面 OpenOCD 50kHz+ 连 DP 都过不了，pyOCD 1000kHz 全过。原因未定位，不合并结论。

## 2026-10-08 OpenOCD examination flaky 备注（VCP 镜像）

- 现象：同一条 1kHz 全命令，一天内出现过 examination 全过 / ap2+cpu0 失败 / DPIDR 乱码三种结果；基线镜像同样复现过失败，排除 VCP 回归。
- pyOCD（`-f 1kHz`，DP+`read32`）全程稳定 12/12+，证明探针驱动与目标 AP 无恙；失败只出现在 OpenOCD examination 序列。
- 整块断电后重测：DPIDR 通过，cpu0 examination 通过（M7 r1p1），`0x5C001000=0x20036450`；
  附带一条非致命 `mem_ap_read: Failed to read memory at 0xe0001fbc`（FPB 地址，不影响后续 `mdw`）。
- 结论：台面 flaky，按「目标状态依赖」记录，不追根因。VCP 验收有效。

## 2026-10-08 USB 改名验证（分支镜像，rename + iSerial=0）

- 产品名/串口名 `MoePCB UART`→`CirnoMoePCB`（11 字符，bLength 不变），`iSerialNumber=0`。
- `lsusb`: `1a86:8019 QinHeng Electronics CirnoMoePCB`；`iSerial 0`；`/dev/ttyACM0` 正常枚举。
- pyocd list 照常识别（UID 变为端口推导值，每次现取）；`readdp=0x6ba02477`，`read32 0x5C001000=0x20036450`。
- OpenOCD：`adapter serial 0123456789` 已失效（找不到设备），改 `cmsis_dap_vid_pid 0x1a86 0x8019` 后 DPIDR 通过。
- VCP 回环 2/2 通过，改名无回归。中间 No ACK 插曲经断电恢复，系目标状态问题。


## 2026-10-14 Task 7 host diagnostics

Command:

    python3 -m unittest discover -s firmware/tools -p 'test_*.py' -v

Result:

    Ran 36 tests in 0.112s
    OK (skipped=1)

Command:

    python3 firmware/tools/moepcb_ble_console.py --help

Result: exit 0 (usage printed).

Note: the skipped test is the optional real-backend test
(test_real_backend_missing_adapter_is_skipped); it is skipped unless
MOEPCB_BLE_REAL=1 and a usable adapter is present.  No hardware, WCH SDK,
or BLE radio verification is claimed.

## 2026-10-14 Task 8 host/static verification (no radio, no WCH SDK, no cross toolchain)

Scope: host protocol/profile/central/wireless/reconnect tests, static
gates, ordinary/VCP dry-run isolation, BLE fail-closed checks,
descriptor/map availability. No flash performed, no hardware touched,
no radio results fabricated. Brief Steps 2/3/4 (Peripheral, Central,
coexistence hardware) left open.

Pre-check: `ps -eo pid,comm,args | grep -Ei "openocd|pyocd" | grep -v grep`
returned empty (no residual probe processes).

Host C tests (native gcc, strict `-std=c99 -Wall -Wextra -Werror
-pedantic -fsanitize=address,undefined`; wireless-link target
touch-rebuilt to prove no stale binary):

    make -C firmware test-moepcb-link           # moepcb_link_protocol C host tests: PASS
    make -C firmware test-moepcb-ble-profile    # moepcb_ble_profile/transport host boundary tests: PASS
    make -C firmware test-moepcb-ble-central    # moepcb_ble_central/peer host boundary tests: PASS
    make -C firmware test-moepcb-wireless-link  # moepcb_wireless_link host tests: PASS

Python host tests:

    python3 -m unittest discover -s firmware/tools -p 'test_*.py' -v
    # Ran 36 tests in 0.125s / OK (skipped=1)
    # The skip is test_real_backend_missing_adapter_is_skipped
    # (requires MOEPCB_BLE_REAL=1 plus a usable adapter).

Console (mock backend, no hardware):

    python3 firmware/tools/moepcb_ble_console.py --help                                    # exit 0
    python3 firmware/tools/moepcb_ble_console.py --backend mock --scan                    # 2 mock MoEPCB adverts, exit 0
    python3 firmware/tools/moepcb_ble_console.py --backend mock --best \
        --send-type 0x01 --no-subscribe                                                   # connect, write 10 bytes, disconnect, exit 0
    python3 firmware/tools/moepcb_ble_console.py --decode-hex 4d500110010502004142729c    # COMMAND seq=5 len=2, NEW, exit 0

Real-backend honesty (bleak installed, no adapter, no MOEPCB_BLE_MOCK):

    python3 firmware/tools/moepcb_ble_console.py --backend auto --scan   # "No matching advertisements found", exit 1
    python3 firmware/tools/moepcb_ble_console.py --backend bleak --scan  # same, exit 1 (no silent pass)

Static/fail-closed gates:

    make -C firmware check-ble-link                       # PASS: no forbidden BLE-callback calls
    make -C firmware check-ble-sdk                        # FAIL (exit 2): SDK directory not found: ../vendor/wchble
    make -C firmware ble-link-selftest                    # exit 2, stops at check-ble-sdk, no image linked
    make -C firmware usb-dap-native-runtime-ble-peripheral  # exit 2, same
    make -C firmware usb-dap-native-runtime-ble-central     # exit 2, same
    rg WCH symbols (GAPRole_Central|GATT_InitClient|PERIPHERAL_MAX_CONNECTION|CENTRAL_MAX_CONNECTION|bleConfig_t|TMOS_|tmos_|GAPROLE_|gattAttribute_t) over firmware/dap/moepcb_ble_* + moepcb_wireless_link.*  # no matches (rg exit 1)

Ordinary/VCP isolation (dry-run token scan):

    make -n -C firmware usb-dap-native-runtime | grep -cE 'MOEPCB_BLE|wchble|BLE_SDK|ble_task'      # 0
    make -n -C firmware usb-dap-native-runtime-vcp | grep -cE 'MOEPCB_BLE|wchble|BLE_SDK|ble_task'  # 0

Not runnable in this environment (left open, not claimed):

- Brief Step 1 baseline: `make -C firmware check` fails with
  `riscv-none-embed-gcc: not found` (exit 127 path, make exit 2), and
  full dry-run link stops at missing `../vendor/ch32v20x`
  (`system_ch32v20x.c` has no rule). No baseline hash recorded.
- `check_cfg_desc.py` needs a built `.elf`; `firmware/build/` holds only
  the 4 host-test binaries, no `.elf`/`.map`. No `Link_ble.ld` by design.
- No `/dev/ttyACM*` present; nRF Connect / two-board / coexistence steps
  not executed. AC-01 through AC-07 and AC-09 remain unchecked.

## 2026-10-14 BLE SDK gate and linker self-test

条件：本地 CH32V20x EVT `CH32V20x_BLE_LIB_V1.4`，SDK 位于仓库外；
PlatformIO `riscv32-esp-elf` 工具链，CH32V208 D8W linker boundary。未烧录，
未连接射频硬件，未声称 Peripheral/Central runtime 或无线 PASS。

    CROSS_COMPILE=/home/Sighthesia/.platformio/packages/toolchain-riscv32-esp/bin/riscv32-esp-elf- \
    BLE_SDK_DIR=/home/Sighthesia/0_Files/Producing/Hardware/MCU/CH32V/CH32V208/CH32V20xEVT/EVT/EXAM/BLE/LIB \
    make -C firmware check-ble-sdk

结果：✅ `PASS: BLE SDK package boundary verified`；69 个归档成员均为
ELF32/RISC-V/RVC/soft-float，项目最小 symbol contract 通过。EVT 归档缺少
可选 `Tag_RISCV_arch`，检查器按 ELF32 + Machine=RISC-V 记录 rv32 证据。

    SDK_DIR=/home/Sighthesia/0_Files/Producing/Hardware/MCU/CH32V/CH32V208/vendor/ch32v20x \
    CROSS_COMPILE=/home/Sighthesia/.platformio/packages/toolchain-riscv32-esp/bin/riscv32-esp-elf- \
    BLE_SDK_DIR=/home/Sighthesia/0_Files/Producing/Hardware/MCU/CH32V/CH32V208/CH32V20xEVT/EVT/EXAM/BLE/LIB \
    make -C firmware ble-link-selftest

结果：✅ ELF 链接成功，`text=158496 data=136 bss=4192`。map 确认应用
Flash 在 `0x00040000` 以下；应用 RAM 从 `0x20004000` 开始，栈位于
`0x2000F800`，Linker 三项断言通过。ELF 实际包含 `BLE_LibInit`、TMOS、
GAP Peripheral/Central、GATT Register/Notification、`LLE_IRQLibHandler`；
BLE-only freestanding `memcpy` 提供 WCH 归档所需 libc 边界。

状态：SDK gate 与 generic linker self-test ✅；WCH runtime adapter、NUS
GATT 注册、Peripheral/Central 镜像、手机/双板/射频验收仍 BLOCKED。

## 2026-10-14 WCH Peripheral runtime link

条件：同上，本地 EVT V1.4 package、PlatformIO RISC-V toolchain；无板卡烧录、
无手机/射频操作。新增 BLE-only WCH binding：BLE heap、RTC/TMOS timer、GAP
Peripheral、GGS/GATT 基础服务、NUS-compatible RX/Notify attributes、GAP
connection callbacks 和 bounded transport notify backend。

    SDK_DIR=/home/Sighthesia/0_Files/Producing/Hardware/MCU/CH32V/CH32V208/vendor/ch32v20x \
    BLE_SDK_DIR=/home/Sighthesia/0_Files/Producing/Hardware/MCU/CH32V/CH32V208/CH32V20xEVT/EVT/EXAM/BLE/LIB \
    CROSS_COMPILE=/home/Sighthesia/.platformio/packages/toolchain-riscv32-esp/bin/riscv32-esp-elf- \
    make -C firmware usb-dap-native-runtime-ble-peripheral

结果：✅ Peripheral `.elf/.hex/.bin` 链接成功，`text=178116 data=300
bss=19336`；Link_ble.ld Flash/RAM 断言通过。Central target 也可链接
共享 runtime boundary，但 Central scan/GATT discovery/CCCD binding 仍未实现，
其 public target 保持 BLOCKED。

状态：Peripheral runtime **build/link PASS only**；不得解释为 BLE 广播、手机
连接、NUS Notify 或双板通信 PASS。硬件验收仍待执行。

## 2026-10-14 WCH Peripheral runtime 烧录与上机检查

条件：worktree `/tmp/opencode/moepcb-ble-wireless`，分支 `feat/moepcb-ble-wireless`
@ `553c66f`（工作区干净）。本机 CH32V208WBU6 处于 USB ISP bootloader（`4348:55e0`）。
无手机 nRF Connect、无第二块板；未接触示波器（无 `AUTO`/`RUN`/`WFSU`）。

### 烧录前核对（全部实测）

- **重建一致性**：用上一节记录的 SDK/工具链命令重建，产出的 `.bin/.hex` 与既有产物
  **逐字节相同**（bin sha256 `64847f2de46e5f3fcda60a2b1e89c739f55024071e484cc2a9d64dcd12b31ae6`），
  `text=178116 data=300 bss=19336`。即有产物对应当前 HEAD。
- **边界**：`.fini` 止于 `0x2b7c4`，`_data_lma = 0x2b7c4`（4 字节对齐断言通过），bin
  178416 B（末地址 `0x2b8f0`），全部落在 `Link_ble.ld` 的 app Flash
  `0x00000000..0x0003ffff` 内；`0x00040000..`（BLE ROM 区）无任何内容。`nm` 无符号落在
  `0x00040000..0x0007ffff`。
- **ROM 合并要求（判定：本镜像不需要）**：本镜像与 WCH 官方非 OTA 例程
  `EVT/EXAM/BLE/Peripheral` 同属 **LIB 模式** —— 源码 `#include "wchble.h"`、构建无
  `-DWCHBLE_ROM`、`-lwchble` 把协议栈链接进 app（`GATT_Init/GAP_Init/LL_Init/
  TMOS_SystemProcess/LLE_IRQHandler` 都在 app 自己的 `.text` 内）；只有
  `OnlyUpdateApp_IAP` / `OnlyUpdateApp_Peripheral`（OTA 方式二 DFU）定义 `WCHBLE_ROM=1`
  并使用 0x00040000 处的独立 192K LIB 镜像。另实测 `libwchble.a` 全部 69 个目标文件与
  最终镜像中，`auipc`/`jalr` 取址均不在 `0x00040000..0x0006ffff`；该区间只出现
  `lui ...,0x40|0x50|0x60` 形式的**数值/位掩码常量**（如 `or`/`andi` 掩 0x40000、计数上限
  0x50000/0x60000），不是取址。因此 `wchble_rom.hex`（实测覆盖
  `0x00040000..0x0006ED20`，191744 B）**不参与本镜像烧录，无需合并**。
- **芯片实测**（`wchisp info`）：CH32V208WBU6[0x8019]，UID `3D-F9-1C-7A-4E-E0-A7-53`，
  BTVER 02.60，Code Flash protected: false，RDPR 未保护，SRAM_CODE_MODE 0b00
  （128K FLASH + 64K SRAM）。wchisp 报「Code Flash: 128KiB」与数据手册一致：表 2-1 注 1
  说明该 128K 是**零等待运行区 R0WAIT**，非零等待区为 `480K - R0WAIT`，CodeFlash 物理上限 480K
  （本镜像 174K 因此有一段落进非零等待区）。

### 工具/链路实测问题（wchisp Linux）

`wchisp 0.3.0`：首次命令成功，其后所有命令 `Error: Operation timed out`（含 `info`/`probe`/
`verify`，设备仍在 `lsusb` 中）；静置 210 s 不恢复。与上游 `ch32-rs/wchisp#22` 描述一致，
上游给出的对策是重新插拔。本次改用 **libusb 端口复位**（`dev.reset()`，不写 flash）恢复：
复位后设备重新枚举，连续 3 次请求均正常应答，随后 `wchisp` 单进程内多命令全部成功。
恢复脚本 `/tmp/opencode/wch-isp-recover.py`。

### 烧录（真实命令与输出）

    python3 /tmp/opencode/wch-isp-recover.py \
      wchisp -v flash firmware/build/cirno_usb_dap_native_runtime_ble_peripheral.bin

    [INFO] Chip: CH32V208WBU6[0x8019] ...
    [INFO] Verify OK
    [INFO] Now reset device and skip any communication errors
    [INFO] Device reset

（wchisp 默认流程 = 擦除 code flash → 写入 179200 B → 读回校验 → 复位；校验阶段读地址一直
推进到 `0x2b8xx`。判据取 `Verify OK` + `Device reset`。**旧 flash 内容未备份**：先前 `verify`
曾报 mismatch，说明板上原内容并非本镜像，而 wchisp 无 dump 子命令。）

### 后验证（最小、只读）

- ✅ USB 枚举：`4348:55e0` 消失，新枚举 `1a86:8019 QinHeng Electronics **Cirno CMSIS-DAP**`
  （bcdDevice 1.00，Mfr `wch.cn`，2 接口：If0 = HID class 3，If1 = vendor 0xFF，即
  CMSIS-DAP v1 + v2），新增 `/dev/hidraw6`（`hid-generic ... [wch.cn Cirno CMSIS-DAP]`）。
- ✅ 探针可见性：`pyocd list` → `wch.cn Cirno CMSIS-DAP  24TYZB4KGDC4ALHXZQFQQCLXGIVD2267`。
- ❌ **BLE 广播未观察到**：主机自带 BLE 控制器（Realtek `0bda:4853`，hci0 已上电）
  20 s 被动扫描共发现 7 个 LE 广播（0x004c/小米等），**没有** `MoEPCB-*` 名称、也没有
  NUS 服务 UUID（`6e400001-…`）的广播。**只记录「本次未观察到」，原因未定位，不得当结论。**
- **未验证**：手机 nRF Connect 连接、NUS RX 写 / TX Notify、双板 Central/Peripheral 通信、
  RSSI/MTU/断连重广播；SWD 侧未接 target（DAP 只验证到枚举与 pyocd 可见，未读 DPIDR）。

### 状态

- **烧录 PASS**：由 `Verify OK` + `Device reset` + 复位后以 `Cirno CMSIS-DAP` 重新枚举 +
  pyocd 列出该探针支持。
- **BLE 无线功能 BLOCKED / 未验证**：无手机与第二块板；一轮被动扫描未观察到广播。**不得据此
  声称 BLE 广播、连接、Notify 或双板通信 PASS。**
- 遗留风险：旧 code flash 内容未备份；目标固件若无法启动，重新进 ISP 本次只验证了端口复位路径，
  物理手段（PB22/上电时序）未验证；`BLE_SDK_LAYOUT.md` 中 "ROM image requirement / Flash
  reservation: TBD" 与本节判定的 LIB 模式结论需要人工确认后再改文档。

## 2026-10-15 Peripheral reflash and BLE rescan

条件：同一 CH32V208WBU6，最新 worktree commit `cf20312`，使用与上一节相同的
Peripheral binary；未接触示波器。构建产物 SHA-256 仍为
`64847f2de46e5f3fcda60a2b1e89c739f55024071e484cc2a9d64dcd12b31ae6`。

    wchisp -v flash firmware/build/cirno_usb_dap_native_runtime_ble_peripheral.bin
    # Verify OK
    # Device reset

烧录后 USB ISP `4348:55e0` 消失，重新枚举为 `1a86:8019 QinHeng Electronics
Cirno CMSIS-DAP`；`pyocd list` 可见探针。主机 Realtek `hci0` 使用
`bluetoothctl --timeout 30 scan on` 进行真实被动扫描，发现多个其他 LE 设备，
但没有 `MoEPCB-*`，也没有 NUS Service UUID `6e400001-b5a3-f393-e0a9-e50e24dcca9e`。

结果：烧录/校验/复位/USB 枚举 ✅；BLE 广播本轮仍未观察到，原因未定位，不构成 BLE
广播失败根因结论。手机连接、NUS RX/TX、Notify、Central 双板、RSSI/MTU 和断连恢复仍未验证。
`btmgmt find` 因当前会话权限不足退出，未作为 BLE 结果使用。

## 2026-10-15 LSI calibration firmware reflash and BLE scan

本轮在上一轮 Peripheral 镜像基础上加入 WCH EVT 同款
`Calibration_LSI(Level_64)`，在 `TMOS_TimerInit` 前校准内部 32 kHz 时钟。
新镜像 SHA-256：
`9a7b7e282eb8de040eb7dbf78dbcae33d047aa9b85e45c4cf3636fe8ecd17f4b`。

    wchisp info
    # CH32V208WBU6[0x8019], UID 3D-F9-1C-7A-4E-E0-A7-53,
    # Code Flash protected: false
    wchisp -v flash firmware/build/cirno_usb_dap_native_runtime_ble_peripheral.bin
    # Verify OK
    # Device reset

烧录后重新枚举为 `1a86:8019 Cirno CMSIS-DAP`，`pyocd list` 可见探针。
随后使用本机 Realtek `hci0`，Bleak 被动扫描 30 秒，共得到 56 个其他广播；
没有 `MoEPCB-*`，没有 NUS service UUID
`6e400001-b5a3-f393-e0a9-e50e24dcca9e`。`bluetoothctl` 同步扫描也未出现
目标设备。

结论：校准镜像烧录/校验/复位/USB 枚举 ✅；BLE 广播本轮仍未观察到。
该结果排除了“镜像尚未烧录校准修复”这一状态差异，但不定位 BLE 广播未出现的根因。
手机连接、NUS RX/TX、Notify、双板 Central/Peripheral、RSSI/MTU 和断连恢复仍未验证。

## 2026-10-15 BB IRQ bridge firmware reflash and BLE scan

本轮验证提交 `718a5f0`：新增强定义 `BB_IRQHandler()`，转发至 WCH
`BB_IRQLibHandler()`；BLE 链接检查确认该符号为强定义，避免 startup 弱处理函数死循环。
新 Peripheral 镜像 SHA-256：
`0d4855c6044d41ba4b46967b7f47b4cb931c05af33e0c6bc606404a63b46e6df`。

    wchisp info
    # CH32V208WBU6[0x8019], UID 3D-F9-1C-7A-4E-E0-A7-53,
    # Code Flash protected: false
    wchisp -v flash firmware/build/cirno_usb_dap_native_runtime_ble_peripheral.bin
    # Verify OK
    # Device reset

烧录后重新枚举为 `1a86:8019 Cirno CMSIS-DAP`，`pyocd list` 可见探针。主机
Realtek `hci0` 使用 Bleak 被动扫描 60 秒，共得到 69 个设备；没有 `MoEPCB-*`，
没有 NUS service UUID `6e400001-b5a3-f393-e0a9-e50e24dcca9e`。
`bluetoothctl` 同步扫描也未出现目标设备。

结论：强 `BB_IRQHandler` 镜像烧录/校验/复位/USB 枚举 ✅；BLE 广播仍未观察到。
因此“缺少 BB_IRQHandler 是唯一根因”已被本轮硬件复测否定；后续应继续核对完整
WCH HAL 初始化、时钟/RTC 生命周期和 BLE 芯片配置。手机连接、NUS RX/TX、Notify、
双板 Central/Peripheral、RSSI/MTU 和断连恢复仍未验证。

## 2026-10-15 Cirno external PA/LNA pin conflict found

根据 `PCB/reimu/Netlist_CirnoMoePCB_DAPLink_2026-09-27.txt`：

- U3 是外部 2.4 GHz 前端 `AT2401C`；U2.51 经 R20 接 U3.4 的 RF TX/RX，U3.10
  经 R22/C12 接 `ANT2`。
- `PA12` 同时连接 U2.47 与 U3.5；`PA11` 同时连接 U2.46 与 U3.6。
  AT2401C 的这两个脚是外部 PA 的 TXEN/RXEN 控制脚，方向与 WCH
  `blePaControlConfig_t` 的两个控制输出相符。
- `PA11/PA12` 也是 USB D-/D+。当前 BLE Peripheral runtime 启用 USB DAP，
  但没有调用 WCH 的 `BLE_PAControlInit()`；因此不能直接把这两个脚配置为 PA
  控制而继续声称 USB 与 BLE 可同时工作。

判定边界：这是网表和芯片脚位对应得到的**设计事实**，尚未用示波器测 U3.5/U3.6
电平，也尚未验证 AT2401C 的实际装配/焊接。它解释了为什么“BLE 栈已链接、USB
正常、无线完全不可见”仍可能同时成立。下一轮应先做 BLE-only + 外部 PA 控制
验证，或明确进行硬件改线；不能在现有 USB+BLE 镜像上盲目加入 PA 控制。

## 2026-10-15 BLE-only external PA diagnostic image

按方案 A 新增独立 target `ble-peripheral-pa-test`，不编译 USB DAP 源码，释放
PA11/PA12 给 Cirno 的 AT2401C `RXEN/TXEN`；在 `GAPRole_PeripheralInit()` 后调用
WCH `BLE_PAControlInit()`，并调用 `BLE_RegInit()` 做 RF 寄存器校准。普通
`usb-dap-native-runtime` 与 `usb-dap-native-runtime-vcp` 的 source list 未改变。

代码提交：`b8169cf test(bluetooth): add external PA diagnostic image`。

    make -C firmware ble-peripheral-pa-test
    # PASS: BLE PA test BB_IRQHandler is a strong definition
    # text=155552 data=276 bss=14000

诊断镜像：`firmware/build/cirno_ble_peripheral_pa_test.bin`，SHA-256：
`10f76d9183f43c7c995ea5de8abbfa920323791bf6e19b96c76bb3d8c783abf3`。
`make check`、普通 runtime 和 VCP runtime 均通过。ELF 符号包含
`BLE_PAControlInit`、`BLE_RegInit` 和强 `BB_IRQHandler`，不含 USB DAP
初始化路径。

本轮未烧录：芯片仍处于运行态 `1a86:8019 Cirno CMSIS-DAP`，`wchisp info`
返回无 `4348:55e0` ISP 设备。因此尚未取得 PA 控制版本的广播结果；进入 ISP
后应先烧录该诊断镜像，再用 Bleak/nRF Connect 扫描 60 秒，并用示波器观察
PA11/PA12 的 TXEN/RXEN 电平变化。

## 2026-10-15 BLE-only external PA diagnostic flash and scan

板子重新进入 ISP `4348:55e0` 后，烧录
`firmware/build/cirno_ble_peripheral_pa_test.bin`：

    wchisp -v flash firmware/build/cirno_ble_peripheral_pa_test.bin
    # Verify OK
    # Device reset

复位后 `1a86:8019` 不再枚举，符合 BLE-only 镜像不包含 USB 的预期。
本机 Realtek `hci0` 使用 Bleak 被动扫描 60 秒，共发现 66 个其他 BLE 设备，
没有 `MoEPCB-*`，没有 NUS service UUID
`6e400001-b5a3-f393-e0a9-e50e24dcca9e`；`bluetoothctl` 同步扫描也未发现目标。

结论：BLE-only + `BLE_PAControlInit` + `BLE_RegInit` 镜像烧录/校验 ✅，USB
消失符合设计；BLE 广播仍未观察到。该结果排除了“USB D+/D- 占用 PA 控制脚”作为
唯一根因，但尚未证明 PA11/PA12 控制电平、RF 空口发射或天线链路正常。下一步应
用示波器观察 PA11/PA12 的控制活动，并用 RF 仪器或官方最小广播镜像做正向对照。

### 示波器检查阻塞

本轮尝试连接 SDS824X HD `192.168.10.2:5025`，TCP 端口可建立连接，但设备在
`*IDN?`/状态查询时主动关闭会话，随后返回 `BrokenPipeError`。主机当前到该地址
的路由经 `Mihomo` 表 `2022`，ICMP 也无响应；因此没有发送时基、延迟、SINGLE
或波形导出命令，也没有得到 PA11/PA12 的平线或活动结论。待示波器 TCP 链路恢复
后，必须按“时基 → 延迟 → SINGLE → 回读 → 先截图后 CSV”顺序观察两根 PA 控制线。

## 2026-10-15 PA11/PA12 oscilloscope capture

子代理独占 SDS824X HD 完成只读检查，用户确认通道归属为 `C3=PA11/RXEN`、
`C4=PA12/TXEN`。仪器：SDS08A0Q909185，固件 `4.8.12.1.1.6.5`；C3/C4
均 DC1M、10x 探头、5 V/div、offset 0。配置和回读按时基、延迟、NORM 武装顺序
执行；NORM 期间未观察到触发，数据导出前未使用 WFSU。

原始产物位于 `/tmp/opencode/`：

- `ble-pa-c3-c4-armed.png`
- `ble-pa-c3-c4-norm-60s.png`、`ble-pa-c3-c4-norm-60s-view.png`
- `ble-pa-c3-c4-C3.csv`、`ble-pa-c3-c4-C4.csv`（NORM 无触发，0 点）
- `ble-pa-c3-c4-auto-live.png`、`ble-pa-c3-c4-auto-live-view.png`
- `ble-pa-c3-c4-C3-auto.csv`、`ble-pa-c3-c4-C4-auto.csv`
- `ble-pa-c3-c4-100ms-live.png`、`ble-pa-c3-c4-100ms-live-view.png`
- `ble-pa-c3-c4-C3-100ms.csv`、`ble-pa-c3-c4-C4-100ms.csv`

观测：C4 以 1.67 V 上升沿在 NORM 模式等待超过 60 s 仍为 Ready；50 us/div
实时窗口和 100 ms/div（约 1 s 窗口）中，C3/C4 均为约 0 V，min `-0.17 V`、
max `0 V`，无跳变；C3 的约 188 mV PKPK 为底噪。示波器在同一会话中可正常
采样和导出其他帧，不能把结果归因于仪器完全失效。

结论：当前 BLE-only PA 镜像运行期间，PA11/PA12 未观察到控制活动；这不能单独
证明 PA 控制链硬件损坏，仍需区分 BLE 栈未进入 RF 事件、GPIO/PA 初始化未生效、
AT2401C 钳位或探头接触问题。下一步应加入一次受控 GPIO 翻转/静态电平对照，或
用已知 GPIO 输出镜像验证 C3/C4 探头接触，再决定是否继续 RF 仪器测试。

## 2026-10-15 PA GPIO probe image oscilloscope verification

烧录 GPIO-only 对照镜像 `cirno_ble_pa_gpio_test.bin` 后，子代理独占示波器验证
`C3=PA11`、`C4=PA12`。原始产物位于 `/tmp/opencode/`：
`ble-pa-gpio-c3-c4-screen.png`、`ble-pa-gpio-c3-c4-screen-fixed.png`、
`ble-pa-gpio-c3-c4-C3.csv`、`ble-pa-gpio-c3-c4-C4.csv`。

结果：C3 为约 `1.00 kHz`、C4 为约 `497 Hz`，两路均约 0 至 `3.32 V`、50% 占空，
两路频率严格 2:1；上升时间约 9.3 ns，只有边沿振铃。结论：PA11/PA12、C3/C4
通道及探头链路 ✅，此前 PA 控制线静态低电平不是探头接触造成的假象。

发现测试镜像的时间参数错误：`100 us` tick 配合 5/10 tick 半周期实际产生
1 kHz/500 Hz，而不是注释目标 10 kHz/5 kHz。已在提交
`0e8af5f fix(bluetooth): correct PA GPIO probe rates` 中改为 `10 us` tick。
修正镜像 SHA-256：
`656968d98af4906aa4213f4e005fa3bdfa492e3a882b6eafee24fedac1fda830`。

当前修正镜像尚未重新烧录：板子仍运行 GPIO-only 镜像，USB 和 ISP 均未枚举，
`wchisp` 当前找不到 `4348:55e0`。因此 10 kHz/5 kHz 的第二轮实测仍待重新进入 ISP。

### 后续实测补充

GPIO-only 修正镜像运行期间，实测频率为 **4.74 kHz 和 9.5 kHz**。若读数顺序
对应当前标注 `C3=PA11`、`C4=PA12`，则两路实际表现约为目标 `5 kHz/10 kHz`
的倒序：C3≈PA12，C4≈PA11。两路均有稳定方波，说明 GPIO 输出、示波器采集
和探头接触均有分辨力；当前需要重新核对探头物理接点或 C3/C4 通道归属，不能
继续把 C3 固定解释为 PA11、C4 固定解释为 PA12。
## 2026-10-15 BLE-only PA runtime capture and scan

子代理独占完成 BLE-only 外部 PA 镜像的烧录、示波器观察和 BLE 扫描。

烧录镜像：`firmware/build/cirno_ble_peripheral_pa_test.bin`，SHA-256
`10f76d9183f43c7c995ea5de8abbfa920323791bf6e19b96c76bb3d8c783abf3`。
芯片为 CH32V208WBU6，UID `3D-F9-1C-7A-4E-E0-A7-53`；`wchisp` 返回
`Verify OK` 和 `Device reset`。开始时 ISP 设备未枚举，约 9 分钟后出现并成功烧录。

### 示波器

仪器：SDS824X HD `SDS08A0Q909185`，固件 `4.8.12.1.1.6.5`；C3/C4 均为
DC1M、10x、1 V/div。配置为 1 ms/div、100 MSa/s、trigger delay `-4 ms`，
SINGLE/NORM 按顺序回读；先截图后 CSV，未发送 AUTO/RUN/WFSU。

产物位于 `/tmp/opencode/moepcb-ble-wireless/`：

- `ble-pa-runtime-c3-c4-trigger-c4.png`
- `ble-pa-runtime-c3-c4-trigger-c4-c3.csv`
- `ble-pa-runtime-c3-c4-trigger-c4-c4.csv`（0 点）
- `ble_scan_result.json`、`ble_scan_log.txt`
- `flash_log.txt`、`usb_watch.log`

C3 静态测量约 mean `-2.2 mV`、PKPK `75 mV`、max `+33 mV`；C4 mean
约 `-0.5 mV`、PKPK `92 mV`、max `+50 mV`，均接近地，没有有效 3.3 V CMOS
控制电平。C4 以 1.5 V 触发的帧已 Stop；C3 触发帧只见约 26 us、约 +/-0.1 V
的窄脉冲群，更像耦合/探头地环路拾取，不像 PA_EN 驱动。C3 以 50 mV 触发
等待 60 s 未触发；C4 CSV 为空，受 SDS824X HD 当前 WAVEDESC/DAT2 导出
兼容性限制，C4 只以截图和面板测量作辅助证据。

### BLE 扫描

Bleak 60 秒共发现 143 个其他设备；`MoEPCB-*` 匹配为 0，NUS UUID
`6e400001-b5a3-f393-e0a9-e50e24dcca9e` 匹配为 0。

结论：BLE-only 镜像烧录成功，但本轮仍未观察到广播，也未观察到有效 PA11/PA12
控制电平。由于 BLE-only 镜像没有 USB 心跳，阴性结果仍不能区分“初始化后卡死/跑飞”
与“PA 控制配置未生效”。另外，GPIO 对照虽证明两条物理测量链路有方波，但本轮
不能仅凭 C3/C4 标签重新确认 PA11/PA12 的物理归属。下一步应制作带独立 1 Hz
心跳 GPIO 的 BLE+PA 镜像，先证明主循环存活，再定位 PA 控制时序；同时用 GPIO
对照固定同一物理探头位置的引脚归属。

## 2026-10-16 Generic BLE Peripheral flash and host scan

烧录镜像：`firmware/build/cirno_usb_dap_native_runtime_ble_peripheral.bin`，大小
`180104` bytes，SHA-256：
`0d4855c6044d41ba4b46967b7f47b4cb931c05af33e0c6bc606404a63b46e6df`。

目标：CH32V208WBU6，UID `3D-F9-1C-7A-4E-E0-A7-53`，代码区未保护。

    wchisp info
    # CH32V208WBU6[0x8019], Code Flash protected: false
    timeout -k 10 120 wchisp -v flash firmware/build/cirno_usb_dap_native_runtime_ble_peripheral.bin
    # Verify OK
    # Device reset

烧录后 USB 复位验证通过：重新枚举为 `1a86:8019 Cirno CMSIS-DAP`，包含 2 个接口：
HID class 3 和 vendor-specific CMSIS-DAP；`pyocd list` 可见
`wch.cn Cirno CMSIS-DAP`。复位后 `wchisp info` 找不到 ISP 设备，符合应用镜像已运行
的预期。

主机 Realtek `hci0` 使用 Bleak 被动扫描 45 秒，共发现 102 个 BLE 设备；
`MoEPCB-*` 匹配数为 0，NUS 服务 UUID
`6e400001-b5a3-f393-e0a9-e50e24dcca9e` 匹配数为 0。

结论：本轮 **烧录/校验/复位/USB 枚举通过**；BLE 空口发现 **未通过或原因未定位**。
不能据此声称通用 BLE 广播成功，也不能仅凭 USB 正常推断 BLE 栈、外部 PA 或天线链路
正常。下一步应制作带独立运行心跳和可观测 BLE 初始化状态的诊断镜像，再区分主循环
卡死、WCH BLE 时钟/初始化、外部 PA 控制和 RF 天线问题。

## 2026-10-17 WCH official Broadcaster flash and scan

烧录 WCH EVT 官方 `BLE/Broadcaster` 例程。该例程是 BLE Broadcaster，不是
Peripheral：只能发不可连接广播，不注册 GATT 服务。

镜像：`/tmp/opencode/wch-broadcaster-cirno/wch_broadcaster.bin`，大小
`129216` bytes，SHA-256：
`a1bf1a614b6ede93d39183b4188a256bed4a4bde6b21179532296b122ed21491`。

目标 UID：`3D-F9-1C-7A-4E-E0-A7-53`。`wchisp flash` 返回 `Verify OK` 和
`Device reset`。

Bleak 使用本机 Realtek `hci0` 被动扫描 60 秒，共发现 107 个设备，匹配到官方
Broadcaster：

| 项目 | 实测值 |
|---|---|
| 扫描名称 | `abc` |
| 地址 | `E0:4E:7A:1C:F9:3D` |
| RSSI | `-70 dBm` |
| Service UUID | 无 |

源码中的 `Broadcaster` 字符串位于 scan response，但该官方例程使用
`GAP_ADTYPE_ADV_NONCONN_IND`，扫描器实际报告的 Local Name 是广告包中的短名称
`abc`。广告数据还包含厂商数据 `ble 04`，不是 GATT 服务。

补充硬件条件：本轮测试已拆除 `AT2401C`，将 CH32V208WBU6 的 `ANT` 引脚直接
连接天线。此条件下官方 Broadcaster 能被扫描发现。

结论：这次结果证明当前芯片 BLE 栈、BLE 时序、BLE 中断、QFN68 `ANT` 引脚、
直接天线主路径和扫描器均可工作；此前 `wch_ble_uart` 和 `MoEPCB-*` 不可见，
不能再优先归因于通用 BLE 栈或手机扫描器。故障边界已收窄到 `AT2401C` 外部
前端链路。当前尚不能仅凭本轮区分 AT2401C 供电、焊接/装配、匹配网络、
TXEN/RXEN 电平时序或前端芯片损坏。

## 2026-10-17 WCH Broadcaster with AT2401C control

使用新增镜像 `firmware/build/cirno_wch_broadcaster_at2401c.bin`，通过
`BLE_PAControlInit()` 控制 Cirno 外部 AT2401C：`PA12=TXEN`、`PA11=RXEN`，
并调用 `BLE_RegInit()`。镜像 SHA-256：
`3cbf75c07f24bc7aacb15803d4ea97573a79d8d80e356fae547619e1aee15ade`。

用户使用手机扫描确认可以发现官方 Broadcaster 的 `abc` 广播名称。

结论：**接入 AT2401C 控制后，经过 AT2401C 的 BLE Broadcaster 已可被发现**。
这证明当前 TXEN/RXEN GPIO 映射、控制极性和 AT2401C 外部 RF 路径至少满足
Broadcaster 发射要求；与此前拆除 AT2401C 直连天线时的 `abc` 发现结果一致。
本结果不等同于 `wch_ble_uart` GATT Peripheral 或 `MoEPCB-*` NUS 服务已通过，
后两者仍需单独烧录和扫描验证。

## 2026-10-17 MoEPCB complete-name advertising isolation

使用 `cirno_moepcb_broadcaster_at2401c.bin`，保持已验证的 WCH Broadcaster
任务、AT2401C 控制和 `GAP_ADTYPE_ADV_NONCONN_IND`，把完整本地名称
`MoEPCB-4EE0` 直接放入主广播包；本轮刻意不包含 NUS UUID，也不使用 scan response。
镜像 SHA-256：
`239a4f063b7d1d49b990b6153ed11166f88c6f5c68902e4149d3d6e700b920c1`。

用户确认 nRF Connect 可发现完整名称 `MoEPCB-4EE0`。结合此前同一 WCH Broadcaster
任务下短名 `MoEPCB` + 128-bit NUS UUID 主广播包可发现、而完整名称位于 scan
response 的镜像在 `ADV_NONCONN_IND` 下只显示短名，结论是：主广播路径和名称构造正常；
`ADV_NONCONN_IND` 不提供 scan response，因此不能用它验证 scan response 名称。

本轮只验证了完整名称广播，**未验证 NUS UUID 广播、GATT Peripheral、连接或数据收发**。
完整名称（13-byte AD field）与 Flags（3 bytes）及 128-bit UUID AD field（18 bytes）
合计 34 bytes，超过 legacy advertising data 的 31-byte 上限；后续要同时公布完整名和
UUID，需使用可扫描的广播角色/事件并把其中一项放入 scan response，或采用其他明确支持的
广播方案，不能把两项直接塞进同一个 legacy 主广播包。

## 2026-10-18 BLE 运行态崩溃根因：基带中断入口从未 `mret`（静态结论，未上机复验）

症状取 `b13ef7d` 崩溃记录（`python3 firmware/tools/ble_diag_read.py --fault`）：
`mcause=2`（非法指令）、`mepc=0xBEEF0080`、`kind=HARDFAULT`、`stage=0x14`（STARTED）、
`heartbeat=11`。即广播开启后 11 轮主循环死亡。本轮排查**全部是静态证据，无硬件动作**。

| # | 观测 | 结论 |
|---|---|---|
| 1 | `riscv32-esp-elf-gcc 8.4` 对 `__attribute__((interrupt("WCH-Interrupt-fast")))` 只报 `'interrupt' attribute directive ignored` | vendor 的 `void BB_IRQHandler(void){ BB_IRQLibHandler(); }` 被编成**裸尾跳**：`j BB_IRQLibHandler`，函数仅 4 字节 |
| 2 | `BB_IRQLibHandler`（lib，0x24f8，276 字节）体内无任何 `mret`，末尾是 `addi sp,sp,16; ret`；其 sp 相对访问只有自己帧里的 `ra/s0/s1`，不碰调用者帧 | 它按普通 C 函数返回，**不会替调用者退出陷阱** |
| 3 | lib 自己的 `LLE_IRQHandler`（0x32f0）：存全部 GPR（128B）→ 经函数指针调 `LLE_IRQLibHandler` → 恢复 → **`mret`**；本仓库 `USBFS_IRQHandler`（0x549c）同形 | 向量入口的正确形态就是"自己 `mret`"；BB 桥缺的正是这一步 |
| 4 | `.vector` 经 `ALIGN(1024)`，`_vector_base=0x400`，条目 n（= `*_IRQn` 枚举值，`ch32v20x.h`）在 `0x400+4n`；实测 USBFS(59)→`0x4ec`、BB(63)→`0x4fc`、LLE(64)→`0x500` | BB 槽位确实指到那个裸尾跳 |
| 5 | `main`（0x33bc）把 **`0xBEEF0080` 常驻在 `s3`**（`lui s3,0xbeef0; addi s3,s3,128`）——它是 `NVIC_SystemReset()` 写 PFIC CFGR 的键值（`NVIC_KEY3|1<<7`） | 主循环调用的每个函数都会把 `s3`（=0xBEEF0080）存进自己的栈帧 |

机制：第一次基带中断进裸尾跳 → 库函数 `ret` 回到**被打断代码的 `ra`**（不是 `mepc`），
陷阱帧没被弹出、`mstatus.MIE` 不再恢复；上一级按错位的基准弹栈时读到的 `ra`
就是邻槽里的 `0xBEEF0080` → 跳过去执行 → 该地址取指得 0/垃圾 → 非法指令，
`mepc` 记为 `0xBEEF0080`。主循环常驻的复位键值解释了为什么**恰好是这个值**，
也解释了同一缺陷在 vendor Broadcaster 镜像上只表现为时好时坏（那里没有该常量常驻）。

**结论边界**：记录里没有中断计数，因此**没有直接证明第一次中断来自 BB**。
可证的是：全树审计后 BB 桥是本镜像里**唯一**不能正确退出陷阱的可达入口
（见下），故这是唯一能产生该记录的机制。

修复：`dap/moepcb_ble_irq.c` 把 `BB_IRQHandler` 写成裸汇编包装
（`addi sp,sp,-128` → 存 `x1,x3..x31` → `call BB_IRQLibHandler` → 恢复 → `mret`），
与 lib 的 `LLE_IRQHandler`、本仓库的 `USBFS_IRQHandler` 同形，不再依赖被忽略的属性。
vendor 源码镜像 `wch-broadcaster-at2401c` 改用
`dap/wch_broadcaster_compat/ch32v20x_it.c`（去掉 BB 定义、NMI 改成复位+自旋）
并链接 `moepcb_ble_irq.c`，使该基线镜像不再是 RF 实验里的混淆项。

回归闸门：新增 `firmware/tools/check_irq_mret.py`（按向量表逐条判"入口能否 `mret`"，
自旋/复位视为合法不返回），已挂进全部 BLE 目标与 `make check-ble-irq`。
它顺带查出**同一缺陷的第二处**：vendor `HAL/RTC.c` 的 `RTCAlarm_IRQHandler`。
该处理函数在本仓库任何镜像里都进不去（唯一使能 `RTCAlarm_IRQn` 的 `SLEEP_Init()`
无人调用，其代码被 gc-section 掉），因此按镜像显式 `--allow` 并在 `Makefile` 写明理由，
其它镜像不放行。

**状态：静态结论 + 编译期修复，尚未上机复验。** 复验判据：烧录
`usb-dap-native-runtime-vcp`（或 `usb-dap-native-runtime-ble-peripheral`）后，
`GAPROLE_STARTED` 之后 `heartbeat` 持续增长、灯带不停帧，且 `--fault` 不再出现
`mcause=2 / mepc=0xBEEF0080`。修复后 `BB_IRQHandler` 从 4 字节裸尾跳变成 132 字节包装体
（`nm -S` 实测；净增约 128 字节代码）。

> 本节结论已于同日**上机复验通过**，见紧随其后的「2026-10-18 上机复验」一节。

## 2026-10-18 上机复验：修复后合并镜像不再崩溃（PASS）

镜像 `firmware/build/cirno_usb_dap_native_runtime_vcp.bin`，
SHA-256 `376c29086dc6c246cfce495199af7ad4963afdea99f7c2da3ae7d1f4fb712626`
（`BB_IRQHandler` = 132 字节包装体，`check_irq_mret.py` PASS）。
烧录：芯片进 `4348:55e0` 后 `wchisp -v flash ...bin` → `Verify OK` / `Device reset`。

| # | 观测 | 读数 |
|---|---|---|
| 1 | 复位后枚举 | `1a86:8019 QinHeng Electronics Cirno CMSIS-DAP` + `/dev/ttyACM0`（USB 活着） |
| 2 | 启动阶段码（修复前 `0x14` 后 11 轮即死） | `stage=0x14 STARTED`、`state=2 ADVERTISING`、`detail=0`、`runtime_present=yes` |
| 3 | 崩溃记录 | `kind=0 NONE`（无记录）、`resets=0x05 POR,SFTRST`、`fingerprint 0xB84FDC50` |
| 4 | 存活计数 | `heartbeat` **3385826**（t≈15 s）→ **6157050**（t≈45 s），持续增长 |
| 5 | 空中可见性（hci0，`bluetoothctl` 20 s） | `NEW Device E0:4E:7A:1C:F9:3D MoEPCB-4EE0` |
| 6 | DAP 层未退化 | `dap_probe.py --swd`：`DAP_Info` 7/7（FW `V2.1.2`、caps `0x1100`、packet 64）、`DAP_Connect(SWD)→0201`、`SWJ_Clock→1100`、`SWJ_Sequence→1200`、`SWJ_Pins→10a3`、`Disconnect→0300` |
| 7 | 灯带（**人眼判读，非仪器读数**） | 正常流动（用户确认；修复前是"一帧不亮"） |

对照（同一台面，修复前镜像的旧记录）：`kind=1 HARDFAULT`、`mcause=0x2`、
`mepc=0xBEEF0080`、`stage=0x14`、`heartbeat=11`、`boots=2`。
即 `heartbeat` 11 → 3.4e6 起，是同一路径同一判据下的复现/消除对照。

边界：

- 本轮的「修好了」只针对**基带中断入口**这一条。`heartbeat` 增长与 DAP 应答
  证明主循环没停；`ADVERTISING` + 空中可见证明 GAP 起的路径通；灯带正常流动
  （用户目视确认，见上表 #7）说明修复前的「一帧不亮」也随之消失。
- 未复验：**连接与 NUS 数据收发**（GATT client 连接、`6E400002/3` 读写通知）
  仍未测；`ble-peripheral-pa-test` 与 MoEPCB Broadcaster 镜像本轮未烧录
  （它们只是共享同一座 `mret` 桥，闸门 PASS，无上机读数）。
- 探测到的 `E0:4E:7A:1C:F9:3D` 与已知 UID `3D-F9-1C-7A-4E-E0-A7-53` 前 6 字节逆序一致。
- 复验期间未接 target；与 SWD 通路的对照见 §3/§4 的台面基线，本轮未重测 SWD 目标读数。

## 2026-10-18 NUS 连接与收发上机验收（6/6 PASS）

镜像 `firmware/build/cirno_usb_dap_native_runtime_vcp.bin`，SHA-256
`d7f474d044bee02a84621aa3ad5f72eaa40bc81cbf6308202dc7e3fd9fb87327`（含 `5f816ec`）。
主机：本机 Realtek `hci0` + bleak（临时 venv，不作为项目依赖）；探针
`E0:4E:7A:1C:F9:3D`（`MoEPCB-4EE0`），RSSI `-54 dBm`。烧录 `Verify OK` / `Device reset`
（wchisp，按住 BOOT0=U9 重新上电进入 `4348:55e0`）。

| # | 用例 | 实测 |
|---|---|---|
| 1 | GATT 发现 | NUS 服务 1 个、RX/TX 各 1 个、CCCD 可写；`MTU=23` |
| 2 | PING/PONG 5 B | PONG 回显 `hello`，只到达 1 次（修复后无重复） |
| 3 | 重复 PING | 同 seq 重发 → 缓存 PONG 重放 |
| 4 | 未知 COMMAND | 回 `ERROR`，payload `01 10 02` |
| 5 | 100 B PING（6 分片） | PONG 100 B 完整；输入写间隔 30 ms 亦通过 |
| 6 | 断开重连 | 断开后重新可见，重连 PING 通过 |

计数判据（`python3 firmware/tools/ble_diag_read.py --link`，vendor 0x15）：
验收后 `rx_frames=5`、`tx_frames=5`；追加一轮 30 ms/100 B 后均为 6。
`duplicates=1`、`unknown_types=1`；
`rx_dropped=transport_rx_dropped=transport_tx_dropped=transport_tx_errors=0`；
`parser_crc_errors=parser_length_errors=parser_version_errors=0`。

三处根因（都可单独表现为「NUS 没通」）：

1. **首帧 CRC 失效**：`0x80` 连接代数标志在 `LinkEncode()` 之后才写进 flags，
   CRC 仍按 `0x00` 计算。抓包实测 PONG 为 `4d50 0102 8007 0500 … f938`，
   按 flags=0x00 算出的 CRC 正是 `0x38f9`（LE `f9 38`）。修复：写标志后重算
   两处（队列槽与调用者缓冲）的 CRC。
2. **同步完成重入**：WCH V1.4 在 `GATT_Notification()` 内同步回调
   `OnNotifyComplete()`，而 `kick_tx()` 在调用返回后才置 `g_tx_in_flight`；
   完成路径看到“空闲”又重入 `kick_tx`，同一分片连发（实测 2 次）并把队头卡死。
   修复：调用前先置 in-flight，失败再清。
3. **busy 尾片无重试**：70 B PONG（4 个通知）只到 3 个；计数 `rx_frames/tx_frames`
   均 +1、错误全 0，说明链路已收到并派发，卡在 transport 的队头分片。修复：
   新增 `MoEPCB_BleTransportService()`，主循环每轮 kick 一次。

边界与未定位项：

- `MTU` 未协商，仍是 23；更大 MTU / 更长帧未测。
- 修复前 30 ms 写间隔失败的 40 B 帧，修复后 100 B 帧在 30 ms 间隔通过；
  早先的“输入分片丢失”结论不成立，`transport_rx_dropped` 始终为 0。
- **未定位**：`--fault-clear`（`NVIC_SystemReset()`）后 `stage=0x14`、`state=2`
  但空口不可见，重新插拔（POR）后恢复；本轮修复后未复测，不归因于上述三处。
- 本轮未接 target，SWD 目标读数未重测；DAP 层只验证到枚举和 NUS 连接共存。

## 2026-10-18 Observer 双角色共存镜像（静态/构建证据，**未上机**）

> **已被取代。** 本节描述的 Observer 版镜像后来上了机，被库直接否决
> （`init_status=0x18`），见下一节「Observer 上机否决 …」。下面的镜像大小与
> SHA 只对应旧二进制，不代表现行 `usb-dap-native-runtime-observe`。

目标：回答「同一镜像能否既做 Peripheral（广播 + NUS 连接）又做 Observer（收对端
广播 + RSSI）」—— 交互灯效要用的能力，也是本仓库首次把 WCH 两个角色放进一个镜像。
官方 EVT 没有 Peripheral+Observer 的例子，库是否接受属未测项。

镜像 `firmware/build/cirno_usb_dap_native_runtime_observe.bin`，大小 `197016` bytes，
SHA-256：
`2b371f53863d72432d3fff0358f633a1f3a99f8d1e7366b13c122783217466a6`。
基线 `usb-dap-native-runtime-vcp.bin` 因新增 0x16 子命令重编译，新 SHA-256
`75150cf1edfc0760c418fa3018fd032773bbb1e0554d11a8f25e4a1b9fa3a52c`
（旧 `d7f474d0…` 对应 `5f816ec`，不再可复现，见下）；纯 `usb-dap-native-runtime.bin`
新 SHA-256 `547e7d7de5bb54a26b2697860b6d14acbd1fb0b648da0dcb41948d8eabe85de3`。

| 项 | 实测（`-Os`，工具链 `riscv32-esp-elf-gcc`） |
|---|---|
| text | 186060 → **196692**（+10632） |
| data + bss | 22584 → **22652**（+68） |
| Flash 占用 | 197016 / 262144（余 ~58 KB） |
| RAM 占用 | 22652 / 49152（余 ~26 KB，另含 WCH 库 7 KB heap） |
| USB 描述符 | `check_cfg_desc.py` PASS，4 接口/IAD 未变 |
| 向量表 `mret` 闸门 | PASS（`check_irq_mret.py`），`BB_IRQHandler` 强定义 PASS |
| `check-ble-sdk` | PASS（新增 Observer 三个符号进 `ble_symbol_contract.txt`） |

本轮**只有静态/构建证据**：没有进入 `4348:55e0`（应用镜像在跑，`wchisp info`
找不到 ISP 设备），需要按住 BOOT0 重新上电才能烧录，因此双角色是否被库接受、
广播是否被扫描饿死、Observer 是否真的收到对端广播，**全部未测**。
不得据此声称并存成立。验收步骤见 `firmware/tools/BLE_WIRELESS.md`「Task 9」。

主机侧新增可离线验证的部分：
`firmware/tools/ble_diag_read.py --observe`（0x16 解码）与
`firmware/tools/test_ble_diag_read.py`（10 个用例，含「解码器字段顺序必须与
`moepcb_ble_observer.h` 枚举一致、字段数必须等于 `*_DIAG_COUNT`」的漂移闸门；
已用临时改枚举顺序确认它确实会 FAIL）。

上机验收脚本 `firmware/tools/ble_observe_accept.py` 也一并落地并离线自检：
它把 0x12/0x15/0x16 读数、主机扫描、NUS PING/PONG、「连着时再读一次 0x16」
串成 7 条判据（`role_started` / `observer_accepted` / `advertising` /
`observer_rx` / `nus_link` / `scan_during_link` / `link_counters`），每条打印
它判的那个数；缺应答记 FAIL 而非静默通过，证据窗口不存在的记 SKIP 且仍以非零
退出码收场。`firmware/tools/test_ble_observe_accept.py` 40 个用例覆盖判据层
（每个缺陷只让它自己那条变红）与硬件编排层（假探针 + 假电台）。编排层当场抓到
两个真实缺陷：参考 `Frame` 的字段是 `frame_type` 而非 `type`（原来会让
`nus_link` 报「link exchange failed」），以及 `addCleanup(mock.patch.dict, …)`
不会真的装上假 `bleak`。漂移闸门已用临时改 `CMD_OBSERVER`/`TYPE_PONG` 确认会
FAIL（2 处改动 → 2 条用例 FAIL）。**本轮仍无硬件结论**：这一节的全部数字都来自
离线的假探针，上机要等 BOOT0 重插后按 Task 9 节跑 `ble_observe_accept.py`。

## 2026-10-18 Observer 上机否决（0x18），改用 Central 角色重建镜像（新镜像**未上机**）

> **本节结尾的「全部待测」已被下一条取代**（Central 版随后上机，7/7 PASS）。
> 这里的 Observer 否决证据、镜像尺寸和 SHA 仍然有效；涉及 Central 版「未上机」的
> 措辞按下一条读。

上一节的 Observer 镜像终于上了机（BOOT0 重插、`wchisp flash`），结果是否决。
2026-10-18 本轮复读（`ble_diag_read.py` / `--observe` / `--fault` / `--link`
与 `ble_observe_accept.py`，板子仍是那张旧 Observer 镜像）：

| 读数 | 值 | 解释 |
|---|---|---|
| 0x12 `stage` | **`0x13` START_FAIL** | `GAPRole_PeripheralStartDevice()` 失败 |
| 0x12 `detail` | `0x02` INVALIDPARAMETER | 被拒的原始返回码 |
| 0x12 `state` | `2` ADVERTISING | 固件**自报**在广播（与实际不符，见下） |
| 0x16 `init_status` | **`0x18` bleInvalidRange** | `GAPRole_ObserverInit()` 直接被栈拒绝 |
| 0x16 `device_start_status`/`queue`/`disc` | `0` | ⚠️ 见下：旧镜像里这三个 0 读作「成功」是**假的** |
| 主机扫描（`moepcb_ble_console.py --backend bleak --scan` 与 `bluetoothctl` 两轮各 45 s） | 73 / 25 / 16 条广播，**0 条 `MoEPCB-`** | 板子**实际完全不在空中** |
| `ble_observe_accept.py` | **6/6 判据 FAIL**（`scan_during_link` SKIP） | `role_started` / `peerscan_accepted` / `advertising` / `peerscan_rx` / `nus_link` / `link_counters` 全红，退出码 1 |
| `--fault` | `kind=0 NONE`、`heartbeat 989823656`、`boots=1` | 没崩、没卡死，**只是角色起不来** |

即「加第二角色」的代价不是「扫描不工作」，而是**把原本能工作的广播拖死**；
而且 `state=2 ADVERTISING` 与空口不可见同时成立 —— 只看自报状态会得出相反结论。

**旧镜像的三个 `0` 是假成功**（这正是本轮加哨兵的理由）：旧版把状态字初始化成 0，
`ObserverInit` 被拒后 `ObserverStartDevice`/`set_event`/`StartDiscovery` 从未执行，
读出来却是 `0 = SUCCESS`。新版在 `MoEPCB_BlePeerScanRoleInit()` 里先把它们写成
`0xFFFFFFFF`，所以「没走到」不会再冒充成功。**当前板上这块就是旧镜像**（`0x16`
读出的是 `0` 而不是 `FFFFFFFF`），因此上面这份记录属于 Observer 版，
**不是**下文的 Central 版。

机制（对 `vendor/ch32v20x/EVT/EXAM/BLE/LIB/libwchble.a` 二进制逆向，属**已读码、
未单步验证**）：`role.o` 里只有一个 `gapRole_TaskID` 字节槽，Peripheral / Broadcaster /
Observer 三者共用；`GAPRole_ObserverEnable()` 见到槽已被占用就返回 `bleInvalidRange`。
`GAPRole_PeripheralEnable()` 后续再用已被污染的 profile 值走 `GAP_DeviceInit()`，
于是拿 `INVALIDPARAMETER` 收场——两半失败是同一条链上的两个点，不是两个独立 bug。

**改造：观察角色换成 Central 角色。** Central 有自己的槽 `gapCentralTaskID`，
`GAPRole_RegisterCentralTaskID()` 在 `gapRole_TaskID` 已被占用时把镜像提升为
master+slave（`gapRole_MasterAndSlave=1`、`gapRole_profileRole=12` =
CENTRAL|PERIPHERAL），而 `GAP_DeviceInit()` 恰好有 role=12 分支同时建两个 device
manager（`GAP_CentDevMgrInit`+`GAP_CentConnRegister`+`SM_InitiatorInit` 之后落回
Peripheral 那套）。这正是 vendor `EVT/EXAM/BLE/CentPeri` 例程用的配对，属受支持的组合。

顺序是承重的，跨两个调用点：

    GAPRole_PeripheralInit()          ← 先占用 gapRole_TaskID
    MoEPCB_BlePeerScanRoleInit()      ← CentralInit + RegisterCentralTaskID（看到槽被占 → 升为 12）
    GAPRole_PeripheralStartDevice()   ← 把 profileRole 12 交给 GAP_DeviceInit()
    MoEPCB_BlePeerScanStart()         ← 注册本模块 TMOS task，从事件里 CentralStartDevice

反序会怎样：`RegisterCentralTaskID()` 发现槽空着就**跳过**升格，随后 Peripheral 把
`profileRole` 覆写成 7，Central 配好却从未初始化（镜像不崩，但永远扫不到东西）。

事件投递也分两条路（同样来自逆向）：扫描结果（`GAP_DEVICE_INFO_EVENT` 0x0D /
`GAP_DEVICE_DISCOVERY_EVENT` 0x01）由 `GAPRole_CentralStartDiscovery()` 填
`gapCentralRoleTaskId`，直投 `GAPRole_CentralProcessEvent()` 的通用分支再进本模块
`eventCB`；而 `GAP_DEVICE_INIT_DONE_EVENT` 只有 `gBleHostPara+2` 一个投递 slot，
已被 Peripheral 占，靠 `MasterAndSlave` 时 `GAPRole_PeripheralProcessEvent()` 转发到
`gapCentralTaskID` 才到得了。所以 0x16 的 4..7 是**两条路径的计数**，不是一条。

新镜像 `firmware/build/cirno_usb_dap_native_runtime_observe.bin`（`-Os`，
`riscv32-esp-elf-gcc`）：

| 项 | 值 |
|---|---|
| size | text **207112** / data **324** / bss **22344** |
| bin | **207436** bytes |
| SHA-256（可复现） | `e6625d9f29fd8afd1ce5368ad9bb7f2f881dd20b2aefb1f7ab78054126efa43f` |
| Flash | 207436 / 262144（余 ~54 KB） |
| RAM | 22668 / 49152（余 ~26 KB，另含 WCH 库约 7 KB heap） |
| 相对 `runtime-vcp` | text +20972（186140 → 207112）、data+bss +84（22584 → 22668） |
| `runtime-vcp` 本轮重编 | bin 186460，SHA `bbf7e3da821ef318cf85c75eb36fce8829b110f5625b0b63bea7012552488bec`（取代上一条的 `75150cf1…`，因 0x16 常量改名+解码表变动） |
| 纯 `runtime` | bin 23188，SHA `547e7d7de5bb54a26b2697860b6d14acbd1fb0b648da0dcb41948d8eabe85de3`（未变） |
| USB 描述符 | `check_cfg_desc.py` PASS，4 接口 / IAD 未变 |
| 向量表 `mret` 闸门 | `check-ble-irq` PASS |
| `check-ble-sdk` | PASS（契约里的 Observer 三符号换成 Central 三符号） |
| `make check` | exit 0 |

⚠️ **上面的 SHA 是把编译时间戳抹掉之后的**：`moepcb_fault_report.c` 把
`__DATE__ " " __TIME__` 的 FNV-1a 打指纹写进镜像，所以同一份源码重编会得到不同的
bin SHA。实测两次重编只差 2 字节（偏移 205349/205352，即 `19:04:08` → `19:05:01` 的
分/秒位），抹掉 `Mmm DD YYYY HH:MM:SS` 这一整段后 SHA 一致 —— 可复现性判据用抹掉
时间戳的那一个，校验身份用 `--fault` 里的指纹（见 `BLE_DIAG.md`）。
`runtime`（无 BLE）镜像里没有这段字符串，所以它的 SHA 原样可复现。

`--gc-sections` 拉进来的差异几乎全在 LL scan 相关函数与本模块：两边都为 59 个
libwchble 对象，`central.o` / `gap_central.o` **原来就已经被链进来**（Peripheral
镜像也带），所以这次涨的是 21 KB 而不是「再塞进一整套栈」。

可读性改动：状态字初值不再是 0，而是哨兵 `MOEPCB_BLE_SCAN_NOT_ATTEMPTED`
（`0xFFFFFFFF`，bStatus_t 只有一字节，撞不上），拿不到 TMOS task 记
`MOEPCB_BLE_SCAN_NO_TMOS_TASK`（`0xFFFFFFF0`）。这样「没走到」不会被读成「成功」——
本轮在旧镜像上看到的 `device_start_status=0` 就是假成功（见上一张表的注）。

代码侧：`firmware/dap/moepcb_ble_peerscan.c/.h` 取代 `moepcb_ble_observer.c/.h`，
`observe` 目标开 `-DMOEPCB_BLE_PEERSCAN`；`check-ble-link` 的禁调用清单指向新文件；
`ble_diag_read.py --observe` 与 `ble_observe_accept.py` 判据名改为
`peerscan_accepted` / `peerscan_rx`，并识别两个哨兵。
`test_ble_diag_read.py` **16 例**（新增 3 例专测「旧镜像 0 值 vs 新镜像哨兵」的解释
行，并已用临时把判据改成 `if False:` 确认它会 FAIL）、
`test_ble_observe_accept.py` 42 例全过。

⚠️ **Central 版当时仍无硬件结论**（下一条记录已经补上）。本轮读的板子跑的是
**旧的 Observer 镜像**：0x16 的 `device_start_status`/`queue_status`/`disc_start_status`
全是 `0`（旧版初值），新版这里必然是 `FFFFFFFF`（未走到），这就是区分两版的现成判据。
探针这轮也恢复了（`dap_probe.py --swd` 7/7 + SWD 自检 5 项全应答、`--fault`
心跳持续增长），但**进不了 `4348:55e0`**：`wchisp info` 报
`No WCH ISP USB device found`，需按住 BOOT0 重新上电才能烧。因此
Central 版是否被库接受、能否在连着 NUS 时继续扫到对端、地址字节序如何，当时全部待测。
烧录后先看这一条：`--observe` 里三个状态变成 `SUCCESS` 而不是 `0xFFFFFFFF`，
就说明新镜像在跑。验收命令不变：

    python3 firmware/tools/ble_observe_accept.py

（本轮已在旧镜像上跑过一次：6/6 判据 FAIL、退出码 1，这份失败记录属于 Observer 版。
下一轮同一命令在同一镜像上 7/7 PASS。）

## 2026-10-18 Central 版上机验收：Peripheral + 对端扫描共存 **7/7 PASS**

镜像 `firmware/build/cirno_usb_dap_native_runtime_observe.bin`，207436 bytes，
抹掉编译时间戳后的 SHA-256
`e6625d9f29fd8afd1ce5368ad9bb7f2f881dd20b2aefb1f7ab78054126efa43f`
（与上一节同一个 bin，本轮只是终于烧上去了）。`wchisp flash` →
`Firmware size: 207872` / `Erased 204 code flash sectors` / `Verify OK` /
`Device reset`；烧完 `lsusb` 回到 `1a86:8019 Cirno CMSIS-DAP`。

身份绑定（避免"烧的是不是这一版"变成猜测）：`--fault` 读出的
`fingerprint 0xCF59D41C` 等于对镜像内嵌的 `Oct 18 2026 19:05:01`
做 FNV-1a（`0x811c9dc5` 起步、`*16777619`）的结果，同一个字符串就能对上。
新版判据也成立：三状态字 `SUCCESS` 而不是 `FFFFFFFF`/`0`。

**验收命令 `ble_observe_accept.py`：7/7 PASS，跑了两轮。**

| 判据 | 第 1 轮打印的数 | 第 2 轮 |
|---|---|---|
| `role_started` | `stage 0x14 STARTED` | 同 |
| `peerscan_accepted` | `init=0 device_start=0 queue=0 discovery=0` | 同 |
| `advertising` | `MoEPCB-4EE0 rssi -52 dBm` | `-56 dBm` |
| `peerscan_rx` | `4195 -> 4875` device-info | `8315 -> 9001` |
| `nus_link` | `PING 5 B -> PONG 5 B` | 同 |
| `scan_during_link` | `4875 -> 5750`（连着时仍在涨） | `9001 -> 9884` |
| `link_counters` | `rx 0->1 tx 0->1 drops 0` | `rx 1->2 tx 1->2 drops 0` |

即：**同一镜像既广播/可连接、又同时在收对端广播**，"加第二角色会把广播拖死"
这一 Observer 版的病在 Central 版上没有复现。0x12 全程 `0x14 STARTED` / `state=2`，
`--fault` `kind=0 NONE`、`boots=1`、`resets=0x05 POR,SFTRST`，心跳持续增长到
6.2e7。

扫描速率（`--observe` 的 `device_info_events` 前后差 ÷ 窗口）：

| 窗口 | device-info | discovery-done | 备注 |
|---|---|---|---|
| 空闲 20 s | 46.0/s | 0.99/s | |
| NUS 连着、PONG 已回，20 s | 47.7/s | 1.04/s | 比值 1.04 |
| NUS 连着 + 脚本想发的 5 Hz 60 B，20 s | 63.5/s | — | 比值 1.38，**下一节已撤销** |
| 空闲 60 s（复测） | 43.5/s | 1.00/s | 与 20 s 窗口一致 |

`discovery_events` 恒为 1.00/s 是因为 `TGAP_DISC_SCAN=1600`（1600 × 625 µs = 1 s）
且每轮结束立刻重开，属设计值。
**连通时扫描速率不降**这一条成立（两轮都成立，下一节还补了更严的对照）；
但上面第三行的 1.38 倍**与那个「5 Hz」都不是固件行为**，见下一节。

`init_done_events` **整场为 0**，而 `discovery_events` 以 1.00/s 在涨 ——
说明开扫走的不是 `GAP_DEVICE_INIT_DONE_EVENT`（那两条投递路径的逆向结论因此
只对一半），而是 `MoEPCB_BlePeerScanStart()` 里 500 tick 的一次性兜底。
未区分：init-done 从未离开 Peripheral task，还是被投到本 task 后让
`SYS_EVENT_MSG` 的排空吃掉了。**该兜底是承重的，删掉会静默停扫。**
已写进 `moepcb_ble_peerscan.c/.h` 的注释。

地址字节序（上一节遗留的未测项）**已确认**：同一 20 s 窗口内主机与固件各记一遍，
按"6 字节反序"匹配上 **54/59** 个不同地址、按正序 **0** 个；广播数据前 8 字节与
主机 `manufacturer_data` 逐字节相同 **3/3**。`last_addr_bytes` 偏大是因为它是
"最后一个 event"的快照，不等于最新一条。注：`bleak` 的 `AdvertisementData`
没有 `.data`，也没有 `BLEDevice.rssi`，取值要用 `adv.manufacturer_data` /
`adv.rssi`（本轮两次踩到，属主机侧脚本错误，不是固件问题）。

顺带复测的旧未定位项：`--fault-clear`（`NVIC_SystemReset()`）之后本轮**正常**——
`stage=0x14`、`state=2`、主机 20 s 内看到 28 次 `MoEPCB-`、扫描计数照涨
（+920 events / +20 disco）。上一轮"重启后空口不可见"没复现，仍未定位，
不得据此声称已修。

⚠️ **本轮不能顺带声称的东西**：

- SWD/烧录通路未测：`openocd` 在 `adapter speed 1/10/100` 全部
  `cannot read IDR`，`pyocd -f 1kHz -M attach` 报 `No ACK`。按纪律这属于
  "基准没恢复就不做对比实验"，且**不得**据此说探针坏了——`dap_probe.py --swd`
  7/7 + SWD 自检 5 项全应答，DAP 层是好的；target 侧这轮没接/没电未确认。
- 广播间隔未达设定值：固件写 `BLE_ADV_INTERVAL=160`（100 ms，主循环里
  `GAP_SetParamValue(TGAP_DISC_ADV_INT_MIN/MAX)` 成功，0x12 停在 `0x14`），
  但主机侧实测 57–63 次/分（≈1 s 一次），与 80–100 次/分不符，
  **原因未定位**（主机侧同窗口内别的设备最高也只到 100 次/分，所以不能排除
  是主机扫描 duty cycle 的锅）。不写进 CURRENT_STATE 的结论。
- MTU 仍未协商（23），>100 B 帧、多从机、低功耗场景未测。

## 2026-10-18 上一节的「1.38 倍 / 5 Hz 60 B」复核：**两个数字都不成立**（脚本错误 + 环境漂移）

上一节把「NUS 连着 + 5 Hz 60 B PING 连发」读成 63.5/s（比值 1.38）并标为未解释。
本轮同样的板子、同一个 bin（`--fault` 指纹 `0xCF59D41C`、`stage=0x14` 不变）复测，
结论是那条既不是固件行为、也不是 5 Hz：**主机脚本从未跑到 5 Hz，而扫描计数的涨落来自
环境里的其他广播源**。

### 1. `device_info_events` 是环境气流量，不是「我们的扫描能力」

固件计的是 `GAP_DEVICE_INFO_EVENT`（每条广播/扫描响应 +1），所以它跟着**房间里有多少
设备在发**走，不跟着我们自己的链路负载走。同窗口开一个主机侧 `bleak` 主动扫描数全部
advertiser 做基准，`fw / host` 这个比值把环境漂移消掉：

| 窗口 | 固件 devinfo | 主机全环境 | fw/host |
|---|---|---|---|
| 6 个连续 15 s 窗口（无连接） | 31.0–33.3/s | 32.6–41.0/s | 1.00–1.32 |
| 连着、交替 idle / 持续写（3 对） | idle 1.11、write 1.16 | — | 归一化后无差 |
| 同上，加两窗 no-response 洪泛 | write-noresp 1.20 | — | 同上 |

8 个背靠背 15 s 空闲窗口的极差是 **44.4–47.7/s（1.07 倍）**；
另一段会话里同样的空闲窗口整体坐在 **29.4–32.4/s**。也就是说这个量的绝对值会随
「今天空气里有多少设备」换档，跨会话直接比两个绝对值没有意义 —— 上一节那个 1.38 倍
正是拿两个不同时刻的窗口相比得到的。

**归一化后「有流量 vs 空闲」无差别**（1.16 vs 1.11，散布 ±0.1）：
「连通时扫描速率不降」成立，且比上一节的说法更强 —— 它是**不受链路流量影响**。

### 2. 那个「5 Hz 60 B」真实只有 0.29 帧/秒

MTU 仍为 23（`client.mtu_size = 23`，ATT 有效 20 B）。60 B 载荷编成帧是 **70 B**，
一次 `write_gatt_char(response=True)` 的实际耗时中位数 **3.3 s**；
5 B 载荷（15 B 帧）是 **0.39 s**。逐档实测（同一进程、序号单调递增）：

| 载荷 | 帧长 | 写成功率 | 中位写延迟 | PONG |
|---|---|---|---|---|
| 5 B | 15 B | 2.03–2.15/s | 390 ms | 31/31、33/33 |
| 20 B | 30 B | 见 3. | 1.9 s | 1/1 |
| 21 B | 31 B | — | 1.5 s | 1/1 |
| 40 B | 50 B | — | 2.0 s | 1/1 |
| 60 B | 70 B | 0.28–0.33/s | 3.3 s | 9/9 |

所以上一节那句「5 Hz 连发」实际发的是 **≈0.29 帧/秒**（延迟把循环压住了），
`rx_frames` 从 4→16 而不是 5 Hz × 20 s = 100，本来就是这条延迟的直接后果。
**未测**：3.3 s 的具体成因（怀疑是 70 B 帧在 MTU 23 上被 BlueZ 走
prepare/execute 长写、以及固件按 20 B 分片且每片一个 notify），没有拆解到单步。

### 3. 「PONG 全 0」是脚本的序号错误，不是固件丢帧

中途出现过 60 B 段 PONG 恒 0、`tx_frames` 从此不再增长（`rx_frames` 照涨）的现象。
原因在 `moepcb_wireless_link.c` 的序号窗口：**每个测试窗口把 seq 重置回 1**，
重放的低序号被判 `MOEPCB_LINK_SEQUENCE_STALE`（`duplicates++`）后**静默丢弃**，
PING 是幂等类型但仍按陈旧处理 —— 于是固件收得到（`rx_frames` 涨）、不回（`tx_frames` 不涨）。
改成全程单调 seq 之后同一载荷 **9/9 PONG**、`dups +0`、`crc +0`。
同一坑也解释了「第二个 5 B 窗口突然 0 PONG」（`dups 56→56` 之外的窗口里 PONG 计数为 0）。

一次 no-response 洪泛（5759 写/秒）把 `tx_dropped` 推高 **+227**：那是链路层发送队列满的
**计数**，不是静默丢，板子没崩、`--fault` 仍 `kind=0`。该数只在洪泛窗口出现，
正常收发窗口 `tx_dropped` 恒不变。

### 4. 会话中途 HID 端点死掉（未定位）

测到一半所有 HID 命令（`ble_diag_read.py --fault`、`dap_probe.py` 的 `DAP_Info`）
在 `os.write()` 上返回 `EPROTO`，而**同一时刻 BLE 侧完全正常**
（`MoEPCB-4EE0` 可连、PING→PONG 通、广播持续）。`usbdevfs` 的 `USBDEVFS_RESET`
（对 `/dev/bus/usb/003/028`）之后立刻恢复，`--fault` 心跳继续增长。
**未定位**：没抓到内核日志（`dmesg` 本机不可读），也不知道是主循环侧还是 USBFS 侧，
不声称已修、也不声称与 BLE 共存有关（当时该镜像已连续跑了两轮验收 + 数十次
`--observe`/`--link` 读）。复测时若再见同样症状，先做 USB 端口复位，别急着怀疑固件。

### 5. 环境侧踩坑（主机脚本，不是固件）

- `BleakScanner.find_device_by_address()` 会**自己再起一个扫描**；同时已有扫描器时
  报 `org.bluez.Error.InProgress`。要么只用一个扫描器、要么从 callback 里抓
  `BLEDevice` 直接连。
- `scanning_mode='passive'` 在本机直接抛 `passive scanning mode requires bluez or_patterns`。
- `wchisp info` 报 `Code Flash: 128KiB` 与 207 KB 镜像烧写 + `Verify OK` 矛盾，
  该行不构成容量限制（上一节已记）。

### 结论

- 「连通时扫描不降」：**成立**，且已用环境归一化加强（原 1.04 倍 → 无差别）。
- 「5 Hz 60 B 连发时上升 1.38 倍」：**撤销**。既没有 5 Hz（实际 0.29/s），
  上升也来自环境漂移（空闲窗口自身极差就有 1.07 倍，跨会话更达 46 → 30/s）。
- `device_info_events` 只能做**同窗口对内**比较（总线速率、归一化比值），
  **跨会话比绝对值无效**。

---

## 2026-10-25 cirno 触摸：头部是**负向**响应，不是灵敏度不够（`touch-telemetry` 上机）

条件：cirno 板，镜像 `cirno_touch_telemetry_headslow120.bin`（临时实验产物，现已被 `firmware/build.sh` 清理；用对应 `TOUCH_*` 变量现编可复现）
（`cfg=thr=200/200/120 st=1/1/7 chg=200/200/800 smp=20 iso=0`，
即头部慢窗 239.5 周期 / 800 循环、胸裙默认窗、无邻路隔离）。
200 Hz 遥测，主机侧 `firmware/tools/touch_telemetry.py`。人手按压，未做机械夹具。

| # | 实验 | 结果 | 状态 |
|---|---|---|---|
| 1 | 静止 5 s（无接触） | σ：裙 0.3 / 胸 0.4 / 头 4.5 counts；max\|delta\|：2 / 2 / 13 | ✅ 噪声几乎为零 |
| 2 | 按住头 6 s 不松 | 头 **−274 ± 33**，胸 −93 ± 3，裙 0；从头到尾没有正峰，`act` 恒 0 | ✅ |
| 3 | 头压力扫描 15 s（轻→重） | 头每秒中位 **−127 … −289**；胸 +14 … +60；裙 +42 … +93 | ✅ 全程负 |
| 4 | 胸压力扫描 15 s（轻→重） | 轻按：胸 **+1123**，头 0，裙 0；重按：胸 +1436、**裙 +1645**、头 +835 | ✅ |
| 5 | 头部开邻路隔离（自检灯条） | 绿条由 5 颗降到 **3 颗**（约 4 倍衰减） | ❌ 隔离是反方向，弃用 |

### 结论

- **头部不是"信号弱"**：静止 σ 4.5 counts，按下幅度 200~290 counts，信噪比 40 倍以上。
- **问题在符号**：头部重按给出负 delta，而判定是 `delta > 阈值`，所以越用力越不触发；
  只有"轻到还在正峰一侧"的按压才会亮 —— 与"头部改亮度很困难"的现场描述完全一致。
  灯条自检当年读到 5 颗（正向），是轻按那一档。
- 灯条自检的分辨率（6 颗 × 2 bit）从来不足以看出符号翻转，这是引入遥测的直接原因。
- 胸/裙仍是正向，且轻按就 +1123，不需要放宽极性。

### 未解释 / 未测

- 头部为何负向（直接皮肤接触形成阻性负载、或焊盘受压靠近地平面）**未定位**，
  未测 R4 实际阻值（仍建议量）。
- 重按胸时裙的响应（+1645）大于胸本身（+1436），仲裁要求领先 1.5 倍 → **重按起手那一下**
  会被判干扰。已经起手的不会丢（`touch_active` 锁存、angry 走电平），所以症状是
  "重按起手没反应"而不是"按住后掉线"；这一条按代码推理，未单独上机验证。
  这是与头部无关的独立问题，本轮不改。
- 遥测报文里的 `ms` 是固件里轮询式 `LED_Millis()` 计数器，被 ADC 阻塞时会丢 tick，
  **不是墙上时间**；速率/时长一律以主机侧为准。

### 上机确认（同日）

按 `|delta|` 判定 + 头部阈值 80 的镜像（临时产物 `cirno_lights_touch_either80.bin`，现已是源码默认值）上机：
**轻按、重按都能稳定切换亮度档**，裙（切图案）与胸（angry）行为不变。操作者判定"正常响应"。

- 这些参数已写进源码默认值（`TOUCH_POLARITY_HEAD=EITHER`、`TOUCH_THRESHOLD_HEAD=80`、
  头部窗口 239.5 周期 / 800 循环），重新构建的 `build/cirno_lights_touch.bin`
  与验收镜像**逐字节相同**。
- 代价：运行镜像的触摸轮询从约 1.1 ms 升到约 2.9 ms（每 20 ms 一次，占空比约 15%），
  阻塞发生在主循环、不在中断里。**探针侧（SWD/VCP）未在本次改动后复测**，
  下次上探针台时按 `docs/CURRENT_STATE.md` 的基线再跑一遍。
- 自检镜像的灯条改为显示 `|delta|`，否则头部（负向）永远显示为黑。

## 2026-10-28 面板键：引脚归属与极性（PB8 / 高电平有效）

**问题**：PB8 上的面板键在实机上完全无效，`touch_input` 锁定、蓝牙开关、人格切换三档都收不到。
其中锁定功能是唯一已接线的，先修它。

**结论（实测）**：按键在 **PB8**，**高电平有效**。失效原因是驱动极性反了，不是灵敏度、不是引脚错。

### 怎么测出来的

分两轮，每轮只回答一个问题。

**第一轮：哪个引脚？** 烧一个同时驱动 PB8 与 PB9 的镜像，两者频率刻意拉开 5 倍
（PB8 设计 2 Hz、PB9 设计 10 Hz）。在**按键网络上**测到 **0.867 Hz**：

- 0.867 Hz = 2 Hz ÷ 2.31，与 PB8 那一路的比值一致 → 按键网络就是 PB8 驱动的网络
- 若测的是 PB9，应看到 10 ÷ 2.31 = 4.33 Hz
- 顺带证明 **PB8 能正常输出**，引脚与焊接都好
- 偏差 2.31 倍来自自旋延时未按实际周期校准，只影响绝对值，不影响两路之比

**第二轮：极性？** 保持上面的方波，按住按键 → **波形变成恒定 3.3 V**。

按键把网络拉到电源、`R25`（10 kΩ → GND）负责松开时拉低，所以：

| 状态 | PB8 网络 |
|---|---|
| 松开 | 0 V（10 kΩ 下拉） |
| 按下 | 3.3 V |

**高电平有效。**

### 原有驱动的错误

`key_input.c` 原来是「内部上拉 + 读低为按下」：

- 内部上拉约 40 kΩ 对 外部 10 kΩ 下拉 → 松开时引脚约 **0.66 V → 读低**
- 低有效逻辑判定"按下"，于是**上电瞬间就锁存为按住**，之后不再产生边沿
- 真实按下把引脚拉到高 → 被解读为"松开"

所以按键并非"没反应"，而是**一直处于按下状态**，唯一的边沿发生在开机那一瞬。

改法：`GPIO_Mode_IPD`（与外部 10 kΩ 同向）+ 读 `Bit_SET` 为按下。
按下接 GND 的板子用 `-DKEY_INPUT_ACTIVE_HIGH=0` 切回。

### 两条被实测否定的旧结论

1. **数据手册注 6 不适用于本板。** 那条说 PB8 与 BOOT0 合封时输入功能全部禁用，
   但它针对 QFN28 的 `CH32V208GBU6`（两个功能物理共用一脚）。
   本板是 QFN68 的 `CH32V208WBU6`，`U2.63`(BOOT0)/`U2.64`(PB8) 是**两个独立引脚**、
   由 PCB 铜箔连成同一网络，**读 PB8 正常**。曾据此判定"PB8 不可用作输入"，是误用条款。
2. **运行中按按键不会进 bootloader。** BOOT0 只在复位时采样。只有"上电瞬间按住"才进
   `4348:55e0`——那是这颗键的原有用途（`U9` 接 3V3、`R25` 下拉），不是故障。

### 过程中浪费的时间（记录下来避免重犯）

`key-probe`（CDC 文本遥测版）始终不枚举，先后猜了四个原因都错：扫描耗时 12 ms、
加 300 ms 首次延迟、扫描耗时 50–100 ms、GPIOB 时钟早于 USB。而
`touch_telemetry` 用几乎同样的代码能正常枚举。

⚠️ **`key-probe` 不枚举的原因至今未查明**，这是本次唯一悬空的未解项。已排除的：
烧录（`Verify OK`）、链接地址（`.init @ 0x0`）、启动文件、源列表缺文件、
USB 符号缺失、描述符结构（校验器 PASS）。已知的差异面：`main()` 里多一次
`RCC_APB2PeriphClockCmd(GPIOB)`、`KeyProbe_BusyDelay()` 自旋、扫描 PB8/PB9。
四个候选都被逐一改过而故障依旧，所以真实原因不在其中，或不止一个。
**出货镜像不走这条代码路径**（`lights_touch` 无 USB，`vcp` 是既有基线与本次改动无关），
因此不影响交付；但若今后再写 USB 诊断镜像，这个坑仍可能在。
要查的话，最省事的路子是从 `touch_telemetry_main.c` 做减法，而不是从新文件做加法。

真正有效的一步是**放弃诊断镜像、先用频率测物理层**：把"引脚在哪、什么极性"用万用表问清楚，
再改驱动测真实功能。诊断固件一旦自身也有 bug（本例是没有 USB 枚举成功），
它给出的"读不到"就与"硬件读不到"无法区分，逻辑上不可证伪。

临时诊断镜像（`key-probe` / `key-blink` / `key-pulse` / `key-level`）已全部删除，
结论留在本条与本文件其它小节。

## 2026-12-12 两块 MoEPCB：Central 发现 + 板间会话上机验收

目标：让一块板作为 Central 扫描、连接另一块 Peripheral，发现 NUS 后跑
`moepcb_wireless_link` 的 HELLO/心跳/WINK，并验证掉电重连。

镜像（本条目对应的构建，`db68d75` + 未提交改动）：

| 镜像 | 文件大小 | SHA-256 |
|---|---|---|
| `cirno_usb_dap_native_runtime_vcp.bin` | 196652 | `955769b6d2efc1f39a3d4b93d16725e023c5b741010e4dc2225f3c525eb14cbf` |
| `cirno_usb_dap_native_runtime_ble_central.bin` | 210232 | `0fb96a3578be2ce9eaf8392706f709abbc74c0cc3dd12cc18e61f4421f35bb3d` |

⚠️ central 的 SHA 是**上机时烧录的那一份**；之后重新构建时 `__DATE__/__TIME__`
崩溃指纹变了，得到 `15dde4e4b6855829f0abde221245fefd37c056be8e6ae73c352d977732fb4169`
（源码内容相同、行为相同，仅构建时间/指纹不同）。VCP 镜像的 SHA 在重建后不变。

两块板均 `CH32V208WBU6`，USB 挂在同一 hub：`3-2.4` = central、
`3-2.1` = peripheral（peripheral 额外导出 `/dev/ttyACM0`）。烧录用
`wchisp --usb -d 0 flash <bin>`，两块依次烧（**不要在烧录前跑 `probe`/`info`**：
`probe -v` 会给 bootloader 留下未结束的会话，之后 `flash` 全超时）。

### 成功读数（稳定 10 s 后取）

```
# central
matches 1  connect_tries 1  connected 1  connect_failures 0  terminated 0
mtu 23  state READY  gatt_errors 0
# peer (central / peripheral)
state ACTIVE  hello_tx 1  hello_rx 2  heartbeat_tx 8  heartbeat_rx 8
peer_seen 1  wink_tx 0  wink_rx 0
# link (两板相同)
rx_frames 10  tx_frames 10  responses 1  retries 0  timeouts 0  duplicates 0
parser_crc_errors 0  transport_tx_errors 0
```

`hello_rx == 2` 是命令与应答各一次；`responses == 1` 只计应答匹配到
pending request 的那一次。

### WINK 双向

```
python3 firmware/tools/ble_diag_read.py --device /dev/hidraw7 --wink
# central: wink_tx 1, wink_ack 1; peripheral: wink_rx 1
python3 firmware/tools/ble_diag_read.py --device /dev/hidraw8 --wink
# peripheral: wink_tx 1, wink_ack 1; central: wink_rx 1
# 两轮 link: responses 2, retries/timeouts/duplicates 0
```

接收端由 `LED_Activity_Event()` 闪一次；`--wink` 是为无人接触焊盘时验收命令路径
加的 DAP vendor 0x1F，触摸头部时走同一路径。

### 掉电重连

普通拔插 peripheral（不按 BOOT0）后 6 s：

```
central: connected 3→4, terminated 2→3, matches 3→4, state READY
peer:    peer_seen 1, heartbeat 12/12
peripheral（新 boot）: hello_tx 1, hello_rx 2, heartbeat 12/12,
                       link rx/tx 14/14, responses 1, 无 retry/timeout/duplicate
```

`connected=3 / terminated=2` 是本次会话之前的两次建链/断开，之后 10 s 内不再增长，
不是持续重连。

### 上机前修掉的三处缺陷（每条都有前后读数）

1. **建链时机**：在 `GAP_DEVICE_INFO_EVENT` 里直接 `GAPRole_CentralEstablishLink()`，
   `matches=42`、`connect_tries=42`、`connect_failures=42`、`connected=0`。
   改为在 `GAP_DEVICE_DISCOVERY_EVENT`（扫描窗口结束）建链，第一次即成功。
   参考 vendor `CentPeri/Central` 的顺序。
2. **WINK 编码**：`peer_send_wink()` 只发 `cause=0x01`，对端 `request[0]` 命中 HELLO 分支，
   回 8 字节 HELLO 应答；central 把它计成 `wink_ack=1` 而 peripheral `wink_rx=0`。
   改为 `[PEER_CMD_WINK, cause]` 后双向 `wink_tx/wink_rx/wink_ack` 各 1。
3. **请求超时单位**：`MOEPCB_LINK_RESPONSE_TIMEOUT_CALLS=1000` 是 Service 调用次数；
   主循环远快于 1 kHz，实测约几毫秒。首轮 `responses=0`、`tx_retries=3`、
   `tx_timeouts=1`、`duplicates=6`。加入 `MoEPCB_WirelessLinkSetTimeSource(
   LED_Animation_Millis)`，超时改为 `MOEPCB_LINK_RESPONSE_TIMEOUT_MS=1500` 后
   `responses=1`、其余全 0。

### 边界

- `--fault-clear`（0x14）只在 report 模式真正 `NVIC_SystemReset()`；健康板只置清除标志，
  不会重启。重连验收因此用普通掉电重上电。
- 本轮未测：手机/主机侧对 peripheral 的 NUS 回归（连接被 central 占住时无法并行）；
  两块板的 RSSI 数值（central 的 `GAPRole_ReadRssiCmd` 已跑，但未从 vendor 读出）；
  MTU 仍 23（`BLE_BUFF_MAX_LEN=27` 的上限，未改）。

## 2026-12-14 — Studio 控灯 / 同步回归（仅宿主，未烧录）

固件 19b1969；两镜像通过链接和中断出口检查，make check、check-ble-link、
7 个 C 宿主目标通过；Python 174 项中 173 通过、真实 BLE 用例 1 项跳过。
官方参考库 a6a9e36 检查 86 个事实、8 处行号、61 个移植检查通过。
新增 TIM5 桩驱动真实 led_animation.c，覆盖临时预览、待同步期间本地操作、
重新同步、菜单/愤怒状态与确认脉冲/活动计数衰减。未测物理相位及实际 Flash 写入。

| 构建 | 字节 | SHA-256 |
|---|---:|---|
| Central | 215204 | f40f3aa667a0f7428f516af959071aa7d8f11433abac53e0b68e556199ba848e |
| VCP | 201260 | 94aa86e2300854f4def4ee7b3f7852a84d6dade8cbe7b4adbbd16ab5536195a4 |

Studio dbfc12e：hidapi 0.16.0 未枚举到目标，Bleak 3.1.0 返回 POWERED_OFF。
未进行写入、重连或双板采样，不更新上一轮实测同步率。

## 2026-12-15 — 无连接发现模式双板 30 秒实测（通过）

镜像为重建后的 `fe9989a`（原 `62e62d2` 代码树；环境丢失 `/tmp` 后从会话记录重建），
`build/nearby/cirno_usb_dap_native_runtime_vcp.bin`，222912 B，
SHA-256 `21634938b5fa173a9970bd98a2a9742137080a6e4feb1f9f444788dc014f3163`。
两块板都烧同一份：`3-2.2` 序列号 `3DF91C7A4EE0`（地址较小，role 1 时钟主板），
`3-2.3` 序列号 `44F91C7A4EE0`（role 2 跟随）。两板 0x04 版本号均为 `fe9989a`。

`python3 docs/bench/2026-12-15-discovery/bench.py`（从该目录运行，30 秒 RGB 采样）：

| 项 | 结果 |
|---|---|
| 稳定样本 / 实时 RGB 匹配 | 1500 / 1526 = **98.30%**（门槛 ≥95%） |
| 最长连续不匹配 | 1 个稳定样本（门槛 ≤1） |
| 稳定样本帧差 | central−VCP：0 出现 1461 次，−1 出现 65 次；最大绝对差 1 |
| 同帧 RGB 交集 | 2717 / 2717 全相等 |
| 0x1E 板间会话 | 两板均 `(0,0,…,0,4294967295)`，未建立 GATT 连接 |
| 0x24 发现遥测 | 两板报告/更新持续增长（reports 236→337、211→298；updates 7220→10261、9435→12435；errors 均为 1） |
| 0x1A Flash 计数 | 采样前后均为 `(0,0,0)`，无隐式写 |

原始数据 `samples.jsonl`、`bench.log`、复算脚本 `analyze.py` 与 `bench.py` 在同目录；
`analyze.py` 输出与 bench 一致（stable 1526, matched 1500, peak 1, sameID 2717/2717）。
这是固件 HID 缓冲区的读数，不是光学测量；顺序读取与稳定样本筛选不能证明固定 10 ms 时延。

未验收：4 秒离开恢复、本地触摸优先、电脑 BLE 连接时暂停发现、固定单灯闪烁现象、
五种互动叠加效果、Studio 实板控灯（0x22/0x23、BLE 0x30 实体键确认、Flash 计数）；
连接模式固定伙伴镜像仍为上一轮代码，未重测。

## 2026-12-15 — nearby 镜像的 USB/BLE 控灯边界与连接暂停（实测）

接上一节，同一 `fe9989a` nearby 镜像、同一两板（`3-2.2` / `3-2.3`）：

| 项 | 结果 |
|---|---|
| USB 0x22 身份 | `3-2.2` = `3df91c7a4ee0`，`3-2.3` = `44f91c7a4ee0`，均与 sysfs `serial` 小写一致 |
| USB 0x23 locate-only | 两板都返回 `65 01`，回读图案/亮度 `(0,0)`；0x1A 保存计数前后均 `(0,0,0)` |
| BLE 0x31（NUS `E0:4E:7A:1C:F9:44`） | 应答 `11 80 640144f91c7a4ee0`，与 USB 身份一致 |
| BLE 0x30 未按实体键 | 应答 `11 00 65000000`，设备拒绝且不改状态（授权门控生效） |
| 电脑 BLE 连接暂停发现 | 连接 `44F9` 板后 1 s：该板 role 0/seen 0、0x24 计数冻结；4 s 后另一板也变 role 0/seen 0（离开恢复路径被触发） |
| 断开重连 | `bluetoothctl disconnect` 后约 2.1 s 两板回到 role 1/2、seen 1；随后再次连接/断开也可恢复 |

未测：BLE 0x30 按住实体键的放行路径（需要手按）、USB 0x23 实际改图案/亮度后的本地恢复
（会清掉当前发现同步，需断电重上电）、触摸与 WINK 叠加观感。

## 2026-12-15 — nearby 稳定性修复后复测（WS2812 中断屏蔽 + 空校正窗口）

新镜像 `62ec421`（`dba943e` 在 WS2812 bit 流期间用 PFIC `IENR/IRER` 屏蔽中断，
`62ec421` 修正 nearby 空校正窗口把 `INT32_MIN` 钳成 `-1` 的 origin 漂移），
223028 B，SHA-256 `8e7c186fa248880e74e47f16d9d7914d7488989746cdb4203b8ee1fe0bd49a41`。
两板重烧后版本号均为 `62ec421`：`3-2.2` = `3DF91C7A4EE0`，`3-2.3` = `44F91C7A4EE0`。

| 项 | 结果 |
|---|---|
| 30 秒稳定样本 / 实时 RGB 匹配 | 1616 / 1628 = **99.26%**（门槛 ≥95%） |
| 最长连续不匹配 | 1 |
| 稳定样本帧差 | 0:1579，−1:49，最大绝对差 1 |
| 同帧 RGB 交集 | 2787 / 2787 全相等 |
| 帧号节拍 | 两板 30 s 各前进 3000 帧（100.00 fps） |
| 0x24 轮询（30 s） | 角色恒 1/2 无切换、无定时器回绕；errors 恒 1；reports 约 2.8–3.1/s，updates 约 91.6/96.7/s |
| 0x1E / 0x1A | 板间保持未连接；Flash 保存计数前后 `(0,0,0)` |

`docs/bench/2026-12-15-discovery-fix/` 存原始 `samples.jsonl`、`bench.log`、`bench.py`、
`analyze.py`。这是软件 RGB 缓冲与遥测结论；WS2812 物理输出抗中断改善需结合肉眼观感
/示波器确认，仍不能以软件像素代替光学测量。`icy` 样式每秒约 1 次的随机单灯爆闪是官方
样式行为，不会被本次中断修复去除。

## 2026-12-15 — nearby 互动叠加与最终同步复测（镜像 `b160b72`）

两板烧录 `b160b72`（`3-2.2` = `3DF91C7A4EE0`，`3-2.3` = `44F91C7A4EE0`，均报版本 `b160b72`），
本地偏好恢复为 pattern 0 / brightness 0。互动物理操作由用户完成，期间用 0x1B/0x24
按 25 ms 记录到 `docs/bench/2026-12-15-interactions/interaction_monitor.jsonl`。

| 互动 | 实测（遥测） | 判定 |
|---|---|---|
| 愤怒传播 | 3-2.2 胸部按住：本板 fury 0→255；3-2.3 远端 fury 约 0.8 s 后开始上升至 255。3-2.2 松开后 3-2.3 约 0.6 s 开始回落（显式 flag=0 立即清除，1 s 丢包超时兜底） | ✅ |
| 摸头回应 | 3-2.2 头部按下：3-2.3 activity 立即 57→0 脉冲（WINK 扫描响应序列） | ✅ |
| 协同充电 | 3-2.2 按住头部：3-2.2 与 3-2.3 activity 均按档位上升到 39（充电叠加），松开时两板依次出现 58/59 释放爆闪后衰减；本地显示修复（`7a5916a`）生效 | ✅ |
| 本地切换 4 s 恢复 | 3-2.2 裙部切换 pattern 0→1 进入 role 3，持续约 4 s 后回到 role 1/pattern 1；对板 pattern 始终不变。头部/裙部本地偏好可落到下次相遇 | ✅ |
| 离开恢复 | 无新鲜广播 4 s 后回 role idle 并 SyncClear（此前已测），交互测试中未回退 | ✅ |

30 秒同步采样（默认样式 0/0，`docs/bench/2026-12-15-discovery-final/`）：

| 项 | 结果 |
|---|---|
| 稳定样本 / 实时 RGB 匹配 | 1535 / 1551 = **98.97%**（上一轮 1567/1585 = 98.86%） |
| 最长连续不匹配 / 帧差 | 1 / 最大 1（0:1515，−1:36） |
| 同帧 RGB 交集 | 2783 / 2783 全相等（两轮均全等） |
| 0x1E / 0x1A | 板间保持未连接；Flash 计数前后 `(0,0,0)` |
| 帧节拍 / 错误计数 | 100 fps；0x24 errors 恒为 1 无增长 |

补充观察：把本地偏好临时切到 pattern 1 / brightness 2（动态变化显著）时，同一台面
30 s RGB 采样为 91.5–94.6%、最长连续不匹配 11（帧差仍 ≤1），因为相邻帧 RGB 差异大，
约 1–2 ms 的帧边界相位抖动被放大；恢复 0/0 后稳定通过。固定同步机制尚未重写。

## 2026-12-15 晚 — 样式同步规则实板验证（镜像 `bdfd3e2`）

两板烧录 `bdfd3e2` 后本地样式先处于不同状态：3-2.2 = pattern 1（亮度 0），
3-2.3 = pattern 0（亮度 0）。按 50 ms 采样 0x20/0x24 记录于
`docs/bench/2026-12-15-style-rule/style_monitor.jsonl`。

| 项 | 结果 |
|---|---|
| 样式不同（0–280.5 s） | 3-2.2 有效帧持续前进；3-2.3 `LastSyncFrame()=0xFFFFFFFF`（未同步）；3-2.2 始终主动样式 1，未被对板改变；3-2.3 未被强制改样式 |
| 本地样式保持 | 3-2.2 被切到 pattern 1 后不自动回退；3-2.3 本地 pattern 0 一直保持 |
| 样式相同后自动恢复 | 3-2.3 裙部切到 pattern 1 后约 1 s 内其帧号变为有效（两侧同为 style 1）；随后同帧 RGB 相同 |
| 固定伙伴 STYLE 事件 | 代码与 host 测试通过；未进行固定伙伴双板实板验证 |

结论：发现模式只在两板样式相同时同步帧/时钟，样式不同各自独立且对板不被改写；
配对模式的 STYLE 传播仍需另烧固定伙伴镜像后实板确认。

## 2026-12-15 夜 — LED 过渡/充电平滑与亮度渐变（镜像 `ad25dd6`）

改动：活动叠加层独立目标 + RGB 交叉淡入淡出（160 ms）、充电亮度按 100 Hz 逐帧
1/256 单位平滑、稳定暖色渐变+慢波（去掉参考实现逐帧随机色与 4 级台阶）、释放波
形平滑并锁存释放段、四档亮度去 snap 改为 32 帧 100 Hz 线性渐变（icy 50 Hz 门控
期间也逐帧推进）。

验证：
- 主机：`test_led_transitions.py` 新增 7 项全过；与 `test_led_brightness.py`、
  `test_led_icy_star.py`、`test_panel_key.py`、`test_key_input.py` 合计 73 项通过；
  `make check`、`make test-nearby` 通过。
- 实板：两板烧录 `ad25dd6` Verify OK，0x04 回报 `ad25dd6`。3-2.2 采到一次活动
  叠加层序列（`docs/bench/2026-12-15-led-transitions/hw_a_activity_event.csv`）：
  25→234 约 0.58 s 逐帧上升（峰值步进 +4..6），回落 234→25 约 0.15 s（最大帧差 14），
  无单帧硬切/0↔255 爆闪；3-2.3 中途重枚举，本地充电/亮度序列本轮未采到（主机覆盖）。
