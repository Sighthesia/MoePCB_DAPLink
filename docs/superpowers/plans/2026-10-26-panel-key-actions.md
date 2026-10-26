# 面板键的三个动作：触摸锁定 / 蓝牙开关 / MIDI 模式

2026-10-26。实现前的设计稿。**状态：步 1~4 全部实现（均未上机）。**
第 4 步（运行时切换）见 §6 与 `usb-dap-native-runtime-dual`。**§3 里「互斥规则」那一行
是我写错的，已在原文位置改正并说明。**

## 1. 目标与已定决策

一个 PB8 按键（`key_input.c`，已实现）承担三个动作。用户已确认的三项决策：

| 决策点 | 结论 |
|---|---|
| MIDI 含义 | 板子枚举成 **USB-MIDI 设备收音符**，Note On 驱动灯效（参考 `KNMK-0002A_Cirduino_MIDI_Twinkle`） |
| 端点冲突 | **替换 CMSIS-DAP v2（EP3/EP4）**，保留 DAP v1（HID）与 CDC 虚拟串口 |
| 手势 | **按时长**：短按 = 触摸锁定，≥1.5 s = 蓝牙开关，≥3 s = MIDI 模式 |

## 2. 硬约束（不是选择，是事实）

**端点预算。** `firmware/dap/ch32v20x_usbfs_device.h` 定义 `DEF_UEP0..7`、`DEF_UEP_NUM = 8`。
当前 `usb-dap-native-runtime-vcp` 的分配：

| 端点 | 用途 |
|---|---|
| EP0 | 控制 |
| EP1 OUT / EP2 IN | CMSIS-DAP v1（HID） |
| EP3 OUT / EP4 IN | CMSIS-DAP v2（bulk） |
| EP5 OUT / EP6 IN / EP7 IN | CDC（数据 + 通信） |

USB-MIDI 需要一对 bulk，无空闲端点。所以 MIDI 模式必须**临时接管 EP3/EP4**，
且 MIDI 与 DAP v2 互斥。

⚠️ **DAP v2 关闭后 pyOCD 会回退到 v1**（我们的驱动本来就同时提供 v1），
但 **OpenOCD 的 `cmsis_dap_vid_pid` 走 v2 路径**，MIDI 模式下不能调试。这是可接受的
副作用，但必须写进文档，不能让人以为"探针坏了"。

**描述符是编译期常量。** `MyCfgDescr[]` 是 `const uint8_t`，且 `usb_hid_probe_desc.c:243`
有 `sizeof(MyCfgDescr) == expected` 的编译期断言。运行时切换必须：
1. 编进两套配置描述符（DAP 版 / MIDI 版）
2. 切换时重新枚举（`USBFS_Device_Init(DISABLE)` → 改 `USBD->UEP...` → `Init(ENABLE)`）

**Windows 上的代价**：设备会消失再出现；接口集合变化可能要求重新绑定驱动。
MIDI 类通常走系统自带 `usbd.sys`/`winmm`，不需要 Zadig，但**未实测**。

## 3. 手势状态机

只有 VCP 镜像有 BLE 和 DAP，所以：

| 镜像 | 短按 | ≥1.5 s | ≥3 s |
|---|---|---|---|
| `cirno_lights_touch` / `_hsi` | 锁定 | *忽略* | *忽略* |
| `cirno_usb_dap_native_runtime_dual` | 锁定 | 蓝牙广播开/关 | DAP v2 ⇄ MIDI 人格切换 |

**判定在松开时做，不在按下时做。** 理由：按时长分级就必然要知道按了多久，
按下即触发会让"想长按结果被当成短按"。代价是短按锁定的响应延迟约 50 ms（松手即响应），
对手感无影响。

按住期间**在跨过每个阈值时闪一次背光**，让用户知道当前松手会发生什么：

```
按下 ──50ms──▶ 仍按住            ──1.5s──▶ 仍按住            ──3s──▶ 仍按住
        (不动作)  背光闪 1 次           背光闪 2 次                  背光闪 3 次
松手 ─▶ 按累计时长决定落到哪一档，执行后统一闪一次 acknowledge
```

