# Unified DAPLink and LED Firmware

## Goal

Produce one deployable CH32V208 firmware image that keeps the verified native USB CMSIS-DAP/SWD runtime available while running the existing MoePCB WS2812 animation. The deployable target is `usb-dap-native-runtime`; the current LED-only image remains available only as a development and hardware-test target.

## Current Boundary

- `firmware/main.c` owns the LED-only `main()` and contains the animation state machine, frame rendering, and blocking 10 ms delay.
- `firmware/dap/usb_dap_native_runtime_main.c` owns the native USBFS CMSIS-DAP `main()` and calls `DAP_Native_Runtime_Service()` from its main loop.
- `firmware/dap/ws2812.c` already provides WS2812 storage, GPIO initialization, pixel mutation, and transmission for PB13 and PA2.
- `DAP_Setup()` invokes `DAP_SETUP()`, which initializes SWD GPIO and calls `WS2812_Init()`.
- The runtime service uses a request/response queue and must remain responsive to USB HID traffic and SWD operations.

## Design

### Animation module

Move the animation state machine from `firmware/main.c` into `firmware/dap/led_animation.c` with a small public interface in `firmware/dap/led_animation.h`:

- `LED_Animation_Init()` initializes animation state, renders the initial frame, and sends it once.
- `LED_Animation_Service()` advances and sends at most one animation frame when its 10 ms deadline has elapsed.

The existing hue mapping, ripple, sweep, decay, random seed, pixel counts, and visual constants remain behaviorally unchanged. The module may keep its state private. `Delay10Ms()` is removed from the shared animation path; timing is provided by a non-blocking millisecond source or an equivalent monotonic scheduler that does not busy-wait.

### Unified runtime loop

Update `usb_dap_native_runtime_main.c` to:

1. Initialize the system clock and verified native USBFS device.
2. Wait for USB configuration as currently required by the runtime lifecycle.
3. Run `DAP_Native_Runtime_Service()` on every loop iteration.
4. Run `LED_Animation_Service()` after the DAP service.

`LED_Animation_Init()` must run only after the required GPIO/WS2812 setup is available. The integration must not reinitialize PA5/PA7 or alter USB endpoint/ISR ownership.

The LED service is cooperative. A WS2812 transmission may occupy the CPU briefly, but it must not add an unbounded delay, wait for USB, or run inside the USB ISR. DAP request queue semantics, bus-reset cleanup, abort handling, and EP2 busy protection remain unchanged.

### Build targets

- Add `led_animation.c` to `USB_DAP_NATIVE_RUNTIME_SOURCES`.
- Make `usb-dap-native-runtime` the documented unified image for flashing and hardware validation.
- Keep `firmware/main.c` and the `all`/LED-only target as a standalone LED regression image unless implementation reveals that a smaller refactor is required for source ownership.
- Do not change the fixed SDK revision, `CH32V20x_D8W` define, linker layout, or generated artifact policy.

## Timing and priority

- DAP service runs before LED service on every main-loop pass.
- LED frame updates target the existing 10 ms cadence and must not call the blocking `Delay10Ms()`.
- A frame transmission must not disable interrupts or modify the SWD pins. Existing WS2812 assembly may remain the transmission primitive, subject to build and waveform verification.
- If the runtime is not USB-configured, LED behavior must follow the chosen implementation policy without preventing later USB enumeration. At minimum, no LED initialization may run before the existing DAP/USB setup ordering is safe.

## Verification

### Static/build checks

- `python3 -m py_compile firmware/tools/dap_probe.py firmware/tools/swd_trigger.py`
- Build with the pinned SDK and the repository toolchain command:
  `make -C firmware SDK_DIR=../vendor/ch32v20x CROSS_COMPILE=<toolchain-prefix> check usb-dap-native-runtime`
- Verify the `.data` flash load address remains 4-byte aligned in the generated map file.
- Run `git diff --check` and ensure no generated build artifacts are manually edited.

### USB/DAP regression

- Confirm HID enumeration remains `1a86:8019`.
- Run the single-client HID probe: `python3 firmware/tools/dap_probe.py --swd`.
- Confirm `DAP_Info`, `DAP_Connect`, `DAP_SWJ_Clock`, `DAP_SWJ_Sequence`, `DAP_SWJ_Pins`, and `DAP_Disconnect` responses remain valid.
- Use `firmware/tools/swd_trigger.py` for repeated capture without running another hidraw client concurrently.

### Hardware waveform checks

- Probe with a shared ground at H1.5.
- Confirm SWD outputs at H1.7/CLK_O and H1.9/DIO_O; SWD uses PA5 through R10 and PA7 through R12.
- Confirm WS2812 output activity at PB13 and PA2. A repeated fixed-color frame is preferred for capture; a single startup frame is not sufficient evidence.
- Treat `0b001` as a valid SWD ACK. `0b111` means no valid target response and is not an IDCODE success.

## Non-goals

- No new USB protocol, vendor command, or LED control command is introduced.
- No target reset signal is added; the board does not expose target reset through the current DAP configuration.
- No change to the PA5/PA7 SWD mapping, USB PB6/PB7 mapping, or CMSIS-DAP packet size/count contract.
- No cleanup of unrelated historical workspace changes or generated artifacts.
