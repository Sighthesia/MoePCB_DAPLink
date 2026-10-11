#!/usr/bin/env python3
"""check_cfg_desc.py - validate a built probe image's USB configuration descriptor.

Why this exists
---------------
The composite configuration descriptor in dap/usb_hid_probe_desc.c is hand
counted, and its wTotalLength is the number the host trusts. Get it wrong and
enumeration fails on the host with a "descriptor error" that names nothing
useful -- the kind of failure that sends you looking at the SWD pins instead of
at the byte you miscounted. The same is true of every interface, endpoint and
string index once three interfaces share one descriptor.

So this walks the descriptor the way a host does and reports anything that is
structurally wrong, before the image is ever flashed. It reads the bytes out of
a built ELF, not out of the C source, so it checks what actually ships.

Usage:
    check_cfg_desc.py firmware/build/cirno_usb_dap_native_runtime_vcp.elf
    check_cfg_desc.py --quiet firmware/build/cirno_usb_dap_native_runtime.elf

Exit status 0 when every check passes, 1 otherwise.

Reference: USB 2.0 section 9, CDC Subclass Specification 1.2 (PSTN1200)
section 6.3, WCH's own SimulateCDC-HID descriptor in the pinned SDK
(openwch/ch32v20x EVT/EXAM/USB/USBFS/DEVICE/SimulateCDC-HID).
"""

import argparse
import sys

from elftools.elf.elffile import ELFFile
from elftools.elf.sections import SymbolTableSection

# Descriptors we know how to find, in the order the device serves them.
KNOWN_DESCRIPTORS = (
    "MyDevDescr",
    "MyCfgDescr",
    "MyLangDescr",
    "MyManuInfo",
    "MyProdInfo",
    "MySerNumInfo",
    "MyDapV2Info",
    "MyCdcInfo",
    "MyHIDReportDesc",
)

DESC_DEVICE = 0x01
DESC_CONFIG = 0x02
DESC_STRING = 0x05
DESC_INTERFACE = 0x04
DESC_ENDPOINT = 0x05
DESC_HID = 0x21
DESC_CS_INTERFACE = 0x24
DESC_IAD = 0x0B

CS_HEADER = 0x00
CS_CALL_MANAGEMENT = 0x01
CS_ACM = 0x02
CS_UNION = 0x06

# The CH32V208 USBFS block has exactly these.
MAX_ENDPOINTS = 8
MAX_EP0_PACKET = 64

CLASS_HID = 0x03
CLASS_CDC_COMM = 0x02
CLASS_CDC_DATA = 0x0A
SUBCLASS_ACM = 0x02


class Report:
    def __init__(self):
        self.errors = []
        self.notes = []

    def error(self, msg):
        self.errors.append(msg)

    def note(self, msg):
        self.notes.append(msg)

    def ok(self, msg):
        self.notes.append("ok: " + msg)


def load_symbols(path):
    """Return {name: bytes} for every known descriptor the ELF defines."""
    out = {}
    with open(path, "rb") as handle:
        elf = ELFFile(handle)
        symtab = elf.get_section_by_name(".symtab")
        if not isinstance(symtab, SymbolTableSection):
            raise SystemExit("%s has no .symtab; is it stripped?" % path)
        wanted = set(KNOWN_DESCRIPTORS)
        for sym in symtab.iter_symbols():
            name = sym.name
            if name not in wanted or sym["st_size"] == 0:
                continue
            if sym["st_shndx"] == "SHN_UNDEF":
                continue
            sec = elf.get_section(sym["st_shndx"])
            if sec is None or not hasattr(sec, "data"):
                continue
            data = sec.data()
            start = sym["st_value"] - sec["sh_addr"]
            out[name] = data[start:start + sym["st_size"]]
    return out