闪 N 次的实现复用 `LED_Animation_Acknowledge()` 的非阻塞计数（`ack_frames_left`），
但要避免连续调用被合并——需要一个新的小接口 `LED_Animation_Blink(uint8_t times)`
或直接操作背光（`Backlight_Set` + 时长）。**倾向前者**：灯效层已经拥有背光。

**互斥规则**：MIDI 模式下按键短按仍可锁定。

> ⚠️ 这一条原来是「长按蓝牙在 MIDI 模式下**改为切回 DAP**（因为 MIDI 模式下没有 BLE 可关）」——
> **这是错的**，实现时已按下面的规则改掉。MIDI 人格与 DAP v2 人格是**同一个镜像**
> （`usb-dap-native-runtime-dual`）里的两个 USB 配置，BLE 栈、广播开关、断连门控在两种人格下
> 完全一样，MIDI 模式下蓝牙照样可以开关。所以三档在两种人格下语义**完全一致**：
>
> | 按住时长 | 两种人格下都是 |
> |---|---|
> | < 1.5 s | 触摸锁定 |
> | ≥ 1.5 s | 蓝牙广播开/关 |
> | ≥ 3 s | DAP v2 ⇄ MIDI 人格切换 |
>
> 只有"固件只有一种人格"的镜像（旧 `usb-dap-native-runtime-midi`、`lights_touch*`）例外：
> 前者 ≥3 s 仍是占位 3 闪，后者两档都编掉。

## 4. 蓝牙开关

现状：`moepcb_ble_wch_runtime.c` 启动时 `GAPROLE_ADVERT_ENABLED = TRUE`，
断连事件里也**强制重新打开**广播：

```c
/* Peripheral_LinkTerminated: the stack does not resume it on its own */
uint8_t advertising = TRUE;
(void)GAPRole_SetParameter(GAPROLE_ADVERT_ENABLED, sizeof(advertising), &advertising);
```

**这是实现开关时必须改的地方**：否则关掉广播后一旦有断连事件，它自己又开了。

设计：
- `moepcb_ble_wch.c` 增加 `MoEPCB_BleWchSetAdvertising(uint8_t on)` / `Get`，
  内部 `GAPRole_SetParameter(GAPROLE_ADVERT_ENABLED, ...)`；`on=0` 时先
  `GAPRole_TerminateLink(conn_handle)` 再关广播，保证真的落地。
- 断连事件里的强制重开改为**受开关状态门控**：只在 `advertising_enabled` 为真时重开。
- 关闭时**不拆 BLE 栈**（不 `BLE_LibInit` 重来），只停广播。栈继续跑，
  功耗不归零但行为可控、可逆、无重新初始化风险。这一点要写清楚，避免被误解成"彻底关蓝牙"。
- 遥测：`BLE_DIAG.md` 的 stage 表增加"用户关闭"状态，避免和"起不来"混淆。

## 5. MIDI 模式

### 5.1 描述符

MIDI 版配置描述符（`REIMU_MIDI_MODE` 编译分支）：

| 接口 | 类 | 端点 |
|---|---|---|
| 0 | HID `0x03` | EP1 OUT / EP2 IN（不变） |
| 1 | Audio Control `0x01` | 0 端点 |
| 2 | MIDI Streaming `0x03` | EP3 OUT / EP4 IN（bulk） |
| 3/4 | CDC `0x02` / `0x0A` | EP5/EP6/EP7（不变） |

bNumInterfaces 从 4 变 5，wTotalLength 相应增加。**必须**同步更新
`check_cfg_desc.py` 的期望与 `usb_hid_probe_desc.c` 里的编译期断言。

### 5.2 MIDI 解析

最小实现：**只解 Note On**（`0x9n` + note + velocity，velocity≠0），
其余消息（Note Off `0x8n`、CC `0xBn`、Pitch Bend `0xEn`、SysEx）**丢弃但必须正确跳过**——
USB-MIDI 事件包是 4 字节固定长度，天然对齐，不需要 running status 状态机。
这比参考示例（MIDIUSB 库处理）简单得多，也更不容易错。

