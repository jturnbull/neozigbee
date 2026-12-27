"""Single-node neoHub 2218 pipe protocol for an isolated lab."""
from struct import pack, unpack
from typing import BinaryIO, Callable

BLOCK_SIZES = {257: 54, 258: 49, 259: 49, 260: 49, 261: 25, 262: 32, 263: 32, 264: 32, 265: 16, 266: 59}


def exact(reader, size):
    result = b""
    while len(result) < size:
        part = reader.read(size - len(result))
        if not part:
            raise EOFError("Incomplete hub message")
        result += part
    return result


def send(writer, reply):
    while reply:
        written = writer.write(reply)
        if not written or not 0 < written <= len(reply):
            raise OSError("Incomplete hub reply")
        reply = reply[written:]
    writer.flush()


def serve(reader: BinaryIO, writer: BinaryIO, node: int, exchange: Callable,
          *, writes=False) -> int:
    """Serve one mapped node. Abort on errors, never invent a successful reply."""
    if type(node) is not int or not 1 <= node < 0xFFF8:
        raise ValueError("Expected a unicast thermostat node")
    count = 0
    previous = {}
    while True:
        opcode = reader.read(1)
        if opcode == b"":
            return count
        if opcode == b"\x0f":
            # Never pass a stock network-leave command to the external coordinator.
            exact(reader, 10)
            continue
        if opcode == b"\x14":
            send(writer, b"\x14\x03\x03")
            continue
        writing = opcode == b"\x04" and writes
        if writing:
            length = exact(reader, 1)[0]
            if length not in (67, 71):
                raise ValueError("Invalid padded frame length")
        elif opcode != b"\x05":
            raise ValueError("Unsupported hub command")

        destination, selector = unpack("<HB", exact(reader, 3))
        if destination != node:
            raise ValueError("Unmapped hub node")
        block = 256 + selector
        if not writing and selector in (15, 16):
            # Firmware 2218 polls optional blocks absent on this thermostat.
            send(writer, pack("<BBHBB", 1, 6, node, selector, 0x86))
            continue
        if block not in BLOCK_SIZES:
            raise ValueError("Unsupported block")
        if writing:
            offset, size = exact(reader, 2)
            if length == 71 and ((block == 266 and size <= length - 7) or
                                 (block == 257 and offset in (6, 45) and size == 1)):
                # Decline clock and single-byte startup changes. Send an explicit unsupported status.
                exact(reader, length - 7)
                send(writer, pack("<BBHBB", 0, 6, node, selector, 0x86))
                continue
            if block not in previous or block > 261:
                raise ValueError("No eligible baseline")
            if (length, offset, size) != ((71, 13, 2) if block == 257 else (67, 0, 12)):
                raise ValueError("Unsupported change")
            value = exact(reader, length - 7)[:size]
            payload = exchange(block, offset=offset, value=value, before=previous[block])
            if payload[offset:offset + size] != value:
                raise ValueError("Unconfirmed change")
        else:
            payload = exchange(block)
        if not isinstance(payload, bytes) or len(payload) != BLOCK_SIZES[block]:
            raise ValueError("Invalid thermostat block")
        previous[block] = payload
        send(writer, pack("<BBHBB", 0 if writing else 1, 6 + len(payload), node, selector, 0) + payload)
        count += 1



# Writable fields in the direct bridge. No arbitrary byte or network writes.
STATUS_FIELDS = {1: 1, 2: 1, 6: 1, 7: 3, 22: 2, 35: 1, 45: 1}
CONFIG_FIELDS = {3: 1, 4: 1, 5: 1, 6: 1, 7: 1, 8: 1, 50: 4, 54: 4}
BIT_MASKS = {1: 0x1D, 2: 0x81, 6: 0x04}


def field_allowed(block, offset, size):
    if block in (257, 266):
        fields = STATUS_FIELDS if block == 257 else CONFIG_FIELDS
        return fields.get(offset) == size
    if offset or not 258 <= block <= 265:
        return False
    return size == BLOCK_SIZES[block] or (block <= 261 and size == (12 if block == 261 else 24))


def confirmed(block, offset, value, data):
    if block == 257 and offset in (1, 2):
        return not (value[0] ^ data[offset]) & BIT_MASKS[offset]
    if block == 266 and offset == 54:
        return 0 <= int.from_bytes(data[54:58], "little") - int.from_bytes(value, "little") <= 6
    return data[offset:offset + len(value)] == value
