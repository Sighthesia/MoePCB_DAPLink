---
name: ch32v-bootloader-ota
description: CH32V208WBU6 16 KiB bootloader, Slot B->A swap, and USB/BLE fast-page OTA invariants. Use when editing Link_bootloader.ld, Link_ble_app.ld, bootloader_main.c, moepcb_boot_core.c, moepcb_ota.c, ota_flash.py, web/src/ota.ts, or diagnosing bootloader jumps that hang before main(), swap loops, or slow OTA writes.
---

# CH32V208 Bootloader & OTA

## Partition Map (480 KiB Flash, alias `0x08000000`)

| Region | Write/Alias Address | Size | Purpose |
|---|---|---|---|
| Bootloader | `0x08000000..0x08003FFF` | 16 KiB | Entry + Slot B→A swap + USB HID DFU (`1a86:8019`, `Cirno/Reimu DAPLink Bootloader`) |
| Slot A | `0x08004000..0x0803BFFF` | 224 KiB | Active application (`exec = 0x00004000`) |
| Slot B | `0x0803C000..0x08073FFF` | 224 KiB | OTA staging area (USB `0x29` / BLE `0x32`) |
| Reserved | `0x08074000..0x08075FFF` | 8 KiB | Future BLE SNV |
| OTA Meta | `0x08076000..0x08076FFF` | 4 KiB | `moepcb_boot_meta_t` (magic `MOEB`, CRC-32) |
| Config | `0x08077000..0x08077FFF` | 4 KiB | `cirno_config_t` |

RAM mailbox (`0x2000FFF0..0x2000FFFF`, 16 B) survives `NVIC_SystemReset()`; both linker scripts end `RAM` at `0x2000FFEF`.

## Hard-Won Invariants

1. **Bootloader startup must keep M-mode (`mstatus = 0x1888`, `MPP=11`).**
   `SRC/Startup/startup_ch32v20x_D8W.S` writes `0x88` (`MPP=00`), which drops `main()` into U-mode on `mret`; jumping to Slot A via `jalr` then traps immediately on the app's first `csrw 0xbc0, t0`. Keep `BOOTLOADER_STARTUP` pinned to `EVT/EXAM/BLE/BackupUpgrade_IAP/Startup/startup_ch32v20x_D8W.S`.
2. **Vector alignment must be inside the `.vector` section.**
   Write `. = ALIGN(1024);` inside `.vector { ... }`, never as `.vector ALIGN(1024) :`. Putting it on the section header aligns VMA only and shifts LMA in the flat `.bin`.
3. **Reload `IWDG` during CRC-32 and Slot B→A swap.**
   App arms a 4.0 s `IWDG` that survives `NVIC_SystemReset()`. Call `IWDG->CTLR = 0xAAAAU` in `MoEPCB_Crc32Flash()`, `copy_slot_b_to_a()`, and `hw_flash_program_page_fast()`.
4. **Always program via the `0x08000000` alias window** and mask PFIC (`IRER`/`IENR` + `fence.i`) around every erase/program sequence (never toggle `mstatus`).
5. **Fast 256 B page programming (`FLASH_ProgramPage_Fast`).**
   `moepcb_ota.c` buffers incoming USB (48 B) / BLE (128 B) chunks in `page_buf[256]` and flushes per full 256 B page (and on `OTA_COMMIT` padded with `0xFF`). Word-by-word `FLASH_ProgramWord` runs ~0.88 KB/s (3m49s for 208 KB); fast page program runs ~16 KB/s (**12.9 s**).
6. **BLE throughput note.**
   `BLE_BUFF_MAX_LEN=251U` + `GAPRole_PeripheralConnParamUpdateReq(..., 6U, 12U, 0U, 200U, ...)` enables negotiated `MTU=247`. On Linux/BlueZ, `bleak` requires `_acquire_mtu()` to read the negotiated MTU instead of defaulting to 23.
7. **`wchisp` discipline.**
   Use `wchisp flash -R` (never `probe`/`info`). To erase stale metadata on a clean factory flash, pad `*_factory_vcp.bin` with `0xFF` to 480 KiB (491,520 B) — `wchisp flash` only erases pages covered by the image.

## Build & Verify

```fish
set -x TC /home/Sighthesia/.platformio/packages/toolchain-riscv32-esp/bin/riscv32-esp-elf-
make -C firmware CROSS_COMPILE=$TC test-bootloader-ota
make -C firmware CROSS_COMPILE=$TC BOARD=cirno bootloader app-vcp factory-vcp
python3 firmware/tools/ota_flash.py --info
python3 firmware/tools/ota_flash.py --flash firmware/build/cirno_app_vcp.bin
python3 firmware/tools/ota_flash.py --enter-dfu
python3 firmware/tools/ota_flash.py --ble --info
```