语义对齐参考 0002 MIDI_Twinkle：收到 Note On → 随机挑一颗灯 `rainbow(D)` 强闪。
本板改用现有 `LED_Animation_Acknowledge()` + 一次短暂的单灯闪（复用
`LED_PATTERN_STAR` 的闪点路径或 `led_animation.c` 新增 `LED_Animation_NoteOn(uint8_t note)`）。

### 5.3 切换流程 —— **完成（未上机）**

实现见 `firmware/dap/usb_personality.c/.h`。骨架与原设计一致，差别只有两点，都是为
了让"拔插"真的发生，说明写在代码注释里：

- 按键只**记录**请求，实际动作在主循环的 `USB_Personality_Service()` 里做（原设计没写谁做、
  在哪个上下文做；不能在按键处理里做，那里离动画/触摸/ADC 太近，而这个动作要占住 USB 十几毫秒）。
- 关设备之后、重开之前，额外把 D+ 拉低一段时间：`USBFS_Device_Init(DISABLE)` 只是清掉
  `bUC_DEV_PU_EN`（上拉），要主机判定"拔掉"还得**保持**这段时间，且 `PD_DIS` 极性是反的
  （0 = 下拉使能）。SDK 的 `Init(ENABLE)` 里那一行 `UD_PD_DIS | UD_PORT_EN` 从来不是
  "拔插"，它只是"上下拉都就位"。

```
切 MIDI:
  UART_Bridge 保活（不动，走 CDC）
  USBFS_Device_Init(DISABLE)
  重配 EP3/EP4 方向与缓冲
  切到 MIDI 配置描述符
  USBFS_Device_Init(ENABLE)
  重置 MIDI 输入解析器
提示：背光闪 3 次

切回 DAP:
  同上，装 DAP v2 描述符，重置 DAP_v2 状态机
提示：背光闪 1 次
```

⚠️ 重新枚举后主机侧一切重新开始（pyOCD 需重连、GDB 会话断）。

## 6. 落地拆分（按可独立验证的顺序）

| 步 | 内容 | 可独立验证 | 风险 |
|---|---|---|---|
| 1 | 按键手势分级（仅时长 → 动作映射），三个动作先用占位回调 | ✅ 上机看背光闪几次 | 低 |
| 2 | 蓝牙广播开关 + 断连门控（**完成，未上机**） | ✅ `nRF Connect` 看广播消失 | 中 |
| 3 | MIDI 描述符 + 端点复用 + Note On 驱动灯（**静态构建完成，未上机**） | ✅ 主机认出 MIDI 设备 → 弹个音 | 高（描述符/枚举） |
| 4 | 运行时切换 + 重新枚举（**完成，未上机**） | ✅ 来回切 10 次不挂 | 最高 |

**步 4 已实现**（见下节），但**必须单独上机验证**，且要先证明"切回 DAP 后 pyOCD 仍能 attach"。

### 步 4 状态：2026-10-26 完成（未上机）

- 新 target `usb-dap-native-runtime-dual` → `build/cirno_usb_dap_native_runtime_dual.bin`。
  源列表 = VCP 的 + `usb_midi.c` + `usb_personality.c` + `panel_key_midi.c`，
  宏为 `-DREIMU_DUAL_TRANSPORT`，**不定义** `REIMU_MIDI_MODE`（那个宏的意思是"本镜像没有 v2 接口"，
  与本镜像相反；两个同时定义在描述符文件里是 `#error`）。**不进 `build.sh` 出货清单。**
- 描述符：`usb_hid_probe_desc.c` 里三块（HID / EP3·EP4 / CDC）拼出四套配置，
  dual 镜像拿到 `MyCfgDescrDapV2`(130) 与 `MyCfgDescrMidi`(195) 两个数组，各自一条编译期长度断言。
  两块描述符的字节与 `vcp` / `midi` 两个单人格镜像**逐字节相同**（同一份宏展开）。
- `check_cfg_desc.py` 现在按符号名找**每一个** `MyCfgDescr*` 并逐个独立校验，报错带配置名；
  `--cfg-symbol` 让 build 规则把"要检的集合"钉死（dual 规则用两次，`vcp` 规则不变）。
  新增独立导出脚本 `dump_cfg_desc.py`（与校验器不共享代码）。
