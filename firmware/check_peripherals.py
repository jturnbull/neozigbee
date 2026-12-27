"""Isolated ARM comparison with synthetic ADC completions and SC2 registers."""

import struct

from unicorn import UC_HOOK_CODE, UC_HOOK_MEM_READ, UC_HOOK_MEM_WRITE
from unicorn.arm_const import (
    UC_ARM_REG_LR,
    UC_ARM_REG_PC,
    UC_ARM_REG_R0,
    UC_ARM_REG_R1,
)


def emulate(cpu, symbol, trace):
    cpu.mem_map(0x40000000, 0x10000)
    cpu.mem_write(0x4000C044, b"\x0e")
    cpu.mem_write(0x4000B808, b"\x20")
    rtc = bytearray(256)
    rtc[16:23] = bytes.fromhex("01 02 03 01 12 10 24")
    rtc[28:32] = bytes.fromhex("84 00 20 33")
    state = dict(tick=65510, status=0x80, rtc=rtc, writes=[])
    frame = []

    def bus(cpu, access, addr, size, value, _):
        if addr == 0x4000C04C:  # Command bits self-clear.
            cpu.mem_write(addr, bytes(4))
        elif cpu.mem_read(0x4000C054, 1)[0] == 3:
            if frame == [0x65]:
                reg = state["reg"]
                sample = state.pop("first_second", rtc[reg]) if reg == 16 else rtc[reg]
                cpu.mem_write(addr, bytes([sample]))
                state["reg"] += 1
            else:
                cpu.mem_write(addr, b"\0")

    def write(cpu, access, addr, size, value, _):
        if addr == 0x4000C04C and value == 4:
            frame.clear()
        if addr == 0x4000C03C and cpu.mem_read(0x4000C054, 1)[0] == 3:
            frame.append(value)
            if frame[0] == 0x64 and len(frame) == 2:
                state["reg"] = value
            elif frame[0] == 0x64 and len(frame) > 2:
                reg = state["reg"]
                state["writes"].append((reg, value))
                if reg != state.get("ignore_write"):
                    rtc[reg] = value
                state["reg"] += 1
        trace.append((addr, value))

    def fake(cpu, pc, size, operation):
        result = 0
        if operation == "tick":
            result = state["tick"]
        if operation in ("calibrate", "request"):
            result = state["status"] if operation == "request" else 0x80
            raw = state["raw"][state["mux"]]
            cpu.mem_write(cpu.reg_read(UC_ARM_REG_R1), struct.pack("<H", raw & 65535))
        if operation == "start":
            state["mux"] = (cpu.reg_read(UC_ARM_REG_R0 + 2) >> 4) & 15
        cpu.reg_write(UC_ARM_REG_R0, result)
        cpu.reg_write(UC_ARM_REG_PC, cpu.reg_read(UC_ARM_REG_LR))

    cpu.hook_add(UC_HOOK_MEM_READ, bus, begin=0x4000C03C, end=0x4000C03C)
    cpu.hook_add(UC_HOOK_MEM_READ, bus, begin=0x4000C04C, end=0x4000C04C)
    cpu.hook_add(UC_HOOK_MEM_WRITE, write, begin=0x4000C000, end=0x4000C0FF)
    for name, op in (
        ("halInternalInitAdc", "skip"),
        ("halStartAdcConversion", "start"),
        ("halRequestAdcData", "request"),
        ("halReadAdcBlocking", "calibrate"),
        ("halInternalResetWatchDog", "skip"),
        ("halCommonDelayMilliseconds", "skip"),
        ("halCommonGetInt16uMillisecondTick", "tick"),
    ):
        addr = symbol[name]
        cpu.hook_add(UC_HOOK_CODE, fake, op, begin=addr, end=addr)
    return state