def parse_string_descriptor(blob):
    """Return (text, declared_len, actual_len) or raise ValueError."""
    if len(blob) < 2:
        raise ValueError("string descriptor shorter than two bytes")
    declared = blob[0]
    if declared != len(blob):
        raise ValueError(
            "bLength says %d but the array is %d bytes: a host will read %d "
            "characters' worth of name and truncate it"
            % (declared, len(blob), max(0, (declared - 2) // 2))
        )
    text = blob[2:].decode("utf-16-le")
    if len(text) * 2 + 2 != declared:
        raise ValueError(
            "%d characters need bLength 0x%02X, not 0x%02X"
            % (len(text), len(text) * 2 + 2, declared)
        )
    return text, declared, len(blob)


def walk_config(cfg, rep):
    """Walk the configuration descriptor. Returns a description dict."""
    if len(cfg) < 9:
        rep.error("configuration descriptor is %d bytes, shorter than the 9 "
                  "a configuration descriptor header needs" % len(cfg))
        return None
    if cfg[0] != 9 or cfg[1] != DESC_CONFIG:
        rep.error("first descriptor is not a 9-byte configuration header "
                  "(bLength=%d bDescriptorType=0x%02X)" % (cfg[0], cfg[1]))
        return None

    total = cfg[2] | (cfg[3] << 8)
    num_ifaces = cfg[4]
    endpoints = {}
    interfaces = []
    iads = []

    if total != len(cfg):
        rep.error("wTotalLength is %d but the array holds %d bytes" % (total, len(cfg)))
    else:
        rep.ok("wTotalLength %d matches the array size" % total)

    if cfg[7] & 0x40:
        rep.error("self-powered bit is set in bmAttributes; this probe is "
                  "bus powered and enumerates inconsistently when it claims "
                  "otherwise")

    off = 9
    while off < len(cfg):
        if off + 2 > len(cfg):
            rep.error("descriptor at offset %d is truncated" % off)
            break
        blen = cfg[off]
        btype = cfg[off + 1]
        if blen < 2:
            rep.error("descriptor at offset %d has bLength %d, which cannot "
                      "hold even bDescriptorType" % (off, blen))
            break
        if off + blen > len(cfg):
            rep.error("descriptor at offset %d claims %d bytes but only %d "
                      "remain" % (off, blen, len(cfg) - off))
            break
        body = cfg[off:off + blen]

        if btype == DESC_INTERFACE:
            if blen != 9:
                rep.error("interface descriptor at %d has bLength %d, not 9" % (off, blen))
            else:
                iface = {
                    "number": body[2],
                    "alt": body[3],
                    "num_ep": body[4],
                    "class": body[5],
                    "subclass": body[6],
                    "protocol": body[7],
                    "iinterface": body[8],
                    "offset": off,
                    "endpoints": [],
                    "hid": False,
                    "union_sub": None,
                }
                interfaces.append(iface)

        elif btype == DESC_ENDPOINT:
            if blen != 7:
                rep.error("endpoint descriptor at %d has bLength %d, not 7" % (off, blen))
            else:
                addr = body[2]
                epnum = addr & 0x0F
                direction = "IN" if addr & 0x80 else "OUT"
                if addr & 0x70:
                    rep.error("endpoint descriptor at %d has reserved bits "
                              "set in bEndpointAddress 0x%02X" % (off, addr))
                if epnum == 0:
                    rep.error("endpoint descriptor at %d claims EP0, which only "
                              "the control pipe may use" % off)
                if epnum >= MAX_ENDPOINTS:
                    rep.error("endpoint %d at offset %d is outside the USBFS "
                              "block's %d endpoints (EP0..EP%d)"
                              % (epnum, off, MAX_ENDPOINTS, MAX_ENDPOINTS - 1))
                maxpkt = body[4] | (body[5] << 8)
                attr = body[3] & 0x03
                if epnum in endpoints:
                    rep.error("endpoint %d is claimed twice (offsets %d and %d)"
                              % (epnum, endpoints[epnum]["offset"], off))
                endpoints[epnum] = {
                    "address": addr,
                    "direction": direction,
                    "attr": attr,
                    "maxpkt": maxpkt,
                    "interval": body[6],
                    "offset": off,
                }
                if interfaces:
                    interfaces[-1]["endpoints"].append(epnum)
                else:
                    rep.error("endpoint descriptor at %d appears before any "
                              "interface descriptor" % off)

        elif btype == DESC_HID:
            if not interfaces:
                rep.error("HID descriptor at %d has no owning interface" % off)
            else:
                interfaces[-1]["hid"] = True
                numdesc = body[5]
                if numdesc != 1:
                    rep.error("HID descriptor at %d says %d subordinate "
                              "descriptors; CMSIS-DAP wants exactly one (the "
                              "report descriptor)" % (off, numdesc))

        elif btype == DESC_CS_INTERFACE:
            subtype = body[2] if blen > 2 else None
            if subtype == CS_UNION:
                if blen != 5:
                    rep.error("union descriptor at %d has bLength %d, not 5"
                              % (off, blen))
                else:
                    if not interfaces:
                        rep.error("union descriptor at %d has no owning "
                                  "interface" % off)
                    else:
                        interfaces[-1]["union_sub"] = body[4]
            elif subtype == CS_CALL_MANAGEMENT:
                if blen < 5:
                    rep.error("call management descriptor at %d is %d bytes, "
                              "too short to carry bDataInterface" % (off, blen))
                else:
                    if not interfaces:
                        rep.error("call management descriptor at %d has no "
                                  "owning interface" % off)
                    else:
                        interfaces[-1]["call_mgmt_data_iface"] = body[4]
            elif subtype == CS_ACM:
                if blen < 4:
                    rep.error("ACM descriptor at %d is %d bytes, too short to "
                              "carry bmCapabilities" % (off, blen))
            elif subtype == CS_HEADER:
                if blen != 5:
                    rep.error("CDC header descriptor at %d has bLength %d, not 5"
                              % (off, blen))
            else:
                # Found by the mutation test in this file's sibling,
                # mutate_cfg_desc.py: a corrupted subtype byte used to be
                # skipped in silence, because the walker's chain of else-ifs has
                # no default. A host sees the same thing -- it has no meaning for
                # the subtype either, so it drops the whole function. Refuse it
                # here instead of shipping a descriptor half the host ignores.
                rep.error("class-specific descriptor at %d has subtype 0x%02X, "
                          "which is not one of the functional subtypes CDC "
                          "defines (header 0x00, call management 0x01, ACM 0x02, "
                          "union 0x06)" % (off, subtype))

        elif btype == DESC_IAD:
            if blen != 8:
                rep.error("IAD at %d has bLength %d, not 8" % (off, blen))
            else:
                iads.append({
                    "first": body[2],
                    "count": body[3],
                    "class": body[4],
                    "subclass": body[5],
                    "protocol": body[6],
                    "ifunction": body[7],
                    "offset": off,
                })

        off += blen

    if off != len(cfg):
        rep.error("the descriptor walk ended at offset %d, %d bytes short of "
                  "the array" % (off, len(cfg) - off))
    else:
        rep.ok("every descriptor in the array is well formed and the walk "
               "lands exactly on the end")

    if len(interfaces) != num_ifaces:
        rep.error("bNumInterfaces says %d but the array contains %d interface "
                  "descriptors" % (num_ifaces, len(interfaces)))
    else:
        rep.ok("bNumInterfaces %d matches the %d interface descriptors"
               % (num_ifaces, len(interfaces)))

    numbers = [i["number"] for i in interfaces]
    if numbers != sorted(numbers):
        rep.error("interface numbers are not ascending: %s" % numbers)
    if len(set(numbers)) != len(numbers):
        rep.error("duplicate interface number in %s" % numbers)
    if numbers and numbers != list(range(numbers[0], numbers[0] + len(numbers))):
        rep.error("interface numbers are not contiguous from %d: %s"
                  % (numbers[0], numbers))

    for iface in interfaces:
        if len(iface["endpoints"]) != iface["num_ep"]:
            rep.error("interface %d says bNumEndpoints %d but %d endpoint "
                      "descriptors follow it"
                      % (iface["number"], iface["num_ep"],
                         len(iface["endpoints"])))
        if iface["alt"] != 0:
            rep.error("interface %d has bAlternateSetting %d; nothing in this "
                      "device offers a second setting"
                      % (iface["number"], iface["alt"]))
        if iface["iinterface"] >= len(KNOWN_DESCRIPTORS):
            rep.error("interface %d points at string index %d but only %d "
                      "string descriptors exist"
                      % (iface["number"], iface["iinterface"],
                         len(KNOWN_DESCRIPTORS)))

    for epnum, ep in endpoints.items():
        if ep["maxpkt"] > MAX_EP0_PACKET:
            rep.note("endpoint %d advertises wMaxPacketSize %d, larger than "
                     "the buffer this driver gives it (%d); check that the "
                     "two agree" % (epnum, ep["maxpkt"], MAX_EP0_PACKET))
        if ep["attr"] == 0x01 and ep["interval"] > 1:
            rep.note("endpoint %d is isochronous with bInterval %d"
                     % (epnum, ep["interval"]))
        if ep["attr"] == 0x02 and ep["interval"] != 0:
            rep.error("bulk endpoint %d has bInterval %d; the field is "
                      "ignored for bulk but should be zero"
                      % (epnum, ep["interval"]))

    return {
        "total": total,
        "num_ifaces": num_ifaces,
        "interfaces": interfaces,
        "endpoints": endpoints,
        "iads": iads,
    }


def check_cdc(desc, rep):
    """Check the serial interface as a host driver would bind it."""
    comm = [i for i in desc["interfaces"]
            if i["class"] == CLASS_CDC_COMM and i["subclass"] == SUBCLASS_ACM]
    if not comm:
        return None
    if len(comm) > 1:
        rep.error("%d CDC-ACM control interfaces; a host binds the first and "
                  "ignores the rest" % len(comm))
    ctrl = comm[0]

    data = [i for i in desc["interfaces"] if i["class"] == CLASS_CDC_DATA]
    if not data:
        rep.error("a CDC-ACM control interface exists but no CDC data "
                  "interface does, so nothing can bind it")
        return None

    if ctrl["union_sub"] is None:
        rep.error("interface %d has no union functional descriptor; cdc_acm "
                  "uses it to find the data interface" % ctrl["number"])
    elif ctrl["union_sub"] not in [d["number"] for d in data]:
        rep.error("union points at interface %d, which is not a CDC data "
                  "interface" % ctrl["union_sub"])

    call_mgmt = ctrl.get("call_mgmt_data_iface")
    if call_mgmt is not None and call_mgmt not in [d["number"] for d in data]:
        rep.error("call management points at interface %d, which is not a "
                  "CDC data interface" % call_mgmt)

    if ctrl["num_ep"] != 1:
        rep.error("CDC control interface %d declares %d endpoints; exactly one "
                  "notification pipe is expected" % (ctrl["number"], ctrl["num_ep"]))

    data_iface = data[0]
    if data_iface["num_ep"] != 2:
        rep.error("CDC data interface %d declares %d endpoints; a bulk OUT "
                  "and a bulk IN are both needed"
                  % (data_iface["number"], data_iface["num_ep"]))

    have_out = have_in = False
    for epnum in data_iface["endpoints"]:
        ep = desc["endpoints"].get(epnum)
        if ep is None:
            continue
        if ep["attr"] != 0x02:
            rep.error("CDC data endpoint %d has attributes 0x%02X, not bulk"
                      % (epnum, ep["attr"]))
        if ep["direction"] == "OUT":
            have_out = True
        else:
            have_in = True
    if not have_out:
        rep.error("CDC data interface %d has no bulk OUT endpoint, so nothing "
                  "can reach the bridge" % data_iface["number"])
    if not have_in:
        rep.error("CDC data interface %d has no bulk IN endpoint, so the "
                  "bridge cannot answer" % data_iface["number"])

    for epnum in ctrl["endpoints"]:
        ep = desc["endpoints"].get(epnum)
        if ep is not None and ep["attr"] != 0x03:
            rep.error("CDC control endpoint %d has attributes 0x%02X, not "
                      "interrupt" % (epnum, ep["attr"]))

    # Every CDC interface must sit inside an IAD, or Windows never binds it.
    covering = [a for a in desc["iads"]
                if a["first"] <= ctrl["number"] < a["first"] + a["count"]]
    if not covering:
        rep.error("CDC interfaces %d..%d are not inside any IAD; Windows' CDC "
                  "enumeration will not bind the port"
                  % (ctrl["number"], data_iface["number"]))
    else:
        iad = covering[0]
        rep.ok("interfaces %d..%d are covered by an IAD at offset %d"
               % (iad["first"], iad["first"] + iad["count"] - 1, iad["offset"]))
        if not (iad["first"] <= data_iface["number"] < iad["first"] + iad["count"]):
            rep.error("the IAD covers interface %d but not the CDC data "
                      "interface %d it needs"
                      % (iad["first"], data_iface["number"]))
        if iad["class"] != CLASS_CDC_COMM or iad["subclass"] != SUBCLASS_ACM:
            rep.error("the IAD says class 0x%02X/subclass 0x%02X but the "
                      "function it wraps is CDC-ACM (0x02/0x02)"
                      % (iad["class"], iad["subclass"]))
        if iad["ifunction"] != 0 and iad["ifunction"] >= len(KNOWN_DESCRIPTORS):
            rep.error("the IAD points at string index %d, which does not exist"
                      % iad["ifunction"])

    rep.ok("CDC-ACM interfaces %d (control) and %d (data) are structurally "
           "bindable" % (ctrl["number"], data_iface["number"]))
    return ctrl


def bcd(value):
    """Format a packed-BCD field the way the USB spec writes it.

    bcdUSB is 0x0110 for 1.10. Printing the low byte with %02d renders that as
    "16", and masking to nibbles renders it "1.00"; both look like a wrong
    descriptor rather than a wrong format. Each byte carries two decimal digits.
    """
    major = (value >> 8) & 0xFF
    minor = value & 0xFF
    text = "%d%d.%d%d" % (major >> 4, major & 0x0F, minor >> 4, minor & 0x0F)
    return text[1:] if text.startswith("0") else text


def check_device(dev, rep):
    if len(dev) != 18:
        rep.error("device descriptor is %d bytes, not 18" % len(dev))
        return
    bcd_usb = dev[2] | (dev[3] << 8)
    rep.ok("bcdUSB %s" % bcd(bcd_usb))
    if dev[7] != MAX_EP0_PACKET:
        rep.error("bMaxPacketSize0 is %d; this driver sizes USBFS_EP0_Buf at "
                  "%d and a mismatch stalls every control transfer"
                  % (dev[7], MAX_EP0_PACKET))
    if dev[4] not in (0x00, 0xEF):
        rep.note("bDeviceClass is 0x%02X; a composite device carrying an IAD "
                 "is usually 0xEF, but per-interface classes are what drivers "
                 "actually key on" % dev[4])
    vid = dev[8] | (dev[9] << 8)
    pid = dev[10] | (dev[11] << 8)
    rep.ok("idVendor 0x%04X idProduct 0x%04X" % (vid, pid))
    # Device descriptor layout: [0]=bLength [1]=type [2..3]=bcdUSB
    # [4]=class [5]=subclass [6]=protocol [7]=EP0 [8..9]=VID [10..11]=PID
    # [12..13]=bcdDevice, so the string indices live at 14/15/16 --
    # not 12/13/14 (that off-by-two silently checked bcdDevice instead
    # of the strings, and an iSerialNumber=0 never got noticed).
    for index, label in ((14, "iManufacturer"), (15, "iProduct"),
                         (16, "iSerialNumber")):
        if dev[index] != 0 and dev[index] >= len(KNOWN_DESCRIPTORS):
            rep.error("%s is %d but only %d string descriptors exist"
                      % (label, dev[index], len(KNOWN_DESCRIPTORS)))
    if dev[16] == 0:
        rep.note("iSerialNumber is 0 by design (all units share VID:PID "
                 "1a86:8019, so a fixed serial would collide); select the "
                 "probe by cmsis_dap_vid_pid, and take the UID from "
                 "`pyocd list` live instead of hard-coding it")


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("elf", help="built ELF to inspect")
    ap.add_argument("--quiet", action="store_true",
                    help="only print problems and the summary")
    args = ap.parse_args()

    try:
        syms = load_symbols(args.elf)
    except SystemExit as exc:
        print("error: %s" % exc, file=sys.stderr)
        return 1

    rep = Report()
    missing = [n for n in ("MyDevDescr", "MyCfgDescr") if n not in syms]
    if missing:
        print("error: %s does not define %s" % (args.elf, ", ".join(missing)),
              file=sys.stderr)
        return 1

    print("== %s ==" % args.elf)

    check_device(syms["MyDevDescr"], rep)

    desc = walk_config(syms["MyCfgDescr"], rep)
    if desc is not None:
        print("\ninterfaces:")
        for iface in desc["interfaces"]:
            names = {0x02: "CDC comm", 0x03: "HID", 0x0A: "CDC data",
                     0xFF: "vendor"}
            eps = ",".join("%d%s/attr%d" % (e, desc["endpoints"][e]["direction"],
                                           desc["endpoints"][e]["attr"])
                           for e in iface["endpoints"])
            print("  %d  %-9s class 0x%02X subclass 0x%02X  [%s]  iInterface %d"
                  % (iface["number"], names.get(iface["class"], "?"),
                     iface["class"], iface["subclass"], eps, iface["iinterface"]))
        print("endpoints:")
        for epnum in sorted(desc["endpoints"]):
            ep = desc["endpoints"][epnum]
            attr = {0: "control", 2: "bulk", 3: "interrupt"}.get(ep["attr"],
                                                                 "other")
            print("  EP%d %-3s %-9s wMaxPacket %d  bInterval %d"
                  % (epnum, ep["direction"], attr, ep["maxpkt"], ep["interval"]))
        for iad in desc["iads"]:
            print("IAD at %d: interfaces %d..%d, class 0x%02X"
                  % (iad["offset"], iad["first"],
                     iad["first"] + iad["count"] - 1, iad["class"]))

        cdc = check_cdc(desc, rep)
        if cdc is None and any(i["class"] == CLASS_CDC_DATA for i in desc["interfaces"]):
            rep.error("a CDC data interface exists without a matching "
                      "ACM control interface")

    print("\nstrings:")
    string_indices = {}
    for name, blob in syms.items():
        if name in ("MyCfgDescr", "MyDevDescr", "MyHIDReportDesc", "MyLangDescr"):
            continue
        if not name.startswith("My") or len(blob) < 2:
            continue
        # WCH's string arrays carry bDescriptorType 0x03 rather than the
        # STRING type 0x05. Hosts do not care -- the SETUP wValue already
        # selected STRING, so the type byte is never looked at -- and the
        # descriptor length below is what actually matters, because that one
        # does get copied. Accept both so a real error is not lost in the noise.
        if blob[1] not in (DESC_STRING, 0x03):
            rep.note("%s: bDescriptorType is 0x%02X, not STRING" % (name, blob[1]))
        try:
            text, declared, actual = parse_string_descriptor(blob)
        except ValueError as exc:
            rep.error("%s: %s" % (name, exc))
            continue
        print("  %-14s %3d bytes  %r" % (name, actual, text))
        string_indices[name] = text

    lang = syms.get("MyLangDescr")
    if lang is not None and len(lang) >= 4:
        print("  %-14s %3d bytes  LANGID 0x%04X"
              % ("MyLangDescr", len(lang), lang[2] | (lang[3] << 8)))

    # The device descriptor's string indexes are 1-based into the Lang-0 list.
    dev = syms["MyDevDescr"]
    expected = {
        1: "MyManuInfo",
        2: "MyProdInfo",
        3: "MySerNumInfo",
        4: "MyDapV2Info",
        5: "MyCdcInfo",
    }
    for index in (dev[14], dev[15], dev[16]):
        if index and index not in expected:
            rep.error("a device descriptor field uses string index %d, which "
                      "is not one of %s" % (index, sorted(expected)))
    if desc is not None:
        for iface in desc["interfaces"]:
            if iface["iinterface"] and iface["iinterface"] not in expected:
                rep.error("interface %d uses string index %d, which is not one "
                          "of %s" % (iface["number"], iface["iinterface"],
                                     sorted(expected)))
            elif iface["iinterface"]:
                if expected[iface["iinterface"]] not in syms:
                    rep.error("interface %d is named by string index %d, but "
                              "%s is not in this build"
                              % (iface["number"], iface["iinterface"],
                                 expected[iface["iinterface"]]))

    if not args.quiet:
        print("\nchecks:")
        for note in rep.notes:
            print("  " + note)

    print("")
    if rep.errors:
        for err in rep.errors:
            print("FAIL  " + err)
        print("\n%d problem(s) found in %s" % (len(rep.errors), args.elf))
        return 1
    print("PASS  %s: configuration descriptor is structurally sound" % args.elf)
    return 0


if __name__ == "__main__":
    sys.exit(main())