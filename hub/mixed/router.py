"""Route verified 2218 zones without putting stock radio traffic behind Sonoff."""

import json
import os
from pathlib import Path
from queue import Queue, Full, Empty
import select
import socket
from struct import pack, unpack_from
import sys
from threading import Lock, Thread
from time import monotonic

from adapter import BIT_MASKS, BLOCK_SIZES, confirmed, field_allowed

if __package__:
    from .revision import SUPPORTED
    from .inventory import resolve, check_mapping
else:
    from revision import SUPPORTED
    from inventory import resolve, check_mapping

# Payload counts from the 2218 hmmlx tick dispatcher. 04 includes its
# header in the count. 0a counts only the bytes after the length byte.
FIXED = {5: 4, 6: 7, 8: 2, 15: 11, 17: 1, 18: 2, 20: 1, 21: 1, 22: 3, 23: 1}


def frames(buffer, data, *, replies=False):
    buffer.extend(data)
    while buffer:
        op = buffer[0]
        if replies or op in (4, 10):
            if len(buffer) < 2:
                return
            size = buffer[1] + (2 if not replies and op == 10 else 0)
            if size < (7 if not replies and op == 4 else 2):
                raise ValueError("Invalid frame size")
        else:
            if op not in FIXED:
                raise ValueError(f"Unexpected 2218 command {op}")
            size = FIXED[op]
        if len(buffer) < size:
            return
        frame = bytes(buffer[:size])
        del buffer[:size]
        yield frame


def relay(command, path, router=None):
    with socket.socket(socket.AF_UNIX) as conn:
        conn.settimeout(8)
        conn.connect(path)
        poll = router is not None and command == {"block": 257}
        if poll:
            command = dict(command, poll=True)
        conn.sendall(json.dumps(command).encode() + b"\n")
        result = json.loads(conn.makefile("rb").readline(1024))
        if result["block"] != command["block"]:
            raise ValueError("Unexpected response")
        raw = bytes.fromhex(result["hex"])
        if len(raw) != BLOCK_SIZES[command["block"]]:
            raise ValueError("Bad reply length")
        if poll and result.get("clockChanged") is True:
            router.clock_pending = True
        return raw


FAILURES = (OSError, KeyError, TypeError, ValueError)
WEEK_FAILURES = (Empty,) + FAILURES


class UnsupportedEdit(ValueError):
    pass


def valid_level(packed, status):
    if not status[6] & 1:
        return packed in (0, 1)
    temp = (packed & 127) + (packed >> 7) / 2
    return 41 <= temp <= 86 if status[1] & 16 else 5 <= temp <= 30


def validate_week(status, values):
    heating = bool(status[6] & 1)
    if heating != (258 in values):
        raise ValueError("Wrong programme type")
    for block, data in values.items():
        days = 1 if block in (261, 265) else 2
        if not heating:
            for hour, minute in zip(data[::2], data[1::2]):
                if hour > 24 or minute >= 60 or (hour == 24 and minute):
                    raise ValueError("Invalid timer")
            continue
        six = bool(status[6] & 4)
        if len(data) != (BLOCK_SIZES[block] if six else days * 12):
            raise ValueError("Period count mismatch")
        tail = 18 * days + 1
        if six and any(data[12 * days : tail]):
            raise ValueError("Unexpected programme padding")
        for i in range(days):
            row = data[i * 12 : i * 12 + 12] + data[tail + i * 6 : tail + i * 6 + 6]
            last = -1
            for hour, minute, level in zip(row[::3], row[1::3], row[2::3]):
                if not valid_level(level, status):
                    raise ValueError("Invalid temperature")
                if (hour, minute) == (24, 0):
                    continue
                if hour >= 24 or minute >= 60 or hour * 60 + minute <= last:
                    raise ValueError("Invalid period order")
                last = hour * 60 + minute


