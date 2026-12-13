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
    [1]      stage    last bring-up stage (table below); 0x15 is the one value
                     that is a user action, not a bring-up step
    [2]      flags    bit0 = BLE runtime present in this image
    [3]      state    MoEPCB_BleWchState(): 0 OFFLINE .. 6 ERROR
    [4..7]   detail   int32 LE, raw code the stage rejected (0 = accepted)
    [8..11]  updates  uint32 LE, how many stage records were made

The same image also answers vendor sub-command 0x80 / 0x13 with a crash record
that survives the reset (firmware/dap/moepcb_fault_report.c). When the board
dies without ever reaching the main loop - USB attached but the host gets no
descriptor, WS2812 strip dark - 0x12 above cannot be answered by the running
image, because the running image *is* the one that died. The record is written
before the reboot and read after it:

    python3 firmware/tools/ble_diag_read.py --fault
    python3 firmware/tools/ble_diag_read.py --fault --elf firmware/build/cirno_usb_dap_native_runtime_vcp.elf
    python3 firmware/tools/ble_diag_read.py --fault-clear   # clear + reboot into BLE

Fault payload (40 bytes, see moepcb_fault_report.h):

    [0..3]   0x424C4544 magic ("BLED"), 0 = no record was ever written
    [4..7]   kind   0 none / 1 HardFault / 2 IWDG (main loop stopped) / 3 NMI
    [8..11]  fingerprint  build stamp of the image that wrote the record
    [12..15] mcause  raw mcause CSR
    [16..19] mepc    faulting PC (symbolized when --elf is given)
    [20..23] mtval   raw mtval CSR
    [24..27] heartbeat  completed main-loop iterations before the failure
    [28..31] stage   last BLE bring-up stage reached
    [32..35] boots   boots this record has survived (staleness check)
    [36..39] resets  packed reset-cause flags of the boot being reported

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
    0x15: "ADV_USER_OFF    user switched advertising off (panel key, not a fault)",
}

STATES = ["OFFLINE", "INITIALIZING", "ADVERTISING", "SCANNING",
          "CONNECTING", "CONNECTED", "ERROR"]

# --- crash record (vendor sub-command 0x13) -------------------------------

FAULT_MAGIC = 0x424C4544  # 'BLED', written by the record latch
FAULT_KINDS = {
    0: "NONE      no failure latched",
    1: "HARDFAULT HardFault_Handler latched the CSRs and rebooted",
    2: "WATCHDOG  IWDG fired: the main loop stopped without faulting",
    3: "NMI       NMI_Handler latched the CSRs and rebooted",
}
RESET_FLAGS = [
    (0, "POR"), (1, "PIN"), (2, "SFTRST"), (3, "IWDGRST"),
    (4, "WWDGRST"), (5, "LPWR"),
]
# QV4/RISC-V exception codes (mcause with the interrupt bit clear).
MCAUSE_EXC = {
    0: "instruction address misaligned", 1: "instruction access fault",
    2: "illegal instruction", 3: "breakpoint",
    4: "load address misaligned", 5: "load access fault",
    6: "store address misaligned", 7: "store access fault",
    8: "ecall from U-mode", 9: "ecall from S-mode", 11: "ecall from M-mode",
}


