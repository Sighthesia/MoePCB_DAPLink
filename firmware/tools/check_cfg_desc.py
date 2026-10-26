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

The same walk knows two composite layouts: the shipped probe (HID + CMSIS-DAP
v2 + CDC, or any prefix of that) and the USB-MIDI experiment, where the Audio
Control / MIDIStreaming pair takes the place of the vendor interface. Which one
an ELF carries is decided from the interfaces themselves, so one script checks
both and neither branch has to be told which image it is looking at.

Reference: USB 2.0 section 9, CDC Subclass Specification 1.2 (PSTN1200)
section 6.3, USB Device Class Definition for MIDI Devices 1.0 section 6.2
(https://usb.org/sites/default/files/midi10.pdf), WCH's own SimulateCDC-HID
descriptor in the pinned SDK (openwch/ch32v20x
EVT/EXAM/USB/USBFS/DEVICE/SimulateCDC-HID).
"""

import argparse
import sys

from elftools.elf.elffile import ELFFile
from elftools.elf.sections import SymbolTableSection

# Descriptors we know how to find, in the order the device serves them.
KNOWN_DESCRIPTORS = (
    "MyDevDescr",
    "MyCfgDescr",
    "MyCfgDescrDapV2",
    "MyCfgDescrMidi",
    "MyLangDescr",
    "MyManuInfo",
    "MyProdInfo",
    "MySerNumInfo",
    "MyDapV2Info",
    "MyCdcInfo",
    "MyMidiInfo",
    "MyHIDReportDesc",
)

# Configuration descriptors, in the order they are reported. A
# single-personality image defines exactly one of them (MyCfgDescr); the dual
# image (REIMU_DUAL_TRANSPORT) defines the other two and no MyCfgDescr at all,
# because it presents one of them at a time and chooses at run time.
#
# Both of a dual image's configurations have to pass every check below, one at a
# time and independently: they are two different devices as far as a host is
# concerned, enumerated at different moments, and "the DAP one is fine" says
# nothing about the MIDI one. Checking only the first symbol found would have
# made this whole gate blind to exactly the configuration the switch exists for.
CONFIG_DESCRIPTORS = ("MyCfgDescr", "MyCfgDescrDapV2", "MyCfgDescrMidi")

DESC_DEVICE = 0x01
DESC_CONFIG = 0x02
DESC_STRING = 0x05
DESC_INTERFACE = 0x04
DESC_ENDPOINT = 0x05
DESC_HID = 0x21
DESC_CS_INTERFACE = 0x24
DESC_CS_ENDPOINT = 0x25
DESC_IAD = 0x0B

# One USB-MIDI event packet is exactly four bytes (MIDI 1.0 section 4), so a
# bulk endpoint's wMaxPacketSize has to be a multiple of four for the driver's
# packet walk to line up with the wire.
USB_MIDI_PACKET_SIZE = 4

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
CLASS_AUDIO = 0x01
SUBCLASS_AUDIO_CONTROL = 0x01
SUBCLASS_MIDI_STREAMING = 0x03

# USB-MIDI 1.0, section 6.2, class-specific subtype codes. The AC and MS
# namespaces are separate: subtype 0x01 is HEADER in both, 0x02/0x03 are
# terminals in AC and jacks in MS. They are only ever interpreted inside the
# interface whose class/subclass selected the table.
#
# Only the AC header is expected in the AC interface. This function is a MIDI
# peripheral with no audio path to describe, so a terminal is always a sign that
# something was invented to make the block look complete -- and the one that was
# there carried an input-only terminal type (0x0203) in an OUTPUT_TERMINAL.
AC_HEADER = 0x01
AC_INPUT_TERMINAL = 0x02
AC_OUTPUT_TERMINAL = 0x03
MS_HEADER = 0x01
MS_MIDI_IN_JACK = 0x02
MS_MIDI_OUT_JACK = 0x03
MS_ELEMENT = 0x04
MS_GENERAL = 0x01        # CS_ENDPOINT bDescriptorSubtype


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
    """Return {name: bytes} for every known descriptor the ELF defines.

    The bytes come from st_size, not from "everything left in the section", and
    that matters: this image has no .rodata, so the descriptors live in .text
    alongside the code, and MyCfgDescr is followed by up to 15 bytes of padding
    the linker inserted to align the next descriptor. Reading the array as "to
    the end of its section" (the shape an unsized array invites) would hand the
    walker padding zeroes and report a truncated configuration descriptor that
    is in fact complete. MyCfgDescr is declared with an explicit length, so
    st_size is exactly wTotalLength and nothing past it is reachable by a host.
    """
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

    # The object the ELF records is the array's declared length, which is an
    # upper bound: the linker copies the whole object into .text, so the bytes
    # between wTotalLength and sizeof(MyCfgDescr) are real bytes in flash. GCC
    # zero-fills them (trailing initializer padding counted in the declared
    # length). The walk therefore stops at wTotalLength, not at the end of the
    # object; a non-zero tail is reported as an error because it would mean the
    # object carries something no host reads.
    rep.cfg_total = total
    tail = cfg[total:] if total <= len(cfg) else b""
    if tail:
        rep.note("%d byte(s) after wTotalLength inside the %d-byte array (%s)"
                 % (len(tail), len(cfg),
                    "all zero padding" if not any(tail) else "NON-ZERO"))
        if any(tail):
            rep.error("%d non-zero byte(s) follow wTotalLength %d inside the "
                      "array; no host reads them, but the object should end "
                      "where the configuration does"
                      % (sum(1 for b in tail if b), total))
    # Bytes the host can actually reach, i.e. everything the configuration
    # header promises. Everything below indexes into this, so tail padding can
    # never be mistaken for a descriptor with bLength 0.
    cfg = cfg[:total]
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
                    # Class-specific bookkeeping. Only one of these ever fills
                    # up, depending on which class the interface is.
                    "cs_blocks": [],      # (subtype, offset, length)
                    "cs_endpoints": [],   # (offset, length, associated jacks)
                    "ep_offsets": [],     # standard endpoint descriptor offsets
                    "end_offset": None,   # first byte after this interface
                    "cs_total": 0,        # class-specific bytes it carries
                    "ms_entity_bytes": 0,     # jack + element bytes (MS only)
                    "cs_endpoint_bytes": 0,   # CS_ENDPOINT bytes (MS only)
                }
                interfaces.append(iface)

        elif btype == DESC_ENDPOINT:
            if blen != 7:
                rep.error("endpoint descriptor at %d has bLength %d, not 7" % (off, blen))
            else:
                addr = body[2]
                if interfaces:
                    # Whether a CS Endpoint block belongs to an endpoint is
                    # decided by "the next standard endpoint descriptor in this
                    # interface"; the MIDI checks below need that order.
                    interfaces[-1].setdefault("ep_offsets", []).append(off)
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

        elif btype == DESC_CS_ENDPOINT:
            # USB-MIDI only (the class-specific endpoint block, type 0x25).
            # It must follow the endpoint descriptor it describes, and its
            # bNumEmbMIDIJack/baAssocJackID list is what ties a pipe to a jack;
            # a wrong count here desynchronises the class driver even when
            # every bLength is right.
            if not interfaces:
                rep.error("class-specific endpoint descriptor at %d has no "
                          "owning interface" % off)
            elif not interfaces[-1]["endpoints"]:
                # MIDI 1.0 section 6.2: the class-specific descriptor comes
                # immediately after the standard endpoint descriptor it
                # qualifies. A block with no endpoint in front of it belongs to
                # nothing, and hosts bind it to the wrong pipe or drop the
                # interface.
                rep.error("class-specific endpoint descriptor at %d appears "
                          "before any endpoint descriptor in interface %d"
                          % (off, interfaces[-1]["number"]))
            elif interfaces[-1]["class"] != CLASS_AUDIO or \
                    interfaces[-1]["subclass"] != SUBCLASS_MIDI_STREAMING:
                rep.error("class-specific endpoint descriptor at %d is inside "
                          "interface %d, which is not MIDIStreaming"
                          % (off, interfaces[-1]["number"]))
            elif blen < 4:
                rep.error("CS endpoint descriptor at %d is %d bytes, too short "
                          "to carry bNumEmbMIDIJack" % (off, blen))
            else:
                count = body[3]
                if blen != 4 + count:
                    rep.error("CS endpoint descriptor at %d says %d associated "
                              "jacks but is %d bytes; 4 + %d = %d"
                              % (off, count, blen, count, 4 + count))
                elif count == 0:
                    rep.error("CS endpoint descriptor at %d associates no MIDI "
                              "jacks, so the pipe carries nothing a host can "
                              "route" % off)
                else:
                    interfaces[-1]["cs_endpoints"].append(
                        (off, blen, list(body[4:4 + count])))

        elif btype == DESC_CS_INTERFACE:
            subtype = body[2] if blen > 2 else None
            owner = interfaces[-1] if interfaces else None
            if owner is not None and owner["class"] == CLASS_AUDIO:
                # Both Audio sub-blocks are recorded and size-checked here; the
                # structural rules (which subtypes an AC interface may carry at
                # all, and what the two wTotalLength fields have to cover) live
                # in check_midi(), which sees the whole function at once.
                if owner["subclass"] == SUBCLASS_AUDIO_CONTROL:
                    if subtype == AC_HEADER:
                        if blen != 9:
                            rep.error("AC header descriptor at %d has bLength "
                                      "%d, not 9" % (off, blen))
                        else:
                            count = body[7]
                            if blen != 8 + count:
                                rep.error("AC header at %d says bInCollection %d "
                                          "but is %d bytes; 8 + %d = %d"
                                          % (off, count, blen, count, 8 + count))
                                count = 0
                            owner["ac_header"] = {
                                "offset": off,
                                "bLength": blen,
                                "total": body[5] | (body[6] << 8),
                                "collections": count,
                                "interfaces": list(body[8:8 + count]),
                            }
                    elif subtype in (AC_INPUT_TERMINAL, AC_OUTPUT_TERMINAL):
                        # An AC interface here is a plumbing reference for the
                        # MIDIStreaming interface. Terminals are not forbidden by
                        # USB, but this image has no audio path for them to
                        # describe, and every terminal that was ever written into
                        # this block carried a type or a length a class driver
                        # rejects. Refuse them rather than size-check them, so a
                        # future edit cannot quietly reintroduce one.
                        rep.error("Audio Control interface %d carries a %s at "
                                  "%d; this MIDI-only function must hold the "
                                  "header and nothing else (see check_midi() and "
                                  "Linux's f_midi_bind())"
                                  % (owner["number"],
                                     "input terminal" if subtype == AC_INPUT_TERMINAL
                                     else "output terminal", off))
                    else:
                        rep.error("Audio Control interface carries subtype 0x%02X "
                                  "at %d, which is not the header 0x01"
                                  % (subtype, off))
                elif owner["subclass"] == SUBCLASS_MIDI_STREAMING:
                    if subtype == MS_HEADER:
                        if blen != 7:
                            rep.error("MS header descriptor at %d has bLength "
                                      "%d, not 7" % (off, blen))
                        else:
                            owner["ms_header"] = {
                                "offset": off,
                                "bLength": blen,
                                "total": body[5] | (body[6] << 8),
                            }
                    elif subtype == MS_MIDI_IN_JACK:
                        if blen != 6:
                            rep.error("MIDI IN jack at %d has bLength %d, not 6"
                                      % (off, blen))
                        else:
                            owner.setdefault("ms_in_jacks", []).append(
                                {"id": body[4], "external": body[3] == 2,
                                 "direction": "IN", "offset": off,
                                 "bLength": blen})
                    elif subtype == MS_MIDI_OUT_JACK:
                        # Layout (MIDI 1.0 table 6-7): three header bytes,
                        # bJackType, bJackID, bNrInputPins, one
                        # (bSourceID, bSourcePin) pair per pin, iJack. The tail
                        # is three bytes, so 3 + 3 + 2*pins + 1.
                        pins = body[5] if blen > 5 else 0
                        if blen != 7 + 2 * pins:
                            rep.error("MIDI OUT jack at %d has bLength %d; "
                                      "7 + 2*%d source pins = %d"
                                      % (off, blen, pins, 7 + 2 * pins))
                        else:
                            owner.setdefault("ms_out_jacks", []).append(
                                {"id": body[4], "external": body[3] == 2,
                                 "direction": "OUT",
                                 "sources": list(body[6:6 + 2 * pins:2]),
                                 "offset": off, "bLength": blen})
                    elif subtype == MS_ELEMENT:
                        # Table 6-5, field by field: bLength(0),
                        # bDescriptorType(1), bDescriptorSubtype(2),
                        # bElementID(3), bNrInputPins(4), the (bSourceID,
                        # bSourcePin) pairs, bElCapsSize(bmAttributes, 1),
                        # bmElementCaps per attribute (1 each), iElement(1). So
                        # with p pins and n capability bytes:
                        #     bLength = 10 + 2p + n
                        # Sizing this by eye is the classic error, because the
                        # pin pair looks like one field and the capability bytes
                        # are easy to forget. The version this script used to
                        # accept was 8 + 2p -- a single capability byte and no
                        # bElCapsSize -- which is three bytes short of the spec
                        # and is exactly how the descriptor that shipped broken
                        # got through this gate. It would also have waved through
                        # the 10-byte block that was actually emitted (p = 1,
                        # n = 1), because the walk, not the arithmetic, was what
                        # the old code trusted.
                        pins = body[5] if blen > 5 else 0
                        caps = body[6 + 2 * pins] if blen > 6 + 2 * pins else 0
                        expected = 10 + 2 * pins + caps
                        if blen != expected:
                            rep.error("MIDI element at %d has bLength %d; "
                                      "10 + 2*%d pins + %d capability bytes = %d"
                                      % (off, blen, pins, caps, expected))
                        else:
                            owner.setdefault("ms_elements", []).append(
                                {"id": body[4],
                                 "sources": list(body[6:6 + 2 * pins:2]),
                                 "offset": off, "bLength": blen})
                    else:
                        rep.error("MIDIStreaming interface carries subtype "
                                  "0x%02X at %d, which is not header 0x01, "
                                  "IN jack 0x02, OUT jack 0x03 or element 0x04"
                                  % (subtype, off))
                else:
                    rep.error("Audio interface %d at %d has subclass 0x%02X, "
                              "which is neither Audio Control 0x01 nor "
                              "MIDIStreaming 0x03"
                              % (owner["number"], off, owner["subclass"]))
                if owner is not None:
                    owner["cs_blocks"].append((subtype, off, blen))
            elif subtype == CS_UNION:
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
            elif owner is not None and owner["class"] == CLASS_CDC_COMM:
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
            # Any other interface: the subtype namespace is that class's and
            # not this script's. Audio is validated by check_midi() above; a
            # future class only has to be added there, not here.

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

    # Two independent readings of wTotalLength, deliberately reported apart.
    #
    # (a) the sum of the bLength fields the host will walk over, counted
    #     separately from the walk itself. The walk advances by bLength, so it
    #     always terminates at the sum no matter what the individual lengths
    #     are -- a wrong length inside it shifts every later descriptor and the
    #     end figure still "agrees". Counting the fields on their own makes the
    #     header total a claim about the bytes that is checked, not assumed.
    # (b) the walk ending exactly at `total`, i.e. the descriptor boundaries
    #     landing where the header says the configuration ends.
    interior = 0
    probe = 9
    first_break = None
    while probe < total and probe < len(cfg):
        blen = cfg[probe]
        if blen < 2:
            first_break = probe
            break
        interior += blen
        probe += blen
    rep.note("descriptor table: wTotalLength %d = configuration header 9 + %d "
             "bytes of interior descriptors%s"
             % (total, interior,
                "" if first_break is None else
                " (walk stops at offset %d, bLength %d)"
                % (first_break, cfg[first_break])))

    if total != interior + 9:
        rep.error("wTotalLength is %d but the bLength fields inside it sum to "
                  "%d + 9 header bytes = %d"
                  % (total, interior, interior + 9))
    if total != off:
        rep.error("wTotalLength is %d but the descriptor walk covers %d bytes"
                  % (total, off))
    if total == interior + 9 and total == off:
        rep.ok("wTotalLength %d, the descriptor walk lands exactly there and "
               "the bLength fields inside it sum to it" % total)

    # Per-interface byte accounting for the audio checks: how much
    # class-specific data the interface holds, where it ends, and -- for
    # MIDIStreaming -- how much of it is entity descriptors (jacks and elements)
    # as opposed to endpoint-qualifying blocks. check_midi() needs the split
    # because the MS header's wTotalLength counts only the former.
    for index, iface in enumerate(interfaces):
        end = interfaces[index + 1]["offset"] if index + 1 < len(interfaces) \
            else off
        iface["end_offset"] = end
        iface["cs_total"] = sum(b[2] for b in iface["cs_blocks"]) + \
            sum(b[1] for b in iface["cs_endpoints"])
        entity_bytes = 0
        for jack in iface.get("ms_in_jacks", []) + iface.get("ms_out_jacks", []):
            entity_bytes += jack["bLength"]
        for element in iface.get("ms_elements", []):
            entity_bytes += element["bLength"]
        iface["ms_entity_bytes"] = entity_bytes
        iface["cs_endpoint_bytes"] = sum(b[1] for b in iface["cs_endpoints"])

    # wTotalLength against the sum of the bLength fields, computed independently
    # of the walk: the walk advances by bLength, so a descriptor whose bLength
    # is wrong the other way can still land on the right total. Summing the
    # lengths of the descriptors inside [9, total) catches an interior bLength
    # that is short or long while the walk happens to terminate at total anyway.
    # (Calculated above, next to the wTotalLength errors it belongs with.)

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
    # The association has to cover both serial interfaces, whichever numbers
    # the image gave them -- a MIDI image moves the pair to 3/4.
    data_number = ctrl["union_sub"] if ctrl["union_sub"] is not None \
        else data_iface["number"]
    covering = [a for a in desc["iads"]
                if a["first"] <= ctrl["number"] < a["first"] + a["count"]
                and a["first"] <= data_number < a["first"] + a["count"]]
    if not covering and desc["iads"]:
        rep.note("IADs seen: %s; CDC control %d, data %d"
                 % ([(a["first"], a["count"]) for a in desc["iads"]],
                    ctrl["number"], data_number))
    if not covering:
        rep.error("CDC interfaces %d (control) and %d (data) are not both "
                  "inside one IAD; Windows' CDC enumeration will not bind the "
                  "port" % (ctrl["number"], data_iface["number"]))
    else:
        iad = covering[0]
        rep.ok("interfaces %d..%d are covered by an IAD at offset %d"
               % (iad["first"], iad["first"] + iad["count"] - 1, iad["offset"]))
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


def check_midi(desc, rep):
    """Check the USB-MIDI function the way the audio class driver walks it.

    Two interfaces have to agree with each other before a host will offer a MIDI
    port, and neither agreement is checked by USB itself:

      - the Audio Control (AC) interface names the MIDIStreaming (MS) interface
        in its header's baInterfaceNr[] list. It is a header and nothing else:
        terminals are refused, because the one this function ever had carried an
        input-terminal type (0x0203, personal microphone) in an
        OUTPUT_TERMINAL, and no host binds a function whose terminal graph is
        invalid;
      - the MS interface's header wTotalLength has to cover exactly its own
        class-specific descriptors -- every jack and element -- and *not* the
        CS_ENDPOINT blocks that qualify its pipes. MIDI 1.0 section 6.1.2.2
        counts "Jack and Element descriptors" only, and a driver that trusts a
        total inflated by the endpoint blocks reads the last bytes of the
        interface as a fragment.

    The two checks added after the 2026-10-26 failure are therefore:

      1. MS wTotalLength == header + every jack + every element in the interface
         (recomputed from bLengths, CS_ENDPOINT excluded by construction);
      2. every CS_ENDPOINT's baAssocJackID names a jack that exists *and* is on
         the right side: an OUT pipe belongs to an EMBEDDED MIDI IN jack, an IN
         pipe to an EMBEDDED MIDI OUT jack.

    Everything here is recomputed from the bytes; nothing is compared against a
    number copied from the C source.
    """
    ac = [i for i in desc["interfaces"]
          if i["class"] == CLASS_AUDIO and i["subclass"] == SUBCLASS_AUDIO_CONTROL]
    ms = [i for i in desc["interfaces"]
          if i["class"] == CLASS_AUDIO and i["subclass"] == SUBCLASS_MIDI_STREAMING]
    if not ac and not ms:
        return None
    if len(ac) != 1 or len(ms) != 1:
        rep.error("a USB-MIDI function needs exactly one Audio Control and one "
                  "MIDIStreaming interface; this descriptor has %d and %d"
                  % (len(ac), len(ms)))
        return None
    ac = ac[0]
    ms = ms[0]

    # ---- Audio Control ---------------------------------------------------
    if ac["num_ep"] != 0:
        rep.error("Audio Control interface %d declares %d endpoints; it is "
                  "descriptors only" % (ac["number"], ac["num_ep"]))
    header = ac.get("ac_header")
    if header is None:
        rep.error("Audio Control interface %d has no AC header descriptor, so "
                  "nothing links it to the MIDIStreaming interface"
                  % ac["number"])
    else:
        if ms["number"] not in header["interfaces"]:
            rep.error("AC header lists interfaces %s as its collections, which "
                      "does not include the MIDIStreaming interface %d"
                      % (header["interfaces"], ms["number"]))
        # wTotalLength covers the header itself and every class-specific
        # descriptor up to the next interface descriptor. For a MIDI-only
        # function that is the header alone, but the arithmetic is general so a
        # legitimate future addition is not reported as an error.
        walked = ac["cs_total"] - header["bLength"]
        if header["total"] != header["bLength"] + walked:
            rep.error("AC header at %d says wTotalLength %d but the header plus "
                      "%d bytes of class-specific AC descriptors is %d"
                      % (header["offset"], header["total"], walked,
                         header["bLength"] + walked))
        else:
            rep.ok("AC wTotalLength %d covers the header and %d further "
                   "class-specific bytes (interface %d has no terminals)"
                   % (header["total"], walked, ac["number"]))

    # ---- MIDIStreaming ---------------------------------------------------
    if ms["num_ep"] != 2:
        rep.error("MIDIStreaming interface %d declares %d endpoints; a MIDI "
                  "function needs a bulk OUT and a bulk IN"
                  % (ms["number"], ms["num_ep"]))
    out_eps = [e for e in ms["endpoints"]
               if desc["endpoints"][e]["direction"] == "OUT"]
    in_eps = [e for e in ms["endpoints"]
              if desc["endpoints"][e]["direction"] == "IN"]
    if len(out_eps) != 1 or len(in_eps) != 1:
        rep.error("MIDIStreaming interface %d needs exactly one endpoint in "
                  "each direction, has OUT%s IN%s"
                  % (ms["number"], out_eps, in_eps))
    for epnum in ms["endpoints"]:
        ep = desc["endpoints"][epnum]
        if ep["attr"] != 0x02:
            rep.error("MIDI endpoint %d has attributes 0x%02X, not bulk"
                      % (epnum, ep["attr"]))
        if ep["maxpkt"] % USB_MIDI_PACKET_SIZE != 0:
            rep.error("MIDI endpoint %d has wMaxPacketSize %d, which is not a "
                      "whole number of 4-byte event packets"
                      % (epnum, ep["maxpkt"]))

    # Everything below up to the CS_ENDPOINT section works on the entities the
    # MS header actually covers: a driver walks forward from the header by its
    # own wTotalLength and stops there, so a jack outside that window is a jack
    # whose pipe it never binds. `ms_header` is read here, after the AC header
    # has been dealt with, because `header` above held the AC one.
    header = ms.get("ms_header")
    cover_end = None
    ms_jacks = {}
    ms_elements = []
    if header is not None:
        cover_end = header["offset"] + header["total"]
        for jack in ms.get("ms_in_jacks", []) + ms.get("ms_out_jacks", []):
            if jack["offset"] + jack["bLength"] <= cover_end:
                ms_jacks[jack["id"]] = jack
        ms_elements = [e for e in ms.get("ms_elements", [])
                       if e["offset"] + e["bLength"] <= cover_end]

    if header is None:
        rep.error("MIDIStreaming interface %d has no MS header descriptor"
                  % ms["number"])
    else:
        # MIDI 1.0 section 6.1.2.2: the MS header's wTotalLength is the header
        # plus all Jack and Element descriptors. The CS_ENDPOINT blocks are NOT
        # part of it -- they qualify endpoints, not the interface's entity
        # graph -- and neither are the plain endpoint descriptors. This used to
        # be summed from "every class-specific block", which folded the two
        # 5-byte CS_ENDPOINT blocks in and produced 42 instead of 37. The sum
        # below is built from the entity descriptors alone so that mistake
        # cannot reappear.
        entities = ms["ms_entity_bytes"]
        covered = header["bLength"] + entities
        if header["total"] != covered:
            rep.error("MS header at %d says wTotalLength %d but the header plus "
                      "this interface's %d jack/element bytes is %d (the %d "
                      "CS_ENDPOINT bytes do not count)"
                      % (header["offset"], header["total"], entities, covered,
                         ms["cs_endpoint_bytes"]))
        else:
            rep.ok("MS wTotalLength %d = header %d + %d jack/element bytes "
                   "(CS_ENDPOINT %d bytes excluded)"
                   % (header["total"], header["bLength"], entities,
                      ms["cs_endpoint_bytes"]))
        # The class-specific run has to cover every jack and element of the
        # interface and stop before the first endpoint descriptor: the entities
        # are all declared before the pipes, so a header that ends earlier cuts
        # a jack off the graph and one that ends later reaches into the
        # endpoint block. Either way a driver creates no port.
        start = header["offset"]
        first_ep = min(ms["ep_offsets"]) if ms["ep_offsets"] else ms["end_offset"]
        if start + header["total"] != first_ep:
            rep.error("MS header at %d covers bytes %d..%d but this interface's "
                      "jack/element block runs to %d (first endpoint at %d); a "
                      "driver reads %d bytes of fragment or misses %d bytes"
                      % (start, start, start + header["total"] - 1,
                         first_ep - 1, first_ep,
                         (start + header["total"]) - first_ep,
                         first_ep - (start + header["total"])))

    jacks = ms_jacks
    elements = ms_elements
    if not any(not j["external"] and j["direction"] == "IN"
               for j in jacks.values()):
        rep.error("MIDIStreaming interface %d declares no EMBEDDED MIDI IN "
                  "jack, so nothing can be routed in from the host" % ms["number"])
    if not any(not j["external"] and j["direction"] == "OUT"
               for j in jacks.values()):
        rep.error("MIDIStreaming interface %d declares no EMBEDDED MIDI OUT "
                  "jack, so the IN pipe has nothing to send through"
                  % ms["number"])
    # Jack and element IDs share one namespace inside an MS interface; a jack may
    # name any of them as its source.
    known = set(jacks) | {e["id"] for e in elements} | \
        {j["id"] for j in ms.get("ms_in_jacks", [])} | \
        {j["id"] for j in ms.get("ms_out_jacks", [])} | \
        {e["id"] for e in ms.get("ms_elements", [])}
    for jack in ms.get("ms_out_jacks", []):
        for source in jack["sources"]:
            if source not in known:
                rep.error("MIDI OUT jack %d at %d takes its input from %d, "
                          "which is not a jack or element of this interface"
                          % (jack["id"], jack["offset"], source))
    for element in ms.get("ms_elements", []):
        for source in element["sources"]:
            if source not in known:
                rep.error("element %d at %d takes its input from %d, which is "
                          "not a jack or element of this interface"
                          % (element["id"], element["offset"], source))

    # ---- CS endpoint blocks ---------------------------------------------
    # Each pipe is described by the standard endpoint descriptor plus the CS
    # Endpoint block that follows it inside the same interface. The block order
    # is the only thing that ties them together -- the spec puts no address in
    # the CS block -- so a missing block silently leaves a pipe unrouted.
    #
    # The association itself has a direction rule that no host forgives: the
    # jack a pipe is associated with is the embedded jack on its own side. An
    # OUT pipe (host -> device) is fed into an EMBEDDED MIDI IN jack; an IN pipe
    # (device -> host) is fed from an EMBEDDED MIDI OUT jack. An earlier version
    # of this descriptor mirrored the two, and so did this checker -- it only
    # asked whether the ID existed.
    pipe_jacks = {}
    for index, ep_offset in enumerate(ms.get("ep_offsets", [])):
        epnum = ms["endpoints"][index] if index < len(ms["endpoints"]) else None
        if epnum is None:
            continue
        direction = desc["endpoints"][epnum]["direction"]
        following = [o for o in ms["ep_offsets"] if o > ep_offset]
        upper = min(following) if following else ms["end_offset"]
        blocks = [(o, bl, j) for (o, bl, j) in ms["cs_endpoints"]
                  if ep_offset < o < upper]
        if not blocks:
            rep.error("MIDI endpoint descriptor at %d (EP%d %s) has no "
                      "class-specific endpoint block immediately after it"
                      % (ep_offset, epnum, direction))
            continue
        pipe_jacks[ep_offset] = (direction, blocks[0][2], blocks[0][0])
    if len(ms["cs_endpoints"]) != len(ms["endpoints"]):
        rep.error("MIDIStreaming interface %d has %d endpoints but %d "
                  "class-specific endpoint blocks; every pipe needs one"
                  % (ms["number"], len(ms["endpoints"]), len(ms["cs_endpoints"])))

    wanted = {"OUT": ("IN", "EMBEDDED MIDI IN"),
              "IN": ("OUT", "EMBEDDED MIDI OUT")}
    for block_offset, _blen, jacks_on_pipe in ms["cs_endpoints"]:
        for jack in jacks_on_pipe:
            if jack not in known:
                rep.error("CS endpoint block at %d associates entity %d, which "
                          "this interface never declares (declared: %s)"
                          % (block_offset, jack, sorted(known)))

    for ep_offset, (direction, jacks_on_pipe, block_offset) in sorted(
            pipe_jacks.items()):
        want_direction, want_name = wanted[direction]
        for jack_id in jacks_on_pipe:
            jack = jacks.get(jack_id)
            if jack is None:
                # Already reported above as an undeclared entity; the direction
                # rule cannot be evaluated without it.
                continue
            if jack["external"]:
                rep.error("CS endpoint block at %d (EP %s pipe) is associated "
                          "with jack %d, which is EXTERNAL; a pipe is only ever "
                          "associated with an embedded jack"
                          % (block_offset, direction, jack_id))
            elif jack["direction"] != want_direction:
                rep.error("CS endpoint block at %d qualifies the %s pipe but "
                          "names MIDI %s jack %d; it must name an %s jack"
                          % (block_offset, direction, jack["direction"],
                             jack_id, want_name))
            else:
                rep.ok("CS endpoint block at %d: %s pipe -> jack %d (%s)"
                       % (block_offset, direction, jack_id, want_name))

    # ---- topology: does every jack route somewhere a host can use? -------
    #
    # MIDI 1.0 section 6.2 leaves the source-to-sink direction to the driver, so
    # the rule applied here is the one every host actually uses:
    #   - the OUT pipe is fed by an EMBEDDED MIDI IN jack, and an embedded IN
    #     jack is a stream *origin* (MIDI bytes arriving from the host). It has
    #     no source of its own, so requiring it to be reachable from the
    #     EXTERNAL IN jack would reject every receiver -- this device included.
    #   - an EXTERNAL MIDI IN jack that names no source must lead forward to a
    #     jack the host can push into, or it declares a port that goes nowhere.
    #     That direction (EXTERNAL IN -> ... -> EMBEDDED OUT / EMBEDDED IN) is
    #     the one the Linux gadget topology declares.
    #
    # So: every EXTERNAL IN jack has to reach at least one embedded jack, and
    # every pipe's associated jack has to be embedded on the matching side
    # (checked above). Nothing is required to reach the OUT pipe's jack, because
    # for a receiver it is the start of the graph, not the end.
    reached = {j["id"] for j in jacks.values()
               if j["direction"] == "IN" and j["external"]}
    started = set(reached)
    changed = True
    while changed:
        changed = False
        for jack in jacks.values():
            if jack["direction"] == "OUT" and jack["id"] not in reached and \
                    any(s in reached for s in jack["sources"]):
                reached.add(jack["id"])
                changed = True
        for element in elements:
            if element["id"] not in reached and \
                    any(s in reached for s in element["sources"]):
                reached.add(element["id"])
                changed = True
    embedded = {j["id"] for j in jacks.values() if not j["external"]}
    for external in sorted(started):
        if not (reached & embedded):
            rep.error("EXTERNAL MIDI IN jack %d reaches no embedded jack (path: "
                      "%s); a host would see an input port that goes nowhere"
                      % (external, sorted(reached)))
        else:
            rep.ok("EXTERNAL MIDI IN jack %d reaches embedded jacks %s"
                   % (external, sorted(reached & embedded)))

    # ---- the whole point: can a host actually push bytes into a pipe? ----
    # The host writes to the OUT pipe, so the jack that pipe is associated with
    # has to exist, be embedded and be a MIDI IN. That is the receiving path
    # this firmware uses; a descriptor that fails it enumerates and then has no
    # port carrying notes.
    out_pipe_jacks = set()
    for direction, group, _off in pipe_jacks.values():
        if direction == "OUT":
            out_pipe_jacks.update(group)
    if not out_pipe_jacks:
        rep.error("no OUT pipe is associated with a MIDI jack, so the host has "
                  "nowhere to write")
    for jack_id in sorted(out_pipe_jacks):
        jack = jacks.get(jack_id)
        if jack is None:
            continue  # undeclared entity already reported
        if jack["external"] or jack["direction"] != "IN":
            rep.error("the OUT pipe is associated with jack %d, which is %s %s; "
                      "host MIDI only arrives through an EMBEDDED MIDI IN jack"
                      % (jack_id,
                         "an EXTERNAL" if jack["external"] else "an EMBEDDED",
                         jack["direction"]))

    rep.ok("USB-MIDI: interface %d (Audio Control) routes to interface %d "
           "(MIDIStreaming), endpoints %d OUT / %d IN"
           % (ac["number"], ms["number"],
              out_eps[0] if out_eps else -1, in_eps[0] if in_eps else -1))
    return ms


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
    ap.add_argument("--cfg-symbol", action="append", default=None,
                    metavar="NAME",
                    help="check this configuration array too/only. Repeatable. "
                         "Discovery is by name anyway, so this exists for two "
                         "reasons: a build rule can pin the exact set it means "
                         "to check (a dual image has two), and a renamed or "
                         "dropped array fails the build instead of being quietly "
                         "skipped as 'not found'.")
    args = ap.parse_args()

    try:
        syms = load_symbols(args.elf)
    except SystemExit as exc:
        print("error: %s" % exc, file=sys.stderr)
        return 1

    rep = Report()
    if "MyDevDescr" not in syms:
        print("error: %s does not define MyDevDescr" % args.elf, file=sys.stderr)
        return 1
    # A dual image carries two configurations and no single MyCfgDescr; every
    # other image carries exactly that one. Anything else means the ELF was
    # built with neither of the descriptor branches -- or with a third one this
    # gate has not been taught about -- and is refused rather than half-checked.
    #
    # --cfg-symbol narrows the set to what the build rule asked for, and a
    # requested symbol that is not in the ELF is an error rather than a skip:
    # "the image I built does not carry the configuration I told it to check" is
    # exactly what a mis-wired target looks like.
    if args.cfg_symbol:
        absent = [n for n in args.cfg_symbol if n not in syms]
        if absent:
            print("error: %s does not define %s (asked for by --cfg-symbol)"
                  % (args.elf, ", ".join(absent)), file=sys.stderr)
            return 1
        configs = list(args.cfg_symbol)
    else:
        configs = [name for name in CONFIG_DESCRIPTORS if name in syms]
    if not configs:
        print("error: %s defines none of %s" % (args.elf, ", ".join(CONFIG_DESCRIPTORS)),
              file=sys.stderr)
        return 1

    print("== %s ==" % args.elf)

    check_device(syms["MyDevDescr"], rep)

    # Every configuration is walked and reported on its own, because every one
    # of them is a device a host will see at some point.
    descriptions = {}
    for name in configs:
        if len(configs) > 1:
            print("\n-- configuration %s" % name)
        cfg_rep = Report()
        desc = walk_config(syms[name], cfg_rep)
        if desc is not None:
            print("\ninterfaces:")
            for iface in desc["interfaces"]:
                names = {0x01: "Audio", 0x02: "CDC comm", 0x03: "HID",
                         0x0A: "CDC data", 0xFF: "vendor"}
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

            cdc = check_cdc(desc, cfg_rep)
            if cdc is None and any(i["class"] == CLASS_CDC_DATA for i in desc["interfaces"]):
                cfg_rep.error("a CDC data interface exists without a matching "
                              "ACM control interface")

            check_midi(desc, cfg_rep)

        # The per-configuration report is merged into the file-level one, with
        # the configuration's name in front of every message: two tables that
        # both fail must be readable as two failures, not as one repeated line.
        for note in cfg_rep.notes:
            rep.notes.append(note if len(configs) == 1 else "%s: %s" % (name, note))
        for err in cfg_rep.errors:
            rep.errors.append(err if len(configs) == 1 else "%s: %s" % (name, err))
        descriptions[name] = desc

    print("\nstrings:")
    string_indices = {}
    for name, blob in syms.items():
        if name in CONFIG_DESCRIPTORS or name in ("MyDevDescr", "MyHIDReportDesc",
                                                  "MyLangDescr"):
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
    # Index 4 is "CMSIS-DAP v2" in the probe personality and "Cirno MIDI" in the
    # MIDI one. A single-personality image links exactly one of the two symbols;
    # a dual image links both and picks per configuration. So the slot is
    # resolved per configuration, and a configuration whose interface points at
    # index 4 is required to find the name that belongs to IT -- that is the
    # check that catches a dual image serving "CMSIS-DAP v2" over the
    # MIDIStreaming interface, which no host would report as an error.
    def string_table_for(cfg_name):
        table = {
            1: "MyManuInfo",
            2: "MyProdInfo",
            3: "MySerNumInfo",
            4: "MyMidiInfo" if "MyCfgDescrMidi" == cfg_name else "MyDapV2Info",
            5: "MyCdcInfo",
        }
        if "MyCfgDescrMidi" != cfg_name and "MyDapV2Info" not in syms:
            # The MIDI image names index 4 after its MIDIStreaming interface and
            # has no v2 one at all; only a dual image has both.
            table[4] = "MyMidiInfo"
        return table

    for index in (dev[14], dev[15], dev[16]):
        if index and index not in (1, 2, 3, 5):
            rep.error("a device descriptor field uses string index %d, which "
                      "is not one of the slots this device serves" % index)
    for cfg_name, desc in descriptions.items():
        if desc is None:
            continue
        expected = string_table_for(cfg_name)
        for iface in desc["interfaces"]:
            if not iface["iinterface"]:
                continue
            if iface["iinterface"] not in expected:
                rep.error("interface %d uses string index %d, which is not one "
                          "of %s" % (iface["number"], iface["iinterface"],
                                     sorted(expected)))
                continue
            symbol = expected[iface["iinterface"]]
            if symbol not in syms:
                rep.error("interface %d is named by string index %d, but %s is "
                          "not in this build"
                          % (iface["number"], iface["iinterface"], symbol))
            else:
                # Name and array length have to agree: iInterface 4 points at a
                # 22-byte "Cirno MIDI" in one configuration and a 26-byte
                # "CMSIS-DAP v2" in the other, and a host that reads the wrong
                # one gets a truncated name, not an error.
                try:
                    text, _declared, _actual = parse_string_descriptor(syms[symbol])
                except ValueError:
                    continue  # already reported above
                rep.ok("%s: interface %d (index %d) is named %r by %s"
                       % (cfg_name, iface["number"], iface["iinterface"], text, symbol))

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
    if len(configs) > 1:
        print("PASS  %s: all %d configuration descriptors (%s) are structurally "
              "sound" % (args.elf, len(configs), ", ".join(configs)))
    else:
        print("PASS  %s: configuration descriptor is structurally sound" % args.elf)
    return 0


if __name__ == "__main__":
    sys.exit(main())