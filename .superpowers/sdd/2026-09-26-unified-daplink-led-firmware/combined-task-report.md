# Unified DAPLink and LED Firmware Report

## Result

Implemented the unified `usb-dap-native-runtime` firmware image. The native CMSIS-DAP/SWD runtime now owns the shared WS2812 animation, with DAP service scheduled before the cooperative LED service.

## Changed Files

- `firmware/dap/led_animation.c`: shared hue rendering, pixel mapping, decay, ripple/sweep state machine, and `rdcycle`-based 10 ms scheduler.
- `firmware/dap/led_animation.h`: public initialization and cooperative service interface.
- `firmware/main.c`: reduced to the LED-only diagnostic entrypoint.
- `firmware/dap/usb_dap_native_runtime_main.c`: initializes animation after production `DAP_Setup()` and services it after DAP runtime service; debug branches remain isolated.
- `firmware/Makefile`: includes the shared module in LED-only and native runtime builds and tracks its header dependency.
- `AGENTS.md`: documents the unified image and shared animation ownership.

Implementation commit: `af684f5` (`feat(firmware): unify daplink and led runtime`)

## Commands and Outputs

1. `make -C firmware SDK_DIR=../vendor/ch32v20x CROSS_COMPILE=/home/Sighthesia/.platformio/packages/toolchain-riscv32-esp/bin/riscv32-esp-elf- all usb-dap-native-runtime`
   - Passed. LED-only image: `text 2836`, `data 20`, `bss 2120`.
   - Passed. Unified runtime image: `text 13164`, `data 40`, `bss 4100`.
   - The SDK directory does not contain `SDK_REVISION`, and the repository's existing `check-sdk` rule permits that condition; the requested pinned revision path was used.

2. `python3 -m py_compile firmware/tools/dap_probe.py firmware/tools/swd_trigger.py`
   - Passed. Generated `firmware/tools/__pycache__` files were removed; the pre-existing tracked probe bytecode was preserved.

3. `rg '^\\.data\\s+0x.*load address' firmware/build/reimu_usb_dap_native_runtime.map`
   - Passed: `.data 0x0000000020000000 0x28 load address 0x0000000000003768`.
   - `0x3768` is 4-byte aligned.

4. `git diff --check` on the changed source and documentation files
   - Passed (`DIFF_CHECK_OK`).
   - Generated Intel HEX and linker map files were excluded from this source check and were not committed.

## Hardware Verification

Physical hardware verification was not available in this session. USB HID enumeration, `dap_probe.py --swd`, SWD waveform capture, and WS2812 waveform capture were not run. No hardware result is being reported as passed.

## Fix Round

Review findings addressed:

- P1: added the shared `USB_DAP_NATIVE_RUNTIME_HEADERS` dependency variable and applied it to every runtime/debug `.elf` rule using `USB_DAP_NATIVE_RUNTIME_SOURCES` or `USB_DAP_DEBUG_HSI_SOURCES`, including HSI debug images.
- P2: corrected the implementation commit reference from `4bf69b1` to `af684f5`.

Fix commit: `229c7e0` (`fix(build): track led header in runtime variants`).

Commands and results:

1. `make -C firmware SDK_DIR=../vendor/ch32v20x CROSS_COMPILE=/home/Sighthesia/.platformio/packages/toolchain-riscv32-esp/bin/riscv32-esp-elf- usb-dap-native-runtime usb-dap-debug-a usb-dap-debug-b usb-dap-debug-c usb-dap-debug-i usb-dap-debug-j usb-dap-debug-k usb-dap-debug-l usb-dap-debug-n`
   - Passed. Production runtime, representative normal debug variants, both HSI variants, and the remaining source-list variants linked successfully.

2. `git diff --check`
   - Passed for the source and report changes; generated build artifacts were not staged.

## Metadata Correction

Corrected commit metadata in `.superpowers/sdd/2026-09-26-unified-daplink-led-firmware/combined-task-report.md`; this note makes no behavior claim.
