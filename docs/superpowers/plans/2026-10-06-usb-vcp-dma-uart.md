# USB VCP DMA UART Refactor Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Replace the normal CH32V208 virtual-serial UART path with USART1 RX DMA and bounded main-loop TX polling while preserving the verified USBFS CDC layer and keeping the old TXE experiments reproducible as legacy targets.

**Architecture:** The normal VCP target will use a new DMA-backed UART ownership boundary: DMA1 Channel5 writes a 512-byte USART1 RX buffer, the main loop polls and transfers newly arrived bytes into the bridge RX ring, and the main loop sends the bridge TX ring with a bounded TXE polling budget. The current USBFS CDC class layer, EP5/EP6/EP7 descriptors, NAK retry state machine, and DAP runtime remain unchanged. The current interrupt-driven implementation will be preserved under a separate legacy source set for the already-built TXE diagnostics.

**Tech Stack:** CH32V208 WCH SDK revision `baef0054588f4826548429ff4e7a9257d752ef2f`, bare-metal C, USBFS CDC-ACM, DMA1 Channel5, existing Makefile targets, Python host-side diagnostic scripts.

## Global Constraints

- Keep the current USBFS CDC-ACM descriptors and endpoint allocation: EP5 OUT, EP6 IN, EP7 notification.
- Keep cirno UART pins: H1.2 = PA9 = USART1_TX and H1.4 = PA10 = USART1_RX.
- The normal VCP image must not enable `USART_IT_TXE`, `USART_IT_RXNE`, or depend on `USART1_IRQHandler`.
- Use `DMA1_Channel5` for `USART1_RX`; this is confirmed by the same-revision WCH `USART_Idle_Recv` example.
- Do not add USART TX DMA in this change; TX is bounded main-loop polling.
- Do not modify `firmware/dap/usb_cdc_acm.c/.h` unless a focused test proves a CDC defect.
- Do not alter the baseline `cirno_usb_dap_native_runtime.bin`; preserve sha256 prefix `e2593e95`.
- Keep the reference notice before code derived from the local CH32V305-DAPLink-HS snapshot and link to `https://gitee.com/fhcloud/ch32v305_dap` where applicable.
- Do not touch unrelated untracked paths: `PCB_Layers_PNG/`, `input_file_0.jpeg`, and `固件/`.
- Every completed task ends with a focused test and an English conventional commit.

---

## File Map

**Create:**

- `firmware/dap/uart_dma.h` — DMA1 Channel5 constants and low-level RX polling API.
- `firmware/dap/uart_dma.c` — USART1 RX DMA buffer setup, circular-buffer polling, and DMA statistics.
- `firmware/dap/uart_dma_selftest.c` — standalone CDC diagnostic image that reports DMA counter movement and received bytes without using the normal bridge.
- `firmware/tools/vcp_dma_read.py` — host decoder for the DMA selftest report.
- `firmware/tools/test_vcp_dma_read.py` — host-side synthetic tests for the decoder and circular-index arithmetic.

**Modify:**

- `firmware/dap/uart_bridge.c` — normal bridge orchestration, DMA RX polling, bounded TX polling, line-coding transition boundary.
- `firmware/dap/uart_bridge.h` — normal bridge API and DMA statistics accessors used by diagnostics.
- `firmware/Makefile` — split normal DMA source set from legacy ISR source set; add DMA selftest and DMA VCP targets.
- `firmware/tools/VCP_SERIAL.md` — replace the normal-path TXE diagnosis with DMA/polling verification and label TXE images legacy.
- `docs/superpowers/specs/2026-10-06-usb-vcp-dma-uart-design.md` — record the verified `DMA1_Channel5` source and final implementation decisions.

**Preserve as legacy:**

- `firmware/dap/uart_bridge_legacy_txe.c` — exact copy of the current interrupt-driven bridge for `vcp-txe`, `txeno`, `txefix`, `txefall`, and other historical diagnostic images.
- `firmware/dap/vcp_txe_probe.c/.h` — retained only by legacy TXE targets; not linked into the normal DMA VCP image.

