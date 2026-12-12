# BLE 启动遥测（USB 读取）

BLE Peripheral 起不来时，不需要示波器/逻辑分析仪。**带 BLE 的运行镜像**（`usb-dap-native-runtime-vcp`）
在 CMSIS-DAP 厂商命令里回一条「启动阶段码」，主机用 hidraw 直接读。

## 为什么不用 PC0..PC3

诊断镜像 `ble-peripheral-pa-test` 曾把阶段码打到 PC0..PC3（`-DMOEPCB_BLE_DIAG_GPIO`），
那是**没有 USB 的时候**唯一能读的通道。正常镜像有 USB，同一条信息走 DAP 厂商命令即可：

- 不占用引脚，不改变台面接线，也不需要探针；
- 能读到 GPIO 表达不了的东西：失败点的**原始返回码**、`MoEPCB_BleWchState()`、记录次数；
- 与 `SWDIO_DIAG_*`/`TOUCH_DIAG_SNAPSHOT` 同一套机制（`firmware/cmsis_dap/DAP_vendor.c`）。

PC0..PC3 只保留在 USB-free 的 `ble-peripheral-pa-test` 镜像里（低 4 位镜像 stage，够不到 0x10 以上的码）。

## 命令

```text
请求  [0x80, 0x12]        ID_DAP_Vendor0 的子命令 BLE_DIAG_STAGE
应答  [0x80, <12 字节负载>]
```

负载布局（`ble_diag_snapshot()`，`DAP_vendor.c`）：

| 偏移 | 含义 |
|---|---|
| 0 | `0x5A` magic（主机靠它定位负载，传输层多插字节也不会错位） |
| 1 | `stage` 最后进入的启动阶段 |
| 2 | `flags` bit0 = 本镜像链了 BLE runtime |
| 3 | `state` `MoEPCB_BleWchState()`：0 OFFLINE … 6 ERROR |
| 4..7 | `detail` int32 LE，该阶段被拒绝的原始返回码（成功为 0） |
| 8..11 | `updates` uint32 LE，记录过多少次阶段码 |

## 用法

```bash
python3 firmware/tools/ble_diag_read.py                    # 读一次
python3 firmware/tools/ble_diag_read.py --loop 20 --interval 1   # 轮询，看是否卡住/重试
python3 firmware/tools/ble_diag_read.py --raw               # 附带原始 64 字节
```

脚本走 interface 0 的 hidraw（`1a86:8019`），写 65 字节 `[0x00, 64 字节包]`，与
`swd_trigger.py` / `daplink_watch.py` 同一约定。首次访问无权限时先跑
`sudo firmware/tools/enable_dap_access.sh`。

不想用脚本也可以手工问：

```bash
python3 -c "
import os,select
fd=os.open('$(ls /dev/hidraw* | head -1)', os.O_RDWR)
os.write(fd, b'\x00' + bytes([0x80,0x12]).ljust(64, b'\x00'))
print(os.read(fd, 64).hex())
os.close(fd)"
```

## 链路/传输计数器（0x15）

    python3 firmware/tools/ble_diag_read.py --link

请求 `[0x80, 0x15]`；应答 `[0x80, 0x5B, 15 × u32 LE]`（61 字节，两个包型都装得下）。
用于判定「帧没到链路」还是「响应没发出去」：

| 索引 | 字段 | 含义 |
|---|---|---|
| 0 | rx_frames | 完整帧进入 dispatch 的次数 |
| 1 | rx_dropped | 链路 RX 队列满丢帧 |
| 2 | tx_frames | 完整帧交给 transport 的次数 |
| 3 | tx_dropped | 链路 TX 队列满丢帧 |
| 4 | tx_retries | stop-and-wait 重传次数 |
| 5 | tx_timeouts | 重传耗尽 |
| 6 | responses | 匹配到 pending 的应答 |
| 7 | duplicates | 重复/过期帧 |
| 8 | unknown_types | 未知类型（已回 ERROR） |
| 9..11 | parser_* | 长度/版本/CRC 错误 |
| 12 | transport_rx_dropped | transport RX 队列满 |
| 13 | transport_tx_dropped | transport TX 队列满 |
| 14 | transport_tx_errors | notify 状态错误 |

