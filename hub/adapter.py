"""neoHub 2218 block sizes and permitted thermostat edits."""

BLOCK_SIZES = {257: 54, 258: 49, 259: 49, 260: 49, 261: 25, 262: 32, 263: 32, 264: 32, 265: 16, 266: 59}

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
