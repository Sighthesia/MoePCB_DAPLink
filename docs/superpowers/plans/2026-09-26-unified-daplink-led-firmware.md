# Unified DAPLink and LED Firmware Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Integrate the existing WS2812 animation into the verified native CMSIS-DAP runtime so one `usb-dap-native-runtime` image provides both USB HID/SWD debugging and continuous LED animation.

**Architecture:** Extract the LED state machine into a reusable `led_animation.c/.h` module. Both the LED-only diagnostic image and the native DAPLink runtime call that module; the runtime invokes its non-blocking service after every DAP service pass. Frame cadence uses the RISC-V cycle counter, leaving the existing SysTick-based USB/DAP delay helper untouched.

**Tech Stack:** C99 freestanding firmware, CH32V208WBU6, WCH ch32v20x SDK, RISC-V `rv32imac`, native USBFS HID, CMSIS-DAP/SWD, WS2812 bit-banged output.

## Global Constraints

- The deployable unified target is `usb-dap-native-runtime`.
- DAP service runs before LED service on every main-loop pass.
- LED frame updates target the existing 10 ms cadence and must not call the blocking `Delay10Ms()` or `Delay_Us()`.
- DAP request queue semantics, bus-reset cleanup, abort handling, EP2 busy protection, and USB ISR ownership remain unchanged.
- SWD remains PA5=`CLK_O` through R10 and PA7=`DIO_O` through R12; USB remains PB6/PB7.
- WS2812 remains PB13 and PA2, with the existing 800 kHz assembly transmitter unless waveform verification exposes a separate defect.
- Keep SDK revision `baef0054588f4826548429ff4e7a9257d752ef2f` and the forced `CH32V20x_D8W` define.
- Do not manually edit `firmware/build/`; generated artifacts are verification outputs only.
- Do not revert unrelated pre-existing workspace changes.

## File Map

- Create `firmware/dap/led_animation.h`: public initialization and cooperative service interface.
- Create `firmware/dap/led_animation.c`: private animation state, hue rendering, ripple/sweep state machine, and cycle-counter scheduler.
- Modify `firmware/main.c`: retain the standalone LED-only `main()` as a thin diagnostic entry that uses the shared animation module.
- Modify `firmware/dap/usb_dap_native_runtime_main.c`: initialize the shared animation after DAP setup and service it after CMSIS-DAP processing.
- Modify `firmware/Makefile`: add the shared animation source to the LED-only and native runtime source lists and dependency globs.
- Modify `AGENTS.md`: identify the unified runtime image and the shared animation module if the implementation changes the documented entrypoint facts.

### Task 1: Extract the shared animation module

**Files:**
- Create: `firmware/dap/led_animation.h`
- Create: `firmware/dap/led_animation.c`
- Modify: `firmware/main.c:1-325`
- Modify: `firmware/Makefile:37-40`

**Interfaces:**
- Consumes: `WS2812_Init()` is called by each image's entrypoint before animation initialization; `WS2812_SetPixel()` and `WS2812_ShowAll()` from `ws2812.h`.
- Produces: `void LED_Animation_Init(void)` and `void LED_Animation_Service(void)` in `led_animation.h`.

- [ ] **Step 1: Define the public interface and ownership contract**

  Create the header with an include guard and these declarations:

  ```c
  void LED_Animation_Init(void);
  void LED_Animation_Service(void);
  ```

  Document that callers initialize WS2812 GPIO first, `LED_Animation_Init()` sends the initial frame, and `LED_Animation_Service()` is safe to call repeatedly from the cooperative main loop.

- [ ] **Step 2: Move the animation state and pure frame logic**

  Move the constants and functions currently in `firmware/main.c` into `led_animation.c`: random generation, hue conversion, logical-to-strip mapping, flash decay, frame rendering, ripple advancement, and sweep advancement. Keep the current constants, seed `0xA57B`, pixel ordering, color formulas, and state transitions unchanged.

  Keep all animation state file-private. Initialize the state in `LED_Animation_Init()` exactly as the current standalone `main()` does, render the initial frame, and call `WS2812_ShowAll()` once.

- [ ] **Step 3: Implement non-blocking 10 ms scheduling**

  Add a private cycle-counter helper using the existing 96 MHz `SystemCoreClock` contract:

  ```c
  static uint32_t LED_ReadCycles(void)
  {
      uint32_t cycles;
      __asm__ volatile ("rdcycle %0" : "=r"(cycles));
      return cycles;
  }
  ```

  Define the interval as `SystemCoreClock / 100U`. `LED_Animation_Init()` sets the first deadline to the current cycle count so the initial frame is immediate. `LED_Animation_Service()` returns when `(int32_t)(now - next_frame_cycles) < 0`; otherwise it advances one frame, renders it, transmits it, and sets `next_frame_cycles = now_after_show + interval`. Do not loop to catch up missed frames and do not touch SysTick.

