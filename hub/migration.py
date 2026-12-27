"""One physical room per transaction. Recovery never transmits a second image."""

import json
import subprocess as sp
import struct
import time
from .deployment import ROOT, MIXED, archive_files, connection, checksum, OTA
from .mixed.revision import REVISION, SUPPORTED
from .mixed.inventory import identities
from firmware.ota import verify_shared


def status(args, addresses=(), *, starting=False):
    source = (
        (MIXED / "inventory.py").read_text()
        + "\n"
        + (MIXED / "observe.py").read_text()
        + f"\nprint(json.dumps(snapshot({list(addresses)!r}, identities)))"
    )
    return json.loads(
        sp.check_output(
            connection(args) + ["python3.13 -B -"],
            input=source.encode(),
            stderr=sp.PIPE if starting else None,
        )
    )


def checked_status(args):
    first = status(args)
    healthy(first)
    mapping = first["mapping"]
    current = status(args, mapping["migrated"].values())
    healthy(current)
    if current["mapping"] != mapping or current["ids"] != first["ids"]:
        raise ValueError("Room routes changed during the check")
    if current["radio"] != mapping["finalised"]:
        raise ValueError("Original radio startup state disagrees with saved routes")
    if any(current["ids"][z] != a for z, a in mapping["migrated"].items()):
        raise ValueError("Room address mismatch")
    validate(current, mapping["migrated"])
    print(f"Read all ten blocks from {len(mapping['migrated'])} migrated devices.")
    return current


def display(report):
    m = report["mapping"]
    for zone, slot in m["inventory"].items():
        route = "direct" if zone in m["migrated"] else "stock"
        target = report["targets"][str(slot)]
        heat, timer = report["outputs"][str(slot)]
        print(
            slot,
            zone,
            route,
            "offline" if slot in report["offline"] else "online",
            "timeclock" if target is None else f"{target} °C",
            ("timer on" if timer else "timer off")
            if target is None
            else ("heat requested" if heat else "no heat requested"),
            "override" if slot in report["overrides"] else "",
        )
    print(
        "Cloud connected",
        report["cloud"],
        "direct links",
        len(report["links"]),
        "original network disabled at startup",
        report["radio"],
    )


def healthy(state, missing=()):
    m = state["mapping"]
    allowed = {m["inventory"][name] for name in missing}
    if (
        set(state["offline"]) - allowed
        or not state["cloud"]
        or state["free"] < 32 * 1024**2
    ):
        raise ValueError("Check offline rooms, cloud and storage")
    if not set(m["migrated"].values()) <= set(state["links"]):
        raise ValueError("Missing direct link")


def unchanged(before, after):
    for name in ("ids", "timers"):
        if before[name] != after[name]:
            raise ValueError("Changed " + name)
    for name in ("targets", "outputs"):
        if before[name] != after[name]:
            raise ValueError("Check changed " + name + " before continuing")


def validate(state, zones):
    for zone in zones:
        slot = state["mapping"]["inventory"][zone]
        blocks = state["blocks"][state["ids"][zone]]
        b = bytes.fromhex(blocks[0])
        if len(blocks) != 10 or b[0] not in SUPPORTED or b[36] != 12 or b[1] & 16:
            raise ValueError("Unexpected thermostat revision, model or units")
        if bool(b[6] & 1) == (slot in state["timers"]):
            raise ValueError("Changed timeclock mode")
        if b[6] & 1:
            selection = b[35] & 31
            fraction = int.from_bytes(b[12:13], "little", signed=True)
            if selection > 4 or b[11:13] == b"\xff\xff" or abs(fraction) > 9:
                raise ValueError(f"{zone} has no valid primary temperature")
            if selection in (3, 4) and b[28] == 255:
                raise ValueError(f"{zone} has no floor temperature")
        target = state["targets"][str(slot)]
        if target is not None and float(target) != b[13] + b[14] / 10:
            raise ValueError("Room target mismatch")