---

### Task 1: Freeze the DMA mapping evidence and legacy boundary

**Files:**
- Create: `firmware/dap/uart_bridge_legacy_txe.c`
- Modify: `firmware/Makefile`
- Modify: `docs/superpowers/specs/2026-10-06-usb-vcp-dma-uart-design.md`
- Test: Makefile target dependency/source-set checks

**Interfaces:**
- Legacy source continues exporting exactly `UART_Bridge_Init()`, `UART_Bridge_Service()`, `UART_Bridge_GetRxOverrun()`, and `UART_Bridge_GetTxDropped()`.
- Normal source will later export the same bridge API, so runtime main does not change.

- [ ] **Step 1: Copy the current ISR bridge into the legacy source set.**

```bash
cp firmware/dap/uart_bridge.c firmware/dap/uart_bridge_legacy_txe.c
```

Keep the contents byte-for-byte identical at this step; do not combine the DMA refactor with preservation work.

- [ ] **Step 2: Add separate Makefile source variables.**

Define:

```make
USB_DAP_NATIVE_RUNTIME_VCP_DMA_SOURCES := $(DAP_DIR)/usb_cdc_acm.c \
                                          $(DAP_DIR)/uart_bridge.c \
                                          $(DAP_DIR)/uart_dma.c \
                                          $(SRC)/Peripheral/src/ch32v20x_usart.c \
                                          $(SRC)/Peripheral/src/ch32v20x_dma.c

USB_DAP_NATIVE_RUNTIME_VCP_LEGACY_SOURCES := $(DAP_DIR)/usb_cdc_acm.c \
                                             $(DAP_DIR)/uart_bridge_legacy_txe.c \
                                             $(SRC)/Peripheral/src/ch32v20x_usart.c
```

Change only the normal `usb-dap-native-runtime-vcp` rule to use the DMA set. Change every historical TXE/diag/push/selftest rule to use the legacy set plus its existing diagnostic source.

- [ ] **Step 3: Add the mapping evidence to the design and VCP docs.**

Record the exact local source and lines:

```text
vendor/ch32v20x/EVT/EXAM/USART/USART_Idle_Recv/User/main.c
USART1_TX PA9, USART1_RX PA10, USART_RX_CH DMA1_Channel5,
peripheral &USART1->DATAR, USART_DMACmd(USART1, USART_DMAReq_Rx, ENABLE)
```

- [ ] **Step 4: Build both source sets before changing behavior.**

Run:

```bash
TC=/home/Sighthesia/.platformio/packages/toolchain-riscv32-esp/bin/riscv32-esp-elf-
make -C firmware SDK_DIR=../vendor/ch32v20x CROSS_COMPILE=$TC- \
  usb-dap-native-runtime-vcp \
  usb-dap-native-runtime-vcp-txe \
  usb-dap-native-runtime-vcp-txeno
```

Expected: all targets build, proving the legacy split has no behavior change.

- [ ] **Step 5: Commit.**

```bash
git add firmware/dap/uart_bridge_legacy_txe.c firmware/Makefile \
  docs/superpowers/specs/2026-10-06-usb-vcp-dma-uart-design.md
git commit -m "build(vcp): preserve TXE bridge as a legacy source set"
```

### Task 2: Add the DMA RX low-level module and decoder tests

**Files:**
- Create: `firmware/dap/uart_dma.h`
- Create: `firmware/dap/uart_dma.c`
- Create: `firmware/dap/uart_dma_selftest.c`
- Create: `firmware/tools/vcp_dma_read.py`
- Create: `firmware/tools/test_vcp_dma_read.py`
- Modify: `firmware/Makefile`

