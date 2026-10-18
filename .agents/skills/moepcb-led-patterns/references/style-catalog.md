# 样式族精确目录

所有数值取自 `docs/ref/MoePCB/src/MoePCB.cpp`，可直接照抄。
参考仓库：[MizuhasiYukkie/MoePCB](https://github.com/MizuhasiYukkie/MoePCB)（MIT）。

## 目录

- [共享计数器和亮度表](#共享计数器和亮度表)
- [A. 呼吸 / 状态灯](#a-呼吸--状态灯)
- [B. 虹色 rainbow](#b-虹色-rainbow)
- [C. 冰蓝 icy](#c-冰蓝-icy)
- [D. 秋色 autumn](#d-秋色-autumn)
- [E. 剑 sword](#e-剑-sword)
- [F. gaming](#f-gaming)
- [G. 星点 / 流星](#g-星点--流星)
- [H. Master Spark](#h-master-spark)
- [I. 水平仪 lvmeter](#i-水平仪-lvmeter)
- [J. mute](#j-mute)
- [全局 morph 覆盖层](#全局-morph-覆盖层)
- [副模式字母对照（陷阱）](#副模式字母对照陷阱)

---

## 共享计数器和亮度表

三个计数器在 `update()` 里自增，是所有样式的公共时基：

| 计数器 | 步进/帧 | 周期（@50Hz） | 用途 |
|---|---|---|---|
| `general_cnt` | +1 | 256 帧 = 5.12s | 三角波、位置驱动、脉冲 |
| `rainbow_cnt` | +1.2 | 300 帧 = 6.0s | 连续色环 |
| `gaming_cnt` | +6 | 42.7 帧 = 0.85s | 快速全彩 |

`general_cnt` 是 `uint8_t`，所有走它的样式相位都天然 mod 256（安全）。
**`rainbow` 是唯一直接用 float 相减、不做 uint8 截断的样式**——见坑位清单。

通用亮度表 `_brightnessTable[4] = {10, 25, 65, 175}`，被 `rainbow`/`autumn`/`sword`/`lvmeter` 共用。
各样式另有自己的表（见各节）。

---

## A. 呼吸 / 状态灯

专给背灯（示例里恒为 `LED1`，即 NeoPixel 索引 0）。

| API | H | S | V_raw 波形 | 峰值 | 周期 |
|---|---|---|---|---|---|
| `breath(id)` | 0（白） | 0 | `cnt<128 ? cnt/3 : (255-cnt)/3` | 42 | 256 帧 |
| `moonbreath(id)` | 60 | 200 | `0-64-0-64` 三角 | 64 | 256 帧 |
| `cyanbreath(id)` | 160 | 255 | 同上 | 64 | 256 帧 |

三个都**直写 `V_raw`**（绕过插值），所以瞬时跟随，但因为是三角波所以看起来平滑。

**范式用途**：背灯 = 心跳 / 状态。0007 Yukarino 把它做成状态机：

```
(ribbon_L || ribbon_R) || ir_detectflag  → cyanbreath(LED1) + cyanbreath(LED2)   "我看到你了"
否则（真待机）                            → breath(LED1) + mute(LED2)            LED1 心跳、LED2 全灭
```

⚠️ 源码里"摸到缎带"和"IR 看到同伴"是**两个并列分支**（`0007..ino:466-473` 的 `pattern1()`，
`pattern2()` 里另有同样一份 389-396），效果完全相同；
`mute(LED2)` 挂在**待机**分支里，不是"附近有人"。别读成三态。

---

## B. 虹色 rainbow

```cpp
rainbow(id, phase_shift, sub_mode)
```

- `H = rainbow_cnt - phase_shift`（float，**phase 必须自己保持在 0..359**）
- `S = 255`
- `V = _brightnessTable[brightness]` = 10/25/65/175
- 偶发闪烁守卫：`if (random(0,250)==0) { if (led_id != led_id_last) { 强制亮 } }`
  → **任何稀疏闪烁样式都要抄这个守卫**，否则同一颗灯会连帧连闪抽搐。

| 副模式 | 色相 | 闪烁 |
|---|---|---|
| A | 连续 | 1/250 自然偶发 |
| B | `((c-p)>>5)<<5` 量化到 32° 一档 → 数字/像素感 | 1/250 自然偶发 |
| C | 连续 | **完全不闪** |
| D | 连续 | **每次调用都强制闪**，`midi_twinkleTable` = 65/155/255/255 |

A 与 C 的色相计算完全相同，唯一差别是闪不闪。源码注释：
「サブモードAはナチュラルキラキラ、Bはデジタル的、CはAのキラキラ無し、Dは強制キラッ（MIDIとかで使う）」

---

## C. 冰蓝 icy

Cirduino（0002）的主样式。

- 基础亮度**极低**：`icy_brightnessTable` = **3 / 10 / 20 / 30**
- `S` 每帧 **-3** 缓慢"熄火"
- 命中高光后 `V = icy_twinkleTable` = 40/65/165/255
- 命中色：95% 概率 `H = random(140,250)` 水色；**5% 概率** `H = 42` 暖黄 accent（`S` 压到 180）

| 副模式 | 行为 | 观感 |
|---|---|---|
| A | `random(0,200)==0` → 满值爆闪 | 自然闪烁的幽蓝光 |
| B | `random(0,50)==0` → `V` 在 [base, twinkle] **区间随机**；未命中则 `V_raw = V_last`（记住上次并强制压住） | 阶梯感 / 数字感 |

**范式要点**：低亮度基底 + 稀疏高光 + 少量异色点缀 = "冷/静"氛围。
0002 Cirduino **不传相位**（7 颗全同色），这是刻意的均匀柔光，不是遗漏。

---

## D. 秋色 autumn

```cpp
autumn(id, phase_shift)   // 无副模式参数
```

- `tmp = (uint8_t)(general_cnt - phase)`
- ⚠️ **源码的两个分支写反了**（`MoePCB.cpp:278-281`，官方 bug，照抄才叫还原）：

  ```cpp
  uint8_t tmp = general_cnt - phase_shift;
  if (127 < tmp) H = map(tmp, 0,127, 240, 120);   // tmp 128..255
  else           H = map(tmp, 127,255, 120, 240); // tmp 0..127
  ```

  （对照 `sword` 的同款写法是正着的：`if (tmp < 127) map(tmp, 0,127, ...)`。）两段的 `map()` 输入都落在自己的区间**之外**（被外推），合起来才是连续三角波：
  tmp `0..127` → H `1..120` 递增，tmp `128..255` → H `120..0` 递减。
  → **实际取值区间 0~120**（红→橙→黄→绿，这才是"秋色"），周期 256 帧 = 5.12s。
- 若真想要"绿→青→蓝紫"，把两个 `map` 的区间对调即可——但那是**修改**，不是官方观感。
- `S = 255`，`V = _brightnessTable[brightness]`
- 带 1/250 自然闪烁（同 B 的守卫）

**副模式靠外部改步长实现**（0003 的做法）：

| 步长 | 观感 |
|---|---|
| `200 * k` | 大跨度彩色轮播（每颗灯颜色差异明显） |
| `20 * k` | 邻近色柔和渐变 |

---

## E. 剑 sword

```cpp
sword(id, phase_shift, sub_mode, color_mode)
```

- `tmp = (uint8_t)(general_cnt - phase)`
- `color_mode == A` 燃烧色：`H = map(tmp, 0,127, 8, 56)` 往返回（红橙）
- `color_mode == B` 空色：`H = map(tmp, 0,127, 140, 255)` 往返回（青蓝紫）
- `S`：`tmp<150 → map(tmp,0,200,255,200)`，否则 `map(tmp,200,255,200,255)`
- `sub_mode == B` 额外叠一道扫黑：
  `V_raw = V - map(tmp, 0,255, 0, {9,18,60,130})`（按亮度档取不同深度）
  → 一道暗带沿剑身扫过

**范式要点**：颜色模式与扫法模式**解耦**，支持"同一特效换皮 + 换扫法"。
0004 用一个触点做 2×2 组合（4 种形态）。

---

## F. gaming

```cpp
gaming(id, phase_shift)
```

- `H = map((uint8_t)(gaming_cnt - phase), 0, 255, 0, 360)`
- `S = 255`
- `V = gaming_brightnessTable` = **25 / 65 / 175 / 250**（比 rainbow 亮一档）
- 速度：`gaming_cnt` 每帧 +6 → 43 帧一圈 ≈ **0.85s**（比 rainbow 快约 **7 倍**：360/0.85s ≈ 424°/s vs 60°/s）

全例中最亮的连续流光，语义固定为 `PATTERN_MODE == 2`（战斗/专注/工作）。

相位表（照抄要按本板灯数重算，不要搬数字）：

| 出处 | 步长 | 实际分配 |
|---|---|---|
| 0004 case2 | **10°** | 前 6 颗 `0,0,10,20,30,40` + 剑 10 颗 `50 + 10*i`（`50..140`）。源码注释写"位相差20度"但代码是 **10** |
| 0003 / 0005 / 0006 / 0007 case2 | **20°** | 全板铺开到 `220`（0005：14 颗 `0,0,20,40,60,80,100,120,120,140,160,180,200,220`，中间有一处重复的 120；0003 写 `k*20`、0006 写 `i*20`） |
| 0007 `pattern2` 的伞 | `10 * k` | 还套了 `10*100` / `10*60` 这种"倍数技巧"——**它在 `uint8` 域失效**，见坑位清单 bug #2 |

---

## G. 星点 / 流星

### twinklestar(id, sub_mode) —— 真·稀疏星点

- `star_brightnessTable` = **全 0** → 常态完全灭，只有随机命中才亮
- 命中概率 1/200（最暗档）~ 1/100（最亮档）——**越暗越难命中**
- 命中色：95% `H = random(30,60)` 黄；5% `H = random(140,250)` 蓝（`S` 压到 180）
- `sub_mode == A`：未命中时正常衰减
- `sub_mode == B`：未命中时 `V_raw = V_last`（**保持上次亮度**，亮灯不会立刻消失）

用法：给 N 颗灯都调 `twinklestar(A)`，得到随机分布的星点。
0005 用它表示"帽子上的星"，探测到同伴时换成 `moonbreath`（= "我看到你了"）。

### marisa_twinkle(id, position) —— 按时间轴爆闪的点光

- 常态 `V = {2, 3, 3, 4}`（几乎灭）
- 另有 `1/(500~100)` 随机微亮（随亮度档）
- **当 `general_cnt == position` 时强制满亮爆闪**：
  `H = map(position, 0, 29, 0, 360)`，95% 概率；5% 概率改 `H = random(140,250)` 蓝
- 随机微亮时 `H = random(30,60)` 黄

**用法**：把 N 颗灯的 `position` 设成**不均匀递增**的一串 —— 0005 用
`2, 4, 6, 9, 13, 16, 19, 24, 29`，0006 用 `0, 3, 6, 7, 9, 12, 16, 18, 21, 23, 25, 27, 29`，
得到沿链条跑的一串稀疏亮点。
0~29 只跨 **30 帧 = 0.6s**，所以"一次流星扫过 10 颗灯"只要 0.6 秒。

0006 Marisa 在此基础上叠三波：

| 波 | position 偏移 | 时刻 |
|---|---|---|
| 主波 | `0, 3, 6, 7, 9, 12, 16, 18, 21, 23, 25, 27, 29`（13 颗；LED7 那个 3 在探测到同伴时换成 `moonbreath`） | 0 ~ 0.58s |
| 第二波 | 主波 + `60` | +1.2s |
| 第三波 | `0,1,4,5,6,7` + `110` | +2.2s |

并用 `random(0,10)==0` 触发 → "偶发群闪"。

---

## H. Master Spark

唯一"全灯覆盖"的效果族。

### masterspark(id, phase_shift[, hakkero])

20 帧一脉冲（0.4s），按 `(general_cnt - phase) % 20`：

| 分支 | 行为 |
|---|---|
| `== 0` | `S=255, V=255, H=10` 强光满彩 |
| `== 2` | `S=0`（满白）+ `H = random(30,60)` 黄；1/7 概率全彩 `H = random(0,360)` |
| default | `V = 80` 基础亮度 |

自身发光衰减：`if (S < 205) S += 50; if (S < 255) S += 1;` / `if (V_raw > V) V_raw -= 8`

`hakkero = true` → 强制 `V=255, S=255, H=random(0,360)` = "这一颗炸了"。
只有 0006 真传了 `true`（`masterspark(LED7, 1, true)`）；0005 的 `maspa()` 里 LED11 写着
「このLEDだけ超輝度にする」却调了两参重载（= `false`）→ **注释的意图没生效**。

### masterspark_charge() —— 不传 led_id，遍历全部灯

- `if (V_raw < 80) V_raw += 4` → 爬到 80
- `H = random(30, 90)` 橙黄，`S = 220`
- 0→80 需 20 帧（0.4s）；外部 gauge 阈值 30（30 帧 = **0.6s 蓄力**）—— 两个数不是同一件事

### 三段式状态机（0005 `case 0` / 0006 `case 0`+`case 1`；0007 没有）

```cpp
if      (gauge == 0) pattern_normal();      // 常态
else if (gauge < 30) masterspark_charge();  // 蓄力（30 帧 ≈ 0.6s 满）
else                 maspa();               // 释放：全灯 masterspark(led, 0..10, hakkero)
```

各板差异（别以为同构）：

| 板 | 状态机在哪 | gauge 从哪来 |
|---|---|---|
| 0005 | **只有 `case 0`**（`case 1` 直接 `pattern2()`） | **只有 IR**：`command == MASTER_SPARK` → `maspa_gauge = data`；`maspa_detectflag`（150 帧）归零后每帧 -1。本地**不蓄力**（`STONE` 触点被读出来但源码里从未使用） |
| 0006 | `case 0` **和** `case 1` | **星触点**：按住时 `if (gauge < 35) gauge += 1`，`gauge == 30` 时广播 `MASTER_SPARK`，松开每帧 -1 |
| 0007 | **无** | `musou_detectflag` / `musou_gauge` 是死变量（只有衰减，没有赋值）；它的 `masterspark()` 只用来画眼位 |

---

## I. 水平仪 lvmeter

```cpp
lvmeter(id, atach_position, sub_mode)   // atach_position 是 0..255
lvmeter_input(v)                          // v 被 constrain 到 0..300
```

- `H = map(atach_position, 0, 255, 180, -10)` → **位置越靠上越红**（0=青，255=红）
- `S = 255`，`V = _brightnessTable[brightness]`
- `_LevelMeter < atach_position` → `V_raw = 0`（灭）；否则亮
- `sub_mode == B`：`(_LevelPeak/25) == (atach_position/25)` → **峰值灯常亮**（peak-hold）

衰减（在 `update()` 里）：

| 量 | 每帧衰减 |
|---|---|
| 电平 `_LevelMeter` | `-v/10 - 1` |
| 峰值 `_LevelPeak` | `-v/30 - 1` |

**用法**：N 颗灯按固定阈值分配。0004 Tensuino 用递减排列
（`255, 230, 205, 175, 150, 125, 100, 75, 50, 25` = 从背 LED16 到 LED7），
外部喂 MIDI velocity `map(v, 0, 127, 0, 280)`。
**故意喂到 280 > 255** → 整条打满当削顶/过载指示。

---

## J. mute

`H = S = V = 0`。注意 `S` 也会走 -3/帧的缓慢回落路径，直接置 0 即可。

---

## 全局 morph 覆盖层

`update()` 里 4 层 `morph(target, H, Gauge)`，**每个样式都躲不掉**，直接改写最终 H/S/V。
`morph` 自动选色环上**较近的方向**过渡，所以色相跳变不会绕远路。

| 触发 | 附加效果 | 上升 | 下降 |
|---|---|---|---|
| `angry(true)` | `H→-7` 品红；`S ≥ Fury`；`V ≥ Fury - pulsation` | +6/帧（`+5` 再保底 `+1`） | **-13/帧**（`-12` 再保底 `-1`） |
| `cold(true)` | `H→190` 蓝；`S ≥ Cold` | +1/帧 | -1/帧 |
| `heat(true)` | `H→0` 红；`S ≥ Heat` | +1/帧 | -1/帧 |
| `drunk(true)` | `H→-7`；`S ≥ Drunk` | +1/帧 | -1/帧 |

- `pulsation` 在 `Fury > 250` 时 +8 充电（>160 归零）→ 心跳过速 → 明暗脉动。
- 任一 flag 为真时，**背灯单色 LED 点亮**（硬件信号，不走 NeoPixel）。
- 0005/0006/0007 加了 **IR 情绪传染**：收到别人的 `ANGRY` 帧 → 本地也 `angry(true)` 保持 3 秒。

> 结论：「摸胸就整条变红」**不需要改任何样式代码**。新增交互优先找这一层。

---

## 副模式字母对照（陷阱）

**A/B/C/D 在每个样式里含义都不同**，照抄名字会串：

| 样式 | A | B | C | D |
|---|---|---|---|---|
| `rainbow` | 自然偶发闪 | 32° 量化（数字感） | 完全不闪 | 每次强制闪（MIDI 用） |
| `icy` | 自然偶发闪 | 阶梯感 + 区间随机 + 保持上次 | — | — |
| `twinklestar` | 自然偶发闪 | 保持上次亮度 | — | — |
| `lvmeter` | 简单 | 峰值常亮（peak-hold） | — | — |
| `sword` | （`color_mode` 才用 A/B：A 燃烧色、B 空色） | 扫黑 | — | — |
| `marisa_twinkle` | 不用副模式，用 `position` | — | — | — |

唯一有源码注释定义的是 `rainbow`。其他样式照抄字母必错。
