# USB-MIDI 模式

2026-10-26。**状态：静态构建，已过构建闸门，未上机。**

两个镜像，同一份 MIDI 实现：

| target / 产物 | 人格 | 面板键 ≥3 s |
|---|---|---|
| `usb-dap-native-runtime-midi` / `cirno_usb_dap_native_runtime_midi.bin` | 编译期固定为 MIDI，**没有** DAP v2 | 无动作（静默） |
| `usb-dap-native-runtime-dual` / `cirno_usb_dap_native_runtime_dual.bin` | DAP v2 与 MIDI **都在**，运行时切 | 切人格，见 §6 |

前者是设计稿的第 3 步（单人格实验）；后者是第 4 步（运行时切换）。`firmware/build.sh`
两个都不出货。

```bash
cd firmware
make usb-dap-native-runtime-midi      # 单人格
make usb-dap-native-runtime-dual      # 两套人格 + 切换
python3 tools/check_cfg_desc.py build/cirno_usb_dap_native_runtime_dual.elf   # 两套都要 PASS
python3 tools/dump_cfg_desc.py build/cirno_usb_dap_native_runtime_dual.elf    # 直接看字节
wchisp flash build/cirno_usb_dap_native_runtime_dual.bin
```

## 1. 这个镜像和 VCP 镜像差在哪

| 项 | `cirno_usb_dap_native_runtime_vcp` | `cirno_usb_dap_native_runtime_midi` | `..._dual` |
|---|---|---|---|
| 接口 0 | HID，CMSIS-DAP **v1** | 同左（不变） | 同左 |
| 接口 1/2 | 厂商类，CMSIS-DAP **v2** | Audio Control / MIDIStreaming | **两套都在**，同时只有一套出现在配置里 |
| 接口 3/4 | CDC 控制 / 数据 | 同左（接口号相同） | 同左 |
| EP3 OUT / EP4 IN | v2 命令 / v2 应答 | MIDI 接收 /（已声明，从不发送） | 归当前人格 |
| EP5/6/7 | CDC | 同左（不变） | 同左 |
| BLE / 灯效 / 触摸 / 面板键 | 有 | 同左（不变） | 同左 |

源列表 = VCP 的源列表 **把 `usb_dap_v2.c` 换成 `usb_midi.c`**，再加 `-DREIMU_MIDI_MODE`。
`-DREIMU_DAP_V2` 仍然要定义：它不是"有 v2 接口"的意思，而是"EP3/EP4 这一对端点接上了"，
驱动里那些 `#ifdef REIMU_DAP_V2` 的端点接线正好是这个镜像要复用的。真正区分两者的是
`REIMU_MIDI_MODE`：它让描述符去掉 v2 接口、让运行时主循环改调 `USB_MIDI_Service()`。

## 2. 描述符

`wTotalLength = 195`（0xC3），`bNumInterfaces = 5`。数组以显式长度
`MyCfgDescr[MY_CFG_DESCR_LEN]` 声明，`MY_CFG_DESCR_LEN == 195`，所以 `sizeof()` 就是
`wTotalLength`，编译期断言守得住。

逐段（偏移为实测）：

| 偏移 | 长度 | 内容 |
|---|---|---|
| 0x000 | 9 | 配置头 |
| 0x009 | 41 | 接口 0 HID（9 接口 + 9 HID + 7 EP1 + 7 EP2 …） |
| 0x029 | 9 | 接口 1 Audio Control（class 0x01 / subclass 0x01，无端点） |
| 0x032 | 9 | AC Interface Header（`wTotalLength` = **9**，**只有头，没有 Terminal**） |
| 0x03B | 9 | 接口 2 MIDIStreaming（class 0x01 / subclass 0x03，2 端点） |
| 0x044 | 7 | MS Interface Header（`wTotalLength` = **37**） |
| 0x04B | 6 | MIDI IN Jack 1（**EXTERNAL**） |
| 0x051 | 9 | MIDI OUT Jack 2（**EMBEDDED**，源 = 1） |
| 0x05A | 6 | MIDI IN Jack 3（**EMBEDDED**） |
| 0x060 | 9 | MIDI OUT Jack 4（**EXTERNAL**，源 = 3） |
| 0x069 | 7 | Endpoint EP3 OUT bulk 64 |
| 0x070 | 5 | CS Endpoint（关联 jack **3** = EMBEDDED MIDI IN） |
| 0x075 | 7 | Endpoint EP4 IN bulk 64 |
| 0x07C | 5 | CS Endpoint（关联 jack **2** = EMBEDDED MIDI OUT） |
| 0x081 | 8 | IAD，接口 3..4，class 0x02 |
| 0x089 | 58 | CDC 控制（9 + 5 + 5 + 4 + 5 + 7） + 数据（9 + 7 + 7） |