def load_symbols(path):
    """Minimal ELF32 symbol reader: [(addr, size, name)] sorted by address.

    Deliberately toolchain-free: the point of --fault is to work on the host
    that flashed the board, which may not have the RISC-V nm on PATH.
    """
    import struct

    try:
        with open(path, "rb") as fh:
            data = fh.read()
    except OSError as exc:
        print(f"elf: {exc}")
        return []
    if data[:4] != b"\x7fELF" or data[4] != 1:
        print(f"elf: {path} is not a 32-bit ELF")
        return []

    (shoff,) = struct.unpack_from("<I", data, 0x20)
    shentsize, shnum, _shstrndx = struct.unpack_from("<HHH", data, 0x2E)
    sections = []
    for index in range(shnum):
        fields = struct.unpack_from("<IIIIIIIIII", data, shoff + index * shentsize)
        sections.append({
            "type": fields[1], "offset": fields[4], "size": fields[5],
            "link": fields[6], "entsize": fields[9],
        })

    symbols = []
    for section in sections:
        if section["type"] != 2:  # SHT_SYMTAB
            continue
        strtab = sections[section["link"]]
        entsize = section["entsize"] or 16
        for index in range(section["size"] // entsize):
            off = section["offset"] + index * entsize
            name_off, value, size, info, _other, shndx = struct.unpack_from(
                "<IIIBBH", data, off)
            if value == 0 or shndx == 0 or (info & 0xF) not in (1, 2):
                continue  # skip undefined / non code+data symbols
            start = strtab["offset"] + name_off
            end = data.index(b"\x00", start)
            symbols.append((value, size, data[start:end].decode("utf-8", "replace")))
    symbols.sort()
    return symbols


def symbolize(symbols, addr):
    """`name+0xNN` for the symbol containing addr, or None."""
    import bisect

    if not symbols:
        return None
    addresses = [symbol[0] for symbol in symbols]
    index = bisect.bisect_right(addresses, addr) - 1
    if index < 0:
        return None
    start, size, name = symbols[index]
    if size and addr >= start + size:
        return None
    return f"{name}+0x{addr - start:x}"


def read_fault(response):
    """Decode the 40-byte crash record; None when there is no record.

    Like decode() above, the record is located by its own magic rather than
    trusted to sit at a fixed offset, so a transport that prepends a byte
    cannot silently shift the fields.
    """
    if response is None:
        return None
    for offset in range(4):
        if len(response) < offset + 40:
            break
        if int.from_bytes(response[offset:offset + 4], "little") != FAULT_MAGIC:
            continue
        body = response[offset:offset + 40]
        words = [int.from_bytes(body[i * 4:i * 4 + 4], "little") for i in range(10)]
        return {
            "kind": words[1], "fingerprint": words[2], "mcause": words[3],
            "mepc": words[4], "mtval": words[5], "heartbeat": words[6],
            "stage": words[7], "boots": words[8], "resets": words[9],
        }
    return None


def describe_fault(record, symbols):
    lines = []
    kind = record["kind"]
    lines.append(f"kind      {kind}  {FAULT_KINDS.get(kind, 'UNKNOWN')}")

    if kind in (1, 3):
        code = record["mcause"] & 0xFF
        lines.append(f"mcause    0x{record['mcause']:08X}  "
                     f"{MCAUSE_EXC.get(code, 'code ' + hex(code))}")
        where = symbolize(symbols, record["mepc"])
        lines.append(f"mepc      0x{record['mepc']:08X}  {where or '(no --elf)'}")
        lines.append(f"mtval     0x{record['mtval']:08X}")
    else:
        # A stopped loop has no CSR to latch; mepc/mcause are stale by design.
        lines.append("mcause    -         (not latched: nothing faulted)")
        lines.append("mepc      -         (the loop never took a trap)")

    label = STAGES.get(record["stage"], "UNKNOWN")
    lines.append(f"stage     0x{record['stage']:02X}  {label}")
    lines.append(f"heartbeat {record['heartbeat']} main-loop iterations completed")
    lines.append(f"boots     {record['boots']}   fingerprint 0x{record['fingerprint']:08X}")

    names = [name for bit, name in RESET_FLAGS if record["resets"] & (1 << bit)]
    lines.append(f"resets    0x{record['resets']:02X}  {', '.join(names) or 'none'}")

    if record["boots"] > 1:
        lines.append("note      this record predates the current boot: it survives "
                     "resets until a power cycle or --fault-clear")
    if kind == 2:
        lines.append("note      the loop stopped but the CPU did not fault: look at "
                     "`stage` for the last step that ran, and at firmware/dap/"
                     "moepcb_ble_wch_runtime.c for what that stage calls")
    if record["heartbeat"] == 0 and kind == 2:
        lines.append("note      heartbeat 0: the bring-up never completed a full "
                     "main-loop pass, so the stop is inside BLE/init, not the loop")
    return lines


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


def read_report(path, timeout, command=0x12):
    fd = os.open(path, os.O_RDWR)
    try:
        packet = bytes([0x80, command]).ljust(REPORT_SIZE, b"\x00")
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


LINK_COUNTERS = [
    "rx_frames", "rx_dropped", "tx_frames", "tx_dropped", "tx_retries",
    "tx_timeouts", "responses", "duplicates", "unknown_types",
    "parser_length_errors", "parser_version_errors", "parser_crc_errors",
    "transport_rx_dropped", "transport_tx_dropped", "transport_tx_errors",
]


def read_link(response):
    """Decode the 0x15 payload: magic 0x5B + 15 uint32 LE."""
    if response is None:
        return None
    search = min(4, max(0, len(response) - 61 + 1))
    for offset in range(search):
        if response[offset] != 0x5B:
            continue
        body = response[offset:offset + 61]
        return [int.from_bytes(body[1 + i * 4:5 + i * 4], "little")
                for i in range(15)]
    return None


PEER_SCAN_FIELDS = [
    "init_status", "device_start_status", "queue_status", "disc_start_status",
    "init_done_events", "device_info_events", "discovery_events", "other_events",
    "last_rssi", "last_addr_type", "last_addr_low", "last_addr_high",
    "last_data_len", "last_data_low", "last_data_high",
]

# The four leading fields are bStatus_t values (0 == SUCCESS). The index order
# must match enum { MOEPCB_BLE_SCAN_* } in firmware/dap/moepcb_ble_peerscan.h.
PEER_SCAN_STATUS_FIELDS = ("init_status", "device_start_status",
                           "queue_status", "disc_start_status")

# queue_status only: tmos_set_event() was never reached because the TMOS task
# could not be registered. Distinct from NOT_ATTEMPTED on purpose.
PEER_SCAN_QUEUE_NO_TASK = 0xFFFFFFF0

# Every status word starts as this; a word that still holds it was never
# reached, so an unreached step can never be read as SUCCESS.
PEER_SCAN_NOT_ATTEMPTED = 0xFFFFFFFF


CENTRAL_FIELDS = [
    "task_id", "start_status", "scan_status", "init_done_events",
    "device_info_events", "discovery_events", "matches", "connect_tries",
    "connected", "connect_failures", "terminated", "gatt_errors",
    "notify_or_fail_status", "mtu", "state",
]
CENTRAL_STATES = ["IDLE", "SCANNING", "CONNECTING", "CONNECTED",
                  "DISC_SVC", "DISC_CHAR", "DISC_DESC", "READY", "ERROR"]
CENTRAL_NOT_ATTEMPTED = 0xFFFFFFFF


def read_central(response):
    """Decode the 0x1D payload: magic 0x5D + 15 uint32 LE."""
    if response is None:
        return None
    search = min(4, max(0, len(response) - 61 + 1))
    for offset in range(search):
        if response[offset] != 0x5D:
            continue
        body = response[offset:offset + 61]
        if len(body) < 61:
            return None
        return [int.from_bytes(body[1 + i * 4:5 + i * 4], "little")
                for i in range(15)]
    return None


def describe_central(values):
    lines = []
    for name, value in zip(CENTRAL_FIELDS, values):
        if name in ("start_status", "scan_status"):
            shown = "NOT ATTEMPTED" if value == CENTRAL_NOT_ATTEMPTED else f"0x{value:02x}"
        elif name == "state":
            shown = (CENTRAL_STATES[value]
                     if value < len(CENTRAL_STATES) else str(value))
        else:
            shown = str(value)
        lines.append(f"{name:20s} {shown}")
    return lines


PEER_LINK_FIELDS = [
    "state", "ready", "hello_tx", "hello_rx", "heartbeat_tx",
    "heartbeat_rx", "wink_tx", "wink_rx", "pong_rx", "busy",
    "ready_edges", "peer_lost", "peer_seen", "heartbeat_age_ms", "wink_ack",
]
PEER_LINK_STATES = ["IDLE", "PROBING", "ACTIVE"]


def read_peer_link(response):
    """Decode the 0x1E payload: magic 0x5E + 15 uint32 LE."""
    if response is None:
        return None
    search = min(4, max(0, len(response) - 61 + 1))
    for offset in range(search):
        if response[offset] != 0x5E:
            continue
        body = response[offset:offset + 61]
        if len(body) < 61:
            return None
        return [int.from_bytes(body[1 + i * 4:5 + i * 4], "little")
                for i in range(15)]
    return None


def describe_peer_link(values):
    lines = []
    for name, value in zip(PEER_LINK_FIELDS, values):
        if name == "state":
            shown = (PEER_LINK_STATES[value]
                     if value < len(PEER_LINK_STATES) else str(value))
        elif name == "heartbeat_age_ms" and value == 0xFFFFFFFF:
            shown = "never"
        else:
            shown = str(value)
        lines.append(f"{name:20s} {shown}")
    return lines


def read_peer_scan(response):
    """Decode the 0x16 payload: magic 0x5C + 15 uint32 LE."""
    if response is None:
        return None
    search = min(4, max(0, len(response) - 61 + 1))
    for offset in range(search):
        if response[offset] != 0x5C:
            continue
        body = response[offset:offset + 61]
        if len(body) < 61:
            return None
        return [int.from_bytes(body[1 + i * 4:5 + i * 4], "little")
                for i in range(15)]
    return None


def peer_scan_notes(values):
    """One-line interpretation of the 0x16 status words, or None.

    Kept separate from describe_peer_scan() so the interpretation can be tested
    without a board: the 2026-10-18 Observer image initialised its status words
    to 0, so three steps that never ran read back as SUCCESS. The current build
    starts them at PEER_SCAN_NOT_ATTEMPTED, which is the discriminator.
    """
    if values[0] != 0 and all(word == 0 for word in values[1:4]):
        return ("status words read 0, so this board still carries the old "
                "Observer image; the current build would report "
                f"0x{PEER_SCAN_NOT_ATTEMPTED:08X} for steps it never reached")
    if values[0] != 0:
        return ("the scanning role was rejected by the stack; steps after it "
                "are reported as never attempted")
    return None


def describe_peer_scan(values):
    """Render the 0x16 words. `values` is the 15-word list from read_peer_scan."""
    obs = dict(zip(PEER_SCAN_FIELDS, values))
    lines = []
    for name in PEER_SCAN_STATUS_FIELDS:
        value = obs[name]
        if value == 0:
            text = "SUCCESS"
        elif name == "queue_status" and value == PEER_SCAN_QUEUE_NO_TASK:
            text = "FAILED (no TMOS task)"
        elif value == PEER_SCAN_NOT_ATTEMPTED:
            text = "not attempted (step never reached)"
        else:
            text = f"0x{value:02X}"
            name_of = STATUS.get(value & 0xFF)
            if name_of:
                text += f"  {name_of}"
        lines.append(f"{name:20s} {text}")
    for name in PEER_SCAN_FIELDS[4:8]:
        lines.append(f"{name:20s} {obs[name]}")

    rssi = obs["last_rssi"]
    if rssi > 127:
        rssi -= 256
    addr = bytes([(obs["last_addr_low"] >> (8 * i)) & 0xFF for i in range(4)] +
                 [(obs["last_addr_high"] >> (8 * i)) & 0xFF for i in range(2)])
    data = bytes([(obs["last_data_low"] >> (8 * i)) & 0xFF for i in range(4)] +
                 [(obs["last_data_high"] >> (8 * i)) & 0xFF for i in range(4)])
    lines.append(f"{'last_rssi':20s} {rssi} dBm")
    lines.append(f"{'last_addr_type':20s} {obs['last_addr_type']}")
    # Printed exactly as the stack reported it (index 0 first).  A host scanner
    # prints the same 48-bit address the other way round, so read this field as
    # "bytes on air" until the experiment has confirmed the order against a
    # known peer.  The advertisement bytes below are the on-air AD order.
    lines.append(f"{'last_addr_bytes':20s} {addr.hex(' ')}"
                 f"  (stack order; host scanners print the reverse)")
    lines.append(f"{'last_adv_data':20s} {data[:obs['last_data_len']].hex(' ')}"
                 f"  (len {obs['last_data_len']})")
    return lines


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
    elif stage == 0x15:
        # Deliberately not worded as a failure: the panel key switched the
        # advertiser off, and the next long press switches it back on. Say so,
        # because the alternative reading ("the radio died") is what sends
        # someone looking at the bring-up stages below 0x14.
        lines.append("note    the user switched advertising off with the panel key; "
                     "this is not a fault. Hold the key >= 1.5 s again to turn it "
                     "back on (stage returns to 0x14). The BLE stack is still "
                     "running -- only the advertiser stopped")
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
    parser.add_argument("--fault", action="store_true",
                        help="read the reset-surviving crash/hang record (0x13) "
                             "instead of the live stage (0x12)")
    parser.add_argument("--fault-clear", action="store_true",
                        help="clear the crash record and reboot into the normal "
                             "BLE path (0x14)")
    parser.add_argument("--elf", help="image to symbolize the faulting PC "
                                      "against (default: the built VCP image)")
    parser.add_argument("--link", action="store_true",
                        help="read link/transport counters (0x15) after the "
                             "current boot")
    parser.add_argument("--observe", action="store_true",
                        help="read the peer-scan telemetry (0x16) from the "
                             "observe image (usb-dap-native-runtime-observe)")
    parser.add_argument("--central", action="store_true",
                        help="read the Central discovery/GATT telemetry (0x1D) "
                             "from the central image")
    parser.add_argument("--peer", action="store_true",
                        help="read the board-to-board conversation counters "
                             "(0x1E)")
    parser.add_argument("--wink", action="store_true",
                        help="ask the peer-link layer to send one WINK (0x1F)")
    parser.add_argument("--sync", action="store_true",
                        help="read the LED frame-sync state/offset/delay/frame (0x21)")
    args = parser.parse_args()

    path = args.device or find_hidraw()
    if path is None:
        sys.exit("no 1a86:8019 hidraw device found; is the probe plugged in?")

    if args.fault_clear:
        response = read_report(path, args.timeout, command=0x14)
        if response is None:
            sys.exit(f"{path}: no response to 0x14 (no record support, or the "
                     "board is not running the merged image)")
        accepted = response[1] if len(response) > 1 else None
        print(f"fault clear: {'accepted, rebooting' if accepted else 'NOT supported'}")
        return

    if args.link:
        response = read_report(path, args.timeout, command=0x15)
        if args.raw and response is not None:
            print(response.hex())
        counters = read_link(response)
        if counters is None:
            sys.exit(f"{path}: no link counters "
                     f"({'timeout' if response is None else 'not supported'})")
        for name, value in zip(LINK_COUNTERS, counters):
            print(f"{name:24s} {value}")
        return

    if args.observe:
        response = read_report(path, args.timeout, command=0x16)
        if args.raw and response is not None:
            print(response.hex())
        values = read_peer_scan(response)
        if values is None:
            sys.exit(f"{path}: no peer-scan telemetry "
                     f"({'timeout' if response is None else 'not an observe image'})")
        for line in describe_peer_scan(values):
            print(line)
        note = peer_scan_notes(values)
        if note is not None:
            print(f"note    {note}")
        return

    if args.sync:
        response = read_report(path, args.timeout, command=0x21)
        if response is None:
            sys.exit(f"{path}: no response to 0x21")
        body = response[1:]
        if len(body) < 17 or body[0] != 0x61:
            sys.exit(f"{path}: no sync telemetry (not a sync image)")
        state = int.from_bytes(body[1:5], "little")
        offset = int.from_bytes(body[5:9], "little", signed=True)
        delay = int.from_bytes(body[9:13], "little")
        frame = int.from_bytes(body[13:17], "little")
        names = ["OFF", "PROBING", "SETTING", "ACTIVE", "ERROR"]
        print(f"sync_state   {state}  {names[state] if state < len(names) else '?'}")
        print(f"offset_ms    {offset}")
        print(f"delay_ms     {delay}")
        print(f"apply_frame  {frame}")
        return

    if args.wink:
        response = read_report(path, args.timeout, command=0x1F)
        if response is None:
            sys.exit(f"{path}: no response to 0x1F")
        accepted = response[1] if len(response) > 1 else 0
        print(f"peer wink: {'queued' if accepted else 'not supported by this image'}")
        return

    if args.central:
        response = read_report(path, args.timeout, command=0x1D)
        if args.raw and response is not None:
            print(response.hex())
        values = read_central(response)
        if values is None:
            sys.exit(f"{path}: no Central telemetry "
                     f"({'timeout' if response is None else 'not a central image'})")
        for line in describe_central(values):
            print(line)
        return

    if args.peer:
        response = read_report(path, args.timeout, command=0x1E)
        if args.raw and response is not None:
            print(response.hex())
        values = read_peer_link(response)
        if values is None:
            sys.exit(f"{path}: no peer-link telemetry "
                     f"({'timeout' if response is None else 'not a peer-link image'})")
        for line in describe_peer_link(values):
            print(line)
        return

    if args.fault:
        elf = args.elf or os.path.join(
            os.path.dirname(os.path.abspath(__file__)),
            "..", "build", "cirno_usb_dap_native_runtime_vcp.elf")
        symbols = load_symbols(elf) if args.elf or os.path.exists(elf) else []
        for index in range(args.loop):
            if index:
                import time
                time.sleep(args.interval)
            response = read_report(path, args.timeout, command=0x13)
            if args.raw and response is not None:
                print(response.hex())
            record = read_fault(response)
            if record is None:
                print(f"{path}: no crash record "
                      f"({'timeout' if response is None else 'record never written'})")
                continue
            for line in describe_fault(record, symbols):
                print(line)
            if index + 1 < args.loop:
                print()
        return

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
