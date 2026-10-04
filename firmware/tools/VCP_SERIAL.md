# 虚拟串口（CDC-ACM + USART1 桥）

> **状态（2026-10-04）：代码已写完并通过编译与描述符结构校验；尚未烧录上机，枚举与字节传输都是未验证项。**
> 见文末「已验证 / 未验证」。别把本文当实测结论引用。

## 1. 它是什么

复合设备的第三个接口：USB CDC-ACM 虚拟串口，把主机字节流和板上一对硬件 UART 引脚对接起来。
系统里会出现真正的串口设备（Linux `/dev/ttyACM0`，Windows `COMx`），任何串口软件都能直接用。

原始需求是「参考 CherryDAP」，但**CherryDAP 并没有真正的虚拟串口**，
这一点必须先说清楚，否则后面所有取舍都会走偏：

| | CherryDAP 的 UART | 本项目的 VCP |
|---|---|---|
| 承载方式 | CMSIS-DAP 命令 0x20~0x23 的 vendor 扩展 | USB CDC-ACM 类，独立接口 |
| 谁能收发 | 只有支持该扩展的 CMSIS-DAP host 工具 | 任何串口软件、任何语言 |
| 系统里能否看到串口 | **不能** | 能 |
| 对 HID v1 的要求 | `DAP/Source/UART.c` 开头 `#ifdef DAP_FW_V1 #error`，v1 下直接编译失败 | 与 HID 无关 |

所以实现参考的是 **WCH 自己 SDK 里的 `SimulateCDC-HID` 例程**（同一个 USBFS 驱动家族，
和本仓库用的是同一份 `ch32v20x.h` / `usb_desc.c` 结构），CherryDAP 只作为功能清单参考。

## 2. 硬件接线（据 cirno 网表）

`Netlist_CirnoMoePCB_DAPLink_2026-09-27.txt`：

```
'$1N175' ; R6.1 U6.2        H1 2 脚 <- R6
PA9      ; R6.2 U2.44      R6      -> PA9（芯片 44 脚）
'$1N176' ; R7.1 U6.4        H1 4 脚 <- R7
PA10     ; R7.2 U2.45      R7      -> PA10（芯片 45 脚）
```

| H1 脚 | 网络 | MCU | 方向 |
|---|---|---|---|
| **2** | R6（100Ω） | **PA9** | **TX**（探针发出） |
| **4** | R7（100Ω） | **PA10** | **RX**（探针接收） |

选这一对的理由：**PA9/PA10 就是 USART1 的默认复用引脚，不需要开 AFIO 重映射**，
网表里 100Ω 串联电阻也已经在位（防接错 / 被外部供电的目标板顶死）。

引脚表依据：CH32V208 数据手册的引脚复用表里，PA9 上的 `USART1_TX`、PA10 上的 `USART1_RX`
**没有重映射后缀**，而 PB6/PB7、PA12 那些变体都带 `_1` / `_2` 后缀 —— 无后缀即默认映射。

网表里其他空着但**没法用**的候选，写在这里免得下次又找一遍：

| 候选 | 为什么不行 |
|---|---|
| USART3 on PB10/PB11 | 也是默认映射，但 cirno 网表里 `PB10 ; U2.29`、`PB11 ; U2.30` 都是**单脚悬空网络**，板上根本够不着 |
| USART2 on PD5/PD6 | 网表同为单脚悬空，没引到排针 |
| UART4 on PC10/PC11 | 引到了 H1.8/H1.10，但这两个脚是 USART3 的重映射对；USART2_TX 的默认脚 PA2 已被 WS2812 数据线占用 |

PA9/PA10 与板上其它功能无冲突：WS2812 用 PA2，触摸用 PA4/PC4/PC5，背光用 PA6，SWD 用 PB13/PB15。

## 3. USB 端点分配

CH32V208 的 USBFS 一共 8 个端点，这是第三次分配，前两次都留了位置：

| 端点 | 方向 | 接口 | 用途 |
|---|---|---|---|
| EP0 | 双向 | 设备 | 控制 |
| EP1 | OUT | 0（HID） | CMSIS-DAP v1 命令 |
| EP2 | IN | 0（HID） | CMSIS-DAP v1 应答 |
| EP3 | OUT | 1（厂商类） | CMSIS-DAP v2 命令 |
| EP4 | IN | 1（厂商类） | CMSIS-DAP v2 应答 |
| **EP5** | **OUT** | **3（CDC 数据）** | **主机 → 桥** |
| **EP6** | **IN** | **3（CDC 数据）** | **桥 → 主机** |
| **EP7** | **IN** | **2（CDC 控制）** | **SERIAL_STATE 通知** |

配置描述符因此是 3 个接口 + 1 个 IAD，`wTotalLength` 从 64（0x40）变成 130（0x82）。
CDC 两个接口被包在一个 IAD 里，**这不是可选装饰**：`cdc_acm` 靠 IAD 的
`bFunctionClass/SubClass` 绑驱动，Windows 的 CDC 枚举也走同一套结构。

