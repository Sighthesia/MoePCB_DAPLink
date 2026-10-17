#!/usr/bin/env python3
"""Read the BLE bring-up telemetry over USB (no scope, no spare pin).

The running image answers CMSIS-DAP vendor command 0x80 / 0x12 with the stage
its BLE bring-up stopped at. That replaces watching PC0..PC3 on a logic
analyser in the USB-free diagnostic image: same codes, but available in the
normal USB (VCP) image while USB stays up.

    python3 firmware/tools/ble_diag_read.py
    python3 firmware/tools/ble_diag_read.py --loop 20 --interval 1

Response payload (framed by the magic byte, see DAP_vendor.c):

    [0]      0x5A magic
    [1]      stage    last bring-up stage (table below)
    [2]      flags    bit0 = BLE runtime present in this image
    [3]      state    MoEPCB_BleWchState(): 0 OFFLINE .. 6 ERROR
    [4..7]   detail   int32 LE, raw code the stage rejected (0 = accepted)
    [8..11]  updates  uint32 LE, how many stage records were made

hidraw writes must be 65 bytes: a zero Report ID plus one 64-byte DAP packet.
"""

import argparse
import os
import select
import sys

VID = 0x1A86
PID = 0x8019
REPORT_SIZE = 64
MAGIC = 0x5A
DEFAULT_TIMEOUT = 1.0

STAGES = {
    0x00: "IDLE            nothing ran yet",
    0x01: "ENTER           runtime init entered",
    0x02: "LIB_FAIL        BLE_LibInit() failed",
    0x03: "LIB_OK          BLE_LibInit() ok",
    0x04: "TASK_FAIL       TMOS_ProcessEventRegister() failed",
    0x05: "TIME_FAIL       TMOS_TimerInit()/RTC failed",
    0x06: "ROLE_FAIL       GAPRole_PeripheralInit() failed",
    0x07: "ADV_ENABLE_FAIL GAPROLE_ADVERT_ENABLED rejected",
    0x08: "ADV_DATA_FAIL   GAPROLE_ADVERT_DATA rejected",
    0x09: "SCAN_RSP_FAIL   GAPROLE_SCAN_RSP_DATA rejected",
    0x0A: "MIN_INT_FAIL    GAPROLE_MIN_CONN_INTERVAL rejected",
    0x0B: "MAX_INT_FAIL    GAPROLE_MAX_CONN_INTERVAL rejected",
    0x0C: "GAPPARAM_FAIL   GAP_SetParamValue() rejected",
    0x0D: "NUS_GGS_FAIL    GGS_AddService() failed",
    0x0E: "NUS_GATTS_FAIL  GATTServApp_AddService() failed",
    0x0F: "NUS_SVC_FAIL    GATTServApp_RegisterService() failed",
    0x10: "GGS_FAIL        GGS_SetParameter(name) failed",
    0x11: "EVENT_FAIL      tmos_set_event(START_DEVICE) failed",
    0x12: "QUEUED          start event queued, TMOS has not run it yet",
    0x13: "START_FAIL      GAPRole_PeripheralStartDevice() failed",
    0x14: "STARTED         advertising start accepted",
}

STATES = ["OFFLINE", "INITIALIZING", "ADVERTISING", "SCANNING",
          "CONNECTING", "CONNECTED", "ERROR"]

# WCH bStatus_t values that show up in `detail`.
STATUS = {
    0x00: "SUCCESS",
    0x01: "FAILURE",
    0x02: "INVALIDPARAMETER",
    0x03: "INVALID_TASK",
    0x04: "MSG_BUFFER_NOT_AVAIL",
    0x05: "INVALID_MSG_POINTER",
    0x06: "INVALID_EVENT_ID",
    0x07: "INVALID_INTERRUPT_ID",
    0x08: "NO_TIMER_AVAIL",
    0x09: "NV_ITEM_UNINIT",
    0x0A: "NV_OPER_FAILED",
    0x0B: "INVALID_MEM_SIZE",
    0x0C: "NV_BAD_ITEM_LEN",
    0x10: "bleNotReady",
    0x11: "bleAlreadyInRequestedMode",
    0x12: "bleIncorrectMode",
    0x13: "bleMemAllocError",
    0x14: "bleNotConnected",
    0x15: "bleNoResources",
    0x16: "blePending",
    0x17: "bleTimeout",
    0x18: "bleInvalidRange",
    0x19: "bleLinkEncrypted",
    0x1A: "bleProcedureComplete",
    0x1B: "bleUndefined",
    0x1C: "bleMemNotFree",
    0x1D: "bleGAPUserCanceled",
    0x1E: "bleGAPConnNotAcceptable",
    0x1F: "bleGAPBondRejected",
    0x20: "bleInvalidPDU",
    0x21: "bleInsufficientAuthen",
    0x22: "bleInsufficientEncrypt",
    0x23: "bleInsufficientKeySize",
}