校验算术：9 + 41 + 9 + 9 + 9 + 7 + 6 + 9 + 6 + 9 + 7 + 5 + 7 + 5 + 8 + 58 = **195**。

### 三处必须记住的规范细节

三处都曾写错，而且**完整枚举、不报错、就是不出 MIDI 端口**：

1. **MS 头 `wTotalLength` 不含 CS_ENDPOINT。** MIDI 1.0 §6.1.2.2 定义它是
   "header + 所有 Jack 和 Element 描述符"。本镜像 = 7 + 6 + 9 + 6 + 9 = **37**。
   把两个 5 字节 CS_ENDPOINT 也算进去就得到 42，主机随后把接口末尾当成残片。
2. **不收 Element 描述符。** Table 6-5：`bLength = 10 + 2p + n`（p = bNrInputPins，
   n = bElCapsSize）。旧版写 10，把 `bElCapsSize`/`bmElementCaps` 漏了，后面每个字段都错位。
   正确长度是 13；这个板子不滤波也不映射，Element 没有任何信息，**直接删掉**（Linux 也不放）。
3. **Audio Control 里不放 Terminal。** 旧版四个 Terminal 的 Out Terminal 用了 `0x0203`
   （Personal microphone，输入终端专用类型），出现在输出终端里是非法类型。
   MIDI-only 功能只需要 AC 头 + `baInterfaceNr[]` 指向 MS 接口，Linux 的
   `f_midi_bind()` 也是这样（`UAC_DT_AC_HEADER_SIZE(1)` = 9，无 Terminal）。

### Jack 顺序与方向配对

| 方向 | 路径 | 管道关联 |
|---|---|---|
| 主机 → 设备 | MIDI IN(EXT 1) → MIDI OUT(EMB 2) | — |
| 声音进来 | MIDI IN(EMB 3) → MIDI OUT(EXT 4) | **EP3 OUT ↔ jack 3** |
| 反向（本镜像不发送） | — | **EP4 IN ↔ jack 2** |

规矩是：**OUT 管道配 EMBEDDED MIDI IN jack，IN 管道配 EMBEDDED MIDI OUT jack**。
反过来（镜像配对）主机同样不出端口。

### 构建闸门

`check_cfg_desc.py` 不认识上表里的数字，它把字节从 ELF 里读出来**重算**：

- `wTotalLength` == `bLength` 之和 == 实际走到的字节数；
- MS 头 `wTotalLength` == header + 所有 jack + 所有 element，**按 bLength 累加，不含
  CS_ENDPOINT**；
- AC 头 `wTotalLength` == AC 接口里类特定描述符之和，且 **AC 接口出现 Terminal 直接报错**；
- 每个 CS_ENDPOINT 的 `baAssocJackID` 必须指向**已声明**的 jack，且**方向配对正确**
  （OUT → EMBEDDED MIDI IN，IN → EMBEDDED MIDI OUT，EXTERNAL jack 一律不行）；
- OUT 管道关联的 jack 必须存在且是 EMBEDDED MIDI IN（这是主机真正写数据的路径）；
- 每个 EXTERNAL MIDI IN jack 必须能走到至少一个 embedded jack。

