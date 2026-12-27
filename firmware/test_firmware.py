"""Exercise the linked application without an SDK device or a stock image."""

from hub.mixed.revision import REVISION
import struct
from unicorn.arm_const import UC_ARM_REG_SP, UC_ARM_REG_XPSR
from unicorn import UC_HOOK_CODE
from unicorn.arm_const import UC_ARM_REG_LR, UC_ARM_REG_PC, UC_ARM_REG_R0, UC_ARM_REG_R1

PAN = bytes(range(8))


BASE = 0x08002000


def call(cpu, addr, *args, sp=0x200016A0, count=100000):
    for i, v in enumerate(args):
        cpu.reg_write(UC_ARM_REG_R0 + i, v)
    # Independent Thumb calls must not inherit IT state from an MMIO hook.
    cpu.reg_write(UC_ARM_REG_XPSR, 1 << 24)
    cpu.reg_write(UC_ARM_REG_SP, sp)
    cpu.reg_write(UC_ARM_REG_LR, BASE - 3)
    cpu.emu_start(addr | 1, BASE - 4, count=count)
    if cpu.reg_read(UC_ARM_REG_PC) != BASE - 4:
        raise ValueError(hex(addr), hex(cpu.reg_read(UC_ARM_REG_PC)))
    return cpu.reg_read(UC_ARM_REG_R0)


def verify_overrides():
    from sdk.check_startup import check

    cpu, symbols = check()
    snap = symbols["snapshot"]
    runtime = snap + 420
    cpu.mem_write(snap, bytes(508))
    cpu.mem_write(snap, struct.pack("<I", 64))
    cpu.mem_write(runtime + 4, b"\x06")  # Scheduled heating

    def run(name, *args):
        return call(cpu, symbols[name], *args, sp=symbols["__stack_end"])

    def period(start):
        cpu.mem_write(runtime + 14, struct.pack("<h", 1600 + 18 * 90))
        cpu.mem_write(runtime + 20, struct.pack("<II", start, start + 3600))
        cpu.mem_write(snap + 496, struct.pack("<I", start + 100))
        assert run("primary_target", snap, runtime) == 1600 + 18 * 90

    def edit(value):
        raw = int(1600 + value * 90)
        run("neo_target", snap, raw)
        assert run("primary_target", snap, runtime) == raw

    period(100000)
    edit(23)
    edit(18)
    period(103600)
    edit(18.5)
    period(107200)
    cpu.mem_write(symbols["dirty"], bytes(4))
    edit(18.5)
    assert cpu.mem_read(symbols["dirty"], 1)[0] & 0x10
    edit(19)
    period(110800)

    # Model a successful RTC write without the physical I2C device.
    def write_clock(machine, pc, size, data):
        machine.mem_write(
            symbols["neo_wall"], struct.pack("<I", machine.reg_read(UC_ARM_REG_R0))
        )
        machine.reg_write(UC_ARM_REG_R0, 1)
        machine.reg_write(UC_ARM_REG_PC, machine.reg_read(UC_ARM_REG_LR))

    clock = symbols["neo_set_clock"] & ~1
    cpu.hook_add(UC_HOOK_CODE, write_clock, begin=clock, end=clock)
    assert run("neo_set_time", snap, 110901)
    assert run("primary_target", snap, runtime) == 1600 + 18 * 90
    edit(19)
    assert run("neo_set_time", snap, 110902)
    assert run("primary_target", snap, runtime) == 1600 + 19 * 90
    print("Overrides expire and fresh targets work across programme boundaries")


def verify_hold_expiry():
    from sdk.check_startup import check

    cpu, symbols = check()
    snap = symbols["snapshot"]
    out = 0x20001000
    deadline = 120000
    for heating in (0, 64):
        cpu.mem_write(snap, bytes(508))
        cpu.mem_write(snap + 12, struct.pack("<I", deadline))
        for enabled, now, minutes, active in (
            (0, deadline - 60, 1, False),  # Duration written before enable
            (1, deadline - 1, 1, True),
            (1, deadline, 0, False),
            (1, deadline + 1, 0, False),
        ):
            cpu.mem_write(snap, struct.pack("<I", heating | enabled | 0x100))
            cpu.mem_write(snap + 496, struct.pack("<I", now))
            assert call(cpu, symbols["neo_report"], 0x101, out, snap,
                        sp=symbols["__stack_end"]) == 0
            report = cpu.mem_read(out + 1, 54)
            assert report[7:9] == bytes([0, minutes])
            assert report[2] == (0x81 if active else 0x01)
    print("Heating and timer hold flags expire with the countdown")