def stock_pan(wire):
    if checksum(wire) != OTA:
        raise ValueError("Unexpected stock firmware in backup")
    rom = bytearray(wire[78:206])
    pos = 206
    while wire[pos : pos + 2] == b"\xfd\x03":
        size, address = struct.unpack_from(">HI", wire, pos + 2)
        if address != 0x08002000 + len(rom):
            raise ValueError("Invalid stock record")
        rom.extend(wire[pos + 8 : pos + 4 + size])
        pos += 4 + size
    return rom[0x27BA0:0x27BA8]


def maintenance(args, data, flag, application=b""):
    ota = (
        (ROOT / "firmware/ota.py")
        .read_text()
        .replace("from hub.mixed.revision import REVISION", f"REVISION = {REVISION}")
    )
    files = {
        "input": data,
        "application": application,
        "ota.py": ota.encode(),
        "observe.py": (MIXED / "observe.py").read_bytes(),
        "maintenance.py": (ROOT / "hub/ota/maintenance.py").read_bytes(),
    }
    cmd = (
        """set -eu
umask 077
dir=$(mktemp -d /run/upgrade.XXXXXX)
cd "$dir"
trap 'cd /; rm -f "$dir"/*; rmdir "$dir"' EXIT
tar xf -
sha256sum -c SHA256SUMS >/dev/null
python3.13 -Bu maintenance.py """
        + flag
    )
    sp.run(connection(args) + [cmd], input=archive_files(files), check=True)


def wait_for_routes(args, expected, allowed):
    # The hub can appear online while still loading its programme blocks.
    # Only repeat reads. The route has already been committed.
    deadline = time.monotonic() + 360
    last_error = None
    while time.monotonic() < deadline:
        time.sleep(5)
        try:
            current = status(args, starting=True)
            if (
                current["mapping"] != expected
                or not current["cloud"]
                or set(current["offline"]) - allowed
            ):
                continue
            return status(args, expected["migrated"].values(), starting=True)
        except sp.CalledProcessError as exc:
            if exc.returncode == 255:
                raise
            last_error = exc
    raise TimeoutError(
        "Route saved. Check bridge and room status before continuing."
    ) from last_error


def route(args, before, zone, missing=()):
    mapping = before["mapping"]
    address = before["ids"][zone] if zone is not None else None
    data = json.dumps(dict(before=mapping, zone=zone, address=address)).encode()
    maintenance(args, data, "--route")
    expected = dict(mapping, migrated=dict(mapping["migrated"]))
    if zone is None:
        expected["finalised"] = True
    else:
        expected["migrated"][zone] = address
    allowed = {mapping["inventory"][name] for name in missing}
    print(
        "Route saved. Waiting for the hub to restart and reading each device.",
        flush=True,
    )
    after = wait_for_routes(args, expected, allowed)
    healthy(after, missing)
    unchanged(before, after)
    validate(after, expected["migrated"])
    if after["mapping"] != expected or after["radio"] != expected["finalised"]:
        raise ValueError("Unexpected active routes or radio state")
    display(after)


def released(site, state):
    """A thermostat handed off without a bridge will be offline on the old hub."""
    result = set()
    for zone, address in state["ids"].items():
        receipt = site / (address + ".json")
        if zone in state["mapping"]["migrated"] or not receipt.exists():
            continue
        job = json.loads(receipt.read_text())
        if job["zone"] != zone or job["state"]["ids"] != state["ids"]:
            raise ValueError("Handover record does not match this house")
        result.add(zone)
    return result


