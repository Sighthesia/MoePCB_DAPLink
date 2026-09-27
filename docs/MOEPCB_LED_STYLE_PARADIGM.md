# MoePCB LED 样式范式

> 参考来源：[MizuhasiYukkie/MoePCB](https://github.com/MizuhasiYukkie/MoePCB)（MIT，Copyright 2023 Mizuhasi Yukkie），
> 以及本仓库 `docs/ref/MoePCB/examples/KNMK-000{A,B,C,D,E,F,G}*` 全部 11 个官方示例。
> 本文是对该库与其示例的**范式归纳**，不是库文档的翻译。

---

## 0. 一句话概括

> **每个样式函数只往「H 色相 / S 饱和 / V 亮度」三个目标值里写数；整条灯带的流动感全部来自「给每颗灯传一个不同的相位」；
> 交互、亮度档位、温度/情绪是叠加在样式之上的全局层，永不写进样式里。**

---

## 1. 底层模型：两套值 + 一次统一求解

| 层 | 变量 | 含义 | 更新方式 |
|---|---|---|---|
| 指令值（样式写入） | `H[i]` `S[i]` `V[i]` | 目标 | 样式函数随时覆盖 |
| 实际值（送进 LED） | `H_raw[i]` `S_raw[i]` `V_raw[i]` | 当前 | `update()` 追従 |

`update()` 每帧做的事：

- **H 硬切**：`H_raw = H`（无插值）。色相瞬变——所以样式要平滑必须自己在 H 上给三角波。
- **S 缓变**：`S_raw += (S - S_raw) / 10`（每帧追 10%）。
- **V 缓变**：`V_raw += (V - V_raw) / 30`；但 `V_raw < 16` 时改用 **±0.5/帧的固定步进**
  ——防止暗端被 1/30 比例收敛拖成"死黑"。
- 全部 `H_raw` 做一圈（±360）归一，再 `HSV(0..360 → 0..65535)` 输出，`show()`。

**范式推论**：想让某颗灯"立刻炸亮"，样式必须直写 `V_raw`（库内 `breath/masterspark/rainbow(D)/marisa_twinkle` 都这么干）；
想让某颗灯"慢慢淡出"，只写 `V` 就够了。

---

## 2. 编排骨架（所有示例同构）

```cpp
// 固定 20ms 节拍（TIMER4 @50Hz；本板为协作式主循环手动调用）
void MoePCB_Task() {
  switch (PATTERN_MODE) {          // 摸裙子 → 0/1/2 循环
    case 0: /* 样式组 A */ break;
    case 1: /* 样式组 B */ break;
    case 2: /* 样式组 C = gaming */ break;
  }
  update();                        // 只调一次，统一求解+发送
}
```

- **`update()` 每个节拍只能调一次**，在所有 `xxx()` 调用之后。
- `PATTERN_MODE` 由**触摸上升沿**（`flag==0` 才执行 + 置 1，松开清 0）循环切换，不用消抖延时。
- 有第二触点的板（0003/0004/0007）再加 `SUB_PATTERN_MODE`，并在 `PATTERN_MODE==2`（gaming）时**禁用**该触点。
- 确认反馈统一走 `acknowledge()`：亮背灯 → 全灭 60ms → 灭背灯。定时器模式下要先临时关中断。

---

## 3. 相位扇范式（最核心的手法）

同一帧里给每颗灯调**同一个样式**，只改 `phase_shift`：

```cpp
// 0001 Fraduino：6 颗正面灯，60° 步长 = 整条正好走满一圈色环
Fran.rainbow(LED4,     0, A);
Fran.rainbow(LED3,    60, A);
Fran.rainbow(LED2, 60*2, A);
...
```

各示例实测的步长都是"步长 × 灯数 ≈ 有意义的落点"：

| 步长 | 灯数 | 覆盖角 | 观感 | 出处 |
|---|---|---|---|---|
| 60°×k | 6~7 | 360° | 整条一条完整彩虹，正虹 | 0001 / 0002 / 0004 |
| 50°×k | 8 | 400° | 略超一圈，起始略错开 | 0005 |
| 40°×k | 7 | 280° | 柔和色带，无重复 | 0006 pattern2 |
| 30°×k | 9 | 240° | 半圈渐变 | 0003 case1 sub0 |
| 300°×k | 9 | — | **失效，见 §9** | 0003 case1 sub1 |
| 28°×i | 10 | 280° | 剑刃渐变扫过 | 0004 `sword` |
| 20°×k | 9~13 | 200~260° | 邻色渐变，最柔和 | 0003 autumn sub1 / 全部 gaming |
| 10°×k | 6 | 60° | 几乎同色，轻微层次 | 0007 |
| 200°×k | 9 | 200°（mod256） | 大跨度跳色 | 0003 autumn sub0 |
| 0（不传） | 7 | — | 全灯同步柔光 | 0002 `icy` |

**规律**：`步长 × 灯数` 落在 240~360 之间最好看（色带连续不重复）；<180 是同色系柔雾；>360 会因为截断而错乱。

### 3.1 必须先画"走线顺序表"

所有示例的 `phase` 分配顺序**都不是 LED 编号顺序**，而是作者手写的**物理串联走向**：

```
0003 Hina  autumn 调用顺序:  LED5 LED4 LED3 LED2 LED10 LED9 LED8 LED7 LED6
           → 物理链 = LED6 →7→8→9→10→2→3→4→5（代码给的是反向的相位）
0006 Marisa position 顺序:  LED8 LED6 LED5 LED4 LED3 LED2 LED14 LED12 LED13 LED11 LED9 LED10
           → 物理链即这 12 个的排列（沿身体轮廓的蛇形走线）
```

> **移植铁律**：先在纸上定"灯带走线顺序"（从灯带第一个到最后一个），
> 然后给走线序号 i 分配 `phase = STEP × i`，逻辑索引 = 走线索引。
> 这一步做错，动画看起来就是"某段不动、某段乱跳"。

---

## 4. 样式族目录

下表的数值全部来自 `MoePCB.cpp`，可直接照抄。

### A. 呼吸 / 状态灯 —— 专给背灯 `LED1`

| API | H | S | V_raw 波形 | 峰值 |
|---|---|---|---|---|
| `breath(id)` | 0（白） | 0 | 三角波，直写 | 42 |
| `moonbreath(id)` | 60 | 200 | 三角波（0-64-0-64） | 64 |
| `cyanbreath(id)` | 160 | 255 | 同上 | 64 |

- `moonbreath` / `cyanbreath` 周期 256 帧，`breath` 周期 256 帧。
- **范式用途**：背灯 = "心跳 / 状态"。
  0007 把它做成状态机：`breath`（待机）→ `mute`（别人在附近且无人触碰时灭）→ `cyanbreath`（"我看到你了"）。

### B. 虹色 `rainbow(id, phase, sub)`

- `H = rainbow_cnt - phase`，`rainbow_cnt` 每帧 **+1.2**（300 帧 = 6.0s 一圈）。
- `S = 255`，`V = _brightnessTable[bright]` = 10 / 25 / 65 / 175。
- 副模式（**注意每个样式对 A/B/C/D 的定义都不同**）：

| 副模式 | 行为 |
|---|---|
| A | 连续色环 + 自然偶发闪烁（`random(0,250)==0`） |
| B | 色相量化到 32° 一档（`((c-p)>>5)<<5`）→ 数字 / 像素感 |
| C | 连续色环，**完全不闪** |
| D | **每次调用都强制闪**（`midi_twinkleTable` = 65/155/255/255）→ MIDI 触发用 |

- 闪烁守卫：`if (led_id != led_id_last)` —— 防止同一颗灯连帧连闪抽搐。**任何稀疏闪烁样式都要抄这个守卫。**

### C. 冰蓝 `icy(id, sub)` —— Cirduino 的主样式

- 基础亮度极低：`icy_brightnessTable` = **3 / 10 / 20 / 30**（对比 rainbow 的 10/25/65/175）。
- `S` 每帧 **-3** 缓慢"熄火"。
- `sub = A`：`random(0,200)==0` → 爆发高光 `V=icy_twinkleTable`（40/65/165/255），
  `H = random(140,250)` 水色；**5% 概率**改 `H=42` 暖黄 accent（`S` 压到 180）。
- `sub = B`：`random(0,50)==0` → 高光，且 **V 在 [base, twinkle] 区间随机**；
  未命中则 `V_raw = V_last`（记住上次亮度并强制压住）→ **阶梯感 / 数字感**。
- **范式要点**：低亮度基底 + 稀疏高光 + 少量异色点缀 = "冷/静"氛围。
  0002 Cirduino **不传相位**（7 颗全同色），这是刻意的均匀柔光，不是遗漏。

### D. 秋色 `autumn(id, phase)`

- `tmp = (uint8_t)(general_cnt - phase)`；`tmp<127 → H = map(tmp,0,127,240,120)`，否则 `240→120` 反向。
  实际取值区间 120~240（绿→青→蓝紫），周期 256 帧 = 5.12s。
- 带 1/250 自然闪烁（同 B 的守卫）。
- 副模式靠**外部改步长**实现：200°×k = 大跨度彩色轮播；20°×k = 邻近色柔和渐变。

### E. 剑 `sword(id, phase, sub, color_mode)`

- `color_mode`：`A` 燃烧色 `H 8↔56`（红橙）；`B` 空色 `H 140↔255`（青蓝紫）。
- `S` 随相位在 200↔255 之间。
- `sub = B` 额外对 `V_raw` 叠一道扫黑：`V_raw = V - map(tmp,0,255,0,{9,18,60,130})`（按亮度档取不同深度）
  → 一道暗带沿剑身扫过。
- **范式要点**：颜色模式与闪烁模式**解耦**，支持"同一特效换皮 + 换扫法"（0004 用触点做 2×2 组合）。

### F. Gaming `gaming(id, phase)` —— "战斗 / 专注"全彩态

- `H = map(gaming_cnt - phase, 0, 255, 0, 360)`，`gaming_cnt` 每帧 **+6** → 43 帧一圈 ≈ **0.86s**（比 rainbow 快 5 倍）。
- `S = 255`，`V = gaming_brightnessTable` = **25 / 65 / 175 / 250**（比 rainbow 亮一档）。
- 全例中最亮的连续流光，语义固定为 `PATTERN_MODE == 2`。
- 0007 想加速写成 `gaming(LED6, 10*100)` —— 见 §9，这是错的。

### G. 星点 / 流星

**`twinklestar(id, sub)`** —— 真·稀疏星点
- `star_brightnessTable` = 全 0（**常态完全灭**），只有随机命中才亮。
- 命中概率 1/200（最暗档）~ 1/100（最亮档）——**越暗越难命中**。
- 命中色：95% `H = random(30,60)` 黄；5% `H = random(140,250)` 蓝。
- `sub = B`：未命中时 `V_raw = V_last`（保持上次）→ 亮灯不会立刻消失。

**`marisa_twinkle(id, position)`** —— 按时间轴爆闪的点光
- 常态 `V = star_brightnessTable` = **2 / 3 / 3 / 4**（几乎灭），另有 1/(500~100) 随机微亮。
- **当 `general_cnt == position` 时强制满亮爆闪**，色相 `H = map(position, 0, 29, 0, 360)`。
- **用法**：把 N 颗灯的 `position` 设成**不均匀递增**的一串
  （0, 2, 4, 6, 9, 13, 16, 19, 24, 29），得到沿链条跑的一串稀疏亮点。
  0~29 只跨 **30 帧 = 0.6s**，所以"一次流星扫过 10 颗灯"只要 0.6 秒。
- 0006 再叠第二波（`+60`，1.2s 后）和第三波（`+110`，2.2s 后），
  并用 `random(0,10)==0` 触发 → "偶发群闪"。

### H. Master Spark（大师火花）—— 唯一"全灯覆盖"样式

`masterspark(id, phase[, hakkero])`
- 20 帧一脉冲（0.4s）：`cnt%20==0` → 满彩 `H=10` 强光；`==2` → 满白 `S=0` + 黄（1/7 概率全彩随机 H）；其余 → `V=80`。
- 自身发光衰减：`S += 50/+1` 回充，`V_raw -= 8`。
- `hakkero = true` → 强制 `V=255, S=255, H=random` = "这一颗炸了"。

`masterspark_charge()` —— **不传 led_id，直接遍历全部灯**
- `V_raw += 4/帧` 爬到 80，`H = random(30,90)` 橙黄，`S = 220` → 蓄力辉光。

**三段式状态机范式**（0005/0006/0007 一致）：

```cpp
if      (gauge == 0) pattern_normal();   // 常态
else if (gauge < 30) masterspark_charge();  // 蓄力（30 帧 ≈ 0.6s 满）
else                 maspa();          // 释放：全灯 masterspark(led, 0..10, hakkero)
```

### I. 水平仪 `lvmeter(id, atach_position, sub)`

- `H = map(atach_position, 0, 255, 180, -10)` → **位置越靠上越红**（0=青，255=红）。
- `_LevelMeter < atach_position` → `V_raw = 0`（灭）；否则亮。
- `sub = B`：`(_LevelPeak/25) == (atach_position/25)` → **峰值灯常亮**（peak-hold）。
- `lvmeter_input(v)` 写电平（`constrain 0..300`）；电平每帧衰减 `-v/10 -1`，峰值每帧 `-v/30 -1`。
- **用法**：N 颗灯按固定阈值分配（0004 用 255,230,205,175,150,125,100,75,50,25 递减 = 从背到裙摆），
  外部喂 MIDI velocity `map(v,0,127,0,280)`。
  **故意喂到 280 > 255** → 整条打满当削顶/过载指示。

### J. `mute(id)` —— H=S=V=0

---

## 5. 全局氛围覆盖层（交互 = 叠加，不是改样式）

`update()` 里有 4 层 `morph()`，**每个样式都躲不掉**，直接改写最终 H/S/V：

| 触发 | 色相 morph 到 | 附加效果 | 上升 | 下降 |
|---|---|---|---|---|
| `angry(true)` | -7（品红） | `S ≥ Fury`，`V ≥ Fury - pulsation` | +6/帧 | -12/帧 |
| `cold(true)` | 190（蓝） | `S ≥ Cold` | +1/帧 | -1/帧 |
| `heat(true)` | 0（红） | `S ≥ Heat` | +1/帧 | -1/帧 |
| `drunk(true)` | -7 | `S ≥ Drunk` | +1/帧 | -1/帧 |

- `morph` 会自动选色环上**较近的方向**过渡，所以色相跳变不会绕远路。
- `pulsation` 在 Fury>250 时 +8 充电（>160 归零）→ 心跳过速 → 明暗脉动。
- 任一 flag 为真时，**背灯 `LED0` 单色 LED 点亮**。
- 0005/0006/0007 加了 **IR 情绪传染**：收到别人的 `ANGRY` 帧 → 本地也 `angry(true)` 3 秒。

> **范式结论**：「摸胸就整条变红」**不需要改任何样式代码** —— 触摸只管开关 flag，
> 颜色混合由 `update()` 统一做。新增交互时优先找这一层，而不是新写样式。

---

## 6. 全局亮度四档

- `brightness` 0~3 循环（`brightness_add()`），由**摸头上升沿**触发。
- 每个样式有**自己的亮度表**，所以低档位下某些样式几乎不可见（这是被接受的）：

| 亮度档 0/1/2/3 | 用途 |
|---|---|
| 10 / 25 / 65 / 175 | `rainbow` `autumn` `sword` `lvmeter`（通用基准） |
| **3 / 10 / 20 / 30** | `icy`（整体压暗） |
| **0 / 0 / 0 / 0** | `twinklestar`（低档完全不可见） |
| **2 / 3 / 3 / 4** | `marisa_twinkle`（几乎灭） |
| **25 / 65 / 175 / 250** | `gaming`（整体提亮） |
| 80 / 255 | `masterspark` |

- `brightness_add()` 会**硬刷**全灯 `V` 和 `V_raw`（不渐变）+ 调 `acknowledge()` → 触摸反馈明确。

---

## 7. 板级范式对照表

| 板 | 灯数 | 触点 | 主样式 | 相位步长 | 背灯 | 特殊层 |
|---|---|---|---|---|---|---|
| 0001 Fraduino | 7 | 头/胸/裙 | `rainbow` | 60° | `breath` | 摸头换亮度档、摸胸变红、摸裙切 3 模式 |
| 0002 Cirduino | 7 | 头/胸/裙 | `icy` | 无（全同色） | `breath` | 同上 |
| 0003 Hina | 10 | 头/胸/裙/缎带 | `autumn` / `rainbow` / `gaming` | 200°·20° / 30°·300° / 20° | `breath` | 缎带切子模式（gaming 下禁用） |
| 0004 Tenshi | 16 | 头/胸/裙/剑 | `rainbow` + `sword` + `lvmeter` | 60° / 28° / 阈值表 | `breath` | 剑触点 2×2 组合切剑色模与扫法 |
| 0005 Pachu | 16 | 头/胸/裙/石 | `twinklestar`+`rainbow` / `masterspark` | 50° / 0~10 | `breath`→`moonbreath` | IR 群同步 `Set_general_cnt` |
| 0006 Marisa | 16 | 头/胸/围裙/星 | `marisa_twinkle` ×3 波 + `rainbow` | 0..29 / +60 / +110 | `breath`→`moonbreath` | 蓄力三段式 + `hakkero` 超亮星 |
| 0007 Yukari | 14 | 头/胸/裙/左右缎带 | `icy` / `rainbow` / `gaming` / `masterspark` | 10° | `breath`/`mute`/`cyanbreath` | 3 态触点 → 3 套眼位布局 + 外部单色 PWM |

### 7.1 0007 的"分区编排"范式（最完整的结构）

同一帧内**按身体部位分工**，每区用不同样式，互不干扰：

```
背灯   LED1/LED2   → breath / mute / cyanbreath   （状态）
伞     LED6~11     → icy（常态） / rainbow（有人） / gaming（双触点）
眼     LED3,4,5,12,13,14 → masterspark 右侧 / 左侧 / 双侧 三种相位布局
                                    → marisa_twinkle（无触点，稀疏星点）
外部单色 LED D9/D10 → PWM，用对数表 LED_POWER[] + 每帧 -- 的一阶平滑
```

- 罕见事件爆闪用概率：常态 `random(0,1000)==0`，密一点的模式 `random(0,400)==0`。
- 单色 LED 的亮度用 50 级**对数表**映射到 0-255，再按全局 `brightness` 缩放 `/4 /2 /1`。

### 7.2 跨设备同步范式（0005/0006/0007）

- 帧格式：`{板ID<<8 | 命令, 数据}`，NEC 红外广播。
- **群内相位同步**：收到特定 ID（如魔理沙）→ `Set_general_cnt(data)`
  → 自己所有"位置驱动"效果（`marisa_twinkle` / `masterspark` 脉冲）自动对齐。
- **状态广播心跳**：`if (100 + random(0,5) < IR_cnt) { IR_cnt = 0; broadcast(); }` → 约每 2 秒一次，带随机抖动避免撞车。
- **存在检测**：`ir_detectflag = 200` 倒计时（4s @50Hz）而非布尔 —— 收到就重置为满，没人发就自然衰减到 0。
- **施法同步**：`maspa_gauge = data` —— 远端直接把你本地的蓄力条拉到同一值。

### 7.3 触感 / 环境范式

- 触摸：开机 `ADCTouch.read(pin, 500)` 取基线，循环里 `read(pin, 20) - offset`，阈值 **>50** 判定。
- 一律用**上升沿 flag**（`flag==0` 才执行），保证"按住只触发一次"；0004 额外加 `delay(200)` 防抖。
- 温度感知（全部示例里都是注释状态）：CPU 温度 >50°C → `heat(true)`；<10°C → `cold(true)`。
  需按个体校准（示例给的是 `cputemp(26.0, 305.0)`）。

---

## 8. 时序常量速查（50Hz 节拍下）

| 量 | 步进/帧 | 周期 |
|---|---|---|
| `general_cnt` | +1 | 256 帧 = **5.12s** |
| `rainbow_cnt` | +1.2 | 300 帧 = **6.0s** |
| `gaming_cnt` | +6 | 42.7 帧 = **0.85s** |
| `masterspark` 脉冲 | 20 帧 | **0.4s** |
| 蓄力满（gauge 0→30） | 30 帧 | **0.6s** |
| `marisa_twinkle` 流星（0→29） | 30 帧 | **0.6s** |
| `breath` / `moonbreath` | 256 帧 | **5.12s** |
| IR 存在保持 | 200 帧 | **4.0s** |
| IR 情绪保持 | 150 帧 | **3.0s** |
| IR 心跳 | 100~105 帧 | **~2.0s** |
| 触摸主循环 | `delay(15)` 或对齐 20ms | — |

节拍对齐写法（不补时、不追赶）：

```cpp
static unsigned long past_t;
while (millis() < (past_t + 20)) ;
past_t = millis();
```

**冲突警告**：库注释明确写 `IRsend` / 其它库与 TIMER4 同时用会失效 →
0005/0006/0007 全部改成 `begin(false)`（**定时器关闭**）并在主循环手动调 `MoePCB_Task()`。
本板 CH32V208 走的正是这条路（协作式主循环 + SysTick 计时）。

---

## 9. 不要照抄的坑

1. **只有 `rainbow()` 的 `phase_shift` 必须自己保持在 0..359。**
   其余样式（`autumn` `gaming` `sword` `masterspark`）都先过 `uint8_t` 截断，天然 mod 256，安全。
   `rainbow` 直接用 float 相减，而 `update()` 的绕回**只补一圈**（`if(<0) +=360`），
   所以 `phase = 300*k`（0003 case1 sub1）在 k≥2 时会得到负色相 → 颜色乱跳。**该子模式是坏的。**
2. **0007 的 `gaming(LED6, 10*100)` 是无效加速。** `cnt_tmp` 是 `uint8_t`，
   `1000 mod 256 = 232`、`600 → 88`、`800 → 32` —— 想要 100 实际拿到 232。倍数技巧在 uint8 域不成立。
3. **副模式字母 A/B/C/D 在每个样式里含义都不同**（见各节表格），照抄名字会串。
   唯一有文档的是 `rainbow`（源码注释：A 自然闪 / B 数字化 / C 不闪 / D 强制闪）。
4. `icy` / `twinklestar` / `marisa_twinkle` 把 `const uint8_t ...Table[4]` 声明在**函数体内** → 每次调用都重新初始化。
   移植到 MCU 时应提到 `static const` 或文件级，省栈。
5. `while (!IrReceiver.isIdle());` 这行在 `update()` **之前**——NeoPixel 发送会长时间占用总线，必须与中断源错开。
   移植时同理：WS2812 裸机发送期间不要让其他中断改颜色缓冲。

---

## 10. 移植到本板（CH32V208 / cirno，6 颗 WS2812）

### 已有对应

| 范式要素 | 本板现状 |
|---|---|
| 20ms 节拍 + 协作式主循环 | ✅ 已有（SysTick + `STRE` 计时） |
| 三态模式循环 | ✅ `cirno` 的模式机 |
| 低亮度基底 + 稀疏高光（icy） | ✅ `led_animation.c` 的 `CIRNO_ICY_*` / `RenderIcyMode` |
| 偶发闪烁 + `led_id_last` 守卫 | ✅ `icy_last_led` |
| 自然闪烁（rainbow A 语义） | ✅ `RenderSparkle` |
| 相位波（masterspark 语义） | ✅ `RenderRipple` / `StartRipple` / `StartSweep` |
| 启动时全灯扫一遍 | ✅ `RenderBootWipe` |

### 缺口（按建议优先级）

1. **相位扇**（§3）：6 颗灯 → `60°×i` 正好一圈，**这正是 0001/0002 原始设定**。
   需要先按 AGENTS.md 的约定落实"逻辑索引 = 物理索引旋转 3 位"。
2. **全局覆盖层**（§5）：`angry/cold/heat` 的 HSV morph 混合，是"触摸改变整条颜色"最省代码的做法。
   本板尚无 `PC2/PC3/PC4/PC5` 触摸输入，可先用 DAP 活动状态做情绪钩子。
3. **`masterspark` 三段式**（§H）：0.6s 蓄力 + 释放闪光 + `hakkero` 超亮单灯，
   适合做"SWD 正在忙 / 正在写 flash"的状态提示 —— 这对调试器有真实功能意义。
4. **全彩高速 `gaming`**（§F）：本板 `cirno` 只有 icy 冷色系，缺一条"活跃/高亮"的全彩态。
5. **电平表**（§I）：可映射到 DAP 传输吞吐或 USB 枚举进度，替代目前固定相位。
6. **亮度四档**（§6）：本板亮度是固定常量，缺"可触摸切换"维度。

### 移植注意

- WS2812 输出线：`cirno` 单路 **PA2**（网表标 PA13，与实物不符，以实测为准）。
- 6 颗物理串联顺序 `LED6 → LED7 → LED8 → LED5 → LED4 → LED3`，勿按编号顺序分配相位。
- 发送函数是裸机 RISC-V 汇编时序，**不要在发送函数内读写 `mstatus` CSR**；
  `update()`（即"算颜色"）阶段才可以做其它工作。
- 亮度表请保持 4 档整数表，不要引入浮点插值（QingKe V4 无 FPU，float 走软浮点会拖慢节拍）。