- [ ] **Step 4: Reduce the LED-only entrypoint to the shared module**

  Replace the animation implementation in `firmware/main.c` with a small diagnostic entrypoint:

  ```c
  int main(void)
  {
      SystemCoreClockUpdate();
      WS2812_Init();
      LED_Animation_Init();
      while (1) {
          LED_Animation_Service();
      }
  }
  ```

  Include `led_animation.h`; retain `ws2812.h` and the existing system startup source requirements. Remove the old blocking `Delay10Ms()` and all duplicated private animation functions.

- [ ] **Step 5: Compile the LED-only image and commit**

  Add `$(DAP_DIR)/led_animation.c` to the existing `SOURCES` list and add `$(DAP_DIR)/led_animation.h` to the LED-only header dependencies before building. This keeps Task 1 independently buildable.

  Run:

  ```bash
  make -C firmware SDK_DIR=../vendor/ch32v20x \
    CROSS_COMPILE=/home/Sighthesia/.platformio/packages/toolchain-riscv32-esp/bin/riscv32-esp-elf- \
    all
  git diff --check
  ```

  Expected: the LED-only image links without duplicate symbols or `-Werror` failures and `git diff --check` is clean. Commit only the shared module and LED-only entrypoint changes:

  ```bash
  git add firmware/main.c firmware/dap/led_animation.c firmware/dap/led_animation.h firmware/Makefile
  git commit -m "refactor(led): share animation scheduler"
  ```

### Task 2: Integrate animation into the native DAPLink runtime

**Files:**
- Modify: `firmware/dap/usb_dap_native_runtime_main.c:12-140`

**Interfaces:**
- Consumes: `LED_Animation_Init()` and `LED_Animation_Service()` from Task 1; existing `DAP_Setup()`, `DAP_Native_Runtime_Service()`, and `USBFS_DevEnumStatus` lifecycle.
- Produces: one runtime main loop that owns both DAP and LED services without changing USB ISR hooks.

- [ ] **Step 1: Add the animation module include**

  Include `led_animation.h` beside the existing DAP and USB headers. Do not include or call `firmware/main.c`.

- [ ] **Step 2: Initialize animation after runtime DAP setup**

  In the production branch, immediately after the existing `DAP_Setup()` call inside the `!dap_started` block, call `LED_Animation_Init()`. This preserves the current ordering where `DAP_Setup()` configures PA5/PA7 and invokes `WS2812_Init()` only after USB configuration is complete. Keep `dap_started = 1` after both setup calls.

  Keep debug compile-time branches (`REIMU_RT_NO_DAP`, `REIMU_RT_SETUP_ONLY`, and `REIMU_RT_SERVICE_ONLY`) behaviorally unchanged; the bisection images must not accidentally start the production animation path before their intended setup.

- [ ] **Step 3: Schedule LED service after DAP service**

  In the existing `if (dap_started)` block, preserve the current conditional call to `DAP_Native_Runtime_Service()` first, then call `LED_Animation_Service()`. The service must run once per main-loop pass, never from `USBFS_IRQHandler`, and must not be placed before the DAP service.

- [ ] **Step 4: Build the unified runtime and commit**

  Run:

  ```bash
  make -C firmware SDK_DIR=../vendor/ch32v20x \
    CROSS_COMPILE=/home/Sighthesia/.platformio/packages/toolchain-riscv32-esp/bin/riscv32-esp-elf- \
    check usb-dap-native-runtime
  rg '^\\.data\\s+0x.*load address' firmware/build/reimu_usb_dap_native_runtime.map
  git diff --check
  ```

  Expected: the runtime links, the linker alignment assertion passes, and the map shows a 4-byte-aligned `.data` load address. Commit:

  ```bash
  git add firmware/dap/usb_dap_native_runtime_main.c
  git commit -m "feat(dap): run led animation in native runtime"
  ```

### Task 3: Update build ownership and repository guidance

**Files:**
- Modify: `firmware/Makefile:41-54,207-224`
- Modify: `AGENTS.md:6-60`

**Interfaces:**
- Consumes: `firmware/dap/led_animation.c` from Task 1.
- Produces: build targets that cannot silently omit the shared animation module and documentation that names the unified image.