改这三处任何一处而不改 `wTotalLength`，或者把管道配错方向，闸门都会失败。
判据演示：`/tmp` 里可以按旧结构（AC 4 Terminal + 10 字节 Element + MS 42）造一份描述符
喂给 `walk_config()`，会得到 9 条报错；新版描述符是 0 条。

## 3. 主机侧怎么验证

**Linux**

```bash
lsusb -d 1a86:8019 -v | grep -A3 -i audio     # 应看到 AudioControl 与 MIDIStreaming
aconnect -l                                    # 出现 "Cirno MIDI"，客户端号为 N
amidi -l                                       # 出现 "hw:1,0,0  Cirno MIDI"
amidi -p hw:1,0 -S '90 3C 64'                  # 发 Note On（中央 C，力度 100）→ 一颗灯闪
amidi -p hw:1,0 -S '80 3C 00'                  # Note Off → 不该有任何反应
```

`snd-usb-audio` 内建就处理 MIDIStreaming，不需要装驱动；内核不认时先看
`dmesg | tail` 里的 `usb 1-1: new full-speed USB device` 后面有没有
`cannot get min/max values` / `invalid MIDI endpoint block` 之类。

**Windows**

设备管理器 → "声音、视频和游戏控制器" 下应出现 `Cirno CMSIS-DAP`（MIDI 端口走系统
`usbaudio.sys`，不需要 Zadig）。用任意 MIDI 播放器（如 MIDIberry、LoopMIDI + 任意 DAW）
选这个端口，弹一个音符看灯。**未实测。**

**pyOCD / OpenOCD**

- pyOCD 仍可用，自动回落到 HID v1：`pyocd cmd -t stm32h750xx -f 1kHz -M attach -c "readdp 0x00"`。
- **OpenOCD 用不了**：它的 cmsis-dap 驱动要厂商 bulk 接口（v2），这个镜像没有。
  真跑会得到 `Error: CMSIS-DAP command CMD_DAP_INFO not supported` 之类的报错，
  那不是探针坏了。

## 4. 灯效语义

`LED_Animation_NoteOn(note)`：随机一颗灯、按参考的 60°/LED 相位 + 音符编号旋转色相，
立刻点亮并向底色调衰减。它是 `flash[]` / `flash_hue[]` / `flash_sat[]` / `snap_pending[]`
的又一个写者，不是新图层的灯效；`LED_PATTERN_STAR` 下改走它的"点被击中"路径。
背光与 `LED_Animation_Acknowledge()` 一律不碰——一串和弦不能变成闪光灯。

只处理 CIN `0x09`（Note On）且 `velocity != 0` 的事件；Note Off（`0x08`）、
velocity 0 的 Note On、CC、Pitch Bend、SysEx 全部跳过。USB-MIDI 事件包固定 4 字节，
**不需要 running status 状态机**。

## 5. 还没验证的

- 主机是否真的枚举出 MIDI 端口、Note On 是否点亮对应 LED —— **完全未上机**。
  本节三处规范修正改变了描述符结构，但"结构合规"与"主机认出来"之间仍隔着一次实机。
- EP4 IN 已声明却从不入队：某些主机在打开设备时会对 IN 管道做一次读，
  预期被 NAK，未实测。
- 与 BLE 同时跑时的时序（MIDI 服务在主循环，BLE 也在主循环），未实测。
- Windows 上是否需要额外 INF，未实测。

## 6. dual 镜像与运行时切换

`usb-dap-native-runtime-dual` 把两套配置都编进一个镜像，用面板键 ≥3 s 在两者之间切。
用户已确认前提：**用 MIDI 的时候不需要探针**，所以两者互斥、可切。

### 6.1 怎么切

| 按住 | 动作 | 背光 |
|---|---|---|
| ≥ 3 s（当前 DAP v2） | 切到 MIDI | 3 闪 |
| ≥ 3 s（当前 MIDI） | 切回 DAP v2 | 1 闪 |
| 失败 | 不变 | 4 闪 |

≥ 1.5 s 那一档在两种人格下都还是蓝牙广播开关（BLE 是独立栈，与 USB 人格无关）。

