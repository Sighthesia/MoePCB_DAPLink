# 移植到本板（CH32V208 / cirno）

## 目录

- [本板事实](#本板事实)
- [已复刻的范式要素](#已复刻的范式要素)
- [缺口清单（按建议优先级）](#缺口清单按建议优先级)
- [移植坑位清单](#移植坑位清单)
- [官方示例本身的三个 bug（不要照抄）](#官方示例本身的三个-bug不要照抄)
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
| 触摸输入 | `PC2`(饰品) `PC3`(裙) `PC4`(胸) `PC5`(头) — **当前未初始化、未读取、未响应** | AGENTS.md |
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
| 低亮度基底 + 稀疏高光（`icy` 语义） | ✅ `CIRNO_ICY_*` + `AdvanceIcyMode()` / `RenderIcyMode()` |
| 偶发闪烁 + `led_id_last` 守卫 | ✅ `icy_last_led`（`led_animation.c:474`） |
| 5% 异色 accent 点缀 | ✅ `CIRNO_ICY_ACCENT_ODDS` / `CIRNO_ICY_ACCENT_HUE_DEG` |
| S 缓慢回落（"熄火"） | ✅ `flash[]` 每帧递减（`led_animation.c:462`） |
| 沿链跑的一道亮带（`masterspark` 语义） | ✅ `RenderRipple()` / `StartRipple()` / `StartSweep()`（`-DCIRNO_STANDBY_RIPPLE`） |
| 启动时全灯扫一遍 | ✅ `RenderBootWipe()`（官方无此设计，为本板新增） |
| 概率事件间隔抖动 | ✅ `CIRNO_EVENT_MIN_FRAMES..MAX_FRAMES` |

⚠️ **`CIRNO_STANDBY_RIPPLE` 是编译期开关，不是运行时模式。**
要加真正的"三模式循环"（对应 `PATTERN_MODE`），见缺口 #1。

---

## 缺口清单（按建议优先级）

### 1. 相位扇（`orchestration.md` 相位扇节）— 最高价值

本板 6 颗灯 → `60°×i` 正好一圈，**这正是 0001 Fraduino / 0002 Cirduino 的原始设定**。

需要做：
- 引入一个 `rainbow_cnt` 式色环计数器（每帧 +1.2 → 100Hz 下 +1.2 得到 5.0s 一圈）
- 加一条全彩 `gaming` 模式（`V` 用 `gaming_brightnessTable[1] = 65`，比 icy 亮得多）
- **顺带把 `CIRNO_STANDBY_RIPPLE` 的编译期开关改成运行时 `PATTERN_MODE`**
  （对应官方 `PATTERN_MODE` 0/1/2 循环；将来接 `PC3` 触摸上升沿即可切模式）

### 2. 全局 morph 覆盖层 — 最高性价比

`angry/cold/heat/drunk` 的 HSV 混合，是"触摸改变整条颜色"最省代码的做法：
**不用改任何样式代码**。本板尚无触摸输入，可先用 DAP 活动状态做钩子
（例如"SWD 正在忙" → 琥珀色脉动）。

实现要点：`update()` 里对每颗灯算
`H = morph(target_hue, H, gauge)`，沿色环取**较短方向**；
`V = max(V, gauge) - pulsation`。用整数运算即可（QingKe V4 无 FPU）。

### 3. Master Spark 三段式 — 对调试器有真实功能意义

0.6s（100Hz 下 60 帧）蓄力 → 20 帧（100Hz 下 40 帧）脉冲 → `hakkero` 单灯超亮。

**适合做 "正在写 flash / 正在枚举 USB / DAP 命令超时" 的状态提示** ——
这是 `led_animation.c` 目前完全没有的能力，而且对调试器本身有实际信息量。

### 4. 电平表 `lvmeter`

可映射到 DAP 传输吞吐或 USB 枚举进度，替代目前固定相位的 ripple。
要点：位置越高越红（`H = map(pos, 0, 255, 180, -10)`），峰值灯用 `_LevelPeak/25` 分桶常亮。
故意喂超量程（>255）当削顶指示。

### 5. 亮度四档

本板亮度是编译期常量（`CIRNO_BASE_VALUE` 等），缺"可触摸切换"维度。
`PC5`（头）在官方语义里就是"亮度档"——接上后 `brightness_add()` 即可。

### 6. 稀疏星点 `twinklestar`

真·稀疏点光（常态全灭）。适合做"待机时几乎不亮，偶尔一颗闪一下"的低功耗观感。
与现有 icy 的区别：icy 是"每颗灯都微弱发光 + 一颗爆发"，twinklestar 是"全灭 + 一颗亮"。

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
7. **flash 衰减值**：`CIRNO_DECAY_STEPS = 3`（官方每帧递减，本板每 3 帧递减一次），
   这样在本板的 100Hz 下和官方 50Hz 观感一致。搬新效果时沿用这个换算。

### 结构

8. **`RenderFrame()` 只能调一次 `WS2812_Show()`** —— 所有样式往 `SetPixel()` 写，最后统一 show。
9. **`AdvanceFrame()` 与 `RenderFrame()` 必须成对**，别把状态推进塞进 render 里。

---

## 官方示例本身的三个 bug（不要照抄）

| # | 位置 | 现象 | 原因 |
|---|---|---|---|
| 1 | 0003 Hina `case 1` 子模式 1 的 `rainbow(LED_k, 300*k, A)` | k≥2 时颜色乱跳 | `rainbow` 是唯一不做 `uint8_t` 截断的样式（float 相减），而 `update()` 的绕回**只补一圈**（`if(<0) +=360`），`300*2=600` → 负色相 → `map()` 出负数 → 截成 `uint16_t` 变成垃圾色。**该子模式是坏的。** |
| 2 | 0007 Yukarino `gaming(LED6, 10*100)` 之类 | 想要的"加速"完全没生效 | `gaming` 的 `cnt_tmp` 是 `uint8_t`：`1000 mod 256 = 232`、`600 → 88`、`800 → 32`。想要 100 实际拿到 232。**倍数技巧在 uint8 域不成立。** |
| 3 | 副模式字母 A/B/C/D | 照抄名字会串 | 每个样式对 A/B/C/D 的定义都不同（对照表见 `style-catalog.md` 末节）。唯一有源码注释定义的是 `rainbow`。 |

外加一条移植注意点：库的 `icy` / `twinklestar` / `marisa_twinkle` 把
`const uint8_t ...Table[4]` 声明在**函数体内** → 每次调用都重新初始化。
本板应保持 `static const` 或文件级（现有 `CIRNO_ICY_*` 宏已是正确做法）。

---

## 代码落点对照

| 范式概念 | 本板对应物 |
|---|---|
| `general_cnt` / `rainbow_cnt` / `gaming_cnt` | **缺** → 需新增计数器（相位扇的前提） |
| `V[i]` / `V_raw[i]` 两层值 | `flash[WS2812_LED_COUNT]`（单个 amount，`RenderIcyMode` 自己做混合） |
| `brightness` 0~3 | **缺** → 编译期常量 |
| `angry/cold/heat` morph | **缺** |
| `random_state` | `NextRandom()`（16-bit LFSR，最大周期抽头） |
| `led_id_last` 守卫 | `icy_last_led` |
| `pattern1()` / `pattern2()` | **缺** → 目前只有 `RenderIcyMode` / `RenderRipple`（后者编译期） |
| `update()` | `RenderFrame()` + `WS2812_Show()` |
| `MoePCB_Task()` | `LED_Animation_Service()`（协作式主循环调用） |
| `begin()` | `LED_Animation_Init()`（调用方需先 `WS2812_Init()`） |
| `acknowledge()` | **缺** |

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
- [ ] `rainbow` 的相位步长 × 6 落在 240~360？（其他样式的相位走 `uint8_t`，mod 256 安全）
- [ ] 相位没有用"×10 / ×100"这种倍数技巧？
- [ ] 稀疏闪烁都加了"不与上一颗同灯"守卫？
- [ ] 新增的帧数常量按 100Hz 换算过（官方值 ×2）？
- [ ] 亮度表是整数 4 档，没有浮点？
- [ ] `WS2812_Show()` 每帧只调一次？
- [ ] 没有在 `ws2812.c` 的发送函数里加新的 CSR 访问？
- [ ] SysTick 的 `STRE` 还在（第 75 行附近）？
- [ ] 改动没有破坏 `-DCIRNO_STANDBY_RIPPLE` 和 `-DCIRNO_LED_DIAG` 两个编译期模式的构建？
      （`make check` 只验默认配置，务必手动各编一次）