判读：`rx_frames` 增加但主机没收到完整应答，先看 13/14；`rx_frames` 不动再看 1/9..11。
2026-10-18 的 70 B PONG 只到 3/4 分片，就是靠「`tx_frames` 增加、12..14 全 0」
把范围收窄到 transport 队头分片被栈 busy 拒绝。

## 对端扫描遥测（0x16，Central 角色）

    python3 firmware/tools/ble_diag_read.py --observe

请求 `[0x80, 0x16]`；应答 `[0x80, 0x5C, 15 × u32 LE]`（61 字节）。**只有
`usb-dap-native-runtime-observe` 镜像回答**，其余镜像回一个 `0x00`
（弱符号缺失，和 0x15 的约定一样）。

它回答的是「同一镜像能不能既被连接、又在扫描」：Peripheral 角色照常广播/连接，
另一个角色另外收对端广播。这个角色**是 Central，不是 Observer**：

- Observer 版实测被库拒绝（`init_status=0x18 bleInvalidRange`），且连带把 Peripheral
  的启动拖成 `0x02 INVALIDPARAMETER`、空口彻底消失。原因是 `role.o` 只有一个
  `gapRole_TaskID` 槽，Peripheral / Broadcaster / Observer 共用。
- Central 有自己的槽，`GAPRole_RegisterCentralTaskID()` 在 Peripheral 已占槽时把镜像
  升为 master+slave（`profileRole=12`），`GAP_DeviceInit()` 有对应分支同时建两套
  device manager——与 vendor `CentPeri` 例程同构。

完整机制、顺序约束与实测记录见 `docs/BENCH_LOG.md` 2026-10-18 末两条。

**前四个字段是状态字**：`0` = SUCCESS，`0xFFFFFFFF` = 该步**从未走到**
（哨兵，不是成功），`0xFFFFFFF0` 只出现在 `queue_status`，表示
`TMOS_ProcessEventRegister()` 没拿到 task。`bStatus_t` 只有一字节，撞不上这两个值。

| 索引 | 字段 | 含义 |
|---|---|---|
| 0 | init_status | `GAPRole_CentralInit()` |
| 1 | device_start_status | `GAPRole_CentralStartDevice()`（master+slave 时**早返回 0 即成功**） |
| 2 | queue_status | `tmos_set_event()`；`FFFFFFF0` = 没拿到 TMOS task |
| 3 | disc_start_status | `GAPRole_CentralStartDiscovery()` 最近一次 |
| 4 | init_done_events | 本模块收到的 `GAP_DEVICE_INIT_DONE_EVENT` 次数（经 Peripheral task 转发） |
| 5 | device_info_events | `GAP_DEVICE_INFO_EVENT` 次数（**每收到一条广播/扫描响应 +1**） |
| 6 | discovery_events | `GAP_DEVICE_DISCOVERY_EVENT` 次数（扫描一轮结束，随即重新开扫） |
| 7 | other_events | 其余 GAP opcode |
| 8 | last_rssi | uint8，主机按 int8 还原（>127 减 256） |
| 9 | last_addr_type | 0 public / 1 random |
| 10..11 | last_addr_low/high | 6 字节地址，**栈序**（index 0 在前） |
| 12 | last_data_len | 广播数据长度 |
| 13..14 | last_data_low/high | 广播数据前 8 字节（在线 AD 顺序） |

判读：

- `init_status != 0`：栈不接受这个角色，`--observe` 会把返回码翻成名字
  （如 `0x18 bleInvalidRange`）。此时**不要**再解释 4..14，它们没意义。
- **怎么确认板子跑的是新版**：新版三个状态字初值是 `FFFFFFFF`，旧版是 `0`。
  若看到 `init_status` 非 0 而另外三个是 `0`，板子上是**旧的 Observer 镜像**
  （那三个 0 是「从未执行」被记成成功），不是本文这一版；`--observe` 末尾会直接
  打印这个判断（`peer_scan_notes()`），不用自己对字段。
