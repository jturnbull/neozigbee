"""Offline neoHub pipe tests using synthetic nodes and payloads."""
from io import BytesIO
import unittest
from unittest.mock import Mock

from adapter import serve


class FragmentedPipe(BytesIO):
    def read(self, size):
        return super().read(min(size, 1))

    def write(self, data):
        return super().write(data[:2])


class AdapterTests(unittest.TestCase):
    node = 0x1234
    status = bytes.fromhex("05 34 12 01")

    def setUp(self):
        self.out = FragmentedPipe()
        self.out.flush = Mock()

    def test_six_reads_across_fragmented_streams(self):
        # Golden response lengths from the 2218 ARM replay.
        lengths = {1: 60, 2: 55, 3: 55, 4: 55, 5: 31, 6: 38, 7: 38, 8: 38, 9: 22, 10: 65}
        requests = bytearray()
        responses = bytearray()
        data = {}
        for selector, length in lengths.items():
            requests.extend([5, 0x34, 0x12, selector])
            responses.extend([1, length, 0x34, 0x12, selector, 0])
            payload = bytes(range(selector, selector + length - 6))
            data[256 + selector] = payload
            responses.extend(payload)
        count = serve(FragmentedPipe(requests), self.out, self.node, data.pop)
        self.assertEqual(count, 10)
        self.assertEqual(self.out.flush.call_count, 10)
        self.assertEqual(self.out.getvalue(), responses)
        self.assertFalse(data)

    def test_repeated_read_uses_fresh_data(self):
        source = Mock(side_effect=[b"a" * 54, b"b" * 54])
        serve(BytesIO(self.status * 2), self.out, self.node, source)
        header = bytes.fromhex("01 3c 34 12 01 00")
        self.assertEqual(self.out.getvalue(), header + b"a" * 54 + header + b"b" * 54)

    def test_invalid_node_configuration(self):
        for node in (0, -1, True, 1.0, "1", 0xFFF8, 0xFFFF, 0x10000):
            with self.subTest(node=node), self.assertRaises(ValueError):
                serve(BytesIO(), self.out, node, self.fail)

    def test_reject_before_reading_source(self):
        for frame in ("04", "01", "05 12 34 01", "05 ff ff 01",
                      "05 34 12 00", "05 34 12 0b", "05 34 12 ff"):
            stream = BytesIO(bytes.fromhex(frame) + self.status)
            with self.subTest(frame=frame), self.assertRaises(ValueError):
                serve(stream, self.out, self.node, self.fail)
            self.assertEqual(stream.read(), self.status)
        self.assertEqual(self.out.getvalue(), b"")

    def test_eof_at_each_boundary(self):
        self.assertEqual(serve(BytesIO(), self.out, self.node, self.fail), 0)
        for length in (1, 2, 3):
            with self.subTest(length=length), self.assertRaises(EOFError):
                serve(BytesIO(self.status[:length]), self.out, self.node, self.fail)
        self.assertEqual(self.out.getvalue(), b"")

    def test_reject_bad_data_and_propagate_timeout(self):
        for data in (None, "x" * 54, b"", bytes(53), bytes(55)):
            with self.subTest(data=data), self.assertRaises(ValueError):
                serve(BytesIO(self.status), self.out, self.node, Mock(return_value=data))
        with self.assertRaises(TimeoutError):
            serve(BytesIO(self.status), self.out, self.node, Mock(side_effect=TimeoutError))
        self.assertEqual(self.out.getvalue(), b"")

    def test_stalled_writer_aborts_stream(self):
        self.out.write = Mock(return_value=0)
        source = Mock(return_value=bytes(54))
        with self.assertRaises(OSError):
            serve(BytesIO(self.status * 2), self.out, self.node, source)
        source.assert_called_once_with(257)
        self.out.flush.assert_not_called()


if __name__ == "__main__":
    unittest.main()