**Interfaces:**
- `void UART_DMA_Init(void);`
- `void UART_DMA_Stop(void);`
- `void UART_DMA_Start(void);`
- `uint16_t UART_DMA_Read(uint8_t *dst, uint16_t max_len);`
- `uint16_t UART_DMA_Available(void);`
- `uint32_t UART_DMA_GetDropped(void);`
- `uint16_t UART_DMA_GetCounter(void);`
- `uint16_t UART_DMA_GetWritePos(void);`

- [ ] **Step 1: Write decoder tests first.**

Add synthetic cases covering:

```python
def test_dma_write_position_from_counter_wraps():
    assert write_pos(512, 512) == 0
    assert write_pos(512, 1) == 511
    assert write_pos(512, 256) == 256

def test_dma_reader_copies_contiguous_data():
    dma = bytes(range(8))
    assert simulate_read(dma, read_pos=2, write_pos=6, max_len=8) == bytes(range(2, 6))

def test_dma_reader_copies_across_wrap():
    dma = bytes((0xA0 + i) & 0xFF for i in range(8))
    assert simulate_read(dma, read_pos=6, write_pos=2, max_len=8) == bytes((0xA6, 0xA7, 0xA0, 0xA1))

def test_report_rejects_wrong_magic_or_length():
    assert decode_reports(b"DMA!") == []
```

The test helper must use the same modulo arithmetic as the C module and must assert that a DMA full-wrap cannot be silently represented as a positive byte count; the implementation will expose the bounded polling invariant in the report.

- [ ] **Step 2: Implement the fixed DMA constants and state.**

`uart_dma.h` must define:

```c
#define UART_DMA_RX_BUFFER_SIZE 512U
#define UART_DMA_RX_CHANNEL DMA1_Channel5
#define UART_DMA_RX_REQUEST USART_DMAReq_Rx
#define UART_DMA_RX_MASK (UART_DMA_RX_BUFFER_SIZE - 1U)
```

`uart_dma.c` owns a 512-byte aligned DMA buffer, `dma_read_pos`, `dma_dropped`, and the DMA channel setup. Configure peripheral-to-memory, byte width, memory increment, circular mode, very-high priority, and no DMA interrupt.

- [ ] **Step 3: Implement `UART_DMA_Init()` and lifecycle functions.**

The implementation must:

```c
RCC_AHBPeriphClockCmd(RCC_AHBPeriph_DMA1, ENABLE);
DMA_DeInit(UART_DMA_RX_CHANNEL);
DMA_Init(... USART1->DATAR, dma_rx_buffer, DMA_DIR_PeripheralSRC ...);
DMA_Cmd(UART_DMA_RX_CHANNEL, ENABLE);
USART_DMACmd(USART1, UART_DMA_RX_REQUEST, ENABLE);
```

`UART_DMA_Stop()` disables the USART DMA request and DMA channel. `UART_DMA_Start()` clears the buffer counter and read position before enabling the channel. No `NVIC_EnableIRQ(USART1_IRQn)`, `USART_ITConfig(...RXNE...)`, or DMA IRQ is allowed in this module.

- [ ] **Step 4: Implement bounded circular-buffer polling.**

`UART_DMA_Read()` must:

1. Read `DMA1_Channel5->CNTR` once into a local.
2. Compute `write_pos = (UART_DMA_RX_BUFFER_SIZE - cntr) & UART_DMA_RX_MASK`.
3. Compute available bytes modulo the buffer.
4. Copy at most two contiguous spans into `dst`.
5. Advance `dma_read_pos` only after each copy completes.
6. Return the copied byte count.

The C comments must state the polling invariant: the main loop must poll often enough that DMA does not lap `dma_read_pos` by a full 512-byte buffer. `UART_DMA_GetDropped()` counts software-ring drops; it must not falsely claim to detect an unobservable multi-wrap in pure polling mode.

- [ ] **Step 5: Add the DMA selftest report.**

`uart_dma_selftest.c` emits a fixed `DMAR` record over `USB_CDC_PushTx()` containing magic, DMA counter, write position, available bytes, bytes read, and dropped count. It must not use the UART bridge or any USART interrupt. The target is only for validating DMA1 Channel5 with PA9/PA10 shorted and host-generated bytes.