- `init_status=0` 但 `device_info_events` 停 0：先看 `queue_status`（没 task 就永远
  不会开扫）与 `disc_start_status`（非 0 = 开扫被拒）；两者都 0 才轮到「附近确实
  没有 BLE 设备」，用主机 `bleak` 扫一遍作对照。
- `device_info_events` 涨而 0x12/0x15 仍正常：共存在固件层面成立。
- ⚠️ **第 5 字是环境气流量，不是「我们的扫描吞吐」。** 它计的是全房间的
  `GAP_DEVICE_INFO_EVENT`，绝对值会随房间换档（同一块板子两段会话分别坐在
  44–48/s 与 29–32/s，单段会话内 8 个连续窗口极差也有 1.07 倍）。
  **只能同窗口内比较**：要论证「链路/流量没有拖慢扫描」，同窗口开主机侧
  `bleak` 扫一遍数全部 advertiser 做基准，比 `固件 / 主机` 这个比值
  （实测空闲 1.11、写循环 1.16、no-response 洪泛 1.20，散布内无差别）。
  **不要跨会话比绝对值** —— 2026-10-18 曾因此得出「5 Hz 连发时 1.38 倍上升」的
  假结论，已撤销（那个 5 Hz 实际只有 0.29 帧/秒，见 `docs/BENCH_LOG.md` 同日末条）。
- 4..7 有两条投递路径：扫描结果直投 Central task，init-done 经 Peripheral task 转发。
  2026-10-18 上机实测 `init_done_events` **整场为 0**，而 `discovery_events` 恰好
  1.00/s、`device_info_events` 随环境在 29–48/s —— 开扫走的是 `MoEPCB_BlePeerScanStart()`
  里 500 tick（约 0.31 s）那一枪，init-done 那条路在本库上没有生效。该兜底是**承重的**，
  不是冗余。（未区分：init-done 从未离开 Peripheral task，还是被投到本 task 后
  被 `SYS_EVENT_MSG` 的排空吃掉了。）
- 地址字节序**已上机确认**（2026-10-18）：`last_addr_bytes` 是**栈序**，主机扫描器
  打印的 48 位地址是这 6 字节的反序。同一时间窗内主机与固件各记一遍，按反序匹配上
  **54/59** 个地址、按正序 **0** 个；广播数据前 8 字节与主机 `manufacturer_data`
  逐字节一致 3/3（对照组：同一时间窗内主机侧 139 个设备，故不是"随便都能对上"）。
  注意 `last_addr_bytes` 偏大：它是「最后一个 event」的快照，不等于最新一条。


上面这些判据已经编成一条命令
（`firmware/tools/ble_observe_accept.py`，见 `BLE_WIRELESS.md` 的 Task 9 节）：
它把 0x12/0x15/0x16 的三次读数、主机扫描、NUS PING/PONG 和「连着时再读一次
0x16」串起来，逐条打印 PASS/FAIL 和它判的那个数（判据名
`peerscan_accepted` / `peerscan_rx`）。手动复核仍用
`ble_diag_read.py --observe` / `--link`。

## 阶段码