def migrate(args):
    current = status(args)
    m = current["mapping"]
    zone = args.zone
    site = args.site
    pending = site / "pending.json"
    if pending.exists():
        raise ValueError(
            "Inspect pending.json before another transfer. Use connect after pairing."
        )
    missing = released(site, current)
    if (
        m["finalised"]
        or zone not in current["ids"]
        or zone in m["migrated"]
        or zone in missing
    ):
        raise ValueError("Select one stock room by exact name")
    healthy(current, missing)
    ids = identities(site, m["inventory"])
    if ids != current["ids"]:
        raise ValueError("Backup does not match live rooms")
    address = ids[zone]
    application = (ROOT / "build/firmware/neostat.bin").read_bytes()
    network = bytes.fromhex((site / "stock-pan").read_text())
    target = bytes.fromhex(address[2:])[::-1]
    wire = (ROOT / "build/firmware/neostat.ota").read_bytes()
    verify_shared(wire, application)
    data = network + target + wire
    maintenance(args, data, "--check", application)
    print(f"{zone} ({address}): keep joining closed until prompted.", flush=True)
    if not args.write:
        print("Preflight only. No firmware sent or routes changed.")
        return
    latest = status(args)
    healthy(latest, missing)
    unchanged(current, latest)
    if latest["mapping"] != m or released(site, latest) != missing:
        raise ValueError("Concurrent route change")
    with pending.open("x") as out:
        json.dump(dict(zone=zone, digest=checksum(data), state=current), out)
    maintenance(args, data, "", application)
    pending.rename(site / (address + ".json"))
    print(f"Check for {address} on your coordinator and close pairing when it appears.")
    print(
        "Joining is unconfirmed. Use connect only if you have a compatible neoHub bridge."
    )


def connect(args):
    """Attach an already paired room. This never sends firmware or requests leave."""
    zone, site = args.zone, args.site
    current = status(args)
    m = current["mapping"]
    if m["finalised"] or zone not in current["ids"]:
        raise ValueError("Select a room by exact name")
    address = current["ids"][zone]
    receipt = site / (address + ".json")
    pending = site / "pending.json"
    record = pending if pending.exists() else receipt
    job = json.loads(record.read_text())
    old = job["state"]
    if (
        job["zone"] != zone
        or old["ids"] != current["ids"]
        or old["mapping"]["inventory"] != m["inventory"]
    ):
        raise ValueError("No matching handover record")
    missing = released(site, current) - {zone}
    if address not in current["links"]:
        raise ValueError(
            f"Check pairing and request a temperature read through the bridge for {address}"
        )
    routed = zone in m["migrated"]
    check = status(args, m["migrated"].values() if routed else [address])
    if check["mapping"] != m or check["ids"] != current["ids"]:
        raise ValueError("Concurrent route change")
    healthy(check, missing if routed else missing | {zone})
    unchanged(current, check)
    slot = str(m["inventory"][zone])
    block = bytes.fromhex(check["blocks"][address][0])
    if not routed:
        # The original hub can report a placeholder once the thermostat leaves.
        if int(slot) in check["offline"] and check["targets"][slot] is not None:
            check["targets"][slot] = str(block[13] + block[14] / 10)
        if (
            check["targets"][slot] != old["targets"][slot]
            or check["outputs"][slot] != old["outputs"][slot]
        ):
            raise ValueError("Check changed room target or output before routing")
    validate(check, m["migrated"] if routed else [zone])
    if block[0] != REVISION:
        raise ValueError("Wrong firmware for the new route")
    if not args.write:
        print("Direct link verified. Routes unchanged.")
        return
    if routed:
        display(check)
    else:
        route(args, check, zone, missing)
    if record == pending:
        pending.rename(receipt)


def finalise(args):
    first = status(args)
    healthy(first)
    m = first["mapping"]
    if (
        m["finalised"]
        or not m["inventory"]
        or m["inventory"].keys() != m["migrated"].keys()
    ):
        raise ValueError("Require every room migrated and original network active")
    state = status(args, m["migrated"].values())
    healthy(state)
    unchanged(first, state)
    validate(state, m["inventory"])
    if state["mapping"] != m:
        raise ValueError("Routes changed")
    if args.write:
        route(args, state, None)
    else:
        print("All rooms verified. Original radio unchanged.")