**EP5/EP6/EP7 是这块硬件最后三个端点。** 用掉之后这个镜像就没有余量再加接口了。

## 4. 代码

| 文件 | 作用 |
|---|---|
| `dap/usb_cdc_acm.c/.h` | CDC-ACM 类层：端点缓冲、类请求、SERIAL_STATE、两个 512 字节环形缓冲 |
| `dap/uart_bridge.c/.h` | USART1 驱动 + 双向桥，两个 512 字节环形缓冲 |
| `dap/usb_hid_probe_desc.c/.h` | 追加 IAD + CDC 接口描述符 + 字符串 `"MoePCB UART"`（索引 5） |
| `dap/usb_hid_probe_device.c/.h` | EP5/EP6/EP7 缓冲、端点初始化、中断分发、弱符号钩子 |

分层原则和本仓库其他地方一致：

- **中断只碰标量和一次拷贝**（`USB_CDC_OnEp5Out` 往环里写、`USART1_IRQHandler` 往环里写）。
- **所有端点硬件操作都在主循环**（`USB_CDC_Service` 装 EP6/EP7，`UART_Bridge_Service` 搬数据）。
- 每个环形缓冲恰好一个生产者、一个消费者，互不重入，所以**不需要临界区**。

### ⚠️ 故意不碰 AFIO

`UART_Bridge_Init()` 只开 `GPIOA` 和 `USART1`（APB2）的时钟，**不开也不写 AFIO**。

不是忘了，是因为 **SDK 的 `GPIO_PinRemapConfig()` 在这个固件里不安全**：它的 PCFR1 分支里有
`tmpreg |= ~DBGAFR_SWJCFG_MASK;`，会把 SWJ 掩码之外的每一位都置 1，再写回 `AFIO->PCFR1`。
那些位正是本探针 SWD 通路依赖的，而 `docs/ARCHIVE/` 里已经记着上一次 AFIO 改动难以归因的教训。

PA9/PA10 是默认映射，本来就不需要重映射，保持复位状态即可。
（`DAP_config.h` 为了 SWD 引脚会开 AFIO 的**时钟**，但从不写它的寄存器 —— 那没有危险。）

### 两个已踩过的坑，留在代码注释里

1. `USART_DeInit()` 是**整个外设复位**（RCC 复位脉冲，不是写寄存器），会把 `CTLR1` 清零，
   连带清掉 `RXNEIE`。所以改波特率后必须重新使能接收，否则**改一次波特率就永久收不到了**。
   `uart_apply_coding()` 是唯一开接收的地方，初始化路径也因此不会漏。
2. 改线序必须**等到发送环空**（`bridge_tx_idle()`），否则会截断一帧。
   而且要在「能应用的时候才去取」—— `USB_CDC_TakeLineCodingChange()` 取了就清标志，
   先取后等会把这次改动丢掉。

### 编译开关

`REIMU_CDC_VCP`，和 `REIMU_DAP_V2` 同样的约定：**关掉时描述符和中断处理逐字节不变**。
它必须和 `REIMU_DAP_V2` 同时打开（CDC 接口排在 v2 之后），否则 `usb_hid_probe_desc.c`
里的 `#error` 会拦下来。

## 5. 怎么用

```bash
make -C firmware SDK_DIR=../vendor/ch32v20x \
    CROSS_COMPILE=/home/Sighthesia/.platformio/packages/toolchain-riscv32-esp/bin/riscv32-esp-elf- \
    usb-dap-native-runtime-vcp

wchisp flash firmware/build/cirno_usb_dap_native_runtime_vcp.bin   # 先让芯片进 4348:55e0
```

打开后：

```bash
ls -l /dev/ttyACM*       # Linux 内置 cdc_acm，插上就该出现
dmesg | tail             # 确认绑到了 ttyACM0 而不是某个 unknown device
minicom -D /dev/ttyACM0  # 波特率跟目标板一致即可，默认 115200 8N1
```

对端接法：**H1.2（PA9 = TX）→ 目标 RX，H1.4（PA10 = RX）← 目标 TX**，
**共地用 H1.5 或 H1.12**（cirno 的 H1 是 2×6，两个脚都是地）。

> 注意：**别把 PA9/PA10 当 5V 逻辑用。** PA9 是 AF 推挽输出、PA10 是浮空输入，
> 两者都是 3.3V CMOS 电平。目标板若发 5V UART，需外部电平转换；
> 网表里的 100Ω 只限流，不降压。

### Windows

需要给 `1a86:8019` 绑一次 CDC ACM 驱动（Zadig，或厂商 INF）。
**本仓库没有提供 INF**，和 v2 接口需要绑 WinUSB 是同一类问题，见 `AGENTS.md`。

## 6. 校验工具

配置描述符是手工数的字节，而 `wTotalLength` 是主机唯一信任的那个数字 ——
数错了主机只会报一句不指名的 "descriptor error"。所以有：