- ISR 里的分派用"读一个字节 + 直接调用"，不用函数指针：理由写在 `usb_hid_probe_device.c`
  的分派处（指针是第二个真相，与人格字节不同步时会把 DAP 命令喂给 MIDI 解码器）。
- **新增闸门**：人格切换期间（`uUSB_Quiescing`）USB 中断清标志后直接返回，
  所以切换窗口里的在途传输不会被重新入队、也不会在寄存器被重建时继续跑。
- 撤销了一处原计划：不在切换窗口里逐个端点 NAK。`INT_EN` 只有 SUSPEND/BUS_RST/TRANSFER，
  一次 OUT 只要 NAK 出去就再也进不来中断，直接 return 已经够了；逐个改 `UEPn_RX_CTRL`
  反而多四条要维护的路径。
- **未做的**：上机。主机是否真的看到断开→重连、来回切 10 次是否都恢复、切回后 pyOCD 能否
  attach、Windows 上 WinUSB 绑定是否要重做，全部未实测。

### 步 1 状态：2026-10-26 完成（未上机）

- 新增 `firmware/dap/panel_key.c/.h`：`Panel_Key_Service()` 是唯一入口，主循环只多这一行；
  判定在松开时做，弱符号 `Panel_Key_OnBleToggle()/OnMidiToggle()` 是步 2/3 的接缝
  （步 2 只需在别处给强定义，不改 `panel_key.c`）。
- `key_input.c` 新增 `Key_Input_Released()`（读后即清）与 `Key_Input_HoldMillis()`
  （`LED_Animation_Millis()` 时长，钳到 60 s）；`Key_Input_Pressed()` 语义未变。
- `cirno_lights_touch` / `_hsi` 用 `-DPANEL_KEY_NO_RADIO` 编掉两个长档：长按静默、不闪。
- **跨档反馈只闪一次**（不是计划里的 1→2→3 次）：`LED_Animation_Acknowledge()` 会把
  `ack_frames_left` 重置，连调等于一次；要闪 N 次得给灯效层加新接口，为"你在下一档"这一条信息不值得。
  占位动作的 2/3 次闪是用 `panel_key.c` 内部的非阻塞排队（按帧间隔逐次 arm）实现的，没有动灯效层。
- 宿主测试 `firmware/tools/test_panel_key.py` 覆盖三档边界、`PANEL_KEY_NO_RADIO` 下长按返回
  `NONE`、以及"一次手势只触发一次"（把边沿泄漏一圈 → 190000 次翻转，测试会失败）。
- **未做的**：上机。背光闪法、1.5 s/3 s 的手感、以及"按住时 ADC 阻塞让时长偏短多少"都还没实测。

### 步 2 状态：2026-10-26 完成（未上机）

- `moepcb_ble_wch_runtime.c`：新增 `MoEPCB_BleWchSetAdvertising()` / `MoEPCB_BleWchAdvertisingEnabled()`
  与意图字 `g_adv_user_enabled`；`GAP_LINK_TERMINATED_EVENT` 里那段重开广播**保留但受意图门控**
  （删掉它 = 从没关过广播的人第一次断连就消失；不门控 = 用户关掉后丢一次连接就自己回来）。
  关广播时先 `GAPRole_TerminateLink()` 再写 `GAPROLE_ADVERT_ENABLED`。
- 反馈 1 / 2 / 4 闪，走 `panel_key.c` 已有的排队闪烁，对外只暴露 `Panel_Key_AnnounceBlink()`
  （没有动灯效层）；`panel_key.c` 对蓝牙档的占位 2 闪已删除。
- 真实动作在 `firmware/dap/panel_key_ble.c`（强定义 `Panel_Key_OnBleToggle()`），只编进 VCP 镜像；
  `lights_touch*` 不链它，也不链 BLE 任何符号（`build.sh` 后 `nm` 为空）。
