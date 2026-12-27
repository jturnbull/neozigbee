"""Guard the isolated application's write and heartbeat framing."""
from io import BytesIO
import unittest
from unittest.mock import Mock

from adapter import serve


class Changes(unittest.TestCase):
    read = bytes.fromhex("05 34 12 01")
    change = bytes.fromhex("04 47 34 12 01 0d 02 15 05") + bytes([0xaa]) * 62
    before = bytes(54)
    after = before[:13] + bytes([21, 5]) + before[15:]

    def test_confirmed_target(self):
        source = Mock(side_effect=[self.before, self.after])
        stream = BytesIO(self.read + b"\x14" + self.change)
        out = BytesIO()
        self.assertEqual(serve(stream, out, 0x1234, source, writes=True), 2)
        self.assertEqual(out.getvalue(), bytes.fromhex("01 3c 34 12 01 00") + self.before +
                         bytes.fromhex("14 03 03 00 3c 34 12 01 00") + self.after)
        source.assert_called_with(257, offset=13, value=b"\x15\x05", before=self.before)

    def test_radio_leave_is_consumed_without_forwarding(self):
        stream = BytesIO(b"\x0f" + bytes(10) + b"\x14" + self.read)
        out = BytesIO()
        source = Mock(return_value=self.before)
        self.assertEqual(serve(stream, out, 0x1234, source), 1)
        self.assertEqual(out.getvalue(), bytes.fromhex("14 03 03 01 3c 34 12 01 00") + self.before)
        source.assert_called_once_with(257)

    def test_timer_edits_rejected_even_with_baseline(self):
        for selector in range(6, 10):
            source = Mock(return_value=bytes(16 if selector == 9 else 32))
            read = self.read[:3] + bytes([selector])
            request = bytes([4, 67, 0x34, 0x12, selector, 0, 12]) + bytes(60)
            with self.assertRaises(ValueError):
                serve(BytesIO(read + request), BytesIO(), 0x1234, source, writes=True)
            source.assert_called_once_with(256 + selector)

    def test_configuration_write_is_declined_without_publish(self):
        out = BytesIO()
        frame = bytes([4, 71, 0x34, 0x12, 10, 54, 4]) + bytes(64)
        serve(BytesIO(frame + b"\x14"), out, 0x1234, self.fail, writes=True)
        self.assertEqual(out.getvalue(), bytes.fromhex("00 06 34 12 0a 86 14 03 03"))

    def test_optional_radio_blocks_and_mode_change(self):
        out = BytesIO()
        mode = bytes([4, 71, 0x34, 0x12, 1, 6, 1]) + bytes(64)
        probes = bytes.fromhex("05 34 12 0f 05 34 12 10")
        serve(BytesIO(probes + mode + b"\x14"), out, 0x1234, self.fail, writes=True)
        self.assertEqual(out.getvalue(), bytes.fromhex(
            "01 06 34 12 0f 86 01 06 34 12 10 86 00 06 34 12 01 86 14 03 03"))

    def test_startup_offset_45_is_consumed_without_writing(self):
        out = BytesIO()
        frame = bytes([4, 71, 0x34, 0x12, 1, 45, 1]) + bytes(64)
        serve(BytesIO(frame + b"\x14"), out, 0x1234, self.fail, writes=True)
        self.assertEqual(out.getvalue(), bytes.fromhex("00 06 34 12 01 86 14 03 03"))

    def test_no_prior_read(self):
        with self.assertRaises(ValueError):
            serve(BytesIO(self.change), BytesIO(), 0x1234, self.fail, writes=True)

    def test_unconfirmed_change(self):
        out = BytesIO()
        with self.assertRaises(ValueError):
            serve(BytesIO(self.read + self.change), out, 0x1234,
                  Mock(return_value=self.before), writes=True)
        self.assertEqual(len(out.getvalue()), 60)

    def test_bad_size_node_block_offset_or_inner_length(self):
        for i, value in ((1, 9), (2, 1), (4, 11), (5, 1), (6, 3)):
            data = bytearray(self.change)
            data[i] = value
            source = Mock(return_value=self.before)
            with self.subTest(position=i), self.assertRaises(ValueError):
                serve(BytesIO(self.read + data), BytesIO(), 0x1234, source, writes=True)
            source.assert_called_once_with(257)