- [ ] **Step 1: Add the module to the native runtime source list**

  Add `$(DAP_DIR)/led_animation.c` to `USB_DAP_NATIVE_RUNTIME_SOURCES` so the deployable runtime contains the same animation code. The LED-only `SOURCES` list was updated in Task 1. Keep `ws2812.c` in both lists.

- [ ] **Step 2: Extend dependency globs**

  Add `$(DAP_DIR)/led_animation.h` to the runtime and LED target header dependency expressions, or replace the existing DAP header glob with a glob that covers the new header. The Makefile must rebuild when the public animation interface changes.

- [ ] **Step 3: Update concise agent guidance**

  Add only verified facts to `AGENTS.md`: `usb-dap-native-runtime` is the unified flash image, `firmware/dap/led_animation.c/.h` owns the shared non-blocking animation, and `firmware/main.c` is LED-only diagnostics. Preserve the existing commands and hardware mapping; do not copy the full design or plan into the instructions file.

- [ ] **Step 4: Rebuild both images and commit**

  Run:

  ```bash
  make -C firmware SDK_DIR=../vendor/ch32v20x \
    CROSS_COMPILE=/home/Sighthesia/.platformio/packages/toolchain-riscv32-esp/bin/riscv32-esp-elf- \
    all usb-dap-native-runtime
  git diff --check
  ```

  Expected: both targets link from the shared module, with no duplicate `main()` or missing-header dependency. Commit:

  ```bash
  git add firmware/Makefile AGENTS.md
  git commit -m "build: include shared led module in daplink images"
  ```

### Task 4: Verify the unified firmware before flashing

**Files:**
- Test: `firmware/build/reimu_usb_dap_native_runtime.bin`
- Verify: `firmware/tools/dap_probe.py`, `firmware/tools/swd_trigger.py`

**Interfaces:**
- Consumes: the unified runtime image and existing single-client HID tools.
- Produces: build, USB/DAP, SWD waveform, and WS2812 waveform evidence; no source changes unless a verification failure identifies a concrete defect.

- [ ] **Step 1: Run source and artifact checks**

  Run:

  ```bash
  python3 -m py_compile firmware/tools/dap_probe.py firmware/tools/swd_trigger.py
  rg '^\\.data\\s+0x.*load address' firmware/build/reimu_usb_dap_native_runtime.map
  git diff --check
  ```

  Expected: Python compilation, map alignment, and whitespace checks pass. Remove any `firmware/tools/__pycache__` generated by the check before committing unrelated changes.

- [ ] **Step 2: Flash only the unified image**

  Put the MCU in the `4348:55e0` USB ISP bootloader and run exactly one operation in that USB session:

  ```bash
  wchisp -u flash firmware/build/reimu_usb_dap_native_runtime.bin
  ```

  Expected: erase, write, verify, and reset complete with `Verify OK`. Do not run a separate `wchisp probe` in the same bootloader session.

- [ ] **Step 3: Run the single-client HID regression**

  After the runtime enumerates as `1a86:8019`, run:

  ```bash
  python3 firmware/tools/dap_probe.py --swd
  ```

  Expected: `DAP_Info` items, `DAP_Connect`, clock/configuration, SWJ sequence/pins, and disconnect remain valid. Never run `dap_probe.py` and `swd_trigger.py` concurrently.

- [ ] **Step 4: Capture SWD and WS2812 activity**

  Start the logic analyzer first, with the established SWD channels and ground, then run:

  ```bash
  python3 firmware/tools/swd_trigger.py --count 100 --interval 0.05 --sequence-bits 255
  ```

  Expected: SWCLK/SWDIO activity is visible at H1.7/H1.9 or directly at R10.1/R12.1. Separately probe PB13 and PA2 while the unified firmware is running; repeated WS2812 frames should show approximately 800 kHz data activity. A missing target may still produce SWD `0b111`; that is not a valid target ACK.

- [ ] **Step 5: Record the verification result and commit documentation only if needed**

  If verification reveals no source defect, report the measured results without changing firmware. If a concrete defect is found, add a focused regression or diagnostic note, fix it in a separate conventional commit, rerun the affected checks, and do not mask a hardware wiring failure with source changes.

## Self-Review Checklist

- [x] The plan covers extraction, runtime integration, Makefile ownership, documentation, and build/hardware verification from the design spec.
- [x] No new USB protocol or target-reset behavior is introduced.
- [x] The existing SysTick-based DAP delay path is explicitly left untouched.
- [x] All public interfaces used by later tasks are defined in Task 1.
- [x] Every task ends with an independently testable command and a conventional commit boundary.
- [x] No unverified waveform result is presented as an expected firmware success condition.
