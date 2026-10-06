# USB VCP DMA UART 重构设计

## 状态

设计已确认，进入实现计划阶段。

## 目标

在不改变当前 USBFS CDC-ACM 枚举、描述符、端点分配和已经验证的 EP6 NAK
重试行为的前提下，按照 CH32V305-DAPLink-HS 的 UART 数据路径重构
CH32V208 的 USART1 桥接：

- H1.2 / PA9 继续作为 USART1_TX。
- H1.4 / PA10 继续作为 USART1_RX。
- USB CDC OUT 数据进入 UART TX 队列。
- UART RX 数据进入 USB CDC IN 队列。
- 正常运行路径彻底不使用 USART1 TXE 中断。
- UART RX 改为 DMA 搬运，主循环回收 DMA 已接收数据。
- 主循环中的 UART 发送必须有界，不能因为等待 TXE 长时间阻塞 DAP 服务。

成功标准是：PA9 与 PA10 短接时，主机可通过 `/dev/ttyACM*` 进行多轮逐字节
回环；PA9 示波器上有正确的 115200 8N1 波形；CDC 与 CMSIS-DAP 两条 USB
路径同时保持可用。

## 参考实现

参考来源是仓库内的 CH32V305-DAPLink-HS 快照，原始项目 README 指向
[`fhcloud/ch32v305_dap`](https://gitee.com/fhcloud/ch32v305_dap/)。相关文件：

- `docs/ref/CH32V305-DAPLink-HS/User/usb2uart.c`
- `docs/ref/CH32V305-DAPLink-HS/User/main.c`
- `docs/ref/CH32V305-DAPLink-HS/CherryDAP/dap_main.c`
- `docs/ref/CH32V305-DAPLink-HS/CherryRB/chry_ringbuffer.c`

参考实现的可移植原则，而不是其具体 USBHS 或 USART3 资源：

1. CDC 类驱动负责 USB 端点收发。
2. USART RX 由 DMA 写入固定缓冲区。
3. 主循环根据 DMA 当前计数器计算新增 RX 字节，并转入 ring buffer。
4. UART RX ring 的连续段由主循环交给 CDC IN。
5. CDC OUT ring 的连续段由主循环发送到 UART，参考实现使用 TXE 轮询；
   当前实现采用有界 TXE 轮询，禁止 TXE 中断。
6. line coding 回调只更新 UART 配置，不从 USB 中断上下文执行阻塞操作。

## 现状与问题边界

当前 USB 层已经完成并实测：

- CDC-ACM 枚举成功，If2/If3 绑定 `cdc_acm`。
- 当前 USBFS 端点为 EP5 OUT、EP6 IN、EP7 notification。
- EP6 在主机未打开串口时的 NAK 重试/完成后移动 tail 修复已验证。
- USB CDC 自发推送路径已能持续工作。

当前 UART 层的问题集中在 TXE 中断：

- `USART1_IRQHandler` 负责 RXNE、错误和 TXE 三条路径。
- 启用 TXEIE 后，探针会出现主循环停摆或 TXE 只服务一次的现象。
- host-trigger 诊断已确认至少有一次 ISR 进入并向 `DATAR` 写入一个字节，
  但不再继续依赖 TXE ISR 做正常发送。

因此本次重构不再继续修补 TXE ISR，而是移除正常桥接路径对它的依赖。

## 目标架构

### 数据流

```text
USB EP5 OUT ISR
        |
        v
CDC RX ring  --主循环-->  UART TX ring  --主循环有界轮询 TXE--> USART1 DATAR

USART1 DATAR --DMA--> UART DMA RX buffer --主循环回收--> UART RX ring
        |
        +-----------------------------主循环--> CDC TX ring --> USB EP6 IN
```

### DMA RX

使用 USART1_RX DMA 的固定缓冲区，优先采用 circular mode：

- DMA 写指针由 `buffer_size - DMA_GetCurrDataCounter(channel)` 推导。
- 软件维护 `dma_rx_read`，每次主循环只回收从旧读指针到当前写指针的新增字节。
- 回绕分两段处理，不在 DMA 中断里复制到 CDC。
- DMA 缓冲区大小为 512 字节，与当前 bridge ring 保持同量级。
- DMA 只负责 USART1_RX；不启用 DMA 中断，避免新增一个与 USB/DAP 竞争的
  中断上下文。主循环轮询计数器即可处理正常串流。
- 若 DMA 缓冲区追上软件读指针，记录 RX overrun，并采用“保留最新窗口”或
  “保留最早数据”的既定策略；实现前在测试文档中固定判决。初版默认保留
  已经进入软件 ring 的旧数据，丢弃新到数据并计数。

### UART TX

正常路径不设置 `USART_IT_TXE`，也不依赖 `USART1_IRQHandler` 发送：

- 主循环从 UART TX ring 取一段连续数据。
- 每次最多发送一个有界 chunk，默认不超过 64 字节。
- 每发送一个字节前读取 `USART_STATR_TXE`。
- 如果 TXE 未置位，立即停止本轮并把剩余数据留在 ring 中；不在一次
  `UART_Bridge_Service()` 调用里无限等待。
- 如果本轮发送达到 chunk 上限，下一轮继续。
- 发送完成只依赖 TXE；不需要 TC 中断。

这样保留了参考实现“主循环处理 UART TX”的核心，同时避免参考代码中
逐字节无限等待对本探针 DAP 主循环造成不可控阻塞。

### USART 中断

正常 VCP 镜像中：

- 不调用 `NVIC_EnableIRQ(USART1_IRQn)`。
- 不调用 `USART_ITConfig(USART1, USART_IT_TXE, ENABLE)`。
- 不开启 `USART_IT_RXNE`。
- `USART1_IRQHandler` 不再属于 UART bridge 的运行依赖；可以保留弱符号默认
  向量，但不能包含会影响正常 VCP 行为的 bridge 状态机。

诊断镜像可以单独保留旧 ISR 代码用于历史对照，但诊断代码不得进入主 VCP
target，也不得改变基线镜像。

### Line coding

`CDC_LINE_CODING` 仍由当前 USB CDC 类层解析。主循环在安全边界应用新配置：

1. 暂停 UART TX ring 的本轮发送。
2. 停止 DMA RX，回收当前 DMA 已收到的字节。
3. `USART_DeInit()` + `USART_Init()` 重新设置波特率、停止位、奇偶校验。
4. 重新配置 PA9/PA10 的 USART 复用状态。
5. 重新装载 DMA RX buffer 和软件读指针。
6. 启动 DMA RX。

`dwDTERate == 0`、不支持的数据位或奇偶校验值必须拒绝，不得把 USART 留在
半初始化状态。配置变更的实际应用仍在主循环，不在 USB 控制请求中完成。

## DMA 映射核对结果

参考实现明确使用 USART3 + DMA1 Channel3，但这不能推导 CH32V208 USART1
的映射。已用同 revision 的 WCH SDK 示例完成第一轮核对：

- 来源：[openwch/ch32v20x](https://github.com/openwch/ch32v20x)，本地快照
  `vendor/ch32v20x/EVT/EXAM/USART/USART_Idle_Recv/User/main.c`。
- 该示例明确写出 `USART1_TX -> PA9`、`USART1_RX -> PA10`。
- 该示例定义 `USART_RX_CH` 为 `DMA1_Channel5`。
- DMA 外设地址为 `&USART1->DATAR`，方向为 peripheral-to-memory，随后调用
  `USART_DMACmd(USART1, USART_DMAReq_Rx, ENABLE)`。
- 当前仓库固件源码没有其他 `DMA_Init`、`DMA_Cmd` 或 USART DMA 使用者；USBFS
  使用的是 USB 外设自己的 endpoint DMA，不占用 DMA1 Channel5。

因此当前实现选择 **DMA1 Channel5**，但仍保留硬件自检作为实现完成条件：

1. 构建独立 DMA RX 自检 target，确认 PA9/PA10 短接时 DMA5 的计数器变化。
2. 确认 circular/normal buffer 重装流程不会丢掉首个字节。
3. 只有自检通过后，主 VCP target 才切换到 DMA bridge。

参考示例使用 normal mode + TC/IDLE 辅助处理；本设计采用 circular mode + 主循环
轮询计数器，以避免新增 DMA 中断上下文并保持 USB/DAP 主循环的所有权边界。

## 文件边界

计划修改：

- `firmware/dap/uart_bridge.c`
  - 删除正常路径 TXE/RXNE ISR 依赖。
  - 增加 DMA RX 初始化、回收、ring 搬运和有界 TX polling。
- `firmware/dap/uart_bridge.h`
  - 暴露必要的初始化/服务接口和测试统计，不暴露 DMA 寄存器细节。
- `firmware/Makefile`
  - 增加 DMA 自检 target；主 VCP target 使用新 bridge。
- `firmware/tools/`
  - 增加 DMA RX 自检判读工具和回环测试判据。
- `firmware/tools/VCP_SERIAL.md`
  - 更新从 TXE ISR 诊断迁移到 DMA RX / polling TX 的验证边界。

不修改：

- `firmware/dap/usb_cdc_acm.c/.h` 的已验证 CDC ring 和 EP6/EP7 状态机，除非
  新 bridge 暴露出明确的 CDC 接口问题。
- 基线 `cirno_usb_dap_native_runtime.bin` 的构建输入和字节内容。
- USB 描述符和 EP5/EP6/EP7 分配。

## 验证计划

### 静态验证

- DMA 映射来源、通道冲突和寄存器配置有明确引用。
- 主 VCP ELF 中不再出现 `USART_ITConfig(...TXE...)` 或
  `NVIC_EnableIRQ(USART1_IRQn)` 的正常路径调用。
- `check_cfg_desc.py` PASS。
- `test_vcp_diag_read.py`、现有 CDC 判读测试 PASS。
- 基线镜像 sha256 不变。

### 硬件验证

1. DMA 自检 target：确认 USART1_RX DMA 写指针随输入变化。
2. 主 VCP 镜像枚举：If2/If3 仍绑定 `cdc_acm`。
3. PA9/PA10 短接回环：至少 10 轮逐字节一致。
4. 示波器 C1（PA9）DC 耦合确认 115200 8N1 波形。
5. 不接 target 时确认 CDC 回环不影响 DAP USB 接口。
6. target 接入后 OpenOCD 使用 `adapter speed 1` 完成 DPIDR、DBGMCU_IDC
   和 examination。
7. SET_LINE_CODING 修改波特率后重复回环。
8. 高速连续 OUT 数据下确认 DMA RX overrun 计数与丢弃策略符合文档。

## 暂不纳入

- USART TX DMA。参考实现的 TX 是主循环轮询；先解决 TXE ISR 引入的异常，
  不同时引入 TX DMA request 映射和完成中断。
- USB CDC 描述符重写。
- 重新启用或修复旧 TXE 诊断镜像作为主实现。