- [ ] **Step 6: Add the host decoder and build target.**

`vcp_dma_read.py` must select the device by VID/PID, decode the fixed report, and print the DMA counter/write position/read count. Add:

```make
usb-dap-native-runtime-vcp-dma-selftest
```

The target links the USB runtime, current CDC layer, USART1 peripheral source, DMA source, `uart_dma.c`, and `uart_dma_selftest.c`, but not `uart_bridge.c`.

- [ ] **Step 7: Run tests and commit.**

```bash
python3 firmware/tools/test_vcp_dma_read.py
TC=/home/Sighthesia/.platformio/packages/toolchain-riscv32-esp/bin/riscv32-esp-elf-
make -C firmware SDK_DIR=../vendor/ch32v20x CROSS_COMPILE=$TC- \
  usb-dap-native-runtime-vcp-dma-selftest
```

Expected: decoder tests pass, selftest ELF/BIN builds, and baseline sha256 remains `e2593e95...`.

```bash
git add firmware/dap/uart_dma.* firmware/dap/uart_dma_selftest.c \
  firmware/tools/vcp_dma_read.py firmware/tools/test_vcp_dma_read.py firmware/Makefile
git commit -m "feat(vcp): add USART1 RX DMA Channel5 selftest"
```

### Task 3: Refactor the normal bridge to DMA RX and bounded TX polling

**Files:**
- Modify: `firmware/dap/uart_bridge.c`
- Modify: `firmware/dap/uart_bridge.h`
- Modify: `firmware/Makefile`

**Interfaces:**
- `UART_Bridge_Init()` remains the runtime entry point.
- `UART_Bridge_Service()` remains the main-loop entry point.
- `UART_Bridge_GetRxOverrun()` and `UART_Bridge_GetTxDropped()` remain available.
- New bridge internals consume `UART_DMA_Read()` and never call `USART1_IRQHandler`.

- [ ] **Step 1: Replace ISR-owned RX state with main-loop-owned DMA state.**

In the normal `uart_bridge.c`, remove the normal-path `rx_ring` producer comments and all TXE/RXNE ISR logic. Keep `rx_ring` and `tx_ring` as main-loop-owned rings. Add a `uart_dma_to_rx_ring()` helper that repeatedly calls:

```c
uint16_t got = UART_DMA_Read(block, sizeof(block));
```

then copies into `rx_ring` until either the DMA has no data, the ring is full, or `BRIDGE_CHUNK` bytes have been handled. Count bytes rejected because the software RX ring is full.

- [ ] **Step 2: Remove normal USART interrupt setup.**

`UART_Bridge_Init()` must configure GPIOA, USART1, and DMA but must not call:

```c
NVIC_EnableIRQ(USART1_IRQn);
USART_ITConfig(USART1, USART_IT_RXNE, ENABLE);
```

`uart_apply_coding()` must stop DMA before `USART_DeInit()`, reinitialize USART1, configure DMA request again, and start DMA after the new coding is committed.

- [ ] **Step 3: Implement bounded host-to-UART polling.**

Add `bridge_pump_to_target()` behavior:

```c
uint16_t sent = 0;
while (sent < BRIDGE_CHUNK && tx_tail != tx_head) {
    if ((USART1->STATR & USART_STATR_TXE) == 0U) {
        break;
    }
    USART1->DATAR = tx_ring[tx_tail];
    tx_tail = (uint16_t)((tx_tail + 1U) & BRIDGE_RING_MASK);
    sent++;
}
```

Before that loop, move up to one CDC packet from `USB_CDC_RxTake()` into `tx_ring`. Never enable `USART_IT_TXE`; never wait in an unbounded loop.

- [ ] **Step 4: Keep host forwarding and line-coding order explicit.**

Each normal `UART_Bridge_Service()` call must run in this order:

