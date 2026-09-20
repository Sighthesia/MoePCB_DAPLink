# USB Enumeration Validation Plan

## Purpose

The current `reimu_dap` image is not detected by the host, while a known-good
image on the same board is detected. This makes the failure a firmware issue,
but does not yet distinguish USB clock/startup/interrupt failures from HID
descriptor or CMSIS-DAP glue failures.

## Staged validation

The firmware directory will contain two independent targets:

1. `usb_hid_probe`: the WCH SDK `CompatibilityHID` device path with its
   original control-transfer and endpoint state machine, using a minimal
   product string. It does not include CMSIS-DAP.
2. `daplink`: the existing CMSIS-DAP image. It remains unchanged while the
   probe image is used to validate the USB hardware path.

The probe image must enumerate before any further CMSIS-DAP changes are made.
If it enumerates, the fault is in the current DAP descriptor/glue path. If it
does not enumerate, the fault is in startup, USB clocking, interrupt entry,
or the board-level USB configuration.

## Build and flash

Use the pinned SDK and the available RISC-V compiler:

```bash
make SDK_DIR=/tmp/opencode/ch32v20x-baef0054588f4826548429ff4e7a9257d752ef2f \
  CROSS_COMPILE=/home/Sighthesia/.platformio/packages/toolchain-riscv32-esp/bin/riscv32-esp-elf- \
  usb-hid-probe
```

Flash `firmware/build/reimu_usb_hid_probe.bin`, then unplug and reconnect the
board. Record the host result with `dmesg -w` and `lsusb` on Linux, or Device
Manager on Windows. The probe uses VID `0x1A86` and PID `0x8019` so it cannot
be confused with the DAP image (`0x1A86:0x8018`).

## Interpretation

- Probe is not detected: inspect the probe's USB clock, IRQ entry and D+/D-
  electrical state before changing CMSIS-DAP.
- Probe is detected: retain the native USBFS driver and replace only the HID
  application layer with a DAP request queue, validating one change at a time.

The first DAP-side isolation build starts USB before calling `DAP_Setup()`.
This keeps the known-good USB startup path active while checking whether the
board-specific SWD GPIO setup affects enumeration.

If that image still does not enumerate, `usb-dap-isolation` provides the next
binary split: it links the complete CMSIS-DAP core and DAP USB glue but skips
`DAP_Setup()`. This separates DAP core/link-time effects from board GPIO setup.

Build it with:

```bash
make SDK_DIR=/tmp/opencode/ch32v20x-baef0054588f4826548429ff4e7a9257d752ef2f \
  CROSS_COMPILE=/home/Sighthesia/.platformio/packages/toolchain-riscv32-esp/bin/riscv32-esp-elf- \
  usb-dap-isolation
```

Flash `firmware/build/reimu_usb_dap_isolation.bin` and record whether the host
detects VID `0x1A86`, PID `0x8018`.

The `usb-dap-native` target is a stricter split. It reuses the exact native
CompatibilityHID driver, descriptors, endpoint buffers, and interrupt handler
from the successful probe, while linking the CMSIS-DAP core into the image and
skipping `DAP_Setup()`. It is intended to distinguish the custom USBFS glue
from image/linker or CMSIS-DAP-core effects.

Hardware validation has now confirmed that `firmware/build/reimu_usb_dap_native.bin`
enumerates as VID `0x1A86`, PID `0x8019`, product `CH32V20x`, serial
`0123456789`. This excludes the CMSIS-DAP core, startup code, and linker layout
as the cause of the original enumeration failure.

## Native runtime target

The next isolated target is `usb-dap-native-runtime`. It keeps the exact
enumeration-verified files `usb_hid_probe_device.c` and `usb_hid_probe_desc.c`,
including their USBFS endpoint DMA setup and ISR. Only the application hooks are
replaced by `usb_dap_native_runtime.c`:

- EP1 OUT reports are copied in the USB ISR into a four-slot request ring, with
  full-queue drops and unconditional EP1 re-arm.
- The main loop calls `DAP_ExecuteCommand` and puts responses in a response slot.
- EP2 IN is armed only when `USBFS_Endp_Busy[2]` is clear; the USB ISR clears
  busy after the transfer completes.
- HID control `SET_REPORT` and `GET_REPORT` use a volatile control request and
  response slot, with a drop counter when a control request is already pending.

Build it with:

```bash
make SDK_DIR=/tmp/opencode/ch32v20x-baef0054588f4826548429ff4e7a9257d752ef2f \
  CROSS_COMPILE=/home/Sighthesia/.platformio/packages/toolchain-riscv32-esp/bin/riscv32-esp-elf- \
  usb-dap-native-runtime
```

Flash `firmware/build/reimu_usb_dap_native_runtime.bin` and verify the same
enumeration identity first, then send a CMSIS-DAP `DAP_Info` request over HID
and confirm a 64-byte response on EP2. This target does not copy USBHS or
CherryUSB code from the CH32V305 reference project.

## Enumeration regression bisection (2026-09-19)

`reimu_usb_dap_native_runtime.bin` (SHA-256
`8e1b5f901bbcf8f6b066835d0baff303716ead5552b1261985c6c535db0c1627`)
does not enumerate on hardware, while `reimu_usb_dap_native.bin` does. Three
debug images share the runtime sources with partial behavior disabled:

| image | Setup | Service | purpose |
|---|---|---|---|
| `reimu_usb_dap_debug_a.bin` | no | no | hooks + queue BSS only |
| `reimu_usb_dap_debug_b.bin` | yes | no | does `DAP_Setup()` kill USB? |
| `reimu_usb_dap_debug_c.bin` | no | yes | does the service loop kill USB? |

```bash
make SDK_DIR=../vendor/ch32v20x CROSS_COMPILE=riscv-none-embed- \
  usb-dap-debug-a usb-dap-debug-b usb-dap-debug-c usb-dap-debug-d
```

Flash a, then b, then c in order; after each, check `lsusb -d 1a86:8019 -v`
and `dmesg`. The first image that fails to show VID `0x1A86` / PID `0x8019`
identifies the faulty stage.

Observed so far: a and b enumerate, c is silent on the bus (not even a
transient appearance in 60 s of 0.1 s polling). Since the Service loop is a
no-op with empty queues and the RAM layout is clean (`_ebss 0x200007dc` vs
`_susrstack 0x20007800`), image d keeps the whole DAP core linked (via a
volatile `used` function pointer; a plain `(void)` reference is folded away
by the optimizer) without executing it, separating a link-time boot failure
from a run-time one. If d enumerates, the Service execution context is
lethal; if d is silent, merely linking the DAP core breaks the boot.

Flashing note: after one wchisp session the ROM bootloader (ID `4348:55e0`)
stops answering the ISP hello. USB-reset the bootloader device (e.g. with
`dev.reset()` via pyusb) and run `wchisp flash` immediately without a
preceding `probe`.

## Reference

The USB architecture comparison used
[prosper00/CH32V305-DAPLink-HS](https://github.com/prosper00/CH32V305-DAPLink-HS).
That project uses CherryUSB and CH32V305 USBHS, so its USBHS clock and bulk
endpoint code are not copied into this CH32V208 USBFS target. Its useful
lesson is the separation between USB endpoint callbacks and DAP command
processing in the main loop.