class Router:
    def __init__(self, node, stock, app, exchange, *, writes=False):
        self.node, self.stock, self.app, self.exchange = node, stock, app, exchange
        self.writes = writes
        self.jobs = Queue(maxsize=24)
        self.baseline = {}
        self.clock_pending = False
        self.week_failed = False
        self.lock = Lock()

    def deliver(self, frame):
        with self.lock:
            self.app(frame)

    def submit(self, frame):
        op = frame[0]
        if (
            op not in (4, 5, 6)
            or unpack_from("<H", frame, 2 if op == 4 else 1)[0] != self.node
        ):
            self.stock(frame)
            return
        try:
            self.jobs.put_nowait((monotonic(), frame))
        except Full:
            self.reject(frame, 1)

    def reject(self, frame, status):
        self.deliver(
            pack(
                "<BBHBB",
                1 if frame[0] == 5 else 0,
                6,
                self.node,
                frame[4 if frame[0] == 4 else 3],
                status,
            )
        )

    def checked(self, command):
        block = command["block"]
        payload = self.exchange(command)
        if type(payload) is not bytes or len(payload) != BLOCK_SIZES[block]:
            raise ValueError("Wrong length")
        if block == 257 and (payload[0] not in SUPPORTED or payload[36] != 12):
            raise ValueError("Invalid thermostat status")
        return payload

    def read(self, block):
        return self.checked({"block": block})

    def write(self, block, before, offset, value):
        if not field_allowed(block, offset, len(value)):
            raise UnsupportedEdit("Unsupported field")
        payload = self.checked(
            dict(block=block, before=before.hex(), offset=offset, hex=value.hex())
        )
        if not confirmed(block, offset, value, payload):
            raise ValueError("Edit not confirmed")
        return payload

    def answer(self, frame, block, data):
        self.baseline[block] = data
        self.deliver(
            pack("<BBHBB", int(frame[0] == 5), len(data) + 6, self.node, block - 256, 0)
            + data
        )

    def week(self, first):
        # The 2218 sends all four selectors before waiting for replies.
        # Never acknowledge a prefix or let the last day through on its own.
        frames = [first]
        start = first[4] + 256
        blocks = range(start, start + 4)
        pending = None
        attempted = []
        self.week_failed = True
        try:
            for block in blocks[1:]:
                queued, frame = self.jobs.get(timeout=0.5)
                if frame[0] != 4 or frame[4] != block - 256:
                    pending = queued, frame
                    raise ValueError("Interrupted programme")
                frames.append(frame)
            values = {}
            for block, frame in zip(blocks, frames):
                if (
                    len(frame) != 67
                    or frame[5]
                    or not field_allowed(block, 0, frame[6])
                ):
                    raise ValueError("Invalid programme block")
                values[block] = frame[7 : 7 + frame[6]]
            status = self.read(257)
            validate_week(status, values)
            before = {block: self.read(block) for block in blocks}
            after = {}
            for block, value in values.items():
                original = before[block]
                expected = value + original[len(value) :]
                if expected != original:
                    attempted.append((block, original, expected))
                    if self.write(block, original, 0, value) != expected:
                        raise ValueError("Other periods changed")
                after[block] = expected
            for block in blocks:
                if self.read(block) != after[block]:
                    raise ValueError("Week changed during verification")
        except WEEK_FAILURES as exc:
            print("Programme declined", self.node, type(exc).__name__, flush=True)
            for block, original, expected in reversed(attempted):
                try:
                    current = self.read(block)
                    if current == original:
                        continue
                    if current != expected:
                        raise ValueError("Concurrent edit")
                    self.write(block, current, 0, original[: len(values[block])])
                except FAILURES:
                    print("Programme recovery required", self.node, block, flush=True)
            for frame in frames:
                self.baseline.pop(frame[4] + 256, None)
                self.reject(frame, 1)
            return pending
        self.week_failed = False
        for frame, block in zip(frames, blocks):
            self.answer(frame, block, after[block])

    def clock_allowed(self):
        zone = self.baseline.get(257)
        return zone is not None and (zone[0] >= 40 or not zone[6] & 1)

    def edit(self, frame, block):
        if frame[0] == 6:
            offset, bit, enabled = frame[4:7]
            if (
                block != 257
                or bit > 7
                or enabled > 1
                or not BIT_MASKS.get(offset, 0) & (1 << bit)
            ):
                raise UnsupportedEdit("Unsupported bit")
            data = self.read(257)
            mask = 1 << bit
            if offset == 2 and bit == 7 and enabled:
                # The app may send an enable after a zero-minute timer cancellation.
                if not data[6] & 1 and not any(self.baseline[257][7:9]):
                    enabled = 0
                if (enabled and not any(data[7:9])) or data[7:10] != self.baseline[257][
                    7:10
                ]:
                    raise ValueError("Unconfirmed hold")
            value = bytes([(data[offset] & ~mask) | enabled << bit])
        else:
            offset, size = frame[5:7]
            value = frame[7 : 7 + size]
            if block == 257 and offset == 13 and size == 2:
                target = value[0] + value[1] / 10
                if value[1] not in (0, 5) or not (
                    5 <= target <= 30 or 41 <= target <= 86
                ):
                    raise UnsupportedEdit("Invalid setpoint")
                result = self.checked(
                    dict(block=257, before=self.baseline[257].hex(), target=target)
                )
                if result[13:15] != value:
                    raise ValueError("Target not confirmed")
                return result
            if not field_allowed(block, offset, size):
                raise UnsupportedEdit("Unsupported field")
            if block == 266 and offset == 54:
                # v37-v39 redate expired overrides when setting the RTC.
                # Even an adjustment of one second can restart old heating.
                if not self.clock_allowed():
                    raise UnsupportedEdit("Unsafe clock synchronisation")
            if block == 257 and offset in (1, 2):
                raise UnsupportedEdit("Flags require a bit command")
            if block == 257 and offset == 45 and self.week_failed:
                raise ValueError("Profile did not transfer")
            data = self.read(block)
            if block == 257 and offset == 7:
                hours, minutes, packed = value
                if hours >= 100 or minutes >= 60 or not valid_level(packed, data):
                    raise UnsupportedEdit("Invalid hold")
            if block == 257 and offset == 6:
                # Format synchronisation must never change the physical zone type.
                if value[0] & 1 != data[6] & 1:
                    raise UnsupportedEdit("Wrong zone type")
                value = bytes([(value[0] & 224) | (data[6] & 31)])
        if data[offset : offset + len(value)] == value and (block, offset) != (257, 7):
            return data
        return self.write(block, data, offset, value)

    def process(self, queued, frame):
        op = frame[0]
        block = 256 + frame[4 if op == 4 else 3]
        if block not in BLOCK_SIZES:
            return self.reject(frame, 0x86)
        if op == 4 and 258 <= block <= 265:
            self.week_failed = True
        if monotonic() - queued > 8:
            return self.reject(frame, 1)
        if op != 5:
            expected = 7 if op == 6 else (71 if block in (257, 266) else 67)
            if not self.writes or len(frame) != expected:
                return self.reject(frame, 0x86)
            if 258 <= block <= 265:
                if block in (258, 262):
                    return self.week(frame)
                return self.reject(frame, 0x86)
            if block == 257 and block not in self.baseline:
                return self.reject(frame, 0x86)
        try:
            payload = self.read(block) if op == 5 else self.edit(frame, block)
        except UnsupportedEdit:
            return self.reject(frame, 0x86)
        except FAILURES:
            self.baseline.pop(block, None)
            return self.reject(frame, 1)
        self.answer(frame, block, payload)
        if op == 5 and block == 257 and self.clock_pending:
            self.clock_pending = False
            if not self.writes or not self.clock_allowed():
                return
            # Answer the poll first. The stock app checks drift on opcode 7.
            try:
                clock = self.read(266)
            except FAILURES:
                self.clock_pending = True
                return
            self.deliver(pack("<BBHBB", 7, len(clock) + 6, self.node, 10, 0) + clock)

    def worker(self):
        while True:
            job = self.jobs.get()
            while job:
                job = self.process(*job)