1. If a coding change is pending and `tx_head == tx_tail` and `USART_STATR_TC` is set, stop DMA, apply coding, restart DMA.
2. Poll DMA into `rx_ring`.
3. Move `rx_ring` to `USB_CDC_PushTx()` with the existing bounded chunk behavior.
4. Move CDC OUT data into `tx_ring`.
5. Send at most `BRIDGE_CHUNK` UART bytes by TXE polling.

This keeps USB/DAP service ahead of any potentially slow UART wait and avoids changing the existing CDC endpoint state machine.

- [ ] **Step 5: Update normal Makefile dependencies.**

The normal VCP target must link `uart_bridge.c`, `uart_dma.c`, `usb_cdc_acm.c`, `ch32v20x_usart.c`, and `ch32v20x_dma.c`. Legacy TXE diagnostic targets must link `uart_bridge_legacy_txe.c` and must not link `uart_dma.c` unless their source explicitly needs it.

- [ ] **Step 6: Build and inspect the normal ELF.**

Run:

```bash
TC=/home/Sighthesia/.platformio/packages/toolchain-riscv32-esp/bin/riscv32-esp-elf-
make -C firmware SDK_DIR=../vendor/ch32v20x CROSS_COMPILE=$TC- \
  usb-dap-native-runtime-vcp
${TC}nm firmware/build/cirno_usb_dap_native_runtime_vcp.elf | \
  grep -E 'USART1_IRQHandler|DMA1_Channel5_IRQHandler' || true
```

Expected: the normal bridge does not define `USART1_IRQHandler`, does not reference `USART_IT_TXE`, and contains `DMA1_Channel5` configuration symbols. Build the legacy `vcp-txe` and `vcp-txeno` targets separately to verify historical diagnostics still link.

- [ ] **Step 7: Commit.**

```bash
git add firmware/dap/uart_bridge.c firmware/dap/uart_bridge.h firmware/dap/uart_bridge_legacy_txe.c firmware/Makefile
git commit -m "feat(vcp): move normal UART bridge to DMA RX and polling TX"
```

### Task 4: Add host-side and static regression coverage

**Files:**
- Modify: `firmware/tools/test_vcp_diag_read.py`
- Modify: `firmware/tools/selftest_vcp_loopback.py`
- Modify: `firmware/tools/VCP_SERIAL.md`
- Create: `firmware/tools/check_vcp_dma_symbols.py`

**Interfaces:**
- `check_vcp_dma_symbols.py` accepts one ELF path and exits nonzero when the normal VCP ELF contains `USART1_IRQHandler`, `USART_IT_TXE`, `USART_IT_RXNE`, or lacks the DMA5 peripheral address/reference.

- [ ] **Step 1: Add the ELF symbol/assembly regression checker.**

The checker must invoke the configured `riscv32-esp-elf-nm` and `objdump`, then enforce:

```text
normal VCP: no USART1_IRQHandler definition, no TXEIE/RXNEIE setup,
            DMA1_Channel5 / USART1->DATAR references present
legacy TXE image: USART1_IRQHandler may be present
```

It must print the exact matched lines before returning failure.

- [ ] **Step 2: Extend Python tests for DMA report and bridge invariants.**

Add tests that assert:

- DMA report magic and length are exact.
- Counter-to-write-position conversion handles `CNTR == 512`, `CNTR == 1`, and wrap.
- The host loopback negative/positive controls remain unchanged.
- The legacy TXE decoder still passes its existing SDK-bit-table tests.

- [ ] **Step 3: Document the new normal-path verification.**

Update `VCP_SERIAL.md` to state:

- TXE images are legacy diagnostics only.
- Normal VCP uses DMA1 Channel5 RX and main-loop TX polling.
- DMA selftest command and expected report fields.
- Normal ELF symbol check command.
- DMA polling overrun invariant and software-ring drop counter.

- [ ] **Step 4: Run regression checks and commit.**

