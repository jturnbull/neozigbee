"""Cold start through one complete acquisition cycle with synthetic hardware."""

import struct
from unicorn import UC_HOOK_CODE
from unicorn.arm_const import UC_ARM_REG_LR, UC_ARM_REG_PC, UC_ARM_REG_R0
from check_peripherals import emulate
from sdk.check_startup import check


def check_adc():
    from test_firmware import call

    cpu, s = check()

    def skip(machine, pc, size, data):
        machine.reg_write(UC_ARM_REG_PC, machine.reg_read(UC_ARM_REG_LR))

    vref = s["emberCalibrateVref"]
    cpu.hook_add(UC_HOOK_CODE, skip, begin=vref, end=vref)
    for mux in (9, 10, 0, 1, 2, 3):
        call(cpu, s["halInternalInitAdc"])
        call(cpu, s["halStartAdcConversion"], 1, 42, (mux << 4) | 9, 7)
        cfg = int.from_bytes(cpu.mem_read(0x4000D004, 4), "little")
        assert cfg == (0xF04D | (mux << 7)), hex(cfg)


def acquisition(
    raw, *, power_loss=False, stalled=False, radio_failed=False, frozen=False
):
    cpu, s = check()
    cpu.mem_unmap(0x40000000, 0x10000)
    env = emulate(cpu, s, [])
    cpu.mem_write(0x4000C040, b"\x08")
    env["raw"] = raw
    if power_loss:
        env["rtc"][16:32] = bytes(16)
        env["rtc"][29] = 2
    ticks = 1280 if stalled else 412
    calls = []

    def intercept(machine, pc, size, name):
        calls.append(name)
        if name == "emberSerialInit":
            assert [machine.reg_read(UC_ARM_REG_R0 + i) for i in range(4)] == [
                1,
                15,
                0,
                1,
            ]
        if name == "emberGetNodeType":
            machine.mem_write(machine.reg_read(UC_ARM_REG_R0), b"\x02")
        if name == "neo_peripherals_service":
            assert radio_failed
        if name == "emberTick" or name == "neo_peripherals_service":
            env["tick"] = (env["tick"] + 25) & 65535
            count = calls.count(name)
            if count == 1:
                assert any(cpu.mem_read(s["neo_display"] + 4, 15))
                assert cpu.mem_read(s["snapshot"] + 496, 4) != bytes(4)
            if not frozen and (count * 25) % 1024 < 25:
                rtc = env["rtc"]
                sec = (10 * (rtc[16] >> 4) + (rtc[16] & 15) + 1) % 60
                rtc[16] = sec + 6 * (sec // 10)
            if stalled and count == 412:
                env["status"] = 0
            if count == ticks:
                machine.emu_stop()
                return
        if name == "neo_peripherals_service":
            return
        machine.reg_write(UC_ARM_REG_R0, int(radio_failed and name == "emberInit"))
        machine.reg_write(UC_ARM_REG_PC, machine.reg_read(UC_ARM_REG_LR))

    for name in (
        "halInit",
        "emberInit",
        "emberSerialInit",
        "emberGetNodeType",
        "emberNetworkInit",
        "emberTick",
        "emberNetworkState",
    ):
        cpu.hook_add(UC_HOOK_CODE, intercept, name, begin=s[name], end=s[name])
    if radio_failed:
        addr = s["neo_peripherals_service"]
        cpu.hook_add(
            UC_HOOK_CODE, intercept, "neo_peripherals_service", begin=addr, end=addr
        )
    cpu.emu_start(s["neo_main"] | 1, 0, count=36000000)
    if radio_failed:
        assert not set(calls) & {"emberNetworkInit", "emberTick", "emberNetworkState"}
    else:
        assert calls[:5] == [
            "halInit",
            "emberInit",
            "emberSerialInit",
            "emberGetNodeType",
            "emberNetworkInit",
        ]
    assert (
        calls.count("neo_peripherals_service" if radio_failed else "emberTick") == ticks
    ), hex(cpu.reg_read(UC_ARM_REG_PC))
    assert cpu.mem_read(s["neo_adc_batches"], 4) == struct.pack("<I", 1)
    assert bool(cpu.mem_read(s["neo_clock_valid"], 1)[0]) == (not frozen)

    snap = s["snapshot"]
    assert cpu.mem_read(snap + 0x1F4, 4) == struct.pack("<I", (ticks - 1) * 25 // 1024)
    assert cpu.mem_read(snap + 0x1A4 + 4, 1) == b"\x06"
    if power_loss:
        assert env["rtc"][28:32] == bytes.fromhex("84 00 20 33")
        assert env["writes"]
    else:
        if frozen:
            assert not cpu.mem_read(snap + 420, 1)[0] & 31
        else:
            assert cpu.mem_read(snap + 420 + 70, 3) == bytes(
                [3, 2, 1 + (ticks - 1) * 25 // 1024]
            )
        assert not env["writes"]
    if stalled:
        assert cpu.mem_read(snap + 420 + 48, 1)[0] == 15
        assert not cpu.mem_read(snap + 420, 1)[0] & 31
    assert any(cpu.mem_read(s["neo_display"] + 4, 15))
    assert cpu.mem_read(s["__stack_guard"], 32) == b"\xe2" * 32
    from test_firmware import call

    buf = 0x20002C00
    assert call(cpu, s["neo_report"], 257, buf, snap) == 0
    return struct.unpack("<4I", cpu.mem_read(s["neo_adc"], 16)), bytes(
        cpu.mem_read(buf + 12, 2)
    )


def run():
    check_adc()
    # Signed differential samples from a detached EM357, including the
    # two reference readings. Check the entire path to the on-wire status.
    samples = {9: -5628, 10: -3737, 0: 1341, 1: 1343, 2: -3098, 3: -2988}
    assert acquisition(samples) == (
        (2811208, 2811844, 1402748, 1437652),
        bytes([28, 6]),
    )
    assert acquisition({9: 0, 10: 8000, 0: 4000, 1: 4000, 2: 4000, 3: 4000}) == (
        (900000,) * 4,
        bytes([46, 2]),
    )
    acquisition(samples, frozen=True)
    assert acquisition(samples, radio_failed=True)[1] == bytes([28, 6])
    assert acquisition(samples, power_loss=True)[1] == bytes([28, 6])
    assert acquisition(samples, stalled=True)[1] == bytes([255, 255])
    samples[10] = samples[9]
    assert acquisition(samples) == ((0,) * 4, bytes([255, 255]))
    print(
        "ADC register, LCD, RTC, timer wrap, schedule, temperature and sensor failure verified"
    )


if __name__ == "__main__":
    run()