```bash
# 按主机的走法遍历描述符并检查一致性
python3 firmware/tools/check_cfg_desc.py firmware/build/cirno_usb_dap_native_runtime_vcp.elf

# 校验器本身也要被验证：故意弄坏，看它抓不抓得住
python3 firmware/tools/mutate_cfg_desc.py firmware/build/cirno_usb_dap_native_runtime_vcp.elf
```

`check_cfg_desc.py` 检查：`wTotalLength` 与数组长度一致、`bNumInterfaces` 与实际接口数一致、
每个描述符 `bLength` 合法且遍历恰好落在末尾、端点号不重复且在 EP0..EP7 内、
接口号连续、bulk 端点 `bInterval` 为 0、CDC 的 IAD 覆盖控制+数据两个接口、
union / call management 指向的确实是数据接口、每个字符串的 `bLength` 与字符数对得上。

`mutate_cfg_desc.py` 有 7 个变异用例，全部能被抓住。**它当场就抓出了两个真 bug**：

1. `"MoePCB UART"` 是 **11 个字符**，`bLength` 应为 `0x18`。我原先写 `0x1A`，
   主机读到的会是被截断的名字 —— 这种错在源码里完全看不出来。
2. 校验器自己漏了一类：未知的 CDC 功能描述符 `bDescriptorSubtype` 被**静默忽略**。
   主机同样会忽略整个功能描述符，所以端口能枚举但少了一堆能力 —— 这种错更难查。

## 7. 已验证 / 未验证

### 已验证

| 项 | 判据 |
|---|---|
| 全部 target 编译通过 | `make` 各 target 无 error |
| `make check` 静态检查通过 | 退出码 0 |
| **既有 25 个镜像逐字节未变** | 与 HEAD 临时 worktree 对比，sha256 全等 |
| VCP 镜像描述符结构正确 | `check_cfg_desc.py` PASS |
| 校验器确实能失败 | `mutate_cfg_desc.py` 7/7 变异被抓住 |
| USART1 中断槽位正确 | `.vector[53] == 0x5726 == USART1_IRQHandler`，与 `USART1_IRQn = 53` 一致 |
| `.data` flash 载地址 4 字节对齐 | `Link.ld` 断言 + map 检查 |
| RAM 占用 | VCP 镜像 6880 B / 32 KiB |

体积：`text` 20632 → 24748 字节，`bss` 4524 → 6820 字节。

### 未验证 —— 上机前不要当成结论

- ❌ **USB 枚举没跑过**。描述符正确 ≠ 主机认。Linux `cdc_acm` 能不能绑上是未测项。
- ❌ **字节传输没跑过**。主机 → 桥 → USART1 → 目标板、回程，都没测过。
- ❌ **PA9/PA10 上真有波形没测过**。引脚复用是从数据手册推的，没有示波器抓过。
  本仓库的 SWD 教训正是「以为对的东西要抓一次才算数」。
- ❌ **DAP 还能不能用，没测**。理论上安全（接口 0 仍是 HID，产品字符串 `"CMSIS-DAP"` 未变，
  多出来的 CDC 接口 pyocd/OpenOCD 都会忽略），但**这是推理，不是实测**。
  ⚠️ 尤其要注意 pyocd 默认优先选 v2，而 v2 之上又多了第三个接口 —— 这条路径必须实测。
- ❌ 波特率切换、奇偶校验、停止位、DTR 通知的实际行为。
- ❌ 环形缓冲溢出时的实际丢弃行为（计数器已实现，但没人看过它跳）。

**回退方式**：主运行镜像 `cirno_usb_dap_native_runtime.bin` 一个字节都没变。
如果 VCP 镜像枚举出问题，烧回它即可，调试能力不受影响。

## 8. 上机验证清单

按 `AGENTS.md` 的实验纪律，每一步都要有非自研路径佐证：

1. **先立基线**：插着当前 `cirno_usb_dap_native_runtime.bin`，跑
   `pyocd list` + 一次 `readdp 0x00`，记下 DPIDR。这一步不过就别往下走。
2. 烧 VCP 镜像，`dmesg | tail` 看是否出现 `ttyACM0`。
   - 出现 → 枚举通过，继续。
   - 没出现 → **先看 `lsusb -v` 里本设备的描述符**，确认是描述符问题还是驱动没绑；
     不要直接改固件。
3. 再跑 pyocd / OpenOCD 那两条（`docs/CURRENT_STATE.md` §2），
   **确认 DAP 没有因为第三个接口而退化**。
4. **示波器抓 PA9**：探针烧 VCP 镜像后，什么都不接，让主机从 `/dev/ttyACM0` 发一串字符。
   PA9（H1.2）上应看到该波特率的方波。抓不到 → 问题在 USART1 侧，先别查 USB。
   ⚠️ 10x 探头、别用 PA10 当地（见技能 `sds804xhd-capture`）。
5. 桥接回环：H1.2 接 H1.4，从终端敲字符，应原样回显。
   这一步不依赖任何目标板，能单独证明桥本身是通的。
6. 目标板对测：接真实目标，只测单向。
7. 换了波特率，确认还能收（针对第 4 节那条 `USART_DeInit` 陷阱）。