| 码 | 名字 | 含义 |
|---|---|---|
| 0x00 | IDLE | 还没跑 |
| 0x01 | ENTER | 进入 `MoEPCB_BleWchRuntimeInit()` |
| 0x02 | LIB_FAIL | `BLE_LibInit()` 失败（detail = 它的返回码） |
| 0x03 | LIB_OK | `BLE_LibInit()` 成功 |
| 0x04 | TASK_FAIL | `TMOS_ProcessEventRegister()` 失败（detail = 拿到的 task id） |
| 0x05 | TIME_FAIL | `TMOS_TimerInit()` / RTC 校准失败 |
| 0x06 | ROLE_FAIL | `GAPRole_PeripheralInit()` 失败 |
| 0x07 | ADV_ENABLE_FAIL | `GAPROLE_ADVERT_ENABLED` 被拒 |
| 0x08 | ADV_DATA_FAIL | `GAPROLE_ADVERT_DATA` 被拒 |
| 0x09 | SCAN_RSP_FAIL | `GAPROLE_SCAN_RSP_DATA` 被拒 |
| 0x0A | MIN_INT_FAIL | `GAPROLE_MIN_CONN_INTERVAL` 被拒 |
| 0x0B | MAX_INT_FAIL | `GAPROLE_MAX_CONN_INTERVAL` 被拒 |
| 0x0C | GAPPARAM_FAIL | `GAP_SetParamValue()` 被拒 |
| 0x0D | NUS_GGS_FAIL | `GGS_AddService()` 失败 |
| 0x0E | NUS_GATTS_FAIL | `GATTServApp_AddService()` 失败 |
| 0x0F | NUS_SVC_FAIL | `GATTServApp_RegisterService()` 失败 |
| 0x10 | GGS_FAIL | 设备名 `GGS_SetParameter()` 失败 |
| 0x11 | EVENT_FAIL | `tmos_set_event(START_DEVICE)` 失败 |
| 0x12 | QUEUED | 启动事件已排队，TMOS 还没跑到 |
| 0x13 | START_FAIL | `GAPRole_PeripheralStartDevice()` 返回非 SUCCESS |
| 0x14 | STARTED | 启动被接受（此时才是真的进了广播） |
| 0x15 | ADV_USER_OFF | **用户用面板键把广播关掉了**（不是故障） |

### 0x15 与「广播又出现了」

`0x15 ADV_USER_OFF` 是唯一一个**不是启动步骤**的码：它记录的是用户动作。判读要分清两种情况：

- `stage=0x15` 且探针侧扫不到设备 → 正常，是用户关的。再长按面板键 ≥1.5 s 切回
  （开回来之后 stage 回到 `0x14 STARTED`）。
- `stage=0x07 / 0x13`（或 `0x14` 但空中看不到）→ 才按故障处理，见「判读」。

**断连不会把它解除**：关广播时如果还连着，固件先 `GAPRole_TerminateLink()`
再关广播；断连事件里那段「重开广播」受同一个用户意图门控 —— 所以关掉之后丢一次连接
**state 仍是 0x15**，扫不到就是扫不到。反过来，从没关过的默认状态断连后照旧自动重开。

⚠️ **只停广播，不拆 BLE 栈**：`BLE_LibInit()`、TMOS 定时器、基带中断都还在跑，
电流**不归零**。不要用「关掉后功耗没降」判开关没生效 —— 判据只有空中看不看得见。

## 崩溃/卡死记录（0x13 / 0x14）

上面的阶段码由**正在运行**的镜像回答。如果镜像死在 BLE 启动里，就没人回答它了 ——
实测症状：USB 挂着但主机拿不到描述符、灯带一帧不亮、hidraw 全部超时。
「灯带一帧不亮」只说明 CPU 没跑完初始化或第一轮主循环，**说明不了它是在哪一步死的**。

所以镜像自己在**死之前**把现场写进一段复位不清的 RAM（`.noinit` 段，
`firmware/dap/moepcb_fault_report.c`），复位后新的一轮引导发现记录还在，就**整段跳过 BLE 启动**
（report 模式），只用 USB 把记录吐出来 —— 这样同一个记录可以反复读，不必让板子再一次
穿过杀死它的那条路径。

```text
请求  [0x80, 0x13]        读记录
应答  [0x80, <40 字节负载>]
请求  [0x80, 0x14]        清记录并重启回正常路径
应答  [0x80, 0x01]        接受（0x00 = 本镜像没有记录模块）
```

负载布局（40 字节，`moepcb_fault_report.h`）：

