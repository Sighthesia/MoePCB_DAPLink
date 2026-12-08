# 移植到本板（CH32V208 / cirno）

## 目录

- [本板事实](#本板事实)
- [已复刻的范式要素](#已复刻的范式要素)
- [缺口清单（按建议优先级）](#缺口清单按建议优先级)
- [移植坑位清单](#移植坑位清单)
- [官方示例本身的 bug（不要照抄）](#官方示例本身的-bug不要照抄)
- [代码落点对照](#代码落点对照)
- [自检清单](#自检清单)

---

## 本板事实

| 项 | 值 | 来源 |
|---|---|---|
| 灯数 | 6 颗 WS2812B-2020 | `ws2812.h:WS2812_LED_COUNT` |
| 物理串联顺序 | `LED6 → LED7 → LED8 → LED5 → LED4 → LED3` | 板顺时针，左下角起 |
| 逻辑索引 | 相对物理索引**旋转 3 位**；`WS2812_SetPixel(0)` = 链上第 4 颗（`LED5`，右上角） | `ws2812.h` |
| 数据输出 | **PA2 单路** | 网表标 PA13/U2.48，与实物不符，以实测为准 |
| 帧节拍 | `CIRNO_FRAME_MS = 10`（100Hz） | `led_animation.c` |
| 颜色格式 | GRB / 800kHz | `ws2812.c` |
| 触摸输入 | **PA4**(裙/AIN4) **PC4**(胸/AIN14) **PC5**(头/AIN15)，各串 1kΩ 接裸铜箔 | `firmware/dap/touch_input.c` |
| 背光 | PA6 单色 LED，`acknowledge()` 闪它 | `firmware/dap/backlight.c` |
| 无 IR | — | 本板无红外 |
| 无 CPU 温度传感器 | CH32V208 无内置温感 | — |

**因为本板是 100Hz 而官方示例是 50Hz**，所有官方的"帧数"要 **×2** 才能得到相同的秒数。

`WS2812_SetPixel()` 已经处理了逻辑↔物理旋转 —— **写动画时一律用逻辑索引 `SetPixel()`，
只有排查单颗灯硬件故障才用 `SetPhysicalPixel()`**（诊断模式 `-DCIRNO_LED_DIAG`）。

---

## 已复刻的范式要素

| 范式要素 | 本板实现 |
|---|---|
| 20ms 节拍 + 协作式主循环 | ✅ SysTick + `STRE`（`led_animation.c:75`） |
| 单一 render 函数 + 单一 advance 函数 | ✅ `RenderFrame()` / `AdvanceFrame()` |
| **两层值 + `update()` 追従** | ✅ `cmd_hue/cmd_sat/cmd_val` → `raw_*` → `LedUpdate()`（H 硬切、S 每帧 1/10、V 每帧 1/30、暗端 ±0.5） |
| **情绪 morph 钩子位置** | ✅ `LedUpdate()` 内的标注块 + `MorphHue()`（色相在 `cmd_*` 层），S/V 的 `max()` 抬升与 `pulsation` 在 `raw_*` 层，`angry` 已接真实触摸 |
| 样式可直写实际值实现瞬亮 | ✅ `LedSnap()` + `snap_pending[]`，所有闪烁/走查均瞬亮 |
| 低亮度基底 + 稀疏高光（`icy` 语义） | ✅ `CIRNO_ICY_*` + `AdvanceIcyMode()` / `RenderIcyMode()`（`LED_PATTERNICY`） |
| `icy` 子模式 B（阶梯感 + 保持上次） | ✅ `LED_PATTERNICY_STEPPED`：1/50 概率、区间随机亮度（右开）、未命中时 `raw_val_half = V_last × 2`（参考的 `V_raw = V_last`），点保持上次亮度 |
| **参考的 `V_raw` 追従（icy 亮度曲线）** | ✅ ICY 的实际亮度就是 `raw_val_half`；命中写 `V_raw = V`，之后由共享追従按 `/30`（`V_raw<16` 半级）回落，**每两个板帧推进一次**（`flare_phase` 门控 + `CHASE_HOLD`），即参考 50Hz 的等效速度 |
| **参考的 `S[]`/`S_raw[]`（icy 颜色）** | ✅ `flash_sat[]` 存参考的 `S[]`（每参考帧 -3）；蓝色分支 `random(210,330)` 用 16 位中间量后夹到 255，黄色分支 180；命中时 `S_raw = S`（`raw_sat[]` 直接赋值），之后按共享的 1/10 追従 |
| **相位扇（单样式 + 逐灯相位）** | ✅ `RenderRainbow()` 按逻辑索引 × 60°（覆盖 300°）；`RenderGaming()` 按参考原值 × 20 计数单位（≈28°/灯，覆盖 141°） |
| `rainbow` 慢轮 + 1/250 自然闪烁 | ✅ `LED_PATTERN_RAINBOW`，V=25，6.00 s/圈，闪烁靠两层值自己褪色 |
| `gaming` 快轮 | ✅ `LED_PATTERN_GAMING`，V=65，`gaming_cnt += 3`（uint8 回绕），0.85 s/圈 |
| 共享时基计数器在 `update()` 里步进 | ✅ `rainbow_cnt_q8` / `gaming_cnt` 在 `LedUpdate()` 内，切模式不重置 |
| 运行时 `PATTERN_MODE` | ✅ `pattern_mode` + `LED_Animation_SetPattern/NextPattern/Pattern`；摸裙只循环参考那三个（0→1→3→0），`-DCIRNO_BOOT_PATTERN` 只决定上电值 |
| 偶发闪烁 + `led_id_last` 守卫 | ✅ `icy_last_led`，**逐灯每帧**各掷一次 1/200（隔帧门控，见坑位 10） |
| 5% 异色 accent 点缀 | ✅ `CIRNO_ICY_ACCENT_ODDS` / `CIRNO_ICY_ACCENT_HUE_DEG` |
| S 缓慢回落（"熄火"） | ✅ 由 `LedUpdate()` 的 1/10 追従承担（不再由样式自行衰减） |
| 沿链跑的一道亮带（`masterspark` 语义） | ✅ `LED_PATTERN_RIPPLE`：`RenderRipple()` / `StartRipple()` / `StartSweep()` |
| 上电序列（两轮逐灯走查） | ✅ `RenderBootRamp()`（官方无此设计，为本板新增）：先抓选中图案的静止帧，第一轮让 6 颗灯按 30 ms 间隔、各自用 80 ms 从 0 爬到无彩高光 `CIRNO_BOOT_HIGHLIGHT`（默认 V160，是**下限**不是定值）；第二轮同样顺序、同样节拍，从高光落到各自的常态值（色相/饱和度一起走）。每轮 24 帧，共 48 帧 = 480 ms，全到齐后图案才接管 |
| 概率事件间隔抖动 | ✅ `CIRNO_EVENT_MIN_FRAMES..MAX_FRAMES` |

### 七个模式的对照

| 模式 | 值 | 参考出处 | 观感 |
|---|---|---|---|
| `LED_PATTERNICY` (0) | V 3→65 | 0002 `icy(A)` | 幽蓝微光，偶尔一颗亮起缓缓褪去 |
| `LED_PATTERNICY_STEPPED` (1) | V 随机 3~65，冻结 | 0002 `icy(B)` | 同色但阶梯跳变，偏数字感 |
| `LED_PATTERN_RAINBOW` (2) | V 25，S 255 | 0001 `rainbow(A)` | 6 秒一圈的完整彩虹，偶有自然闪烁 |
| `LED_PATTERN_GAMING` (3) | V 65，S 255 | 0002/0003 `gaming` | 0.85 秒一圈的高速全彩，最亮；相位扇只铺 141°（参考原值） |
| `LED_PATTERN_RIPPLE` (4) | V 3~60 | 无（Reimu 分支自创） | 一道亮带沿链走过，每 6 次事件逐颗走查 |
| `LED_PATTERN_STAR` (5) | 底色 0，闪点 10~165 | 0005 `twinklestar(A)` | 灯带真正全黑，只有零星一点闪一下 |
| `LED_PATTERN_STAR_B` (6) | 底色 0，闪点 0~164，**保持平台** | 0005 `twinklestar(B)` | 命中后恢复 `V_last`，再按参考追随到稳定平台；下一次命中替换平台 |

摸裙切模式的钩子是 `LED_Animation_NextPattern()`，由 `touch_input.c` 的裙触摸上升沿调用。
它只循环参考的 `PATTERN_MODE` 三态：`ICY → ICY_STEPPED → GAMING → ICY`（代码里是 0→1→3→0）。
`RAINBOW` / `RIPPLE` / 两个 `STAR` 子模式只能用 `LED_Animation_SetPattern()` 或 `-DCIRNO_BOOT_PATTERN` 选中，
**不在触摸循环里**——七态循环会让「摸一下裙」不再是参考的那个手势。

### 上电帧序列（与 0002A_Basic 对照）

⚠️ 左列是**意图**：两个参考 sketch 从未调用 `MoePCB_Task()`（官方 bug #6），字面执行是
「上电清屏后全黑、永不动」。下表按「定时器开 / loop 里调 Task」推算。

| 阶段 | 0002A_Basic（意图） | 本板 |
|---|---|---|
| `begin()` / `LED_Animation_Init()` 当帧 | `clear()+show()` → 全黑，`V`/`V_raw` 全清 0 | **全黑**（`cmd_val`/`raw_val_half` 都置 0），第一帧与参考一致 |
| 0–240 ms（第一轮） | 从 0 起 0.5/帧 爬升，6 颗**同步淡入** | 逐灯点亮：第 i 颗在第 `3i` 帧起步，用 8 帧（80 ms）从 0 线性爬到**无彩高光 V160**（S=0），色相仍取常态色相（S 为 0 时不可见，只为交接连续） |
| 240–480 ms（第二轮） | 继续爬到档 1（V10） | 同样顺序再走一遍：每颗从 V160 落回**它在该图案里的常态值**，饱和度同步从 0 升到常态值 |
| 480 ms 后 | 已到档 1 | 最后一颗已到常态，图案原地接管（**没有再淡入/掉黑**） |
| 主机在 480 ms 内枚举 | 无对应物（参考没有 USB/DAP） | 活动脉冲排在 boot 之后（`boot_frames` 优先），不会切掉序列 |
| 首帧亮度档 | 档 **0**（`_brightness` 无初值，见 §5 的「两点需要知道」），第 2 帧起才是档 1 | 第 1 帧就是档 1 |
| 静止色 | V10、S→0（无彩白） | V3、S60 + 色相渐变（冷蓝） |
| PA6 背光 | **上电即常亮**（`begin()` 里先写 `LOW`，关灯那行只在定时器分支内，见 bug #8） | 上电即灭，只在 acknowledge / 按住胸时亮 |

差异可归成两句：**序列层**两边都是"从全黑起来"，本板把"6 颗一起爬"改成"逐颗爬两轮"
（官方没有这个设计，属本板优化；参考的爬升速度是 0.5/帧≈0.17 s/级，本板每腿 8 帧固定走完）。
两轮的意义在默认的 `ICY` 档 1 上最明显：常态只有 V3，如果第一轮直接爬到 V3，逐灯入场几乎看不见；
先走到 V160 再落回来，既看清了"链在醒来"，落回时又是过渡而不是硬切。
**颜色层**的差异来自 icy 底色那笔有意偏离（参考 V10 无彩、本板 V3 冷蓝），与启动路径无关。

⚠️ 第二轮的"目标值"是**当前图案的静止值**，所以：`PATTERN=5`（`STAR`，底色全 0）在第一轮
照样亮起高光，第二轮全部落回 0（= 全黑），48 帧后才开始闪；`PATTERN=4`（`RIPPLE`）的静止值
等于 icy 底色，正常可见；gaming/rainbow 会以静止色（不是转起来的色）走完两轮，交接那一帧才开始转。
高光值由 `CIRNO_BOOT_HIGHLIGHT`（默认 160）决定，与亮度档无关——上电序列刻意不读档位，
否则 `BRIGHTNESS=0` 时逐灯入场会暗到看不见。它是**下限**：常态值高于它的图案（今天只有
`GAMING` 档 3 的 V250）第一轮直接升到自己的常态亮度、第二轮只走饱和度，避免"先到较暗的白色
再亮回来"那一跳。

---

## 选型指南（7 图案 × 4 亮度 = 28 种组合）

下表只列**已验证**的量：亮度值与命中频率取自常量与 300 秒模拟，两者与理论
`6 × 1/概率 × 50 门控/秒 × 5/6 守卫` 逐档吻合；单点褪色取自单灯实测
（100 次点亮总亮帧 ÷ 100，与追従解析解完全一致）。

| 图案 | 档 0 | 档 1 | 档 2 | 档 3 | 关键节拍 |
|---|---|---|---|---|---|
| `ICY` 底色/闪点 | 1 / 40 | **3 / 65** | 6 / 165 | 9 / 255 | 1.27 次/秒，褪 1.86 s |
| `ICY_STEPPED` 区间 | 1–40 | 3–65 | 6–165 | 9–255 | 命中 4× 于此，未命中时保持上次命中值（参考 `V_raw = V_last`） |
| `RAINBOW` 底色 | 10 | **25** | 65 | 175 | 6.00 s/圈，300° 铺开，闪点 1.01 次/秒 |
| `GAMING` 亮度 | 25 | **65** | 175 | 250 | 0.85 s/圈，141° 铺开（20 计数单位 ×i） |
| `RIPPLE` 闪点 | 18–36 | **30–60** | 76–152 | 117–235 | 每 8 帧走一格，6 次事件后逐颗走查 |
| `STAR` 闪点（底色恒 0） | 10 | **25** | 75 | 165 | 1.25 / 1.63 / 2.05 / 2.40 次/秒，褪 0.20 / 0.50 / 0.91 / 1.16 s |
| `STAR_B` 闪点（底色恒 0） | 0–9 | **0–24** | 0–74 | 0–164 | 1/50；未命中时恢复 `V_last`，再按 `/30` 回落到命中值下方的平台 |

### 按用途选

| 想要 | 选 | 理由 |
|---|---|---|
| 桌面环境光，余光可见 | `ICY` **1** | 已调定的默认；底色 3/255 不刺眼，闪点 65 够辨识 |
| 想要明确看到颜色在流动 | `RAINBOW` **2** | V=65 色彩饱和可读；档 3 的 175 在大面积上偏亮 |
| 想要"有东西在动"的提示感 | `GAMING` **0** 或 **1** | 0.85 s/圈本身就抓眼；档 0 的 V=25 相当于 `RAINBOW` 档 1 |
| 想要"几乎不亮，偶尔一点" | `STAR` **0** | 底色真全黑，1.25 次/秒，闪点仅 10/255。**这是与 `ICY` 档 0 的本质区别** |
| 仪表 / 数字感 | `ICY_STEPPED` **2** 或 **3** | 区间 6–165 / 9–255 且冻结，跳变幅度大才看得出"档位" |
| 一道光沿身体走过 | `RIPPLE` **1** 或 **2** | 档 3 的 117–235 是探照灯，不是"幽蓝涟漪" |

### 已知的坑

- **`ICY` 档 0 不要用来表达"暗"**。底色 1/255 与全黑肉眼难辨，而闪点只有 40，
  和 `STAR` 档 0 撞观感。要"暗且有底"就用 `ICY` 档 1，要"暗到没有底"用 `STAR`。
- **`ICY` 档 3 会闪到 255 满白**。在暗环境里是惊吓级别的，注意场合。
- **`STAR` 档 2 起会变"密"**。2.05 次/秒且闪点 75，六颗灯平均同时亮 1.7 颗，
  星点感开始消失。星点观感最强的区间是档 0–1。
- **`STAR` 的褪色约为参考的一半**（见缺口 #6 的时长偏离表）。档 1 是 0.5 s 的
  快速一闪而不是"停留的星点"；STAR-B 则保持在参考追随形成的平台。
- **评估图案时先让探针空闲**。活动指示会**抢占**任何图案（`gauge > 0`），
  看到脉冲不等于图案被改了。
- **活动指示不跟亮度档走**，固定高亮，换档对它是无效的。
- **怒的层级在活动指示之上**：它的 S/V 硬抬发生在追従末尾，比 `RenderActivity()`
  后写，所以按住胸时 masterspark 的脉冲会被顶成品红满亮。参考的 `update()` 也是
  这个顺序（`max(S_raw, FuryGauge)` 在后），不是 bug。

---

## 缺口清单（按建议优先级）

### 1. ~~相位扇~~ — **已完成，且已改成参考原值**

彩虹：本板 6 颗灯 → `60°×i` 覆盖 300°（这是 0001/0002 给 `rainbow()` 传的步长，也是范式
"180~360 最佳"区间内的值）。

gaming：**相位步长改回参考的 20 计数单位**（`CIRNO_GAMING_PHASE_UNITS = 20`），不再用 60°。
关键差别不是"20° vs 60°"，而是 **`gaming()` 的相位单位是快计数器（0..255），不是度数**：
`cnt_tmp = gaming_cnt - phase_shift` 之后再 `map(0..255 → 0..360)`。0002A_Basic 传的是
`0,20,40,60,80,100`，即每灯 20 个计数单位 ≈ 28°、6 颗共 141°。参考自己的 7 灯板也是 141°
（它的 `LED1` 与 `LED4` 同为 0 相位）。之前那种"按 60° 反推成 42 计数单位"的写法会让
`PATTERN_MODE 2` 的色相扇宽翻倍，看起来比参考更"彩虹化"，已废弃。

参考的 `map(0,255 -> 0,360)` 在 position=255 时会算出 360°，本板显式折回 0
（参考靠像素库把 360 当红色，语义上等价，但不该依赖下游兜底）。

### 2. ~~全局 morph 覆盖层~~ — **已完成（只有 `angry`）**

`LedUpdate()` 的 overlay 现在分两处，和参考的两处一一对应：

- **色相**：`MorphHue()` 把 `cmd_hue` 沿较短弧 morph 向 353°（参考的 `morph()` 就是一条
  最短弧规则，复用 `HueBlend()`）。在追従之前，对应参考在 `update()` 循环顶部改 `H[]`。
- **S/V 硬抬 + 脉动**：在追従**之后**、样式 `LedSnap()` 之后，`S_raw = max(S_raw, gauge)`、
  `V_raw = max(V_raw, gauge − pulsation)`，对应参考在 `update()` 循环末尾改 `S_raw` / `V_raw`。
  摸上去当帧就满品红，不是渐变。

`pulsation` 已实现：gauge > 250 时每帧 `+4`、超过 160 归零，从每灯实际值里减掉
（参考 `+8`/帧@50 Hz，折半保 0.4 s、2.5 Hz 的脉动节奏；160 是电平不是时长，不折半）。
松开胸的当帧清零。

背光：怒时 PA6 常亮（参考 `update()` 每帧 `digitalWrite(LED0, LOW)`），不再是只在
acknowledge 时亮。

`fury_active`（参考的 `angly_flag`）由 `LED_Animation_SetAngry()` 置位/清除，
`touch_input.c` 的胸触摸是**电平**输入，按住就一直是怒的。gauge 在 `LedUpdate()`
尾部步进（和参考在 `update()` 尾部一样，在送显之后），因此爬升速度挂在帧钟上，
和触摸服务周期无关。

一处**有意的偏离**：大步长按 100 Hz 折半（`+6`→`+3`，`-12`→`-6`），保底 `±1` 不折半
（折半就是 0，gauge 会卡死）。净效果每帧 `+4` / `-7`，即约 0.64 s 变怒、0.36 s 收，
参考是 0.85 s / 0.39 s。涨落比参考快一点，因为折不了半的保底步现在频率翻倍。

一处**有意的偏离**：参考对 `H[]` 是**就地** morph，而 `icy` / `twinklestar` 只在命中时写
`H`，所以摸过一次胸之后这几档的底色会**永久停在品红**。本板每帧都从样式重新算色相，
退怒后颜色会回来。要复刻这个怪癖就得让 `icy` 不再每帧写自己的静止色相，那会连带去掉
底色渐变（见 §本板事实）。

`cold/heat/drunk` 留了常量位但未接输入。

情绪层与 `acknowledge()` 有一个交叉点必须留意：overlay 会把实际值抬到 gauge，
若不挡住，按住胸的同时点裙，acknowledge 的全灭会立刻被重新点亮。因此
`LedUpdate()` 的 overlay 条件里带了 `ack_frames_left == 0`——参考没有这个冲突，
它的 `acknowledge()` 把定时器中断屏蔽了，`update()` 根本不跑。

### 3. ~~Master Spark 三段式~~ — **已完成，接了真实 DAP 事件**

阶段划分照参考的 `gauge`（官方界是 `== 0` / `< 30` / `else`，30 帧 ≈ 0.6s 蓄满）：
0 = 走当前选中的图案，1~39 = 蓄力，≥40 = 释放 ← 本板把界换算到自己的量程，语义相同。
差别是本板的 `gauge` **会衰减**（每帧 -1），所以活动停止约 0.6 s 后自动交还给图案，
不需要外部判定"释放完毕"。

已接的触发点（分类在 `usb_dap_native_runtime.c:dap_rt_note_activity()`，
刻意放在 DAP 适配层而非 `led_animation.c`，让 LED 模块不依赖 DAP 协议）：

| 事件 | 信号 | 表现 |
|---|---|---|
| 枚举完成 / 总线复位 | `LED_Activity_Event()` | 直接跳到释放段，脉冲 0.21 s |
| `ID_DAP_Info` / `Connect` / `Disconnect` / `ResetTarget` | `LED_Activity_Event()` | 同上 |
| 其余 DAP 命令 | `LED_Activity_Talk()` | gauge +3，持续 SWD 会把 gauge 顶到 60 并保持释放段 |

`ID_DAP_Info` 归到 Event 是因为主机枚举时会连发几十条，若每条都算独立事件会变成扫射。

**"正在写 flash" 尚未覆盖** —— 本固件只有 SWD 探针，镜像由 `wchisp`/USB ISP 烧录，
固件内不写 flash，没有可挂钩的调用点。

### 4. 电平表 `lvmeter`

可映射到 DAP 传输吞吐或 USB 枚举进度，替代目前固定相位的 ripple。
要点：位置越高越红（`H = map(pos, 0, 255, 180, -10)`），峰值灯用 `_LevelPeak/25` 分桶常亮。
故意喂超量程（>255）当削顶指示。

### 5. ~~亮度四档~~ — **已完成**

`brightness` 已是运行时 0~3 变量，每样式一张四档表，`LED_Animation_AddBrightness()`
复刻参考的 `brightness_add()` 循环。默认档 **1**——因为建表之前固件里每一个数值
都恰好是参考的档 1，所以不改档位时观感完全一致。

| 表 | 档 0/1/2/3 | 来源 |
|---|---|---|
| `icy_base_table` | 1 / **3** / 6 / 9 | 本板自定（见下） |
| `icy_flare_table` | 40 / **65** / 165 / 255 | 参考 `icy_twinkleTable` |
| `rainbow_base_table` | 10 / **25** / 65 / 175 | 参考 `_brightnessTable` |
| `rainbow_twinkle_table` | 40 / **65** / 155 / 255 | 参考 `_twinkleTable` |
| `gaming_value_table` | 25 / **65** / 175 / 250 | 参考 `gaming_brightnessTable` |
| `ripple_flash_min/max_table` | 18-36 / **30-60** / 76-152 / 117-235 | 本板自定，按 icy 闪烁档等比缩放 |

两点需要知道：

- **icy 底色不是参考表。** 参考档 1 是 10，本板早前刻意定在 3（约 1%），
  所以这张表取参考的形状（×0.3）重新锚定到 3。档 0 落到 1 是**符合范式的**结果
  ——低档下某些样式几乎不可见，参考自己也是如此。
- **活动指示（`masterspark`）刻意不读档位。** 参考里它就硬编码 255/80，
  因为它的职责是"不可能错过"。把"探针正在忙"这个信号调暗是反效果。

⚠️ 参考的 `_brightness`（`MoePCB.h:121`）确实没有初值，但 `update()` 末尾有一行
`_brightness = constrain(brightness, 0, 3)`（`MoePCB.cpp:685`），而公开的 `brightness`
有初值 **1**（`MoePCB.h:95`）→ 官方实际跑的是**档 1**，只有第一帧例外
（`_brightness` 零初始化 = 0）。本板显式给默认档 1，与官方一致。

### 6. ~~稀疏星点 `twinklestar`~~ — **已完成**

`LED_PATTERN_STAR`。与 icy 的根本区别正是范式说的那条：icy 是"每颗灯微弱发光 +
一颗爆发"，twinklestar 是"**底色四档全是 0**，只有随机命中的那一颗亮"。

| 表 | 档 0/1/2/3 | 来源 |
|---|---|---|
| `star_base_table` | 0 / **0** / 0 / 0 | 参考 `star_brightnessTable`（全 0） |
| `star_twinkle_table` | 10 / **25** / 75 / 165 | 参考 `star_twinkleTable` |
| `star_odds_table` | 1/200 / **1/150** / 1/120 / 1/100 | 参考按档位内联的 randomness |

命中色 95% 暖黄（30~60°）、5% 蓝（140~250°），饱和度都压到 180。
命中后指令值瞬亮、下一帧回 0，**完全靠 `update()` 追従褪色**——所以这个样式
不需要 amount 计数器，是全部样式里最短的一个。饱和度按参考每帧 -3 走
"熄火"，用 `flash_sat[]` 存。

**两个子模式都已实现**：`LED_PATTERN_STAR`（A，未命中正常衰减）与
`LED_PATTERN_STAR_B`（B，未命中把 `V_raw` 恢复到 `V_last`，再按参考追随到平台，
命中区间是 `random(base, twinkle)` 的右开区间）。B 不在摸裙的三态循环里，
只能用 `SetPattern()` 或 `PATTERN=6` 选中。

B 的"保持"由两部分共同保证：`AdvanceStarHold()` 每参考帧恢复
`raw_val_half = star_hold_value × 2`（参考的 `V_raw = V_last`），随后由
`LedUpdate()` 按 `/30` 向零底色追随；`RenderStar()` 只在命中帧把新值作为命令值。
命中时写 `star_hold_value[]`，MIDI Note On 也会更新这个数组。

#### ⚠️ 一处已知的时长偏离

星点的褪色**完全由共享追従层决定**，而追従是每帧生效的。本板 100Hz 是参考
50Hz 的两倍，所以同样的帧数只花一半墙钟时间：

| 档 | 峰值 | 本板 | 参考 |
|---|---|---|---|
| 0 | 10 | 0.20 s | 0.40 s |
| 1 | 25 | 0.50 s | 0.92 s |
| 2 | 75 | 0.91 s | 1.56 s |
| 3 | 165 | 1.16 s | 2.02 s |

**没有为此改共享追従层**，因为 icy（1.84 s，用户已确认）和 ripple 的褪时都
挂在同一层上，改它会连带改动那些已经调好的效果。方向性是对的——越暗越短，
和参考一致，只是整体快一倍。要改的话有两条路：把追従除数 30 调到 60
（影响所有样式），或给星点加一段保持期（观感变成"先亮住再褪"，不是单纯变慢）。

实测占空比（300 秒模拟）：档 0 单灯 4.2%、档 1 13.3%。对比 icy 档 1 是 34%
**且底色常亮**——差异一眼可辨。（档 2/3 的多灯占空比聚合量在模拟里没能与
"命中数 × 单次褪色"对上账，故选型指南不引用占空比，只引用逐档验证过的
命中频率与单点褪色时长。）

---

## 移植坑位清单

### 硬件/时序

1. **发送函数内不要读写 `mstatus` CSR** —— 实测会让程序在第一个数据位输出前停住。
   只在"算颜色"阶段做别的事。见 `ws2812.c`。
2. **SysTick 轮询计时必须置 `STRE`（bit3，自动重装载）** —— `STRE=0` 时计数器越过 `CMP` 继续递增，
   `CNTIF` 只置位一次，非阻塞计时会**永久停在第一帧**。重写 `CMP` 无法重启已在运行的计数器，
   只有 `INIT`（bit5）能重新装载 `CNT`。
3. **发送期间不要让其他中断改颜色缓冲** —— 官方示例对应
   `while (!IrReceiver.isIdle());`，本板同理（USB 中断最危险）。
4. **排查时先烧持续重复的固定帧**再判断数据线是否有波形；只在启动阶段发一帧容易因错过触发而误判。

### 数值/算法

5. **无 FPU，亮度表保持 4 档整数表**，不要引入浮点插值。
   现有 `CIRNO_HUE_STEPS = 1536`（= 255×6）的整数色环换算是正确做法，照抄这个模式。
6. **`CIRNO_FRAME_MS = 10` 是官方的两倍速** —— 搬运任何官方的帧数常量记得 ×2。
7. **衰减要分清是谁的钟**。`CIRNO_DECAY_STEPS = 3`（官方每帧递减，本板每 3 帧
   递减一次）现在只属于 `flash[]` 那种"计数器当亮度"的样式（涟漪、Note On、
   gaming 的残留）。**icy 的亮度不是计数器**：它就是 `raw_val_half`，按参考的
   `/30` 追従走，靠 `flare_phase` 隔帧门控 + `CHASE_HOLD` 让 LedUpdate 在另一半
   帧上不动，得到 50Hz 等效曲线。搬新效果前先问"参考里这是 V_raw 还是计数器"。

### 结构

8. **`LedUpdate()` 是唯一调 `WS2812_Show()` 的地方** —— 样式只写 `cmd_*`，实际值和送显
   都在 `LedUpdate()` 里，不要在样式里直接 `SetPixel()`。
9. **`AdvanceFrame()` 与 `RenderFrame()` 必须成对**，别把状态推进塞进 render 里。
10. **逐灯每帧的概率必须按 100Hz 折算** —— 参考在 50Hz 逐灯掷骰，本板 100Hz 直接照抄会
    让事件密度翻倍。`AdvanceIcyMode()` / `AdvanceRainbow()` 用 `flare_phase` 门控到隔帧一次。
    叠加三倍慢衰减后，占空比会从 34% 冲到 93%（灯永远在闪），这是必须一起算的。
11. **整数域照抄 float 追従会死锁** —— `H_raw/S_raw/V_raw` 在库里是 `float`，
    `delta / 30` 截断后 `|delta| < 30` 时恒为 0。`LedUpdate()` 用「商为 0 且 delta 非 0
    时保底走一格」复现。详见下面 bug 表第 4 条。
12. **共享计数器必须步进在 `LedUpdate()` 里，不是样式里** —— 否则切模式会重置相位，
    灯带会"跳一下"。且步进量要按 100Hz 折半：`rainbow_cnt` +1.2°/帧 → +0.6°/帧，
    `gaming_cnt` +6/帧 → +3/帧。**写成 +1 会把 gaming 的 0.85 秒一圈拉成 2.56 秒**，
    丢掉 gaming 唯一的身份。
13. **相位步长：彩虹按灯数选，gaming 照抄参考** —— `rainbow` 的判据仍是
    步长 × (灯数-1) 落在 180~360（本板 60°×5 = 300°）。`gaming` **不要**套这条：
    它的相位单位是快计数器的 0..255，参考给 0002A_Basic 的就是每灯 20 单位
    （≈141°，6 颗灯），照抄它才是 `PATTERN_MODE 2`。见缺口 #1。
14. **C 的 `%` 保留被除数符号，和 Python 不同** ——
    `(uint8_t)((general_cnt - phase) % 40)` 在 `general_cnt < phase` 时，
    `int` 域的负数被截成 `246~255`（例：`0-4` → `252`），不是正确值 `36`。
    两个后果：
    - **用 Python 复核这段算术会得到相反结论**（Python 是 floor 取模，恒非负）。
      本板 `WrapDelta()` 先归一再收窄。
    - 在当前 `masterspark` 分支下（只判 `== 0` 和 `== 4`）两种写法**恰好行为一致**，
      因为正确值 36~39 和错误值 246~255 都落进 `else`。一旦有人加一个
      `local >= 20` 之类的判断就会炸。**不要依赖这个巧合。**
15. **uint8 计数器与取模周期不整除时，相位会有轻微不均** ——
    `general_cnt` 回绕 256、脉冲周期 40，实测一轮里各灯满亮 7 次而理论是 6.4 次。
    参考的 `256 / 20 = 12.8` 有同样性质，不是缺陷，但要知道它不是严格等分。
16. **`hi - lo + 1` 在 uint8 域会回绕** —— 亮度表里取随机值要算区间宽度，
    若某档出现 `lo=0, hi=255` 则宽度 256 在 uint8 里变成 0，直接除零。
    `RandomFlashValue()` 用 `uint16_t` 算宽度。当前表格最宽 119，暂时安全，
    但改表时要一起看。
17. **换亮度档要同步抬高 amount 计数器的下限** —— icy 的 `flash[]` 以底色为地板，
    底色档位调高后若不把低于新地板的 `flash[i]` 抬上去，灯会短暂渲染在
    自己的静止值之下。`LED_Animation_SetBrightness()` 里做了；涟漪的
    `flash[i]==0` 表示"完全静止"，不能一起抬。
18. **想"这一帧就亮到某个值"必须配 `snap_pending`，只写 `cmd_val` 是无效的** ——
    旧的 `RenderBootWipe()` 就是这个错误：只写 `cmd_val = 90` 不置 `snap_pending`，
    走 `LedUpdate()` 的追従，而暗端规则是**每帧 1 个半级**，每颗灯又只亮 2 帧 →
    主机复算峰值只有 V4.0（第 1 颗）/ V2.5（其余），2% 亮度，肉眼几乎不可见。
    这不是参考行为：官方 `breath` / `masterspark` / `marisa_twinkle` 这类要点亮的样式
    都是**直写 `V_raw`**（float，绕过追従）。现在的 `RenderBootRamp()` 每帧对每颗灯
    `LedSnap()`，爬升完全由它自己的帧表决定，与图案亮度无关。凡是"开机点亮 / 敲一下闪一下"
    的常量，都要一起检查这点。

---

## 官方示例本身的 bug（不要照抄）

| # | 位置 | 现象 | 原因 |
|---|---|---|---|
| 1 | 0003 Hina `case 1` 子模式 1 的 `rainbow(LED_k, 300*k, A)` | k≥2 时颜色乱跳 | `rainbow` 是唯一不做 `uint8_t` 截断的样式（float 相减），而 `update()` 的绕回**只补一圈**（`if(<0) +=360`），`300*2=600` → 负色相 → `map()` 出负数 → 截成 `uint16_t` 变成垃圾色。**该子模式是坏的。** |
| 2 | 0007 Yukarino `gaming(LED6, 10*100)` 之类 | 想要的"加速"完全没生效 | `gaming` 的 `cnt_tmp` 是 `uint8_t`：`1000 mod 256 = 232`、`600 → 88`、`800 → 32`。想要 100 实际拿到 232。**倍数技巧在 uint8 域不成立。** |
| 3 | 副模式字母 A/B/C/D | 照抄名字会串 | 每个样式对 A/B/C/D 的定义都不同（对照表见 `style-catalog.md` 末节）。唯一有源码注释定义的是 `rainbow`。 |

另有一条**数值类型陷阱**，和上面三个 bug 同源（都是"作者想写什么"和"类型实际允许什么"不一致）：

| # | 位置 | 现象 | 原因 |
|---|---|---|---|
| 4 | ~~`icy` / `twinklestar` 的 `S[led_id] = random(210, 330)` 会因 8 位截断回绕~~ | **本行原判断是错的，已作废** | `MoePCB.h:123-140` 把 `S[]`/`S_raw[]`/`H[]`/`V[]` **全部声明为 `float`**，所以 `random(210,330)` 的 210..329 原样进入 `S[]`，`update()` 的 `S[i] = constrain(S[i], 0, 255)`（`MoePCB.cpp:640`）再把它夹到 255 —— **没有回绕**，约 62% 的蓝色闪光落在 255，其余均匀分布 210..254。用 `uint8_t` 截断才会得到"回绕到 0..73"那种近白闪光，那是**移植端自己会犯的错**，不是官方 bug。本板因此用 16 位中间量 + 显式 clamp（`CIRNO_ICY_SAT_MIN/WIDTH/MAX`），并有 `check_moepcb_ref.py` 的 `float S_raw` 断言钉住这条事实。 |
| 5 | 0007 第 32-33 行 `#define RIBBON_R A3` / `#define RIBBON_L A0` | `IR_send(RIBBON_R, ...)` 实际广播出去的命令码是 **21**（`RIBBON_L` 是 **14**） | 宏名与库里的 IR 命令常量 `RIBBON_R=6` / `RIBBON_L=5`（`MoePCB.h`）**撞车**。示例在 `#include <MoePCB.h>` 之后重新定义，把库里的值覆盖了（A3=21、A0=14）。**宏名撞车的典型**：编译不报错，线上语义静默改变（此例无人解码这两个命令，所以只有日志能看出来） |
| 6 | 0001~0004 的 Basic 版 + 全部 4 个 MIDI 版 | 画面完全不动（只有 `begin()` 那一帧清屏） | 这些 sketch 定义了 `MoePCB_Task()` 但**从未调用**它，定时器又没开（`begin()` 默认关）。只有 0005/0006/0007 在 `loop()` 里调了 |
| 7 | 0005 的 `STONE` 触点 + 0007 的 `reimu_detectflag` / `musou_detectflag` / `musou_gauge` | 完全无效 | 只读了/只衰减，没有任何地方赋值或使用。**读到"官方有但没接上"的输入时，先确认它真的接到东西了再复刻** |
| 8 | 全部示例的 `begin()` | 背光从上电起**一直亮**，直到第一次 `update()` / `acknowledge()` | `begin()` 开头无条件 `digitalWrite(LED0, LOW)`（`MoePCB.cpp:36`，ON），而把它关掉的 `digitalWrite(LED0, HIGH)`（`:61`）却在 `if (_timer_enable)` 分支内。示例都写 `begin()`（定时器关，`:47`），所以关灯那行永不执行；`update()` 末尾才关，可 0001~0004 压根没调 `MoePCB_Task()`（bug #6）→ 常亮到底 |

顺带一条移植必知：`H_raw` / `S_raw` / `V_raw` 在库里是 **`float`**。照抄 `S_raw += (S - S_raw) / 10` 到整数域会因截断而死锁——`|delta| < 10`（或 `< 30`）时商恒为 0，追従永久停住。实测无托底时 V 永久卡在 17 不再下降。本板用「商为 0 且 delta 非 0 时保底走一格」复现 float 行为，详见 `led_animation.c:LedUpdate()`。

外加一条移植注意点：库的 `icy` / `twinklestar` / `marisa_twinkle` 把
`const uint8_t ...Table[4]` 声明在**函数体内** → 每次调用都重新初始化。
本板应保持 `static const` 或文件级（现有 `CIRNO_ICY_*` 宏已是正确做法）。

---

## 代码落点对照

| 范式概念 | 本板对应物 |
|---|---|
| `general_cnt` | ✅ `general_cnt`（`uint8_t`，+1/帧，在 `LedUpdate()` 里）——`masterspark` 脉冲的时基 |
| `rainbow_cnt` | ✅ `rainbow_cnt_q8`（色相步，8 位小数），在 `LedUpdate()` 里 +655/256 步 |
| `gaming_cnt` | ✅ `gaming_cnt`（`uint8_t`，+3/帧，在 `LedUpdate()` 里） |
| `PATTERN_MODE` | ✅ `pattern_mode` + `LED_Animation_SetPattern/NextPattern/Pattern` |
| `H[i] S[i] V[i]` 指令值 | `cmd_hue[]` / `cmd_sat[]` / `cmd_val[]`，由 `LedCommandBlend()` 写 |
| `H_raw[i] S_raw[i] V_raw[i]` 实际值 | `raw_hue[]` / `raw_sat[]` / `raw_val_half[]`（V 以 0.5 为单位） |
| 样式直写实际值（瞬亮） | `LedSnap()` + `snap_pending[]` |
| `brightness` 0~3 | ✅ `brightness` 运行时变量 + 7 张四档表；`LED_Animation_AddBrightness()` 复刻 `brightness_add()`，默认档 1 |
| `brightness_add()` 的立即生效 | ✅ 换档时置 `snap_pending[]`，不经过缓变（参考："イージングを無視して"） |
| `acknowledge()` | ✅ `LED_Animation_Acknowledge()` + `RenderAcknowledge()`：**非阻塞**状态机，`ack_frames_left` 计数，`AdvanceFrame()` 减、`RenderFrame()` 画，6 帧 = 60 ms；背光走 `backlight.c` 的 PA6 |
| `angry` morph | ✅ `MorphHue()`（色相，`cmd_*` 层）+ `max()` 抬 `raw_sat`/`raw_val_half` + `pulsation`；怒时 PA6 常亮；`cold/heat/drunk` 留空 |
| 触摸上升沿 flag | ✅ `touch_input.c` 的 `touch_pressed[]`，每次服务周期重算，松开才清 |
| `gauge` 三段式状态机 | ✅ `activity_gauge` + `RenderActivity()`，**覆盖选中图案**，0 时交还 |
| `masterspark_charge()` | ✅ `ActivityCharge()`：直写实际值（`snap_pending`），线性 ±4/帧 |
| `masterspark(led, phase, hakkero)` | ✅ `ActivityRelease()`：相位 0..10 沿链铺开 + 逻辑 1 号灯全程 V=255 |
| `WrapDelta` | ✅ C 的 `%` 负数陷阱的归一化（坑位 14） |
| `random_state` | `NextRandom()`（16-bit 最大周期 LFSR + `MixRandom()` 消相关） |
| `led_id_last` 守卫 | `icy_last_led`（icy 与 rainbow 闪烁共用） |
| `pattern1()` / `pattern2()` | ✅ `RenderPattern()` / `AdvancePattern()` 的 `switch`，6 个模式（触摸循环只走其中 3 个） |
| `update()` | `LedUpdate()`（时基 + 钩子 + 追従 + 唯一 `WS2812_Show()`） |
| `MoePCB_Task()` | `LED_Animation_Service()`（协作式主循环调用） |
| `begin()` | `LED_Animation_Init()`（调用方需先 `WS2812_Init()`） |
| `acknowledge()` | ✅ `LED_Animation_Acknowledge()`：非阻塞状态机，`ack_frames_left` 计数，`AdvanceFrame()` 减、`RenderFrame()` 画，6 帧 = 60 ms；背光走 `backlight.c` 的 PA6 |
| 毫秒时基 | ✅ `LED_Animation_Millis()`，把已有的 SysTick 轮询暴露出去，避免开第二个定时器 |
| 测量只读半边 | ✅ `Touch_Input_Poll()`（采样+判定，不节流不碰灯），`Touch_Input_Service()` = 节流 + Poll + 灯效动作；自检镜像只用前者 |
| 自检镜像 | ✅ `touch_selftest_main.c`：**不链接 `led_animation.c`**，所以没有第二个颜色缓冲写入者；帧节拍用 `Delay_Us()` 而不是第二个时基（`Delay_Us()` 会重配并关掉 SysTick，挨着动画模块是 bug，这里无害正因它不在） |

### 触摸与确认这两个新模块的坑

- **`TOUCH_THRESHOLD` 是全固件唯一一处必须上机实测才能定的数。** 参考板用
  `read - offset > 50`（10 位 ADC），本板 12 位；ADCTouch 测的是电容分压比而不是
  绝对电压，所以按满量程换算成 200（50 × 4096/1024）。**这是从参考板推出来的初值，
  不是本板的答案。** 焊盘面积、走线长度、手上
  有汗都会改这个差值。`Touch_Input_Baseline() / Raw() / Delta()` 就是为重新标定
  留的读数出口，**运行镜像里没有人调用它们**（`--gc-sections` 会直接丢掉），所以另有
  `touch-selftest` / `touch-selftest-baseline` 两张镜像专门把它们显示在灯带上。
  完整步骤见 `firmware/tools/TOUCH_SELFTEST.md`——和 SWD 引脚争议同一条规矩：
  **用实测决定，别靠推理改默认值。**
- **上电基线只能在 `LED_Animation_Init()` 之后、进主循环之前标一次。** 运行时
  20 采样 / 20 ms（三路共 120 次阻塞转换，约 0.2 ms，占 1%）；上电 500 采样
  （三路共 3000 次，约 5 ms），只能在启动时做。
- **CH32V20x 的 ADC 没有内部地通道**（IN16 是温感、IN17 是内部基准），所以
  ADCTouch 的"把采样保持电容放到地"那一步用**一个被拉低的 GPIO** 实现（PA1，
  cirno 网表的单脚网），只在那次转换的几百纳秒里拉低，随即恢复浮空输入——即使
  网表有偏差也不会把它长期钉在 0 V。结构照 `ADCTouchSensor` 的 STM32 移植
  （arpruss，MIT，https://github.com/arpruss/adctouchsensor）。
- **采样时焊盘脚要配成 `GPIO_Mode_AIN` 而不是普通输入**：普通输入会经施密特
  触发器把焊盘上的电荷放掉，读数被压平。
- **等 EOC 必须带超时。** 转换不结束就把主循环（连同 USB）永久停死，对一个
  CMSIS-DAP 探针是最坏的故障，所以 `TOUCH_ADC_TIMEOUT` 到点就返回上一次读数。
- **确认全灭与情绪层互斥**：overlay 会把 `cmd_val` 抬到 gauge，若不挡住，按住胸的
  同时点裙，acknowledge 的全灭会立刻被重新点亮。`LedUpdate()` 的 overlay 条件
  因此带了 `ack_frames_left == 0`——参考没有这个冲突，它的 `acknowledge()` 屏蔽了
  定时器中断，`update()` 根本不跑。
- **触摸服务绝不能进中断**：ADC 转换是阻塞的，ISR 里做会卡在 USB 中途丢包。

改完记得构建验证（见 AGENTS.md）：

```bash
make -C firmware SDK_DIR=../vendor/ch32v20x \
  CROSS_COMPILE=/home/Sighthesia/.platformio/packages/toolchain-riscv32-esp/bin/riscv32-esp-elf- \
  check usb-dap-native-runtime
```

---

## 自检清单

改完动画后逐条过：

- [ ] 走线顺序对了吗？逻辑索引 0 = 链上第 4 颗（`LED5`），不是物理第 1 颗。
- [ ] 相位是按**逻辑索引**递增分配的，不是按物理编号？
- [ ] 彩虹相位步长 × (灯数-1) 落在 180~360？gaming 的相位**照抄参考的 20 计数单位**（141°），不是按灯数放大？
- [ ] 相位没有用"×10 / ×100"这种倍数技巧？
- [ ] 共享计数器步进在 `LedUpdate()` 里，且切模式不会重置它？
- [ ] 计数器步进量按 100Hz 折半过（`rainbow_cnt` 0.6°/帧、`gaming_cnt` +3/帧）？
- [ ] 稀疏闪烁都加了"不与上一颗同灯"守卫？
- [ ] 新增的帧数常量按 100Hz 换算过（官方值 ×2）？
- [ ] 亮度表是整数 4 档，没有浮点？新增的档位查过单调性、`hi-lo+1` 不回绕、
      表相减做分母的地方不为 0？（用 C 验，别用 Python）
- [ ] 换亮度档时同步处理了 amount 计数器的下限？（涟漪的 0 表示静止，不能抬）
- [ ] `WS2812_Show()` 每帧只调一次？（现在固定在 `LedUpdate()` 末尾）
- [ ] 新样式只写 `cmd_*`，没有直接 `SetPixel()`？
- [ ] 瞬亮效果都置了 `snap_pending[]`，而不是等追従慢慢爬？
- [ ] 「闪or基」二值切换都改成了混合？（`flash` 归 0 时直接换成 base 会从 V1 跳到 V25）
- [ ] 整数除法追従都加了「商为 0 保底一格」，没有把 float 的 `/30` 直接照抄？
- [ ] 随机数消耗步数是否随事件变化？若是，`MixRandom()` 是否还在？
- [ ] `map(0,255 -> 0,360)` 折出 360 的情形是否显式折回？
- [ ] 没有在 `ws2812.c` 的发送函数里加新的 CSR 访问？
- [ ] SysTick 的 `STRE` 还在？没有为别的服务新开定时器（用 `LED_Animation_Millis()`）？
- [ ] 情绪层：色相改的是 `cmd_hue`、S/V 硬抬与 `pulsation` 改的是 `raw_*`？（参考就是分这两层）
- [ ] 确认序列非阻塞？`acknowledge()` 不含任何 `delay` / 忙等？
- [ ] 触摸服务在主循环里，不在中断里？运行时采样数是 20 而不是 500？
- [ ] 上电基线在进主循环之前标完，且标定时没有人压在焊盘上？
- [ ] 改了任何与触摸/阈值/背光极性有关的东西，烧过 `touch-selftest` 实测了吗？
      （这三个数都推不出来，见 `firmware/tools/TOUCH_SELFTEST.md`）
- [ ] 改动没有破坏 6 个 `PATTERN=` 模式、4 个 `BRIGHTNESS=` 档和 `-DCIRNO_LED_DIAG` 的**整链**构建？
      （`make check` 只验默认配置，务必每个 `PATTERN=n` 各编一次——`-fsyntax-only`
      不会报 unused-function，必须真链接才能发现某个模式下的死代码）
- [ ] 新增/修改了对**官方数值或行号**的引用？跑 `make -C firmware check-moepcb-ref`
      （80+ 条事实与行号断言；revision 一变就报错，逼你重新核对——`docs/ref/` 不在 git 里）
