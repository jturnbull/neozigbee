"""Twelve-zone regression checks, including an unavailable coordinator."""

import json
from pathlib import Path
from struct import pack
from tempfile import TemporaryDirectory
from threading import Event, Thread
from time import monotonic
import unittest

from mixed.router import Router, frames, resolve, dispatch
from mixed.inventory import routes
from mixed.revision import REVISION


def read(node, selector=1):
    return pack("<BHB", 5, node, selector)


def change(node, target=16, offset=13):
    return pack("<BBHBBBBB", 4, 71, node, 1, offset, 2, target, 5) + bytes(62)


def status(target=16):
    result = bytearray(54)
    result[0], result[36] = REVISION, 12
    result[13:15] = bytes((target, 5))
    return bytes(result)


class Mixed(unittest.TestCase):
    def setUp(self):
        self.stock = []
        self.app = []
        self.requests = []
        self.router = Router(
            1, self.stock.append, self.app.append, self.exchange, writes=True
        )

    def exchange(self, command):
        self.requests.append(command)
        return status(int(command.get("target", 16)))

    def finish(self):
        while not self.router.jobs.empty():
            job = self.router.jobs.get_nowait()
            while job:
                job = self.router.process(*job)

    def setup_hold(self):
        data = bytearray(status())
        data[2], data[6], data[9] = 0x10, 0x81, 18

        def exchange(command):
            self.requests.append(command)
            if "offset" in command:
                self.assertEqual(command["before"], data.hex())
                offset = command["offset"]
                value = bytes.fromhex(command["hex"])
                data[offset : offset + len(value)] = value
            return bytes(data)

        self.router.exchange = exchange
        self.router.submit(read(1))
        self.finish()
        return data

    def test_hold_start_change_cancel(self):
        data = self.setup_hold()
        for hours, temp in [(2, 24), (2, 23), (1, 0x96), (0, 18)]:
            enabled = int(bool(hours))
            fields = bytes([hours, 0, temp])
            edit = bytes.fromhex("04 47 01 00 01 07 03") + fields + bytes(61)
            bit = bytes([6, 1, 0, 1, 2, 7, enabled])
            for frame in frames(bytearray(), edit + bit):
                dispatch(frame, {1: self.router}, self.fail, self.app.append)
            self.finish()
            self.assertEqual(data[7:10], fields)
            self.assertEqual(data[2], 0x10 | (enabled << 7))
            self.assertEqual(self.app[-2][:6], bytes.fromhex("00 3c 01 00 01 00"))
            self.assertEqual(self.app[-1], bytes.fromhex("00 3c 01 00 01 00") + data)

    def test_hold_rejects_unsafe_changes(self):
        for raw in ("02001f", "003c17", "640017", "02009e", "020000"):
            self.setup_hold()
            count = len(self.requests)
            self.router.submit(bytes.fromhex("04470100010703" + raw) + bytes(61))
            self.finish()
            self.assertFalse(any("offset" in r for r in self.requests[count:]))
            self.assertNotEqual(self.app[-1][5], 0)
        for raw in ("06010001020400", "06010001020702", "06010001020701"):
            self.setup_hold()
            count = len(self.requests)
            self.router.submit(bytes.fromhex(raw))
            self.finish()
            self.assertFalse(any("offset" in r for r in self.requests[count:]))
            self.assertNotEqual(self.app[-1][5], 0)

    def test_hold_failed_readback_stops_activation(self):
        data = self.setup_hold()
        self.router.exchange = lambda command: bytes(data)
        self.router.submit(bytes.fromhex("04470100010703020018") + bytes(61))
        self.router.submit(bytes.fromhex("06010001020701"))
        self.finish()
        self.assertEqual([r[5] for r in self.app[-2:]], [1, 0x86])
        self.assertFalse(self.router.baseline)

    def test_inventory(self):
        with TemporaryDirectory() as directory:
            root = Path(directory)
            zones = {f"Zone {n}": n for n in range(1, 13)}
            rows = {str(n): [100 + n, str(200 + n)] for n in zones.values()}
            table = {"devices": rows, "revdev": {str(v[0]): k for k, v in rows.items()}}
            (root / "zones").write_text(json.dumps(zones))
            (root / "devices").write_text(json.dumps(table))
            args = (root, "Zone 1", "0xc9", zones)
            self.assertEqual(resolve(*args), 101)
            migrated = {name: f"0x{200 + n:016x}" for name, n in zones.items()}
            self.assertEqual(set(routes(root, zones, migrated)), set(range(101, 113)))
            for slot in (1, 2):
                with self.assertRaises(ValueError):
                    resolve(root, f"Zone {slot}", "0xff", zones)
            rows["2"][0] = 101
            (root / "devices").write_text(json.dumps(table))
            with self.assertRaises(ValueError):
                resolve(*args)

    def test_all_zones_migrated(self):
        routers = {
            i: Router(i, self.fail, self.app.append, self.exchange, writes=True)
            for i in [1, 2]
        }
        for frame in (read(2), change(1), read(1), change(1, 18), b"\x14"):
            dispatch(frame, routers, None, self.app.append)
        self.assertEqual(self.app.pop(), b"\x14\x03\x03")
        for router in routers.values():
            while not router.jobs.empty():
                router.process(*router.jobs.get_nowait())
        self.assertEqual([r[5] for r in self.app], [134, 0, 0, 0])
        self.assertEqual([r[2] for r in self.app], [1, 1, 1, 2])
        self.assertEqual(self.app[2][19:21], bytes([18, 5]))

    def programme(self, heat=True, six=False, fail=None):
        from adapter import BLOCK_SIZES

        zone = self.setup_hold()
        zone[6] = 64 + heat + 4 * six
        blocks = {257: zone}
        start = 258 if heat else 262
        frames = []
        for block in range(start, start + 4):
            blocks[block] = bytearray(BLOCK_SIZES[block])
            days = 1 if block == start + 3 else 2
            if six:
                row = (
                    bytes.fromhex("0500150800130c00120d0015") * days
                    + bytes(6 * days + 1)
                    + bytes.fromhex("110016160010") * days
                )
            elif heat:
                row = bytes.fromhex("061e94080010110015160010") * days
            else:
                row = bytes.fromhex("060008000c000d001000110013001500") * days
            frames.append(
                pack("<BBHBBB", 4, 67, 1, block - 256, 0, len(row))
                + row.ljust(60, b"\0")
            )

        def exchange(cmd):
            b = blocks[cmd["block"]]
            if "offset" in cmd:
                self.assertEqual(cmd["before"], b.hex())
                data = bytes.fromhex(cmd["hex"])
                b[: len(data)] = data
                if cmd["block"] == 260 and any(data) and fail:
                    if fail == "concurrent":
                        blocks[258][0] = 11
                    raise TimeoutError()
            return bytes(b)

        self.router.exchange = exchange
        return frames, blocks

    def test_week(self):
        for heat, six in [(True, False), (True, True), (False, False)]:
            frames, blocks = self.programme(heat, six)
            for f in frames:
                self.router.submit(f)
            self.finish()
            for f, r in zip(frames, self.app[-4:]):
                self.assertEqual(r[5], 0)
                self.assertEqual(r[6:], blocks[256 + f[4]])
                self.assertEqual(r[6 : 6 + f[6]], f[7 : 7 + f[6]])

    def test_incomplete_or_invalid_week(self):
        frames, blocks = self.programme()
        for group in [
            frames[1:],
            frames[:1] + [read(1)] + frames[1:],
            frames[:3] + [frames[3][:7] + bytes([25]) + frames[3][8:]],
        ]:
            for f in group:
                self.router.submit(f)
            self.finish()
            self.assertNotEqual(self.app[-1][5], 0)
            self.assertFalse(any(any(b) for k, b in blocks.items() if k != 257))

    def test_week_recovery(self):
        for failure in ("timeout", "concurrent"):
            frames, blocks = self.programme(fail=failure)
            for f in frames:
                self.router.submit(f)
            self.router.submit(bytes.fromhex("04470100012d0105") + bytes(63))
            self.finish()
            self.assertTrue(all(r[5] for r in self.app[-5:]))
            self.assertEqual(blocks[258][0], 11 if failure == "concurrent" else 0)
            self.assertFalse(any(any(blocks[k]) for k in (259, 260, 261)))
            self.assertEqual(blocks[257][45], 0)

    def test_clock_sync_cannot_revive_stale_heating_overrides(self):
        frame = bytes.fromhex("044701000a360410203040") + bytes(60)
        for version in (37, 38, 39, 40):
            for heat in (False, True):
                zone = self.setup_hold()
                zone[0], zone[6] = version, 64 + heat
                self.router.submit(read(1))
                self.finish()
                calls = []

                def exchange(command):
                    calls.append(command)
                    data = bytearray(59)
                    if "offset" in command:
                        data[54:58] = bytes.fromhex(command["hex"])
                    return bytes(data)

                self.router.exchange = exchange
                self.router.submit(frame)
                self.finish()
                unsafe = version < 40 and heat
                self.assertEqual(self.app[-1][5], 134 if unsafe else 0)
                self.assertEqual(len(calls), 0 if unsafe else 2)

    def test_clock_report_after_poll(self):
        clock = bytes(range(59))
        for version in (37, 38, 39, 40):
            for heat in (False, True):
                zone = bytearray(status())
                zone[0], zone[6] = version, 64 + heat
                self.router.exchange = lambda cmd: bytes(zone) if cmd["block"] == 257 else clock
                self.router.clock_pending = True
                self.app.clear()
                self.router.submit(read(1))
                self.router.submit(read(1))
                self.finish()
                self.assertEqual([f[0] for f in self.app],
                                 [1, 7, 1] if version == 40 or not heat else [1, 1])
                if len(self.app) == 3:
                    self.assertEqual(self.app[1], bytes.fromhex("07 41 01 00 0a 00") + clock)

    def test_report_retries_after_clock_read_failure(self):
        clocks = iter([b"", bytes(59)])
        self.router.exchange = lambda cmd: status() if cmd["block"] == 257 else next(clocks)
        self.router.clock_pending = True
        self.router.submit(read(1))
        self.finish()
        self.assertTrue(self.router.clock_pending)
        self.router.submit(read(1))
        self.finish()
        self.assertEqual([f[0] for f in self.app], [1, 1, 7])
        self.assertFalse(self.router.clock_pending)

    def test_timer_cancel(self):
        data = self.setup_hold()
        data[6], data[2] = 64, 144
        self.router.submit(bytes.fromhex("04470100010703000000") + bytes(61))
        self.router.submit(bytes.fromhex("06010001020701"))
        self.finish()
        self.assertEqual(data[2], 16)

    def test_interleaved_zone_traffic(self):
        ordinary = [
            frame for node in range(2, 13) for frame in (read(node), change(node))
        ]
        for frame in [read(1), *ordinary, change(1, 17)]:
            self.router.submit(frame)
        self.assertEqual(self.stock, ordinary)
        self.finish()
        self.assertEqual(
            self.requests,
            [{"block": 257}, {"block": 257, "target": 17.5, "before": status().hex()}],
        )
        self.assertEqual(self.app[1], bytes.fromhex("00 3c 01 00 01 00") + status(17))

    def test_stalled_pilot_does_not_stall_radio(self):
        started, release = Event(), Event()

        def offline(_):
            started.set()
            release.wait(3)
            raise TimeoutError

        self.router.exchange = offline
        self.router.submit(read(1))
        thread = Thread(target=self.finish)
        thread.start()
        try:
            self.assertTrue(started.wait(1))
            stock = [read(n) for n in range(2, 13)] + [b"\x14"]
            for frame in stock:
                self.router.submit(frame)
            self.router.deliver(b"\x12\x03\x13")
            self.assertEqual(self.app, [b"\x12\x03\x13"])
            self.assertEqual(self.stock, stock)
        finally:
            release.set()
            thread.join(1)
        self.assertEqual(self.app[-1], bytes.fromhex("01 06 01 00 01 01"))

    def test_no_unsafe_edits(self):
        self.router.submit(change(1))
        self.finish()
        self.router.submit(read(1))
        self.finish()
        for frame in (change(1, 31), change(1, offset=45), read(1, 15)):
            self.router.submit(frame)
        self.finish()
        self.router.process(monotonic() - 12, change(1))
        self.assertEqual(self.requests, [{"block": 257}])
        self.assertEqual(self.stock, [])
        self.assertEqual([r[5] for r in self.app], [134, 0, 134, 134, 134, 1])

    def test_fragmentation(self):
        requests = [
            read(1),
            change(2),
            b"\x14",
            bytes([10, 3, 1, 2, 3]),
            bytes([15]) + bytes(10),
            bytes([18, 19]),
        ]
        replies = [
            b"\x12\x03\x13",
            b"\x14\x03\x03",
            bytes.fromhex("01 3c 01 00 01 00") + status(),
        ]
        for items, direction in ((requests, False), (replies, True)):
            data = b"".join(items)
            for n in range(1, len(data) + 1):
                buf = bytearray()
                self.assertEqual(
                    [
                        f
                        for i in range(0, len(data), n)
                        for f in frames(buf, data[i : i + n], replies=direction)
                    ],
                    items,
                )
                self.assertFalse(buf)
        for bad in [b"\x04\x01", b"\xff"]:
            with self.assertRaises(ValueError):
                list(frames(bytearray(), bad))