**切换会重新枚举**：设备消失再出现，主机侧 pyOCD/OpenOCD 会话、打开的串口、打开的 MIDI 端口
全部断开重来。IDE 里"探针消失了一下"就是这个，不是坏了。

### 6.2 验证步骤（未上机，按这个顺序做）

**A. 切到 MIDI 后 MIDI 还在**

```bash
aconnect -l | grep -i cirno          # 3 闪之后应重新出现 "Cirno MIDI"
amidi -p hw:N,0 -S '90 3C 64'        # 一颗灯闪
lsusb -d 1a86:8019 -v | grep -iA3 audio   # AudioControl + MIDIStreaming
```

**B. MIDI 人格下探针仍可用（v1 回落）**

```bash
pyocd list                            # 应仍列出 wch.cn 探针
SERIAL=$(pyocd list | awk '/wch\.cn/ {for(i=1;i<=NF;i++) if($i=="CMSIS-DAP"){print $(i+1); exit}}')
timeout -k 10 90 pyocd cmd -u $SERIAL -t stm32h750xx -f 1kHz -M attach -c "readdp 0x00"
# 期望 DPIDR 0x6ba02477
```

OpenOCD 在这个人格下**用不了**（它要厂商 bulk 接口），报错不是探针坏了。

**C. 切回 DAP v2 后 pyOCD 仍能 attach（这一步是重点）**

按 ≥3 s、看到 1 闪之后：

```bash
timeout -k 10 90 pyocd cmd -u $SERIAL -t stm32h750xx -f 1kHz -M attach \
  -c "readdp 0x00" -c "read32 0x5C001000"
# 期望 0x6ba02477 与 0x20036450；SERIAL 要重新取（重枚举后可能变）

python3 firmware/tools/dap_probe.py --serial "$SERIAL"   # v1/v2 双路 7/7
```

再跑一次 OpenOCD（`adapter speed 1`），确认 v2 接口回来了。

**D. 来回切 10 次不挂**

```bash
for i in $(seq 10); do
  echo "round $i: 切到 MIDI，等 3 s，切回 DAP"
  sleep 3
  pyocd list | grep -c wch.cn || echo "  !! 探针没回来"
done
```

每一轮都要重新取 `SERIAL`。判据：10 轮之后 `lsusb` 里仍有 `1a86:8019`，且 C 步仍然通过。
中途出现"设备还在但不回命令"= 重新枚举失败，先整块断电再复现一次，不要当场改代码。

**E. 串口在两种人格下都在**

```bash
python3 firmware/tools/vcp_loopback.py --device /dev/ttyACM0 --rounds 3
```

（H1.2–H1.4 短接）切人格前后各跑一遍。

### 6.3 主机侧可能遇到的

- **Linux**：重枚举后 `/dev/ttyACM0` 可能变成 `ACM1`，`aconnect` 的客户端号会变。
  不要写死设备名/客户端号。
- **Windows**：切到 MIDI 后 MI_01 位置变成音频类，MIDI 端口走系统驱动、不需要 Zadig；
  **切回 DAP v2 后 WinUSB 绑定可能没了**，要重新用 Zadig 绑 MI_01（别碰 CDC 那两个）。
- 人格不落盘，断电重上电永远回到 DAP v2。

### 6.4 构建闸门

```bash
python3 firmware/tools/check_cfg_desc.py firmware/build/cirno_usb_dap_native_runtime_dual.elf
# 期望：PASS ... all 2 configuration descriptors (MyCfgDescrDapV2, MyCfgDescrMidi) are structurally sound
python3 firmware/tools/dump_cfg_desc.py firmware/build/cirno_usb_dap_native_runtime_dual.elf
# 两个数组各 130 / 195 字节，wTotalLength 0x0082 / 0x00C3
```

`check_cfg_desc.py` 对每套配置独立校验、报错带配置名；`--cfg-symbol` 可把要检的集合钉死
（dual 的 make 规则正是这么用的）。