def verify():
    from sdk.check_startup import check

    cpu, symbols = check()
    buf = 0x20002C00
    assert symbols["__noinit_end"] <= buf

    def run(name, *args):
        return call(cpu, symbols[name], *args, sp=symbols["__stack_end"])

    # The radio initialiser must not wait for a wake-up SysTick on cold boot.
    assert cpu.mem_read(symbols["fastXtalStartup"], 1) == b"\0"
    run("halCommonBlockUntilXtal")
    assert run("neo_report", 0x101, buf, symbols["snapshot"]) == 0
    assert cpu.mem_read(buf, 2) == bytes([54, REVISION])
    assert run("neo_basic", buf, 0, buf + 128) == 0
    attrs = bytes.fromhex("10 5a 00 0000 0400 0500 0700")
    cpu.mem_write(buf, attrs)
    assert run("neo_basic", buf, len(attrs), buf + 128) == 19
    assert cpu.mem_read(buf + 128, 19) == bytes.fromhex(
        "18 5a 01 0000 00 20 01 0400 86 0500 86 0700 00 30 00"
    )
    calls = []
    security = 0
    network_state = 2
    scans, joins = [], []

    def stub(machine, pc, size, name):
        calls.append(name)
        if name == "emberGetNodeType":
            machine.mem_write(machine.reg_read(UC_ARM_REG_R0), b"\x02")
        if name == "emberStartScan":
            scans.append(machine.reg_read(UC_ARM_REG_R1))
        if name == "emberSetInitialSecurityState":
            state = machine.reg_read(UC_ARM_REG_R0)
            assert machine.mem_read(state + 2, 16) == b"ZigBeeAlliance09"
        if name == "emberJoinNetwork":
            joins.append(bytes(machine.mem_read(machine.reg_read(UC_ARM_REG_R1), 8)))
        results = {
            "emberNetworkState": network_state,
            "emberSetInitialSecurityState": security,
        }
        machine.reg_write(UC_ARM_REG_R0, results.get(name, 0))
        machine.reg_write(UC_ARM_REG_PC, machine.reg_read(UC_ARM_REG_LR))

    for name in (
        "emberGetNodeType",
        "emberNetworkInit",
        "emberGetRadioChannel",
        "emberStopScan",
        "emberStartScan",
        "emberNetworkState",
        "emberSetInitialSecurityState",
        "emberJoinNetwork",
        "emberLeaveNetwork",
    ):
        addr = symbols[name] & ~1
        cpu.hook_add(UC_HOOK_CODE, stub, name, addr, addr)

    ieee = bytes(range(8, 16))
    run("neo_network_restore")
    assert calls.count("emberNetworkInit") == 1
    assert not scans and "emberLeaveNetwork" not in calls
    assert "__commission" not in symbols
    cpu.mem_write(symbols["emLocalEui64"], ieee)
    settings = symbols["snapshot"]
    saved = bytes(cpu.mem_read(settings, 420))

    def service(second):
        cpu.mem_write(settings + 500, struct.pack("<I", second))
        run("neo_join_service")

    def command(sender=0, target=ieee, version=REVISION):
        frame = bytes([21, 196, 16, 114, 64, version]) + target
        cpu.mem_write(buf, frame)
        return run("neo_handover", sender, buf, len(frame))

    def beacon(pan, channel=11, permit=1):
        cpu.mem_write(buf, struct.pack("<HBB8sBB", 0x4321, channel, permit, pan, 2, 0))
        run("emberNetworkFoundHandler", buf)

    assert run("neo_join_start") != 0
    assert not command(target=ieee[:-1])
    assert not command(target=ieee + PAN)  # Old directed command
    assert not command(sender=1)
    assert not command(target=bytes(8))
    assert not command(version=35)
    assert command() and not command()
    service(1)
    assert "emberLeaveNetwork" not in calls
    service(2)
    assert calls.count("emberLeaveNetwork") == 1
    network_state = 0
    run("neo_join_status", 0x91)
    service(6)
    for ch in range(11, 27):
        assert scans[-1] == 1 << ch
        beacon(PAN, ch, permit=0)
        run("emberScanCompleteHandler", ch, 0)
    assert not joins
    service(10)
    beacon(PAN)
    run("emberScanCompleteHandler", 11, 0)
    assert joins == [PAN]
    network_state = 2
    run("neo_join_status", 0x90)
    service(20)
    assert cpu.mem_read(settings, 420) == saved
    assert calls.count("emberLeaveNetwork") == 1
    # A later manual leave can join a different network.
    cpu.mem_write(symbols["neo_leave_requested"], b"\x01")
    service(21)
    network_state = 0
    run("neo_join_status", 0x91)
    assert run("neo_join_start") == 0
    beacon(b"another!")
    run("emberScanCompleteHandler", 11, 0)
    assert joins[-1] == b"another!"
    run("neo_join_status", 0x91)
    security = 1
    assert run("neo_join_start") == 0
    beacon(PAN)
    run("emberScanCompleteHandler", 11, 0)
    assert len(joins) == 2
    network_state = 2
    assert command()
    service(23)
    network_state = 0
    run("neo_join_status", 0x91)
    service(27)
    before = len(scans)
    service(141)
    service(150)
    assert len(scans) == before and calls.count("emberStopScan") == 1
    assert run("neo_join_start") == 0
    security = 0
    beacon(b"new home")
    run("emberScanCompleteHandler", 11, 0)
    assert joins[-1] == b"new home"
    assert cpu.mem_read(settings, 420) == saved
    print(
        f"v{REVISION} open-network migration, profile retention and independent panel pairing passed"
    )


if __name__ == "__main__":
    from sdk.check_loop import run

    if not __debug__:
        raise SystemExit("Enable Python assertions")
    run()
    from sdk.check_recovery import run as recovery
    recovery()
    from sdk.check_saves import run as interrupted_saves
    interrupted_saves()
    verify_overrides()
    verify_hold_expiry()
    verify()
