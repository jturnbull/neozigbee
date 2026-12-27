"""Boot the ELF's flash image in Unicorn with poisoned RAM and inert MMIO."""

import struct
import subprocess

from unicorn import Uc, UC_ARCH_ARM, UC_MODE_MCLASS, UC_MODE_THUMB
from unicorn.arm_const import UC_ARM_REG_PC, UC_ARM_REG_SP, UC_ARM_REG_BASEPRI
from sdk.build import ELF, PREFIX, OUT


def check():
    symbols = {}
    for line in subprocess.check_output(
        [PREFIX + "nm", "-g", ELF], text=True
    ).splitlines():
        address, _, name = line.split(maxsplit=2)
        symbols[name] = int(address, 16)
    image = (OUT / "neostat.bin").read_bytes()
    cpu = Uc(UC_ARCH_ARM, UC_MODE_THUMB | UC_MODE_MCLASS)
    cpu.mem_map(0x08000000, 0x30000)
    cpu.mem_write(0x08002000, image)
    cpu.mem_map(0x20000000, 0x3000)
    cpu.mem_write(0x20000000, b"\xa5" * 0x3000)
    cpu.mem_map(0x40000000, 0x10000)
    cpu.mem_map(0xE000E000, 0x1000)
    sp, reset = struct.unpack_from("<II", image)
    assert sp == symbols["__stack_end"]
    assert reset == symbols["Reset_Handler"] | 1
    assert image[:16] == image[256:272]
    cpu.reg_write(UC_ARM_REG_SP, sp)
    entry = symbols["neo_main"] & ~1
    classify = symbols["halInternalClassifyReset"]
    cpu.emu_start(reset, classify, count=100000)
    assert cpu.reg_read(UC_ARM_REG_PC) == classify
    data_size = symbols["__data_end"] - symbols["__data_start"]
    assert cpu.mem_read(symbols["__data_start"], data_size) == cpu.mem_read(
        symbols["__data_source"], data_size
    )
    bss_size = symbols["__bss_end"] - symbols["__bss_start"]
    assert cpu.mem_read(symbols["__bss_start"], bss_size) == bytes(bss_size)
    assert cpu.mem_read(0x40000018, 4) == struct.pack("<I", 0x307)
    assert cpu.mem_read(0x40004020, 4) == struct.pack("<I", 1)
    cpu.emu_start(classify | 1, entry, count=100000)
    assert cpu.reg_read(UC_ARM_REG_PC) == entry, hex(cpu.reg_read(UC_ARM_REG_PC))
    assert cpu.reg_read(UC_ARM_REG_BASEPRI) == 0x60
    assert cpu.mem_read(0xE000ED08, 4) == struct.pack("<I", symbols["__vector_table"])
    assert cpu.mem_read(symbols["__stack_guard"], 32) == bytes([0xE2]) * 32
    print("EM357 reset reached neo_main, VTOR, BASEPRI and stack guard verified")
    return cpu, symbols


if __name__ == "__main__":
    check()
