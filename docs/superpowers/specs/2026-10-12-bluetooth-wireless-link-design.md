# CH32V208 BLE UART 与 MoEPCB 无线链路设计

## 状态

设计已确认，等待书面规格审阅；实现尚未开始。

## 1. 目标与范围

为 `CH32V208WBU6` 现有 MoEPCB DAPLink 固件增加片上 BLE 5.3 支持，同时提供：

1. 面向手机/电脑 BLE 工具的 BLE UART 服务；
2. 两块 MoEPCB 之间的点对点 BLE 数据链路；
3. 两种使用场景共用的 MoEPCB 帧协议；
4. 与现有 CMSIS-DAP/SWD、USB CDC VCP、触摸和 WS2812 灯效共存的构建目标。

本次不把 BLE 当作外接 UART/AT 模块处理。CH32V208 的 BLE 控制器使用 WCH
提供的 BLE 协议栈，应用层通过 GAP/GATT/TMOS 接口工作。

## 2. 参考资料与外部依赖

芯片能力依据 WCH 的 CH32V208 产品页和数据手册：

- [WCH CH32V208 产品页](https://www.wch-ic.com/products/CH32V208.html)
- [WCH CH32V208 数据手册下载页](https://www.wch-ic.com/downloads/CH32V208DS0_PDF.html)

WCH BLE 库集成形态参考公开的 CH32V208 项目。该项目使用预编译 BLE 库，
但不直接复制其应用代码：

- [openwch/E_Card](https://github.com/openwch/E_Card)

实现前必须取得并固定以下库包内容：

- CH32V208 对应的 WCH BLE 静态库，例如 `LibWCHBLE.a` 或同版本命名文件；
- 与静态库匹配的 BLE 头文件、GAP/GATT/TMOS 定义和初始化示例；
- 库的内存布局、Flash/SRAM 保留区、时钟要求和授权/分发说明；
- Peripheral、Central 或双角色是否由同一库配置支持。

当前仓库固定的 `vendor/ch32v20x` revision
`baef0054588f4826548429ff4e7a9257d752ef2f` 不包含该 BLE 库，因此在库包
导入前只能编译协议和适配接口的宿主测试，不能宣称固件 BLE 可运行。

Task 1 依赖边界（已实现，未固定包）：`firmware/tools/check_ble_sdk.py`
加 `make check-ble-sdk`（`BLE_SDK_DIR ?= ../vendor/wchble`）是唯一的包
完整性门。普通目标不读 `BLE_SDK_DIR`。包事实记录在
`firmware/tools/BLE_SDK_LAYOUT.md`，当前状态为 BLOCKED——包未提供，
所有版本/许可证/内存字段均为 TBD，不得猜测。

## 3. 总体架构

```text
                 +-----------------------------+
                 | BLE stack / TMOS scheduler  |
                 | WCH library adapter         |
                 +--------------+--------------+
                                |
                 +--------------v--------------+
                 | BLE UART GATT transport     |
                 | Peripheral: advertise/NUS   |
                 | Central: scan/connect/NUS   |
                 +--------------+--------------+
                                |
                 +--------------v--------------+
                 | MoEPCB wireless link        |
                 | framing / CRC / sequence     |
                 | queues / duplicate policy    |
                 +--------------+--------------+
                                |
          +---------------------+---------------------+
          |                                           |
   board control / LED                         host bridge API
   optional DAP command                        test and telemetry
```

### 3.1 BLE 栈适配层

新增 `ble_wch_adapter.c/.h`，只负责将项目生命周期映射到 WCH BLE 库：

- 初始化 BLE 配置、随机地址或芯片唯一 ID 派生地址；
- 设置 BLE 时钟、射频参数、发送功率和连接数；
- 注册 WCH 的系统事件、GAP 事件和 GATT 事件回调；
- 向主循环提供非阻塞 `BLE_WCH_Service()`；
- 将连接、断开、MTU 更新、写入和通知完成转换为项目内部事件；
- 记录初始化失败、协议栈错误、连接句柄和最近一次断开原因。

回调中不得执行阻塞 ADC、WS2812 长帧发送、USB 传输或复杂帧解析。回调只
复制短数据到队列并投递事件，由主循环完成后续处理。

### 3.2 BLE UART GATT 传输层

使用 NUS 兼容的 128-bit UUID，保证手机/电脑可用通用 BLE 工具验证：

- Service UUID: `6E400001-B5A3-F393-E0A9-E50E24DCCA9E`
- RX characteristic: `6E400002-B5A3-F393-E0A9-E50E24DCCA9E`
  - 属性：Write / Write Without Response；
  - 方向：主机或 Central 写入设备。
- TX characteristic: `6E400003-B5A3-F393-E0A9-E50E24DCCA9E`
  - 属性：Notify；
  - 方向：设备向主机或 Central 通知。

设备名称固定为 `MoEPCB-XXXX`，其中 `XXXX` 来自芯片唯一 ID 的稳定短后缀，
不能硬编码成两块板相同的名称。广播包应包含 service UUID，扫描端不得只依赖
名称匹配。

BLE ATT payload 的有效长度由协商后的 MTU 决定。传输层不得假定固定 20 字节，
但首版帧分片上限按可用 ATT payload 计算，并限制单次队列处理量，避免长帧占满
主循环。

### 3.3 角色和连接拓扑

采用独立构建角色，避免一开始把双角色所有状态同时压入 32 KB RAM：

- `ble-peripheral`：提供 BLE UART，手机/电脑或另一块板作为 Central 连接；
- `ble-central`：扫描 `MoEPCB-` 设备、按 service UUID 过滤、连接并发现 NUS；
- `ble`：在确认 WCH 库支持双角色且内存余量足够后，提供组合角色实验镜像。

两板直接通信的验收默认采用一块 Peripheral 与一块 Central。Central 只连接
一个匹配的 MoEPCB peer，首版不做多点组网、Mesh 或自动选主。

## 4. MoEPCB 帧协议

BLE UART 只承载字节流，帧协议负责边界、校验和重复处理。首版使用小端格式：

```text
SOF(2) | VERSION(1) | TYPE(1) | FLAGS(1) | SEQ(1) |
LEN(2) | PAYLOAD(LEN) | CRC16(2)
```

字段定义：

- `SOF`：固定 `0x4D 0x50`，用于从任意字节流重新同步；
- `VERSION`：首版为 `0x01`；不支持的版本丢弃并重新找 `SOF`；
- `TYPE`：命令、应答、事件、心跳、能力查询等；
- `FLAGS`：应答请求、错误应答、分片保留位；`0x80` 为连接代数重置标记，
  其余未定义位必须清零；
- `SEQ`：发送端单调递增的 8-bit 序列号；
- `LEN`：payload 长度，首版最大值为 `192` 字节；
- `CRC16`：覆盖 `VERSION` 到 `PAYLOAD` 的全部字节，采用 CRC-16/CCITT-FALSE，
  初值 `0xFFFF`，多项式 `0x1021`，不反射；
- 单帧最大字节数：`2 + 1 + 1 + 1 + 1 + 2 + 192 + 2 = 202`。

接收解析器必须支持任意分片输入，并满足：

1. 等待 `SOF`，错误字节不影响后续同步；
2. 先校验版本和长度，再分配/写入 payload；
3. 长度超过最大值时立即丢弃当前候选帧并回到同步状态；
4. CRC 错误计数并重新寻找下一个 `SOF`；
5. 帧完整后才提交到上层，不把半帧暴露给控制逻辑。

### 4.1 序列号与重复策略

- 请求端每次新请求递增 `SEQ`，重传保持同一 `SEQ`；
- 接收端按 peer 和消息方向保存最近处理窗口；
- 重复的幂等请求可直接重新发送缓存应答；
- 重复的非幂等命令不得再次执行，并返回重复状态；
- 断线重连后序列窗口重置，但连接代数递增，避免旧队列误认成新连接数据。

连接代数标记契约：连接建立后的首个发送帧设置 `FLAGS & 0x80`。接收端看到
该标记且其 `SEQ` 不是当前窗口的最近序列时，先清空当前序列窗口、连接代数加一，
再把该帧按 `NEW` 接受；同一带标记首帧的重传仍按 `DUPLICATE` 处理，不再次增加
连接代数。若连接生命周期事件已经显式完成了重置，
实现可以直接调用等价的 sequence reset API，并发送不带该标记的首帧。序列号
采用 8-bit 半范围规则：差值 `1..127` 为新帧，`0` 为重复，`128..255` 为过期，
其中精确半范围 `0x80` 明确判为过期。

首版不做可靠传输的无限重试。每个需要应答的请求最多重试固定次数，超时后
报告链路错误并交给上层决定是否继续。

## 5. 固件服务调度

现有 `usb_dap_native_runtime_main.c` 的合作式主循环保持结构，新增 BLE 服务
位于非中断上下文：

```c
for (;;) {
    BLE_WCH_Service();
    MOEPCB_Link_Service();
    Touch_Input_Service();
    LED_Animation_Service();
    DAP_Vendor_Fill_Service();
    UART_Bridge_Service();       /* 仅 VCP 构建启用 */
    DAP_Native_Runtime_Service();
}
```

实际插入位置以当前主循环完整代码为准，但必须满足：

- BLE 服务每轮有明确的事件/字节处理上限；
- BLE 不得无限等待连接、通知完成或队列空间；
- 连接断开时清理未发送通知和未完成请求；
- USB VCP 继续使用 USART1 / PA9 / PA10，BLE 不占用 USART1；
- CMSIS-DAP 请求处理和 WS2812 时序不进入 BLE 回调。

## 6. 构建与链接隔离

普通目标保持无 BLE：

- `usb-dap-native-runtime`：现有主运行镜像，字节行为不因 BLE 依赖改变；
- `usb-dap-native-runtime-vcp`：现有 CDC VCP 镜像，USART1 所有权不变。

新增 BLE 目标只在明确目标中加入 BLE 库和源码，例如：

- `usb-dap-native-runtime-ble-peripheral`；
- `usb-dap-native-runtime-ble-central`；
- `ble-link-selftest`，用于不带 USB DAP 的 BLE 验证。

Makefile 使用 `BLE_SDK_DIR` 或等价变量指向外部 WCH BLE 包，并在构建前检查：

- 库文件存在且不是空文件；
- 头文件和库版本标识匹配；
- CH32V208/D8W 架构和 ABI 与当前工具链匹配；
- BLE 目标才链接 BLE 静态库，普通目标不链接。

`Link.ld` 的 Flash/SRAM 区域不能凭猜测修改。库包明确要求保留区后，才增加
命名的 MEMORY 区域或 section，并添加 Flash/RAM 溢出断言。若 BLE 栈要求固定
绝对地址，则必须同时调整启动文件和镜像烧录范围，不能只改链接脚本。

## 7. 错误处理与安全边界

- BLE 初始化失败：保持 USB DAP 和 LED 可用，BLE 状态报告为 `OFFLINE`，不自旋等待；
- BLE 库事件异常：记录错误码，按库要求执行栈复位或全 BLE 重启；
- 广播超时：Peripheral 可重新开始广播，但要有退避，不能每轮重启；
- 连接断开：清除连接句柄、通知队列和未完成请求，回到广播/扫描状态；
- RX 队列满：丢弃新帧并递增计数，不阻塞 BLE 回调；
- 帧长度、版本、CRC 失败：仅丢弃该候选帧，不改变 USB/DAP 状态；
- BLE 数据不直接执行任意内存操作，控制命令必须经过类型和 payload 长度检查；
- 默认不开放 BLE 写入固件、调试权限或 SWD 控制命令，除非另有明确授权协议。

## 8. 验证计划

### 8.1 无硬件/库依赖测试

- CRC16 已知向量测试；
- 帧编码、任意分片解析、SOF 重同步；
- 超长帧、坏版本、坏 CRC、截断帧拒绝；
- 序列号重复、重传和连接代数处理；
- 队列满时不阻塞且统计项递增。

### 8.2 构建验证

- 无 BLE 的现有 `check` 和主运行目标继续通过；
- BLE 目标只在提供匹配 WCH 库后构建；
- `check_cfg_desc.py` 继续通过；
- BLE 目标 map 文件确认 Flash/SRAM 余量和栈边界；
- BLE 目标不包含 USART1 BLE 复用或 VCP 冲突定义。

### 8.3 硬件验证

1. 单板 Peripheral 广播可被 nRF Connect 或同类工具发现；
2. 手机/电脑连接 NUS 后，RX 写入和 TX Notify 双向收发成功；
3. 两块板以 Peripheral/Central 角色连接；
4. 发送请求并收到应答，连续测试至少 1000 个带序列号帧；
5. 注入坏 CRC、截断帧和超长帧，确认板不死机且统计正确；
6. 对端断电/重启后，连接恢复且旧队列不会重复执行；
7. BLE 活跃时同时验证 CMSIS-DAP、USB VCP 和 WS2812 动画；
8. 记录连接间隔、ATT MTU、有效 payload、丢包/重传、RSSI 和功耗观察结果。

## 9. 明确不纳入首版

- BLE Mesh、广播组网和多 Central/多 Peripheral；
- 手机端专用应用；首版使用通用 BLE 调试工具；
- 通过 BLE 远程烧录固件或修改 SWD 权限；
- 通过 BLE 替代 USB CMSIS-DAP；
- 修改已验证的 USB CDC 描述符和 USART1 DMA 桥实现。