```bash
python3 firmware/tools/test_vcp_diag_read.py
python3 firmware/tools/test_vcp_dma_read.py
python3 firmware/tools/selftest_vcp_loopback.py
python3 firmware/tools/check_vcp_dma_symbols.py \
  firmware/build/cirno_usb_dap_native_runtime_vcp.elf
python3 firmware/tools/check_cfg_desc.py \
  firmware/build/cirno_usb_dap_native_runtime_vcp.elf
```

```bash
git add firmware/tools/test_vcp_diag_read.py firmware/tools/selftest_vcp_loopback.py \
  firmware/tools/VCP_SERIAL.md firmware/tools/check_vcp_dma_symbols.py
git commit -m "test(vcp): verify DMA bridge has no USART TXE dependency"
```

### Task 5: Hardware validation and final documentation

**Files:**
- Modify: `firmware/tools/VCP_SERIAL.md`
- Modify: `docs/CURRENT_STATE.md` only if the new hardware results change current truth

- [ ] **Step 1: Build the DMA selftest and enter bootloader.**

```bash
TC=/home/Sighthesia/.platformio/packages/toolchain-riscv32-esp/bin/riscv32-esp-elf-
make -C firmware SDK_DIR=../vendor/ch32v20x CROSS_COMPILE=$TC- \
  usb-dap-native-runtime-vcp-dma-selftest
```

Keep H1.2/H1.4 shorted and flash only after verifying USB is `4348:55e0`.

- [ ] **Step 2: Validate DMA1 Channel5 independently.**

After enumeration, run:

```bash
python3 firmware/tools/vcp_dma_read.py --seconds 5
```

The selftest must accept CDC OUT bytes through `USB_CDC_RxTake()`, send them with the same bounded TX-poll helper used by the normal bridge, and emit a `DMAR` report every 100 ms. Use the host tool's fixed 32-byte payload. Expected: DMA counter changes, write position advances, and decoded bytes match the sent payload. If the counter stays fixed, stop and do not flash the normal DMA bridge.

- [ ] **Step 3: Flash and validate the normal DMA VCP image.**

Run:

```bash
python3 firmware/tools/vcp_loopback.py --rounds 10
```

Expected: 10/10 exact echo. Check `lsusb -t` for If2/If3 `cdc_acm`, and run the scope with C1 on PA9 using DC coupling and 10x probe. A visible UART waveform plus a failed host echo means DMA RX or PA10 wiring; no waveform means TX polling or UART configuration.

- [ ] **Step 4: Revalidate DAP at the current known-good speed.**

With target attached, use OpenOCD at `adapter speed 1` and read DPIDR, `0x5C001000`, CPUID, and examination. Confirm the normal DMA VCP image matches the baseline result.

- [ ] **Step 5: Test line coding changes.**

Use a host serial tool to change baud rate, stop bits, and parity one at a time. After each change run a short loopback and confirm no byte is lost at the transition. A zero baud request must be rejected without leaving USART1 or DMA half-initialized.

- [ ] **Step 6: Record the result and commit only documentation changes.**

Append measured pass/fail counts, image sha256, interface bindings, scope condition, and any DMA drop count to `VCP_SERIAL.md`. Update `CURRENT_STATE.md` only for durable conclusions. Commit:

```bash
git add firmware/tools/VCP_SERIAL.md docs/CURRENT_STATE.md
git commit -m "docs(vcp): record DMA bridge hardware validation"
```

## Self-Review

- The plan covers the spec goal, reference architecture, DMA mapping gate, normal bridge behavior, legacy diagnostics, static checks, and hardware verification.
- No implementation step relies on an unverified DMA channel; Channel5 is tied to the local WCH `USART_Idle_Recv` example.
- Normal VCP and legacy TXE images use separate source sets, so the refactor does not destroy existing diagnostic evidence.
- No task changes USB CDC descriptors or the validated EP6/EP7 state machine.
- The only deliberate polling bound is `BRIDGE_CHUNK = 64`; the normal main loop never waits forever for TXE.
