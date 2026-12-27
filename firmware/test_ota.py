"""Exercise OTA in Unicorn. Optional archived loader stays outside the source tree."""

import hashlib
import struct
import sys
import zlib
from pathlib import Path
from unicorn import (
    UC_MEM_WRITE,
    UC_HOOK_MEM_READ,
    UC_HOOK_MEM_WRITE,
    UC_HOOK_CODE,
    Uc,
    UC_ARCH_ARM,
    UC_MODE_MCLASS,
    UC_MODE_THUMB,
)
from unicorn.arm_const import UC_ARM_REG_R0, UC_ARM_REG_PC, UC_ARM_REG_LR, UC_ARM_REG_SP
from sdk.check_startup import check
from sdk.build import OUT
from test_firmware import call
from ota import package, REVISION

BASE = 0x08000000
BUF = 0x20002C00


def exercise(loader, corrupt):
    cpu, s = check()
    assert s["__noinit_end"] <= BUF
    image = (OUT / "neostat.bin").read_bytes()
    wire = bytearray(package(image))
    # Model the next release with this build's payload.
    struct.pack_into("<I", wire, 14, REVISION + 1)
    identity = bytes(wire[10:18])
    storage = bytearray(0x32000)
    requests, resets = [], []
    shutdown = []

    # Exercise the actual SPI erase driver. Stubbing the bootloader erase
    # as a byte range hid its 32 KiB erase across the settings boundary.
    frame = bytearray()
    erased = []

    def spi(machine, access, addr, size, value, _):
        if addr == 0x4000C03C:
            if access == UC_MEM_WRITE:
                frame.append(value & 255)
            else:
                reply = (
                    {5: 0xBF, 6: 0x8C}.get(len(frame), 0) if frame[:1] == b"\x90" else 0
                )
                machine.mem_write(addr, struct.pack("<I", reply))
        elif addr == 0x4000B010 and value & 8 and frame:
            assert frame[0] in (0x90, 5, 0x50, 1, 6, 0x20)
            if frame[0] == 0x20:
                assert len(frame) == 4
                start = int.from_bytes(frame[1:], "big") - 0xE000
                assert 0 <= start < len(storage) and not start % 4096
                erased.append(start)
                storage[start : start + 4096] = b"\xff" * 4096
            frame.clear()

    cpu.mem_write(0x4000C040, struct.pack("<I", 10))
    cpu.hook_add(
        UC_HOOK_MEM_READ | UC_HOOK_MEM_WRITE, spi, None, 0x4000C03C, 0x4000C03C
    )
    cpu.hook_add(UC_HOOK_MEM_WRITE, spi, None, 0x4000B010, 0x4000B010)
    assert call(cpu, s["neo_flash_init"]) == 1
    for bad in (1, 0x32000, 0xFFFFFFFF):
        assert not call(cpu, s["neo_ota_erase"], bad)
    assert not call(cpu, s["neo_flash_erase"], 0xE000)
    assert not erased

    def hook(addr, name):
        cpu.hook_add(UC_HOOK_CODE, intercept, name, addr, addr)

    def intercept(machine, pc, size, name):
        a, b, c = (machine.reg_read(UC_ARM_REG_R0 + i) for i in range(3))
        result = 0
        if name == "emberFillLinkedBuffers":
            requests.append(bytes(machine.mem_read(a, b)))
            result = 1
        elif name == "halInternalSysReset":
            resets.append(a)
            machine.emu_stop()
            return
        elif name == "shutdown":
            shutdown.append(True)
        elif name == "write":
            assert a + c <= len(storage) and storage[a : a + c] == b"\xff" * c
            storage[a : a + c] = machine.mem_read(b, c)
        elif name == "read":
            assert a + c <= len(storage)
            machine.mem_write(b, bytes(storage[a : a + c]))
        elif name == "validate":
            result = int(storage[: len(wire) - 62] == wire[62:])
        machine.reg_write(UC_ARM_REG_R0, result)
        machine.reg_write(UC_ARM_REG_PC, machine.reg_read(UC_ARM_REG_LR))

    for name in [
        "emberFillLinkedBuffers",
        "emberSendUnicast",
        "emReleaseMessageBuffer",
        "halInternalSysReset",
    ]:
        hook(s[name], name)
    if loader:
        assert (
            hashlib.sha256(loader).hexdigest()
            == "df0296a28c7d7cecdb4c97c56f7dfc72e7071d27d289ddd6439a0685632388f8"
        )
        cpu.mem_write(BASE, loader)
        for off, name in [
            (48, "init"),
            (52, "read"),
            (56, "write"),
            (60, "shutdown"),
        ]:
            hook(struct.unpack_from("<I", loader, off)[0] & ~1, name)
    else:
        cpu.mem_write(BASE + 24, b"\x01\x02")
        for name, action in [
            ("Init", "init"),
            ("Shutdown", "shutdown"),
            ("ReadRawStorage", "read"),
            ("WriteRawStorage", "write"),
            ("ImageIsValidReset", "init"),
            ("ImageIsValid", "validate"),
        ]:
            hook(s["halAppBootloader" + name], action)

    def receive(frame, ep=238):
        cpu.mem_write(BUF, bytes(frame))
        call(cpu, s["neo_ota_receive"], ep, BUF, len(frame))

    def reply(command, data, ep=238):
        receive(bytes((25, requests[-1][1], command)) + data, ep)

    notify = bytes((25, 0, 0, 0, 100))
    receive(notify)
    assert requests[-1][2:] == b"\x01\x00" + identity[:4] + struct.pack("<I", REVISION)
    offer = b"\0" + identity + struct.pack("<I", len(wire))
    reply(2, offer, 237)
    assert len(requests) == 1
    for version in (REVISION - 1, REVISION, 0xFFFFFFFF):
        count = len(requests)
        reply(2, offer[:5] + struct.pack("<I", version) + offer[9:])
        assert len(requests) == count and not erased and not resets
        receive(notify)
        assert len(requests) == count + 1 and requests[-1][2] == 1

    def download(length):
        reply(2, offer)
        for pos in range(0, length, 40):
            chunk = wire[pos : pos + 40]
            assert requests[-1][2:] == b"\x03\x00" + identity + struct.pack("<IB", pos, 40)
            reply(5, b"\0" + identity + struct.pack("<IB", pos, len(chunk)) + chunk)

    if not corrupt:
        # Lose contact after crossing a sector boundary. The old image must
        # stay active and the next download must start at offset zero.
        download(4240)
        count = len(requests)
        for _ in range(40):
            call(cpu, s["neo_ota_tick"])
        assert len(requests) == count + 3
        assert all(req[2:] == requests[count - 1][2:] for req in requests[count:])
        assert shutdown and not resets
        assert storage[0x31FAA : 0x31FAA + 62] == b"\xff" * 62
        erased.clear()
        shutdown.clear()
        receive(notify)
        assert requests[-1][2] == 1
        print("Interrupted transfer cancelled after three retries")

    download(len(wire))
    assert erased == [0x31000, *range(0, len(wire) - 62, 4096)]
    if corrupt:
        storage[320] ^= 1
    for ticks in range(2000):
        call(cpu, s["neo_ota_service"], count=3000000)
        if requests[-1][2] == 6 or shutdown:
            break
    if corrupt:
        assert shutdown and not resets and requests[-1][2] == 3
        assert storage[0x31FAA : 0x31FAA + 62] == b"\xff" * 62
        print("Corrupt EBL rejected before Upgrade End")
        return
    assert requests[-1][2:] == b"\x06\x00" + identity, (ticks, requests[-1])
    assert (
        storage[: len(wire) - 62] == wire[62:]
        and storage[0x31FAA : 0x31FAA + 62] == wire[:62]
    )
    reply(7, identity + struct.pack("<II", 0, 5))
    for _ in range(4):
        call(cpu, s["neo_ota_tick"])
    assert not resets
    cpu.emu_start(s["neo_ota_tick"] | 1, 0, count=10000)
    assert resets == [0x202], resets
    print(
        "OTA bytes",
        len(wire),
        "verification steps",
        ticks + 1,
        "reset 0x202 intercepted",
    )
    if loader:
        cpu = Uc(UC_ARCH_ARM, UC_MODE_MCLASS | UC_MODE_THUMB)
        cpu.mem_map(BASE, 0x30000)
        cpu.mem_map(0x20000000, 0x3000)
        cpu.mem_map(0x40000000, 0x10000)
        cpu.mem_map(0xE000E000, 0x1000)
        cpu.mem_write(BASE, loader)
        # Apply the staged EBL page records to a fresh emulated flash.
        pages = bytearray(b"\xff" * (82 * 2048))
        pages[:128] = storage[16:144]
        pos = 144
        cursor = 128
        while storage[pos : pos + 2] == b"\xfd\x03":
            size, address = struct.unpack_from(">HI", storage, pos + 2)
            assert address == BASE + 8192 + cursor and 4 < size <= 2052
            pages[cursor : cursor + size - 4] = storage[pos + 8 : pos + size + 4]
            cursor += size - 4
            pos += size + 4
        assert cursor == 81 * 2048 + 36 and pages[cursor - 36 : cursor] == b"\xff" * 36
        assert pages[128 : len(image)] == image[128:]
        assert (
            zlib.crc32(b"\xff" * 128 + pages[128 : 81 * 2048])
            == struct.unpack_from("<I", pages, 68)[0]
        )
        cpu.mem_write(BASE + 8192, bytes(pages))
        cpu.mem_write(0x4000002C, struct.pack("<I", 1))
        cpu.mem_write(0x20000000, bytes(0x3000))
        sp, reset = struct.unpack_from("<II", loader)
        cpu.reg_write(UC_ARM_REG_SP, sp)
        entry = s["Reset_Handler"]
        cpu.emu_start(reset, entry, count=1000000)
        assert cpu.reg_read(UC_ARM_REG_PC) == entry
        print("Archived loader accepted EBL and reached SDK 5 reset vector")


if __name__ == "__main__":
    if not __debug__:
        sys.exit("Enable assertions")
    loader = Path(sys.argv[1]).read_bytes() if len(sys.argv) > 1 else None
    exercise(loader, corrupt=True)
    exercise(loader, corrupt=False)
