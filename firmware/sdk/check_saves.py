"""Interrupt each persistent write in the linked application and remount."""

from binascii import crc_hqx
import struct

from unicorn import UC_HOOK_CODE
from unicorn.arm_const import UC_ARM_REG_LR, UC_ARM_REG_PC, UC_ARM_REG_R0

from sdk.check_startup import check


def run():
    from test_firmware import call

    cpu, s = check()
    files = s["neo_files"]
    callbacks = [s["neo_flash_" + name] | 1 for name in ("read", "program", "erase")]
    nor = bytearray()
    stop = None
    writes = 0

    def storage(machine, pc, size, op):
        nonlocal writes
        addr, data, length = [machine.reg_read(UC_ARM_REG_R0 + i) for i in range(3)]
        if op == 2:
            length = 4096
            assert addr % length == 0
        assert addr + length <= len(nor)
        if op == 0:
            machine.mem_write(data, bytes(nor[addr : addr + length]))
        else:
            writes += 1
            if writes == stop:
                machine.emu_stop()
                return
            if op == 2:
                nor[addr : addr + length] = bytes([255]) * length
            else:
                raw = machine.mem_read(data, length)
                for i, b in enumerate(raw):
                    nor[addr + i] &= b
        machine.reg_write(UC_ARM_REG_R0, 1)
        machine.reg_write(UC_ARM_REG_PC, machine.reg_read(UC_ARM_REG_LR))

    for i, fn in enumerate(callbacks):
        cpu.hook_add(UC_HOOK_CODE, storage, i, begin=fn - 1, end=fn - 1)

    def invoke(name, *args):
        return call(cpu, s[name], *args, sp=s["__stack_end"], count=1000000)

    def mount():
        assert invoke("neo_recover", *callbacks)
        invoke("neo_read_files", files, callbacks[0])
        invoke("neo_restore")

    nor[:] = bytes([255]) * (14 * 4096)
    mount()
    invoke("neo_commit", 0x410)
    assert cpu.mem_read(s["neo_saved"], 1) == bytes([3])
    mount()
    assert cpu.mem_read(s["snapshot"], 1)[0] & 64
    total = 0
    for file_id, length, offset, change in ((5, 476, 0, 16), (7, 136, 476, 1024)):
        # Only the first copy is intact. Losing it would lose the programme.
        initial = bytearray([255]) * (14 * 4096)
        for i in range(14):
            struct.pack_into("<HIH", initial, i * 4096 + 4, 0, i, 0)
        old = bytearray(length)
        old[4:7] = bytes([10, 1, 1])
        old[0] = 64
        struct.pack_into("<HHH", initial, 12, 0, file_id, 65535)
        initial[18 : 20 + length] = old + crc_hqx(old, 65535).to_bytes(2, "big")
        struct.pack_into("<HHH", initial, 4088, length + 2, 65535, 0)
        new = old.copy()
        new[20] = 42
        for cut in range(1, 64):
            nor[:] = initial
            mount()
            assert cpu.mem_read(s["neo_config"] + offset, length) == old
            cpu.mem_write(
                (s["snapshot"] if not offset else s["neo_config"] + offset) + 20,
                bytes([42]),
            )
            writes = 0
            stop = cut
            try:
                invoke("neo_commit", change)
            except ValueError:
                if writes != cut:
                    raise
            complete = writes < cut
            stop = None
            cpu.mem_write(s["neo_config"], bytes(612))
            mount()
            result = cpu.mem_read(s["neo_config"] + offset, length)
            assert result in (old, new), (file_id, cut)
            if complete:
                assert result == new
                break
            total += 1
        else:
            raise AssertionError("Save never completed")
    print(f"Recovered an intact record after {total} simulated power interruptions")