| 偏移 | 字段 | 含义 |
|---|---|---|
| 0..3 | `magic` | `0x424C4544`（"BLED"）；**全 0 = 从未写过记录** |
| 4..7 | `kind` | 0 无 / 1 `HardFault` / 2 `IWDG`（主循环停住）/ 3 `NMI` |
| 8..11 | `fingerprint` | 写这条记录的镜像指纹（换镜像后旧记录会被丢弃） |
| 12..15 | `mcause` | 原始 `mcause` CSR（仅 kind 1/3 有效） |
| 16..19 | `mepc` | 出错的那条指令地址（仅 kind 1/3 有效） |
| 20..23 | `mtval` | 原始 `mtval` CSR |
| 24..27 | `heartbeat` | 挂掉前完成的**主循环轮数** |
| 28..31 | `stage` | 死时最后进入的 BLE 启动阶段（同上表） |
| 32..35 | `boots` | 这条记录已经被读了几轮引导 |
| 36..39 | `resets` | 本轮引导的复位原因位（POR/PIN/SFTRST/IWDGRST/…） |

两个覆盖手段：

- **HardFault/NMI**：handler 先把 `mcause`/`mepc`/`mtval` 落进记录再 `NVIC_SystemReset()`。
- **卡死（无异常、纯死循环）**：异常 handler 挂不上，所以另引 IWDG（LSI 时钟，超时
  **≫ 任何合法的一轮主循环**），在 BLE 启动**之前**武装、主循环每轮喂一次。它一旦触发，
  下一轮引导读到 `RCC_FLAG_IWDGRST`，报 `kind=2`。

```bash
python3 firmware/tools/ble_diag_read.py --fault                  # 读记录
python3 firmware/tools/ble_diag_read.py --fault --elf firmware/build/cirno_usb_dap_native_runtime_vcp.elf
python3 firmware/tools/ble_diag_read.py --fault-clear            # 清掉，重启回 BLE 路径
```

`--elf` 会在主机本地解析 ELF 符号表（不依赖 RISC-V `nm` 在 PATH 里），把 `mepc`
翻成 `函数名+偏移`，例如 `Calibration_LSI+0x42`。

**怎么读**：

| 记录 | 结论 |
|---|---|
| `kind=1` + `mepc` | 真异常。`mepc` 就是出错指令，`mcause` 低 8 位是异常类型（5 load access fault / 7 store access fault / 2 illegal instruction / 4/6 未对齐访问…） |
| `kind=2` + `stage` + `heartbeat=0` | 没异常，是死循环，且连一轮主循环都没跑完 → 死点就在 `stage` 那一步（或它调进去的库函数）里 |
| `kind=2` + `heartbeat>0` | 主循环跑过若干轮后停住 → 看 `stage` 与那几轮里做了什么（DAP/触摸/UART/`TMOS_SystemProcess`） |
| `magic=0` | 没有记录：要么本镜像没链记录模块，要么它压根没死过（USB 超时是别的原因） |
| `boots` 一直涨 | 记录在反复被读，说明板子还停在 report 模式（`--fault-clear` 才能回正常路径） |

边界：**记录只回答「哪一步/哪条指令」，不回答「为什么」。** 尤其 `kind=2` 时
`mcause`/`mepc` 是空的（没有异常就没有 CSR 可落），别把那两个字段的 0 当成结论。
另外若死循环里 `mstatus.MIE=0`（关中断），IWDG 照样会复位，但记录里除了 `stage`
不会有更多信息 —— 这也是一种结论。

## 判读

- `0x0F NUS_SVC_FAIL` + `detail 0x02 INVALIDPARAMETER`（**2026-10-17 实际抓到的一次**）：
  服务声明的属性类型长度与 UUID 的实际长度不一致。`GATTServApp_RegisterService()` 内部调
  `GATT_RegisterService()`，后者拿服务声明去比对 `primaryServiceUUID` / `secondaryServiceUUID`
  这两个 **2 字节**常量（`ATT_CompareUUID()`）。服务声明写成 `ATT_UUID_SIZE` 时，栈会把那个
  2 字节常量**按 16 字节读出**、与转换出来的 128 位形式对比，永不相等 → 判 FALSE → 整个服务被拒。
  于是 NUS 不注册、`MoEPCB_BleWchRuntimeInit()` 返回 -1、启动事件根本不排队 ——
  外部表现是「镜像在跑、DAP/VCP 都正常，却扫不到任何广播」。
  服务声明必须写 `{{ATT_BT_UUID_SIZE, primaryServiceUUID}, ...}`。
  特性值那几行用 `ATT_UUID_SIZE` + 128 位 UUID 是对的，不走这条校验。