- **踩过一次的坑**：`panel_key.h` 曾把两个钩子声明成 `__attribute__((weak))`，
  定义继承了 weak，链接器留下 `panel_key.c` 的占位、丢掉真实实现，
  而 `build.sh` 三道闸门全绿。现在头文件只给普通原型，weak 只落在 `panel_key.c` 自己的定义上。
- 遥测：新增 stage `0x15 ADV_USER_OFF`（用户关的，不是故障）与 `0x16`（栈拒绝运行时切换），
  `ble_diag_read.py` 同步认识。
- 宿主测试 `firmware/tools/test_panel_key_ble.py` 直接驱动真实 `ble_state_changed()`：
  关掉后断连仍为关、没关过断连会重开、断链先于关广播、被拒时不翻转且闪 4 次。
  两个方向都做过突变验证（去掉门控 / 整个删掉重开段）确认会失败。
- **未做的**：上机。广播在 `nRF Connect` 里是否真的消失、重开延迟、`GAPRole_TerminateLink()`
  在主循环上下文是否会被拒，都还没实测。

### 步 3 状态：2026-10-26 完成（未上机）

- 新 target `usb-dap-native-runtime-midi` → `build/cirno_usb_dap_native_runtime_midi.bin`。
  源列表 = VCP 的源列表把 `usb_dap_v2.c` 换成 `usb_midi.c`，加 `-DREIMU_MIDI_MODE`；
  `-DREIMU_DAP_V2` **仍然定义**，因为那组 `#ifdef` 管的正是 EP3/EP4 的接线，
  真正区分"有没有 v2 接口"的是 `REIMU_MIDI_MODE`。**不进 `build.sh` 的出货清单。**
- 描述符：接口 0 HID / 1 AudioControl / 2 MIDIStreaming / 3 CDC 控制 / 4 CDC 数据，
  `bNumInterfaces 5`、`wTotalLength 230`。AC 头 51、MS 头 42，逐字节表见
  `firmware/tools/MIDI_MODE.md`。字符串索引 4 在 MIDI 版是 "Cirno MIDI"（不再是
  "CMSIS-DAP v2"，那个接口不存在），复用同一个号，两个符号永不共存。
- `usb_midi.c/.h`：ISR 只把 4 字节事件包解成 Note On 入环（32 个，满了丢并计数），
  解析与灯效在 `USB_MIDI_Service()` 主循环侧；**ISR 里不碰灯效**。
- `LED_Animation_NoteOn(note)`：复用 `flash[]` 一套，`LED_PATTERN_STAR` 走它自己的拍点路径；
  不碰背光、不调 `Acknowledge()`。
- `check_cfg_desc.py` 现在能同时校验两套描述符：它不认识 `wTotalLength` 的字面值，
  而是从 ELF 字节重算 AC/MS 两个类特定头、每个管道的 CS 端点块、
  jack/element 的关联与可达性。DAP 版的 7 个变异测试仍全中，MIDI 版另跑 6 个全中。
- **未做的**：上机。MIDI 端口能否枚举、Note On 是否点亮对应 LED、Windows 是否免驱，
  都还没实测（`firmware/tools/MIDI_MODE.md` §5）。

## 7. 不做什么

- **不做 BLE MIDI**（用户选的是 USB-MIDI）。BLE 与 USB-MIDI 是两条独立路径。
- **不做 MIDI 发送**（板子只收）。
- **不在 `lights_touch` 镜像里做蓝牙和 MIDI**：那个镜像没有 USB/BLE 栈。
- **不做 BLE 栈的彻底断电**（只停广播）。
- **不动触摸、灯效、上电两轮走查**。

## 8. 验证闸门

每步提交前必须过：

```bash
./firmware/build.sh                                    # 三个镜像 + 描述符/mret 闸门
python3 -m unittest firmware/tools/test_key_input.py   # 按键边沿
python3 -m unittest firmware/tools/test_touch_telemetry.py
python3 firmware/tools/check_cfg_desc.py --quiet firmware/build/cirno_usb_dap_native_runtime_vcp.elf
```

步 3 起额外要求：`check_cfg_desc.py` 能同时校验 DAP 版与 MIDI 版两套描述符。
