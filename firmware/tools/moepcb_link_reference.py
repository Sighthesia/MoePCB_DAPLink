"""Reference implementation of the MoEPCB wireless frame protocol.

The connection-reset flag starts a new receiver sequence generation and the
flagged frame is accepted as the first NEW frame. Link lifecycle code can use
SequenceState.reset() when the connection event itself is the generation
boundary.
"""

from dataclasses import dataclass


MOEPCB_LINK_VERSION = 0x01
MOEPCB_LINK_MAX_PAYLOAD = 192
MOEPCB_LINK_MAX_FRAME = 202
SOF = b"MP"

SEQUENCE_STALE = -1
SEQUENCE_DUPLICATE = 0
SEQUENCE_NEW = 1
MOEPCB_LINK_FLAG_CONNECTION_RESET = 0x80
SEQUENCE_CONNECTION_RESET = MOEPCB_LINK_FLAG_CONNECTION_RESET


def crc16_ccitt_false(data: bytes) -> int:
    """Return CRC-16/CCITT-FALSE: init FFFF, poly 1021, no reflection."""
    crc = 0xFFFF
    for byte in data:
        crc ^= byte << 8
        for _ in range(8):
            if crc & 0x8000:
                crc = ((crc << 1) ^ 0x1021) & 0xFFFF
            else:
                crc = (crc << 1) & 0xFFFF
    return crc


@dataclass(frozen=True)
class Frame:
    version: int
    frame_type: int
    flags: int
    sequence: int
    payload: bytes


def encode_frame(frame: Frame) -> bytes:
    if frame.version != MOEPCB_LINK_VERSION:
        raise ValueError("unsupported version")
    if not 0 <= frame.frame_type <= 0xFF:
        raise ValueError("frame type out of range")
    if not 0 <= frame.flags <= 0xFF:
        raise ValueError("flags out of range")
    if not 0 <= frame.sequence <= 0xFF:
        raise ValueError("sequence out of range")
    if len(frame.payload) > MOEPCB_LINK_MAX_PAYLOAD:
        raise ValueError("payload too large")

    body = bytes((frame.version, frame.frame_type, frame.flags,
                  frame.sequence))
    body += len(frame.payload).to_bytes(2, "little") + frame.payload
    return SOF + body + crc16_ccitt_false(body).to_bytes(2, "little")


def decode_frame(encoded: bytes) -> Frame:
    if len(encoded) < 10 or encoded[:2] != SOF:
        raise ValueError("invalid frame")
    if encoded[2] != MOEPCB_LINK_VERSION:
        raise ValueError("unsupported version")
    payload_len = int.from_bytes(encoded[6:8], "little")
    if payload_len > MOEPCB_LINK_MAX_PAYLOAD:
        raise ValueError("payload too large")
    expected_len = 10 + payload_len
    if len(encoded) != expected_len:
        raise ValueError("invalid frame length")
    body = encoded[2:-2]
    actual_crc = int.from_bytes(encoded[-2:], "little")
    if crc16_ccitt_false(body) != actual_crc:
        raise ValueError("crc mismatch")
    return Frame(encoded[2], encoded[3], encoded[4], encoded[5],
                 bytes(encoded[8:-2]))


class Parser:
    """Incremental parser that can recover from arbitrary byte-stream noise."""

    def __init__(self):
        self._buffer = bytearray()
        self.length_errors = 0
        self.version_errors = 0
        self.crc_errors = 0

    def feed(self, data: bytes):
        self._buffer.extend(data)
        frames = []
        while True:
            sof_index = self._buffer.find(SOF)
            if sof_index < 0:
                if self._buffer[-1:] == SOF[:1]:
                    del self._buffer[:-1]
                else:
                    self._buffer.clear()
                break
            if sof_index:
                del self._buffer[:sof_index]
            if len(self._buffer) < 8:
                break
            if self._buffer[2] != MOEPCB_LINK_VERSION:
                self.version_errors += 1
                self._resync_buffer()
                continue
            payload_len = int.from_bytes(self._buffer[6:8], "little")
            if payload_len > MOEPCB_LINK_MAX_PAYLOAD:
                self.length_errors += 1
                self._resync_buffer()
                continue
            frame_len = 10 + payload_len
            if len(self._buffer) < frame_len:
                break
            candidate = bytes(self._buffer[:frame_len])
            del self._buffer[:frame_len]
            try:
                frames.append(decode_frame(candidate))
            except ValueError as exc:
                if str(exc) == "crc mismatch":
                    self.crc_errors += 1
                else:
                    self.length_errors += 1
                self._buffer = bytearray(self._next_sof_suffix(candidate)) + self._buffer
        return frames

    def _resync_buffer(self):
        """Drop through the next SOF, retaining a trailing 0x4D prefix."""
        next_sof = self._buffer.find(SOF, 1)
        if next_sof >= 0:
            del self._buffer[:next_sof]
        elif self._buffer[-1:] == SOF[:1]:
            self._buffer[:] = self._buffer[-1:]
        else:
            self._buffer.clear()

    @staticmethod
    def _next_sof_suffix(candidate: bytes) -> bytes:
        next_sof = candidate.find(SOF, 1)
        if next_sof >= 0:
            return candidate[next_sof:]
        if candidate.endswith(SOF[:1]):
            return candidate[-1:]
        return b""


class SequenceState:
    def __init__(self, generation=0):
        self.generation = generation
        self.initialized = False
        self.last_sequence = 0

    def reset(self):
        """Start a new connection generation and clear the sequence window."""
        self.generation += 1
        self.initialized = False
        self.last_sequence = 0

    def accept(self, sequence: int, flags=0, generation=None):
        if not 0 <= sequence <= 0xFF:
            raise ValueError("sequence out of range")
        if generation is not None and generation != self.generation:
            self.generation = generation
            self.initialized = False
        if (flags & SEQUENCE_CONNECTION_RESET and
                (not self.initialized or sequence != self.last_sequence)):
            self.reset()
        if not self.initialized:
            self.last_sequence = sequence
            self.initialized = True
            return SEQUENCE_NEW
        delta = (sequence - self.last_sequence) & 0xFF
        if delta == 0:
            return SEQUENCE_DUPLICATE
        if delta < 0x80:
            self.last_sequence = sequence
            return SEQUENCE_NEW
        return SEQUENCE_STALE
