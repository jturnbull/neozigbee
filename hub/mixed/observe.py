"""Read the current zone state and request fresh blocks through the hub."""

import json
from pathlib import Path
import shutil
import socket


def query(key):
    with socket.create_connection(("127.0.0.1", 4242), 5) as connection:
        connection.sendall(json.dumps({key: 0}).encode() + b"\0")
        data = bytearray()
        while len(data) < 262144:
            part = connection.recv(8192)
            if not part:
                break
            data.extend(part)
            if b"\0" in part:
                return json.loads(data.split(b"\0", 1)[0])
    raise ValueError("Incomplete local reply")


def overrides(zones):
    return sorted(
        slot
        for slot, row in zones.items()
        if row["HOLD_ON"] or row["TEMPORARY_SET_FLAG"] or row["HOLD_TIME"] != "0:00"
    )


def sample(inventory, port):
    if query("GET_ZONES") != inventory:
        raise ValueError("Changed inventory")
    rows = query("GET_LIVE_DATA")["devices"]
    zones = {inventory[row["ZONE_NAME"]]: row for row in rows}
    if len(rows) != len(inventory) or set(zones) != set(inventory.values()):
        raise ValueError("Missing or duplicate device")
    sockets = [
        line.split()
        for table in ("tcp", "tcp6")
        for line in Path("/proc/net", table).read_text().splitlines()[1:]
        if line.split()[3] == "01"
    ]
    return dict(
        overrides=overrides(zones),
        offline=sorted(i for i, row in zones.items() if row["OFFLINE"]),
        timers=sorted(i for i, row in zones.items() if row.get("TIMECLOCK", False)),
        outputs={i: [row["HEAT_ON"], row["TIMER_ON"]] for i, row in zones.items()},
        targets={
            i: None if row.get("TIMECLOCK", False) else row["SET_TEMP"]
            for i, row in zones.items()
        },
        temperatures={i: row["ACTUAL_TEMP"] for i, row in zones.items()},
        cloud=any(row[2].endswith(":1F40") for row in sockets),
        direct=any(row[1].endswith(f":{port:04X}") for row in sockets),
        free=shutil.disk_usage("/state").free,
    )


def owner():
    uart = Path("/dev/ttymxc1").stat().st_rdev
    for link in Path("/proc").glob("[0-9]*/fd/*"):
        try:
            if link.stat().st_rdev == uart:
                yield int(link.parts[2])
        except FileNotFoundError:
            pass


def radio_off():
    # verify.py creates the marker only after the radio reports no network.
    if not Path("/run/link/radio-off").exists():
        return False
    if list(owner()):
        raise ValueError("Original radio serial port still in use")
    for task in Path("/proc").glob("[0-9]*/comm"):
        try:
            name = task.read_text().strip()
        except FileNotFoundError:
            continue
        if name == "hmmlx":
            raise ValueError("Original radio worker still present")
    return True


def snapshot(addresses, identities):
    import sys

    sys.path[:0] = ["/run/link", "/run/direct"]
    from router import relay

    run = Path("/run/zone/mix/run")
    mapping = json.loads((run / "mapping.json").read_bytes())
    if addresses and mapping != json.loads(Path("/state/mapping.json").read_bytes()):
        raise ValueError("Running room routes differ from the saved routes")
    inventory = mapping["inventory"]
    ids = identities(Path("/run/config"), inventory)
    cfg = json.loads(Path("/run/direct/direct.json").read_bytes())
    report = sample(inventory, cfg["port"])
    report.update(
        mapping=mapping,
        ids=ids,
        radio=radio_off(),
        links=[a for a in ids.values() if (run / (a + ".sock")).is_socket()],
    )
    report["blocks"] = {}
    for address in addresses:
        if address not in ids.values():
            raise ValueError("Unknown thermostat")
        report["blocks"][address] = [
            relay({"block": n}, str(run / (address + ".sock"))).hex()
            for n in range(257, 267)
        ]
    return report
