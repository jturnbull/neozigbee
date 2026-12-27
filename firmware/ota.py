#!/usr/bin/env python3
"""Wrap an EM357 application binary in a neoStat EBL and Zigbee OTA header."""

from hub.mixed.revision import REVISION
import struct
import zlib

BASE = 0x08002000
PAGE_SIZE = 2048
AAT_SIZE = 128
HEADER = struct.Struct("<IHHHHHIH32sI")
ELEMENT = struct.Struct("<HI")


def aat_crc(aat: bytes) -> int:
    """CRC of the EBL portion of the address table with its type still erased."""
    if len(aat) != AAT_SIZE:
        raise ValueError("expected the first 128 bytes of the application")
    return zlib.crc32(aat[:16] + b"\xff\xff" + aat[18:])


def build_ebl(app: bytes) -> bytes:
    if len(app) % 2:
        raise ValueError("EBL programming requires an even application length")
    aat = app[:AAT_SIZE]
    ebl = bytearray(
        struct.pack(">4HII", 0, 12 + AAT_SIZE, 0x0201, 0xE350, BASE, aat_crc(aat))
    )
    # Only the checksum sees the erased type. Preserve every input byte.
    ebl.extend(aat)
    start = AAT_SIZE
    while start < len(app):
        end = min(len(app), (start // PAGE_SIZE + 1) * PAGE_SIZE)
        ebl.extend(struct.pack(">HHI", 0xFD03, end - start + 4, BASE + start))
        ebl.extend(app[start:end])
        start = end
    ebl.extend(struct.pack(">HH", 0xFC04, 4))
    # Unlike the AAT check, the EBL end record stores its CRC little-endian.
    ebl.extend(struct.pack("<I", zlib.crc32(ebl)))
    ebl.extend(b"\xff" * (-len(ebl) % 64))
    return bytes(ebl)


def build_ota(app: bytes) -> bytes:
    ebl = build_ebl(app)
    header = HEADER.pack(
        0x0BEEF11E,
        0x0100,
        HEADER.size,
        0,
        0x1002,
        0x11,
        REVISION,
        2,
        f"NeoStat2 v0.{REVISION}".encode(),
        HEADER.size + ELEMENT.size + len(ebl),
    )
    return header + ELEMENT.pack(0, len(ebl)) + ebl


# Keep the original wire length. Erase the obsolete page 85 record on upgrade.
APP_SIZE = 81 * PAGE_SIZE
BLANK = b"\xff" * 36


def package(image):
    """Build one OTA image for all compatible thermostats."""
    if not 256 <= len(image) <= APP_SIZE:
        raise ValueError("Unexpected application size")
    if image[16:20] != bytes.fromhex("a70a0801") or image[72:84] != b"\xff" * 12:
        raise ValueError("Expected an unfinalised SDK 5 address table")
    if struct.unpack_from("<I", image, 0x94)[0] != BASE + len(image):
        raise ValueError("Unexpected application end address")
    app = bytearray(image.ljust(APP_SIZE, b"\xff"))
    app[72:74] = bytes([4, 84])
    struct.pack_into("<I", app, 68, zlib.crc32(b"\xff" * 128 + app[128:]))
    return build_ota(app + BLANK)


def verify_shared(wire, application):
    if wire != package(application):
        raise ValueError("Unexpected application or transfer envelope")
