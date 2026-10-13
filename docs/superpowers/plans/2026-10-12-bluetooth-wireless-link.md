# CH32V208 BLE UART 与 MoEPCB 无线链路 Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 在不改变现有无 BLE DAPLink 镜像的前提下，为 CH32V208WBU6 增加可独立构建的 BLE Peripheral/Central 镜像、BLE UART GATT 服务和两块 MoEPCB 之间的统一无线帧链路。

**Architecture:** WCH BLE 静态库与 TMOS 负责底层 BLE/GAP/GATT；项目适配层负责时钟、内存、IRQ 和角色生命周期；GATT 传输层负责 Peripheral 服务及 Central 发现；`moepcb_link` 负责帧编码、分片、CRC、序列号、重传和去重。BLE 回调只入队，主循环按预算执行无线服务，现有 USB DAP、USART1 VCP 和 LED 服务继续独立运行。

**Tech Stack:** CH32V208WBU6、固定 `openwch/ch32v20x` SDK revision `baef0054588f4826548429ff4e7a9257d752ef2f`、WCH `libwchble.a`、TMOS、C99 freestanding firmware、Python 3 host-side tests、现有 Makefile/linker。

## Global Constraints

- 必须保留现有 `usb-dap-native-runtime` 和 `usb-dap-native-runtime-vcp` 的无 BLE 构建路径及行为。
- BLE 不得占用 USART1；USART1 的 PA9/PA10 继续归 USB CDC VCP 使用。
- 不得在 BLE IRQ/GATT 回调中执行阻塞 ADC、WS2812 发送、USB 传输或完整帧解析。
- 不得把未确认版本或未确认授权的第三方 `libwchble.a`、`wchble_rom.hex` 二进制提交到本仓库。
- WCH BLE 库只能通过显式 `BLE_SDK_DIR` 接入 BLE 专用目标。
- BLE 目标的 Flash/SRAM 地址和容量必须以目标芯片数据手册、WCH BLE 包和实际 map 文件共同确认，不能复制参考仓库的容量假设。
- 参考实现与来源：[`T0n0T/ch32v20x_usb_mux_uart_ble`](https://github.com/T0n0T/ch32v20x_usb_mux_uart_ble)、[`qiogn/CH32V208RBT6-env-monitor`](https://github.com/qiogn/CH32V208RBT6-env-monitor)、[`openwch/E_Card`](https://github.com/openwch/E_Card)。复制或改写参考代码时，必须在对应文件或代码块前保留来源说明。

---

## 文件与模块边界

### 外部依赖，不提交到仓库

- `BLE_SDK_DIR/libwchble.a`：WCH BLE 静态库，必须与头文件和 ROM 包版本匹配。
- `BLE_SDK_DIR/wchble.h`、`BLE_SDK_DIR/wchble_rom.h`：WCH BLE/TMOS API。
- `BLE_SDK_DIR/ble_task_scheduler.S`：WCH BLE 调度汇编。
- `BLE_SDK_DIR/wchble_rom.hex`：若当前库包要求烧录独立 BLE ROM，作为外部烧录输入，不直接并入普通应用镜像。
- `BLE_SDK_DIR/LICENSE` 或供应商授权说明：用于构建前检查和文档记录。

### 项目源码

- `firmware/dap/moepcb_link_protocol.h/.c`：纯协议编解码、CRC、解析器和序列规则，不依赖 WCH BLE。
- `firmware/dap/moepcb_ble_transport.h/.c`：ATT/NUS 或最终确认的 GATT service 发送/接收抽象，不暴露 WCH 细节。
- `firmware/dap/moepcb_ble_profile.h/.c`：Peripheral GATT profile、广播数据、设备名、连接状态和 Notify。
- `firmware/dap/moepcb_ble_central.h/.c`：Central 扫描、目标过滤、连接、服务/特征发现和 CCCD 订阅。
- `firmware/dap/moepcb_ble_wch.h/.c`：WCH 库初始化、时钟、BLE heap、IRQ、TMOS 事件入口和错误恢复。
- `firmware/dap/moepcb_ble_config.h`：角色、连接数、缓冲区、BLE UUID 和运行预算的单一配置点。
- `firmware/dap/usb_dap_native_runtime_main.c`：仅在 BLE 专用 runtime 目标中加入初始化和主循环服务调用。
- `firmware/Makefile`：增加 BLE SDK 检查和 Peripheral/Central 专用目标；普通目标不加 BLE 源码/库。
- `firmware/Link_ble.ld`：BLE 专用链接布局；只有确认 WCH 库要求后才创建，普通 `Link.ld` 不改。
- `firmware/tools/check_ble_sdk.py`：检查外部依赖的文件、版本标识、架构和不提交边界。
- `firmware/tools/test_moepcb_link_protocol.py`：主机侧协议和异常输入测试。
- `firmware/tools/BLE_WIRELESS.md`：依赖获取、构建、手机测试、两板测试和已知限制。
- `docs/BENCH_LOG.md`：只追加真实硬件测试结果，不提前写 PASS。

### 参考资料更新

- `docs/superpowers/specs/2026-10-12-bluetooth-wireless-link-design.md`：设计基线；若库审计改变 NUS 或内存结论，先更新此文件再改计划。
- `.specs/2026-10-12-bluetooth-wireless-link.md`：任务合同和验收清单。

---

### Task 1: 固定 WCH BLE 依赖、许可证和内存边界

**Files:**
- Create: `firmware/tools/check_ble_sdk.py`
- Create: `firmware/tools/BLE_SDK_LAYOUT.md`
- Modify: `firmware/Makefile:1-66,84-96`
- Modify: `docs/superpowers/specs/2026-10-12-bluetooth-wireless-link-design.md`
- Modify: `.specs/2026-10-12-bluetooth-wireless-link.md`

**Interfaces:**
- Consumes: `BLE_SDK_DIR`, `libwchble.a`, `wchble.h`, `wchble_rom.h`, `ble_task_scheduler.S`, optional `wchble_rom.hex`.
- Produces: `make check-ble-sdk` and a pinned dependency record containing SHA-256, library symbols, compiler ABI, required memory regions, IRQ names, and ROM image requirements.

- [ ] **Step 1: Define the external SDK contract.**

  `check_ble_sdk.py` must accept exactly one SDK directory argument and verify:

  ```text
  libwchble.a
  wchble.h
  wchble_rom.h
  ble_task_scheduler.S
  ```

  It must print each file size and SHA-256, reject missing/empty files, inspect `libwchble.a` with `riscv32-esp-elf-nm` or the configured cross-toolchain `nm`, and require the symbols `BLE_LibInit`, `TMOS_SystemProcess`, `LLE_IRQLibHandler`, `BB_IRQHandler` or the exact symbols documented by the supplied header. If the expected symbols differ, fail with the actual symbol list instead of guessing aliases.

- [ ] **Step 2: Record the package facts.**

  Write `BLE_SDK_LAYOUT.md` with the exact package revision/source URL, license statement, compiler flags, `bleConfig_t` fields, required `MEM_BUF` size, clock callback, IRQ vector names, ROM image requirement, Flash/SRAM reservation, and whether Peripheral/Central/both roles link successfully. Do not copy binary contents into this document.

- [ ] **Step 3: Add a build gate without affecting existing targets.**

  Add:

  ```make
  BLE_SDK_DIR ?= ../vendor/wchble
  .PHONY: check-ble-sdk
  check-ble-sdk:
  	python3 tools/check_ble_sdk.py "$(BLE_SDK_DIR)"
  ```

  Do not add `check-ble-sdk` as a prerequisite of `all`, `usb-dap-native-runtime`, or `usb-dap-native-runtime-vcp`. Add it only to new BLE targets.

- [ ] **Step 4: Verify the gate.**

  Run:

  ```bash
  python3 firmware/tools/check_ble_sdk.py /path/to/ble-sdk
  make -C firmware check
  make -C firmware usb-dap-native-runtime
  make -C firmware usb-dap-native-runtime-vcp
  ```

  Expected: the BLE package report is deterministic; existing targets do not require the external package.

- [ ] **Step 5: Commit.**

  ```bash
  git add firmware/tools/check_ble_sdk.py firmware/tools/BLE_SDK_LAYOUT.md firmware/Makefile docs/superpowers/specs/2026-10-12-bluetooth-wireless-link-design.md .specs/2026-10-12-bluetooth-wireless-link.md
  git commit -m "build(bluetooth): pin WCH BLE dependency boundary"
  ```

### Task 2: Implement and test the standalone MoEPCB frame protocol

**Files:**
- Create: `firmware/dap/moepcb_link_protocol.h`
- Create: `firmware/dap/moepcb_link_protocol.c`
- Create: `firmware/tools/test_moepcb_link_protocol.py`
- Create: `firmware/tools/moepcb_link_reference.py`
- Modify: `firmware/Makefile` only if a host test target is added
- Modify: `docs/superpowers/specs/2026-10-12-bluetooth-wireless-link-design.md` only if implementation reveals a necessary fixed field change

**Interfaces:**
- Produces:

  ```c
  #define MOEPCB_LINK_VERSION 0x01U
  #define MOEPCB_LINK_MAX_PAYLOAD 192U
  #define MOEPCB_LINK_MAX_FRAME 202U

  typedef struct {
      uint8_t version;
      uint8_t type;
      uint8_t flags;
      uint8_t seq;
      uint16_t payload_len;
      uint8_t payload[MOEPCB_LINK_MAX_PAYLOAD];
  } moepcb_link_frame_t;

  uint16_t MoEPCB_LinkCrc16(const uint8_t *data, uint16_t len);
  int MoEPCB_LinkEncode(const moepcb_link_frame_t *frame, uint8_t *out, uint16_t out_cap, uint16_t *out_len);
  void MoEPCB_LinkParserInit(moepcb_link_parser_t *parser);
  int MoEPCB_LinkParserFeedConsumed(moepcb_link_parser_t *parser, const uint8_t *data, uint16_t len, moepcb_link_frame_t *out, uint16_t *consumed);
  int MoEPCB_LinkAcceptSequence(moepcb_link_seq_state_t *state, uint8_t seq, uint8_t flags);
  ```

- [ ] **Step 1: Write failing Python vectors.**

  Cover CRC-16/CCITT-FALSE, exact SOF bytes `0x4D 0x50`, little-endian `LEN`, a zero-length payload, a 192-byte payload, arbitrary byte-by-byte fragmentation, malformed length, unsupported version, CRC failure, and resynchronization after garbage.

- [ ] **Step 2: Implement the Python reference codec.**

  `moepcb_link_reference.py` must use the same constants and CRC definition as the design document. It must never silently truncate payloads; lengths above 192 raise `ValueError`.

- [ ] **Step 3: Implement the C codec.**

  The C parser must be a bounded state machine. On an invalid length or version it returns to SOF search; it must not allocate memory, wait, or call any BLE/USB function. CRC covers `VERSION` through the end of payload and excludes SOF and CRC bytes.

- [ ] **Step 4: Define duplicate behavior.**

  `MoEPCB_LinkAcceptSequence()` must distinguish new, duplicate, and stale sequence values. Retries use the same sequence. The function must be deterministic across 8-bit wrap and reset state when the connection generation changes.

- [ ] **Step 5: Run tests.**

  ```bash
  python3 -m unittest -v firmware/tools/test_moepcb_link_protocol.py
  python3 -m py_compile firmware/tools/moepcb_link_reference.py firmware/tools/test_moepcb_link_protocol.py
  ```

  Expected: all vectors pass, including malformed and fragmented input.

- [ ] **Step 6: Commit.**

  ```bash
  git add firmware/dap/moepcb_link_protocol.* firmware/tools/moepcb_link_reference.py firmware/tools/test_moepcb_link_protocol.py
  git commit -m "feat(bluetooth): add MoEPCB wireless frame codec"
  ```

### Task 3: Add the WCH BLE adapter and service scheduling boundary

**Files:**
- Create: `firmware/dap/moepcb_ble_config.h`
- Create: `firmware/dap/moepcb_ble_wch.h`
- Create: `firmware/dap/moepcb_ble_wch.c`
- Create: `firmware/ble/linker/ble_task_scheduler.S` only as a build reference or wrapper if the package requires project-owned assembly
- Create: `firmware/Link_ble.ld` after Task 1 confirms the actual layout
- Modify: `firmware/Makefile`
- Modify: `firmware/dap/usb_dap_native_runtime_main.c` only in BLE-specific conditional blocks
- Modify: `firmware/tools/BLE_WIRELESS.md`

**Interfaces:**
- Produces:

  ```c
  typedef enum {
      MOEPCB_BLE_OFFLINE = 0,
      MOEPCB_BLE_INITIALIZING,
      MOEPCB_BLE_ADVERTISING,
      MOEPCB_BLE_SCANNING,
      MOEPCB_BLE_CONNECTING,
      MOEPCB_BLE_CONNECTED,
      MOEPCB_BLE_ERROR,
  } moepcb_ble_state_t;

  int MoEPCB_BleWchInit(void);
  void MoEPCB_BleWchService(uint16_t budget);
  moepcb_ble_state_t MoEPCB_BleWchState(void);
  uint32_t MoEPCB_BleWchErrorCount(void);
  uint32_t MoEPCB_BleWchConnectionGeneration(void);
  ```

- [ ] **Step 1: Port only the proven WCH initialization primitives.**

  Adapt the reference sequence: configure RTC/LSI or the package-required 32 kHz source, initialize `bleClockConfig_t`, set `g_LLE_IRQLibHandlerLocation`, set HSE calibration fields only if the supplied WCH header documents them, derive the MAC from `FLASH_GetMACAddress()`, provide an aligned `MEM_BUF`, call `BLE_LibInit()`, enable CRC, and enable the exact BLE IRQs declared by the supplied headers.

- [ ] **Step 2: Make initialization failure non-blocking.**

  Do not copy the reference examples' `while(1)` failure loops. Store the error, enter `MOEPCB_BLE_ERROR`, leave USB DAP/LED service available, and retry only through a bounded backoff service.

- [ ] **Step 3: Add the event queue boundary.**

  WCH callbacks copy only fixed-size event records into a bounded queue. `MoEPCB_BleWchService()` processes at most `budget` events per call and invokes transport callbacks outside interrupt context. Queue overflow increments a counter and drops new events.

- [ ] **Step 4: Add BLE-only build targets.**

  Add separate targets named:

  ```text
  ble-link-selftest
  usb-dap-native-runtime-ble-peripheral
  usb-dap-native-runtime-ble-central
  ```

  Each target must add `-IBLE_SDK_DIR`, `-L BLE_SDK_DIR`, the WCH scheduler source, `-lwchble`, the BLE linker script, and `check-ble-sdk`. Existing targets must not see these flags.

- [ ] **Step 5: Validate the linker boundary.**

  Build the smallest `ble-link-selftest` first and inspect its map file. Require explicit assertions for `.data` load alignment, BLE heap bounds, stack bounds, and total Flash/RAM usage. Do not proceed to DAP integration while the self-test image exceeds the confirmed memory map.

- [ ] **Step 6: Run static/build tests.**

  ```bash
  make -C firmware check-ble-sdk BLE_SDK_DIR=/path/to/ble-sdk
  make -C firmware ble-link-selftest BLE_SDK_DIR=/path/to/ble-sdk
  rg 'USART1|PA9|PA10|UART_Bridge' firmware/build/cirno_ble_link_selftest.map
  ```

  Expected: BLE self-test links, has no USART1 ownership, and reports the confirmed memory layout.

- [ ] **Step 7: Commit.**

  ```bash
  git add firmware/dap/moepcb_ble_config.h firmware/dap/moepcb_ble_wch.* firmware/Link_ble.ld firmware/Makefile firmware/tools/BLE_WIRELESS.md
  git commit -m "feat(bluetooth): add WCH BLE runtime adapter"
  ```

### Task 4: Implement the BLE Peripheral GATT UART service

**Files:**
- Create: `firmware/dap/moepcb_ble_profile.h`
- Create: `firmware/dap/moepcb_ble_profile.c`
- Create: `firmware/dap/moepcb_ble_transport.h`
- Create: `firmware/dap/moepcb_ble_transport.c`
- Modify: `firmware/dap/moepcb_ble_config.h`
- Modify: `firmware/Makefile`
- Modify: `firmware/tools/BLE_WIRELESS.md`

**Interfaces:**
- Produces:

  ```c
  typedef void (*moepcb_ble_rx_cb_t)(const uint8_t *data, uint16_t len);
  int MoEPCB_BleProfileInit(moepcb_ble_rx_cb_t rx_cb);
  int MoEPCB_BleTransportSend(const uint8_t *data, uint16_t len);
  uint16_t MoEPCB_BleTransportPayloadLimit(void);
  uint8_t MoEPCB_BleTransportConnected(void);
  void MoEPCB_BleTransportOnNotifyComplete(uint16_t conn_handle, uint8_t status);
  ```

- [ ] **Step 1: Choose the actual service UUID from the dependency audit.**

  First attempt NUS-compatible UUIDs for host compatibility. If the WCH profile or reference package makes that impractical, use a documented 128-bit custom UUID and update the design/spec before coding. Do not silently use `FFF0/FFF1` from `qiogn`; that profile is telemetry-specific and is not a UART contract.

- [ ] **Step 2: Implement Peripheral advertising.**

  Derive `MoEPCB-XXXX` from the unique ID, include the selected service UUID in advertising data, and configure one Peripheral connection. Reset transport queues on disconnect and re-enable advertising with bounded retry delay.

- [ ] **Step 3: Implement RX Write and TX Notify.**

  RX writes are copied to the transport RX queue and later passed to the frame parser. TX uses the negotiated ATT payload limit, never assumes 20 bytes, and stops when the WCH stack returns `blePending`, `MSG_BUFFER_NOT_AVAIL`, or equivalent. No blocking retry loop is allowed.

- [ ] **Step 4: Add a Peripheral-only smoke target.**

  Build and flash only the Peripheral image. Verify with nRF Connect or an equivalent BLE tool: device discovery, service discovery, RX write, TX Notify, disconnect, and re-advertisement.

- [ ] **Step 5: Commit.**

  ```bash
  git add firmware/dap/moepcb_ble_profile.* firmware/dap/moepcb_ble_transport.* firmware/dap/moepcb_ble_config.h firmware/Makefile firmware/tools/BLE_WIRELESS.md
  git commit -m "feat(bluetooth): add BLE UART peripheral service"
  ```

### Task 5: Implement the BLE Central peer connection and GATT discovery

**Files:**
- Create: `firmware/dap/moepcb_ble_central.h`
- Create: `firmware/dap/moepcb_ble_central.c`
- Create: `firmware/dap/moepcb_ble_peer.c/.h`
- Modify: `firmware/dap/moepcb_ble_transport.c`
- Modify: `firmware/dap/moepcb_ble_config.h`
- Modify: `firmware/Makefile`
- Modify: `firmware/tools/BLE_WIRELESS.md`

**Interfaces:**
- Produces:

  ```c
  int MoEPCB_BleCentralStart(void);
  void MoEPCB_BleCentralService(uint16_t budget);
  int MoEPCB_BleCentralConnected(void);
  int MoEPCB_BleCentralSend(const uint8_t *data, uint16_t len);
  void MoEPCB_BleCentralSetRxCallback(moepcb_ble_rx_cb_t callback);
  ```

- [ ] **Step 1: Port the Central state machine structure.**

  Use the state sequence represented by the public reference (`IDLE`, `SCANNING`, `CONNECTING`, `CONNECTED`, service discovery, characteristic discovery, descriptor discovery, `READY`, `ERROR`), but rewrite it against the exact WCH header/library version from Task 1.

- [ ] **Step 2: Filter and connect only to MoEPCB peers.**

  Filter by service UUID first and `MoEPCB-` name second. Store address type and address bytes from the scan event. Support one active peer in the first image; reject a second connection without disturbing the first.

- [ ] **Step 3: Discover and subscribe.**

  Discover the selected service, RX characteristic, TX characteristic, and CCCD. Exchange MTU, store the negotiated payload limit, enable TX notifications, and enter `READY` only after all handles are valid.

- [ ] **Step 4: Handle disconnect and stale events.**

  Increment a connection generation on every successful link. Drop queued frames from older generations, clear handles, stop discovery tasks, and restart scanning after bounded backoff.

- [ ] **Step 5: Run the Central build and static checks.**

  ```bash
  make -C firmware usb-dap-native-runtime-ble-central BLE_SDK_DIR=/path/to/ble-sdk
  rg 'PERIPHERAL_MAX_CONNECTION|CENTRAL_MAX_CONNECTION|GAPRole_Central|GATT_InitClient' firmware/build/cirno_usb_dap_native_runtime_ble_central.map
  ```

- [ ] **Step 6: Commit.**

  ```bash
  git add firmware/dap/moepcb_ble_central.* firmware/dap/moepcb_ble_peer.* firmware/dap/moepcb_ble_transport.c firmware/dap/moepcb_ble_config.h firmware/Makefile firmware/tools/BLE_WIRELESS.md
  git commit -m "feat(bluetooth): add BLE central peer discovery"
  ```

### Task 6: Connect the frame protocol to BLE UART and the runtime service loop

**Files:**
- Create: `firmware/dap/moepcb_wireless_link.h/.c`
- Modify: `firmware/dap/usb_dap_native_runtime_main.c`
- Modify: `firmware/dap/moepcb_ble_transport.c`
- Modify: `firmware/Makefile`
- Modify: `firmware/tools/BLE_WIRELESS.md`
- Modify: `.specs/2026-10-12-bluetooth-wireless-link.md`

**Interfaces:**
- Produces:

  ```c
  int MoEPCB_WirelessLinkInit(void);
  void MoEPCB_WirelessLinkService(uint16_t budget);
  int MoEPCB_WirelessLinkSend(uint8_t type, uint8_t flags, const uint8_t *payload, uint16_t len, uint8_t *seq_out);
  uint32_t MoEPCB_WirelessLinkStats(moepcb_link_stats_t *out);
  ```

- [ ] **Step 1: Add bounded link queues.**

  Use fixed-size static RX/TX queues sized from `moepcb_ble_config.h`. Queue complete protocol frames, not arbitrary heap allocations. A full queue drops the newest frame and increments an exposed statistic.

- [ ] **Step 2: Connect transport RX to parser.**

  Feed each BLE Write/Notify fragment to `MoEPCB_LinkParserFeedConsumed()` and drain `data + consumed` until the fragment is exhausted. Dispatch only complete, CRC-valid frames. Unknown types return an error response and never execute control code.

- [ ] **Step 3: Implement request/response behavior.**

  Keep the original request sequence on retransmission. Cache the most recent response for idempotent requests. Non-idempotent duplicate requests return a duplicate status without running the command twice. Limit retries and timeouts to constants in the config header.

- [ ] **Step 4: Integrate into the BLE runtime loop.**

  In BLE-specific builds only, initialize after system clock and before entering the existing loop. Add bounded calls to `MoEPCB_BleWchService()`, `MoEPCB_BleCentralService()` or the Peripheral service, then `MoEPCB_WirelessLinkService()`. Keep `Touch_Input_Service()`, `LED_Animation_Service()`, `DAP_Vendor_Fill_Service()`, and `UART_Bridge_Service()` in their existing non-BLE paths.

- [ ] **Step 5: Verify no BLE callback blocks existing paths.**

  Add comments and a static review check for forbidden calls from BLE callbacks: `Delay_`, `WS2812_Show`, `USBFS_Endp_DataUp`, `DAP_ExecuteCommand`, and ADC conversion functions. Run the existing `make check` with `-Werror`.

- [ ] **Step 6: Commit.**

  ```bash
  git add firmware/dap/moepcb_wireless_link.* firmware/dap/moepcb_ble_transport.c firmware/dap/usb_dap_native_runtime_main.c firmware/Makefile firmware/tools/BLE_WIRELESS.md .specs/2026-10-12-bluetooth-wireless-link.md
  git commit -m "feat(bluetooth): route MoEPCB frames over BLE"
  ```

### Task 7: Add host protocol tests, BLE smoke tooling, and documentation

**Files:**
- Create: `firmware/tools/moepcb_ble_console.py`
- Create: `firmware/tools/test_ble_reconnect.py`
- Modify: `firmware/tools/BLE_WIRELESS.md`
- Modify: `docs/BENCH_LOG.md` only with actual test output
- Modify: `.specs/2026-10-12-bluetooth-wireless-link.md`

**Interfaces:**
- `moepcb_ble_console.py` must support scanning by service UUID/name, connecting, writing encoded frames to RX, subscribing to TX, decoding frames, and printing CRC/sequence/link statistics.
- `test_ble_reconnect.py` must use a mock transport for CI and optionally a real BLE backend when explicitly requested; a missing adapter is a skipped hardware test, not a pass.

- [ ] **Step 1: Implement the console without hard-coding a device address.**

  The console selects by service UUID and optionally `MoEPCB-` prefix, displays the address and RSSI, and never assumes two boards have the same address or name suffix.

- [ ] **Step 2: Add mock reconnect tests.**

  Cover peer power-cycle semantics, stale generation frames, pending request timeout, duplicate sequence, CRC failure, and parser recovery. Assert that no duplicate command callback is invoked.

- [ ] **Step 3: Document hardware prerequisites.**

  Record antenna/RF layout requirements from the WCH data sheet and board design. Document the exact build commands, flash inputs, nRF Connect procedure, two-board role assignment, expected service/characteristic UUIDs, ATT MTU, payload limit, and the distinction between USB VCP and BLE UART.

- [ ] **Step 4: Run host tests.**

  ```bash
  python3 -m unittest discover -s firmware/tools -p 'test_*.py' -v
  python3 firmware/tools/moepcb_ble_console.py --help
  ```

- [ ] **Step 5: Commit.**

  ```bash
  git add firmware/tools/moepcb_ble_console.py firmware/tools/test_ble_reconnect.py firmware/tools/BLE_WIRELESS.md .specs/2026-10-12-bluetooth-wireless-link.md
  git commit -m "test(bluetooth): add BLE link host diagnostics"
  ```

### Task 8: Build and perform staged hardware acceptance

**Files:**
- Modify: `docs/BENCH_LOG.md` by append-only entries
- Modify: `firmware/tools/BLE_WIRELESS.md` for verified commands and observed limits
- Modify: `.specs/2026-10-12-bluetooth-wireless-link.md` to mark only proven criteria complete

- [ ] **Step 1: Run the regression baseline before BLE flashing.**

  ```bash
  make -C firmware check
  make -C firmware usb-dap-native-runtime
  make -C firmware usb-dap-native-runtime-vcp
  python3 firmware/tools/check_cfg_desc.py firmware/build/cirno_usb_dap_native_runtime_vcp.elf
  sha256sum firmware/build/cirno_usb_dap_native_runtime.bin
  ```

  Record the baseline hash and do not overwrite it with BLE output.

- [ ] **Step 2: Validate the Peripheral image.**

  Flash the BLE Peripheral image, scan with nRF Connect, connect, discover the service, write a valid frame, receive a Notify response, inject malformed frames, disconnect, and verify re-advertising. Record RSSI, interval, MTU, payload limit, CRC errors, queue drops, and recovery time.

- [ ] **Step 3: Validate the Central image.**

  Flash a second board with the Central image. Confirm scan filtering, address type handling, connection, service/characteristic discovery, CCCD subscription, valid request/response, and disconnect/reconnect after peer power cycling.

- [ ] **Step 4: Verify coexistence.**

  During an active BLE link, run CMSIS-DAP reads, USB VCP loopback/baud switching where the selected image includes VCP, touch input, and LED animation. Check that BLE failures do not stop USB or LED service.

- [ ] **Step 5: Update acceptance status honestly.**

  Mark `AC-01` through `AC-09` only when each has concrete build output or hardware evidence. A successful phone loopback does not mark two-board communication complete; a scan does not mark GATT data exchange complete.

- [ ] **Step 6: Commit verification records.**

  ```bash
  git add docs/BENCH_LOG.md firmware/tools/BLE_WIRELESS.md .specs/2026-10-12-bluetooth-wireless-link.md
  git commit -m "test(bluetooth): record BLE wireless acceptance"
  ```

---

## Final Plan Self-Review

- **Spec coverage:** dependency/license/memory boundary is Task 1; frame format, CRC, fragmentation and duplicates are Task 2; stack lifecycle and recovery are Task 3; Peripheral UART is Task 4; Central peer link is Task 5; unified MoEPCB transport and runtime coexistence are Task 6; host testing is Task 7; hardware acceptance is Task 8.
- **No placeholder check:** the plan contains no unfinished markers or unspecified “appropriate handling” step. Any library-dependent item is an explicit Task 1 gate with a required failure condition.
- **Type consistency:** transport callback `moepcb_ble_rx_cb_t`, `MoEPCB_BleTransportSend`, `MoEPCB_LinkParserFeedConsumed`, and `MoEPCB_WirelessLinkService` are defined before their consumers. WCH symbol names are validated against the supplied package instead of being assumed.
- **Known boundary:** the plan intentionally does not copy the public repositories' binaries or assume their 448 KB/64 KB linker map. That decision is required because this repository's current `Link.ld` is 128 KB Flash/32 KB RAM and the public examples use different mapping assumptions.
