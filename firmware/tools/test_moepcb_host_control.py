#!/usr/bin/env python3
import importlib.util
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent
SPEC = importlib.util.spec_from_file_location("moepcb_host_control", HERE / "moepcb_host_control.py")
MODULE = importlib.util.module_from_spec(SPEC)
assert SPEC.loader is not None
SPEC.loader.exec_module(MODULE)


class HostControlTests(unittest.TestCase):
    def test_invalid_inputs_never_reach_hid(self):
        from unittest.mock import patch
        with patch.object(MODULE, "exchange") as exchange:
            for values in ((None, None, False), (7, 0, False), (0, 4, True), (True, 1, False)):
                with self.assertRaises(ValueError):
                    MODULE.set_lighting("unused", *values)
            exchange.assert_not_called()

    def test_invalid_replies(self):
        from unittest.mock import patch
        for reply in ("80650104", "8065010302", "8065010404"):
            with patch.object(MODULE, "exchange", return_value=bytes.fromhex(reply)):
                with self.assertRaises(RuntimeError):
                    MODULE.set_lighting("unused", 4, None, False)
        for mac in (bytes(6), bytes([255]) * 6):
            with patch.object(MODULE, "exchange", return_value=bytes.fromhex("806401") + mac):
                with self.assertRaises(RuntimeError):
                    MODULE.read_identity("unused")

    def test_identity_parser_extracts_mac(self):
        old = MODULE.exchange
        try:
            MODULE.exchange = lambda *_args, **_kwargs: bytes((0x80, 0x64, 1, 1, 2, 3, 4, 5, 6))
            self.assertEqual(MODULE.read_identity("unused"), bytes((1, 2, 3, 4, 5, 6)))
        finally:
            MODULE.exchange = old

    def test_lighting_parser_checks_status(self):
        old = MODULE.exchange
        try:
            MODULE.exchange = lambda *_args, **_kwargs: bytes((0x80, 0x65, 1, 4, 2))
            self.assertEqual(MODULE.set_lighting("unused", 4, 2, False), (1, 4, 2))
            MODULE.exchange = lambda *_args, **_kwargs: bytes((0x80, 0x65, 0, 0, 0))
            with self.assertRaises(RuntimeError):
                MODULE.set_lighting("unused", 4, 2, False)
        finally:
            MODULE.exchange = old

    def test_wire_exchange(self):
        from unittest.mock import patch
        with patch.object(MODULE.os, 'open', return_value=9), patch.object(MODULE.os, 'close'), \
             patch.object(MODULE.os, 'write', return_value=65) as write, \
             patch.object(MODULE.select, 'select', return_value=([9], [], [])), \
             patch.object(MODULE.os, 'read', return_value=bytes.fromhex('80 65 01 04 02')):
            self.assertEqual(MODULE.set_lighting('test', 4, None, True), (1, 4, 2))
            write.assert_called_once_with(9, bytes.fromhex('00 80 23 a5 01 04 ff 01').ljust(65, b'\0'))

    def test_wire_payload_is_bounded(self):
        self.assertEqual(MODULE.LED_CONTROL, 0x23)
        with self.assertRaises(ValueError):
            MODULE.exchange("unused", MODULE.LED_CONTROL, bytes(63))


if __name__ == "__main__":
    unittest.main()