def write_pipe(fd, data):
    if not select.select([], [fd], [], 2)[1] or os.write(fd, data) != len(data):
        raise OSError("Radio pipe stalled")


def dispatch(frame, routers, stock, app):
    op = frame[0]
    if op in (4, 5, 6):
        node = unpack_from("<H", frame, 2 if op == 4 else 1)[0]
        if node in routers:
            routers[node].submit(frame)
            return
    if stock:
        stock(frame)
    elif op == 20:
        app(b"\x14\x03\x03")


def run(nodes, binary, arguments, writes):
    buffers = {100: bytearray()}
    stock = None
    if binary:
        rx, to_radio = os.pipe2(os.O_NONBLOCK | os.O_CLOEXEC)
        from_radio, tx = os.pipe2(os.O_NONBLOCK | os.O_CLOEXEC)
        pid = os.fork()
        if not pid:
            os.dup2(rx, 100)
            os.dup2(tx, 101)
            os.execv(binary, ["zigbeeapp", *arguments])
        os.close(rx)
        os.close(tx)
        buffers[from_radio] = bytearray()
        stock = lambda b: write_pipe(to_radio, b)

    def app(data):
        write_pipe(101, data)

    routers = {}
    workers = []
    for node, ieee in nodes.items():

        def exchange(command, address=ieee, node=node):
            return relay(command, f"/mix/run/{address}.sock", routers[node])

        routers[node] = Router(node, stock, app, exchange, writes=writes)
        worker = Thread(target=routers[node].worker, daemon=True)
        worker.start()
        workers.append(worker)
    pulse = monotonic() + 10
    try:
        while all(worker.is_alive() for worker in workers):
            if not stock and monotonic() >= pulse:
                app(bytes((18, 3, 19)))
                pulse = monotonic() + 10
            for fd in select.select(list(buffers), [], [], 1)[0]:
                chunk = os.read(fd, 4096)
                if not chunk:
                    return
                for frame in frames(buffers[fd], chunk, replies=fd != 100):
                    if fd == 100:
                        dispatch(frame, routers, stock, app)
                    else:
                        app(frame)
        raise RuntimeError("Zone worker stopped")
    finally:
        if stock:
            os.close(to_radio)
            os.close(from_radio)
            try:
                os.kill(pid, 15)
            except ProcessLookupError:
                pass
            os.waitpid(pid, 0)


if __name__ == "__main__":
    config = json.loads(Path("/mix/run/mapping.json").read_text())
    nodes = check_mapping(Path("/var/local"), config)
    radio = None if config["finalised"] else "/mix/hmmlx"
    run(nodes, radio, sys.argv[1:], config["writes"] is True)