- `0x14 STARTED` + 空中看不到：故障在 GAP 之后 —— PA/LNA 控制、天线、RF 校准，不在初始化顺序。
- `0x13 START_FAIL`：看 `detail`（WCH `bStatus_t`，脚本会翻名字，如 `0x12 bleIncorrectMode`）。
- `0x12 QUEUED` 长期不变：TMOS 没在跑，检查主循环是否还调用 `MoEPCB_BleWchService()`。
- 脚本 **超时**（USB 已枚举、DAP 不答）：基本可以判定卡在 `TMOS_SystemProcess()` 里没返回 ——
  主循环把 BLE 服务排在 DAP 服务之前，TMOS 不返回，DAP 命令就永远轮不到。
  **但这条只在「镜像还活着」时成立**：如果连 USB 枚举都不完整、命令一律无应答，说明镜像是死在
  启动里（不是卡在循环里），用 `--fault` 读崩溃记录（见上节），`0x12` 不会有答案。
- 阶段码会因 `MoEPCB_BleWchService()` 的有限重试而刷新；`updates` 明显增长说明在反复重试初始化。

## Central 发现/GATT 遥测（0x1D）

    python3 firmware/tools/ble_diag_read.py --device /dev/hidrawX --central

仅 central 镜像有；应答 `[0x80, 0x5D, 15 × u32 LE]`。索引见
`moepcb_ble_central_runtime.h`：`task_id, start_status, scan_status,
init_done_events, device_info_events, discovery_events, matches,
connect_tries, connected, connect_failures, terminated, gatt_errors, notify,
mtu, state`。`start_status`/`scan_status` 的 `0xFFFFFFFF` 表示该步从未走到；
`state` 直接读项目状态机（0 IDLE … 7 READY … 8 ERROR）。

## 板间会话计数器（0x1E）

    python3 firmware/tools/ble_diag_read.py --device /dev/hidrawX --peer

peripheral/central 都有；应答 `[0x80, 0x5E, 15 × u32 LE]`。索引见
`moepcb_peer_link.c`：`state, ready, hello_tx, hello_rx, heartbeat_tx,
heartbeat_rx, wink_tx, wink_rx, pong_rx, busy, ready_edges, peer_lost,
peer_seen, heartbeat_age_ms, wink_ack`。`heartbeat_age_ms=0xFFFFFFFF` 表示从未收到。

## 触发一次 WINK（0x1F）

    python3 firmware/tools/ble_diag_read.py --device /dev/hidrawX --wink

请求 `[0x80, 0x1F]`；应答 1 字节（1 = 已排入会话层，0 = 本镜像没有会话层）。
与触摸头部走同一条 `peer_send_wink()`；用于无人接触焊盘时验收交互路径。
接收端由 `LED_Activity_Event()` 闪一次，计数器在对端 `--peer` 的 `wink_rx`。

## 注意

- 之前 `GAPRole_SetParameter()` / `GAP_SetParamValue()` 的返回值被丢弃，初始化失败也会被
  记成 `ADVERTISING`。现在这些检查是硬失败：失败即返回 -1，并留下阶段码。这条改动同时
  存在于 `usb-dap-native-runtime-vcp` 与 `ble-peripheral-pa-test`。
- 纯 USB 镜像（`usb-dap-native-runtime`、`daplink` 等）也带这两条命令，但 `flags=0`、
  `stage=0x00`，`0x13` 回空（没有记录模块）、`0x14` 回 `0x00`：它们没链 BLE runtime，不是故障。
- BLE 镜像里 **USB 初始化排在 BLE 启动之前**（本轮为了让「USB 没枚举」和「枚举后没人服务」
  能区分开而调整的顺序），且 report 模式下一段跳过 BLE 启动。非 BLE 镜像的初始化顺序没动。
