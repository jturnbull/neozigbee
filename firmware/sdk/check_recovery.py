"""Run the linked thermostat against a register-level RTC and saved v35 records."""

from datetime import datetime
import struct

from check_peripherals import emulate
from sdk.check_startup import check


def run():
    from test_firmware import call

    cpu, sym = check()
    cpu.mem_unmap(0x40000000, 0x10000)
    bus = emulate(cpu, sym, [])
    rtc, writes = bus["rtc"], bus["writes"]
    snap = sym["snapshot"]
    run = snap + 420
    config, files = sym["neo_config"], sym["neo_files"]
    out = 0x20002C00

    def invoke(name, *args):
        return call(cpu, sym[name], *args, sp=sym["__stack_end"], count=800000)

    def word(address):
        return int.from_bytes(cpu.mem_read(address, 4), "little")

    def put(address, value):
        cpu.mem_write(address, struct.pack("<I", value))

    def report():
        assert invoke("neo_report", 257, out, snap) == 0
        return cpu.mem_read(out + 1, 54)

    def load(flags, until):
        cpu.mem_write(snap, bytes(508))
        invoke("neo_defaults", config)
        put(config, flags)
        put(config + 12, until)
        cpu.mem_write(config + 420, bytes(range(56)))
        invoke("neo_save", files, config, 3)
        # A damaged first record must not hide the second one.
        cpu.mem_write(files, b"\xff")
        cpu.mem_write(config, bytes(612))
        invoke("neo_restore")
        assert cpu.mem_read(config + 420, 56) == bytes(range(56))

    invoke("neo_refresh_clock")
    assert not writes
    now = int((datetime(2024, 10, 12, 3, 2, 1) - datetime(2000, 1, 1)).total_seconds())
    assert word(sym["neo_wall"]) == now
    bus["first_second"] = 0x6A
    invoke("neo_refresh_clock")
    assert not writes and word(sym["neo_wall"]) == now
    assert cpu.mem_read(sym["neo_clock_valid"], 1)[0]
    rtc[28] = 0
    bus["ignore_write"] = 28
    invoke("neo_refresh_clock")
    assert writes == [(28, 0x84)]
    assert not cpu.mem_read(sym["neo_clock_valid"], 1)[0]
    assert not cpu.mem_read(sym["neo_clock_reset"], 1)[0]
    del bus["ignore_write"]
    invoke("neo_refresh_clock")
    assert writes == [(28, 0x84)] * 2
    assert cpu.mem_read(sym["neo_clock_valid"], 1)[0]
    assert word(sym["neo_wall"]) == now
    for mode in (0, 64):
        load(mode | 1, now + 600)
        assert word(snap + 496) == now
        assert report()[7:9] == bytes([0, 10])
        put(snap + 496, now + 600)
        invoke("neo_control_step")
        assert not word(snap) & 1 and not word(snap + 12)
        assert not report()[2] & 128
        put(snap, mode | 8)
        put(snap + 8, now + 600)
        invoke("neo_control_step")
        assert not word(snap) & 8 and not word(snap + 8)

    for mode in (0, 64):
        # A correct calendar can coexist with uninitialised control bytes.
        rtc[16:23] = bytes.fromhex("01 02 03 01 12 10 24")
        rtc[29] = 0x80
        for mask in range(1, 8):
            writes.clear()
            changed = {reg for bit, reg in enumerate((28, 30, 31)) if mask & (1 << bit)}
            for reg in changed:
                rtc[reg] = 64 if reg == 30 else 0
            invoke("neo_refresh_clock")
            assert {r for r, _ in writes} == changed
            assert rtc[28:32] == bytes.fromhex("84 80 20 33")
            assert word(sym["neo_wall"]) == now
            assert not cpu.mem_read(sym["neo_clock_reset"], 1)[0]
            load(mode | 1, now + 600)
            assert word(snap + 496) == now
            assert report()[7:9] == bytes([0, 10])

        for reg, value in ((29, 0x82), (16, 0x6A)):
            writes.clear()
            rtc[reg] = value
            invoke("neo_refresh_clock")
            assert cpu.mem_read(sym["neo_clock_valid"], 1) == b"\x01"
            assert rtc[28:32] == bytes.fromhex("84 80 20 33")
            assert set(range(16, 23)) <= {r for r, _ in writes}
            before = bytes(rtc)
            load(mode | 0x1B2009, now + 100)
            assert word(snap) == mode and not word(snap + 12)
            assert word(snap + 496) == word(sym["neo_wall"]) > 0
            programme = cpu.mem_read(snap + 130, 280)
            invoke("neo_control_step")
            assert cpu.mem_read(run + 4, 1) == b"\x06"
            assert cpu.mem_read(snap + 130, 280) == programme
            assert any(cpu.mem_read(sym["neo_display"] + 4, 15))
            assert report()[7:9] == bytes(2)
            assert not report()[2] & 128
            writes.clear()
            invoke("neo_refresh_clock")
            assert not writes and bytes(rtc) == before
    rtc[20:23] = bytes.fromhex("29 02 24")
    invoke("neo_refresh_clock")
    assert not writes
    rtc[22] = 0x25
    invoke("neo_refresh_clock")
    assert writes
    load(64, 0)
    writes.clear()
    cpu.mem_write(0x4000C044, bytes([15]))  # NACK
    invoke("neo_refresh_clock")
    assert not writes and not cpu.mem_read(sym["neo_clock_valid"], 1)[0]
    invoke("neo_clock_fault")
    assert any(cpu.mem_read(sym["neo_display"] + 4, 15))
    cpu.mem_write(0x4000C044, bytes([14]))
    invoke("neo_refresh_clock")
    assert not writes and cpu.mem_read(sym["neo_clock_valid"], 1)[0]
    # An uninitialised clock must never extend an absolute deadline.
    put(snap + 496, 0)
    put(snap, 65)
    put(snap + 12, now)
    assert invoke("neo_set_time", snap, now + 3600)
    assert not word(snap + 12) and not word(snap) & 1

    # History rolls once across midnight, and not across a multi-day gap.
    load(64, 0)
    today = word(snap + 496) // 86400
    cpu.mem_write(snap + 80, struct.pack("<hhhhH", 3040, 3490, 0, 0, today - 1))
    cpu.mem_write(snap + 42, struct.pack("<HH", 900, today - 1))
    cpu.mem_write(run + 48, bytes([15]))
    invoke("neo_control_step")
    assert cpu.mem_read(snap + 84, 4) == struct.pack("<hh", 3040, 3490)
    assert struct.pack("<HH", today - 1, 900) in cpu.mem_read(snap + 46, 28)
    put(snap + 496, (today + 8) * 86400)
    invoke("neo_control_step")
    assert cpu.mem_read(snap + 84, 4) == struct.pack("<hh", 32767, 32767)
    assert struct.pack("<HH", today - 1, 900) not in cpu.mem_read(snap + 46, 28)

    # All output bits, complementary outputs and stage routing.
    for model, heat, cool, boost in (
        (0, 2, 2, 0),
        (1, 5, 5, 0),
        (2, 0, 5, 0),
        (3, 2, 1, 0),
        (4, 2, 1, 0),
        (5, 2, 1, 1),
    ):
        for flags in range(32):
            for stage in (0, 65536):
                mask = 0
                if flags & 8:
                    if flags & 3:
                        mask = heat | (boost if stage else 0)
                    elif flags & 4:
                        mask = cool
                    elif flags & 16:
                        mask = 2
                if model in (1, 2):
                    mask = 1 if mask & 1 else 2
                assert invoke("relay_mask", flags | stage, model) == mask
    assert invoke("relay_mask", 10, 255) == 0
    for selector in range(5):
        cpu.mem_write(snap + 5, bytes([selector]))
        put(run, 0x3001F)
        cpu.mem_write(run + 48, bytes([15]))
        invoke("neo_control_step")
        assert not word(run) & 0x3001F
    cpu.mem_write(snap + 5, bytes([255]))
    assert report()[11:13] == bytes([255, 255])
    # Delivery callback argument five is on the stack under the ARM ABI.
    sp = sym["__stack_end"] - 8
    cpu.mem_write(out, struct.pack("<HH", 0xC001, 0xFD05))
    put(run, 0x100)
    for dest, status, expected in ((1, 0, 0), (0, 1, 0), (0, 0, 0x1000)):
        put(sp, status)
        call(cpu, sym["emberMessageSentHandler"], 0, dest, out, 0, sp=sp)
        assert word(run) & 0x1000 == expected
    for _ in range(4799):
        invoke("neo_contact_tick")
    assert word(run) & 0x1000
    invoke("neo_contact_tick")
    assert not word(run) & 0x1000
    # Both UI transfers must return when SC2 never becomes idle.
    cpu.mem_write(0x4000C040, bytes(1))
    invoke("neo_lcd_init")
    invoke("neo_lcd_service")
    print(
        "RTC repair, retained settings, deadlines, history, probes and relay routes verified"
    )