def find_hidraw():
    """Return the hidraw node for the MoEPCB DAPLink, or None."""
    base = "/sys/class/hidraw"
    if not os.path.isdir(base):
        return None
    for name in sorted(os.listdir(base)):
        try:
            uevent = open(os.path.join(base, name, "device", "uevent")).read()
        except OSError:
            continue
        for line in uevent.splitlines():
            if not line.startswith("HID_ID="):
                continue
            _, vendor, product = line.split("=", 1)[1].split(":")
            if int(vendor, 16) == VID and int(product, 16) == PID:
                return f"/dev/{name}"
    return None


def read_report(path, timeout):
    fd = os.open(path, os.O_RDWR)
    try:
        packet = bytes([0x80, 0x12]).ljust(REPORT_SIZE, b"\x00")
        os.write(fd, b"\x00" + packet)  # 65 bytes: Report ID + packet
        ready, _, _ = select.select([fd], [], [], timeout)
        if not ready:
            return None
        return os.read(fd, REPORT_SIZE)
    finally:
        os.close(fd)


def decode(response):
    """Return (stage, flags, state, detail, updates, offset) or None.

    The payload normally starts at byte 1 (byte 0 echoes the 0x80 command ID).
    The magic is searched for in the first few bytes so a transport that adds
    its own framing byte cannot silently shift the decode.
    """
    if response is None:
        return None
    search = min(4, max(0, len(response) - 12 + 1))
    for offset in range(search):
        if response[offset] != MAGIC:
            continue
        body = response[offset:offset + 12]
        detail = int.from_bytes(body[4:8], "little", signed=True)
        updates = int.from_bytes(body[8:12], "little")
        return body[1], body[2], body[3], detail, updates, offset
    return None


def describe(decoded):
    stage, flags, state, detail, updates, offset = decoded
    lines = []
    label = STAGES.get(stage, "UNKNOWN")
    lines.append(f"stage   0x{stage:02X}  {label}")

    state_name = STATES[state] if state < len(STATES) else f"?{state}"
    lines.append(f"state   {state}  {state_name}")

    if detail == 0:
        detail_txt = "(accepted / no code)"
    else:
        name = STATUS.get(detail & 0xFF)
        detail_txt = f"0x{detail:08X} ({detail})"
        if name:
            detail_txt += f"  {STATUS[detail & 0xFF]}"
    lines.append(f"detail  {detail_txt}")
    lines.append(f"records {updates}   payload at byte {offset}"
                 f"   runtime_present={'yes' if flags & 1 else 'NO'}")

    if not flags & 1:
        lines.append("note    this image has no BLE runtime; "
                     "flash usb-dap-native-runtime-vcp")
    elif stage == 0x14:
        lines.append("note    bring-up completed; if nothing is visible on the "
                     "air, the fault is past GAP start (PA / RF)")
    elif stage == 0x12:
        lines.append("note    waiting for TMOS to run the start event: "
                     "check MoEPCB_BleWchRuntimeService() in the main loop")
    return lines


def main():
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--device", help="hidraw node (default: auto-detect)")
    parser.add_argument("--loop", type=int, default=1,
                        help="number of reads (default 1)")
    parser.add_argument("--interval", type=float, default=1.0,
                        help="seconds between reads when --loop > 1")
    parser.add_argument("--timeout", type=float, default=DEFAULT_TIMEOUT)
    parser.add_argument("--raw", action="store_true",
                        help="also print the raw 64-byte response")
    args = parser.parse_args()

    path = args.device or find_hidraw()
    if path is None:
        sys.exit("no 1a86:8019 hidraw device found; is the probe plugged in?")

    for index in range(args.loop):
        if index:
            import time
            time.sleep(args.interval)
        response = read_report(path, args.timeout)
        if response is None:
            print(f"{path}: no response (timeout)")
            continue
        if args.raw:
            print(response.hex())
        decoded = decode(response)
        if decoded is None:
            print(f"{path}: unexpected response {response[:8].hex()}")
            continue
        for line in describe(decoded):
            print(line)
        if index + 1 < args.loop:
            print()


if __name__ == "__main__":
    main()
