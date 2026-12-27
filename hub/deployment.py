#!/usr/bin/env python3
"""Back up and install the neoHub Rev C bridge and prepare neoStat V2 firmware."""

import io
import tarfile
import hashlib
import json
from pathlib import Path
import subprocess as sp

REGIONS = {"mmcblk1": 3959422976, "mmcblk1boot0": 2097152, "mmcblk1boot1": 2097152}
OTA = "5c2d17a12d98324b792b85dd9fd8f64b7600113bcc38043fbeb85d8d76a304d5"
FILES = {name: "/dev/" + name for name in REGIONS}
FILES.update(
    tcm2="/run/config/ota-files/tcm2",
    devices="/run/config/devices",
    zones="/run/config/zones",
    cid="/sys/block/mmcblk1/device/cid",
)


def digest(stream, output=None):
    h = hashlib.sha256()
    size = 0
    while chunk := stream.read(1024 * 1024):
        size += len(chunk)
        h.update(chunk)
        if output:
            output.write(chunk)
    return [size, h.hexdigest()]


def inspect(folder, key):
    def decrypt(name):
        return ["age", "-d", "-i", key, folder / (name + ".age")]

    manifest = json.loads(sp.check_output(decrypt("manifest")))
    if set(manifest) != set(FILES):
        raise ValueError("Incomplete backup")
    for name, (length, expected) in manifest.items():
        if length <= 0 or length != REGIONS.get(name, length):
            raise ValueError(f"Unexpected length for {name}")
        if name == "tcm2" and expected != OTA:
            raise ValueError("Unrecognised thermostat image")
        with sp.Popen(decrypt(name), stdout=sp.PIPE) as proc:
            restored = digest(proc.stdout)
            if proc.wait() or restored != [length, expected]:
                raise ValueError(f"Backup mismatch for {name}")
    print("Verified eMMC, both boot regions, device identity, zone map and v35 OTA")
    return manifest


def connection(args, host="neo-sd"):
    return [
        "ssh",
        "-F",
        args.ssh_config,
        "-oBatchMode=yes",
        "-oStrictHostKeyChecking=yes",
        host,
    ]


def backup(args):
    ssh = connection(args)
    sp.run(
        ssh
        + [
            """set -eu
test "$(cat /sys/block/mmcblk0/device/type)" = SD
test ! -e /state/live
test "$(cat /sys/block/mmcblk1/device/name)" = 004GA0
grep -q '^meshlinkhk2218' /run/config/version
for d in mmcblk1 mmcblk1boot0 mmcblk1boot1; do
    test "$(blockdev --getro /dev/$d)" = 1
done
cd /run/stock
sha256sum -c /run/link/vendor.sha256 >/dev/null
"""
        ],
        check=True,
    )
    recipient = sp.check_output(["age-keygen", "-y", args.key], text=True).strip()
    args.folder.mkdir(mode=0o700)
    manifest = {}
    for name, path in FILES.items():
        print(f"Backing up {name}", flush=True)
        with (
            sp.Popen(ssh + ["cat " + path], stdout=sp.PIPE) as source,
            sp.Popen(
                ["age", "-r", recipient, "-o", args.folder / (name + ".age")],
                stdin=sp.PIPE,
            ) as seal,
        ):
            manifest[name] = digest(source.stdout, seal.stdin)
            seal.stdin.close()
            if source.wait() or seal.wait():
                raise RuntimeError(f"Failed to back up {name}")
    sp.run(
        ["age", "-r", recipient, "-o", args.folder / "manifest.age"],
        input=json.dumps(manifest).encode(),
        check=True,
    )
    inspect(args.folder, args.key)


ROOT = Path(__file__).resolve().parent.parent
MIXED = ROOT / "hub/mixed"


def stock_boot(args):
    with sp.Popen(
        ["age", "-d", "-i", args.key, args.folder / "mmcblk1.age"], stdout=sp.PIPE
    ) as proc:
        proc.stdout.read(4194304)
        boot = proc.stdout.read(8388608)
        while proc.stdout.read(4194304):
            pass
        if proc.wait() or len(boot) != 8388608:
            raise ValueError("Cannot recover stock boot partition")
    return boot


def checksum(data):
    return hashlib.sha256(data).hexdigest()


def bundle(args):
    manifest = inspect(args.folder, args.key)
    cid = sp.check_output(["age", "-d", "-i", args.key, args.folder / "cid.age"])
    if checksum(cid) != manifest["cid"][1]:
        raise ValueError("Incorrect board identity")
    stock = stock_boot(args)
    files = {"cid": cid, "flash": (MIXED / "flash").read_bytes()}
    if args.action == "install":
        boot = (args.image / "boot.fat").read_bytes()
        state = (args.image / "state.tar").read_bytes()
        expected = f"{checksum(boot)}  boot.fat\n{checksum(state)}  state.tar\n"
        if (args.image / "SHA256SUMS").read_text() != expected:
            raise ValueError("Damaged installation files")
        hashes = []
        with tarfile.open(fileobj=io.BytesIO(state)) as tar:
            for item in tar:
                path = Path(item.name)
                if (
                    path.parts[0] != ".neostat"
                    or ".." in path.parts
                    or not (item.isfile() or item.isdir())
                ):
                    raise ValueError("Invalid state archive")
                if item.isfile():
                    name = path.relative_to(".neostat")
                    hashes.append(f"{checksum(tar.extractfile(item).read())}  {name}\n")
            system = tar.extractfile(".neostat/system.tgz")
            with tarfile.open(fileobj=system, mode="r:gz") as payload:
                board = payload.extractfile("./run/site/board.sha256").read().decode()
                if board.split()[0] != checksum(cid):
                    raise ValueError("Image belongs to another hub")
        files.update(
            {
                "state.tar": state,
                "state.sha256": "".join(hashes).encode(),
                "original.sha256": f"{checksum(stock)}  /dev/mmcblk1p1\n".encode(),
            }
        )
    else:
        boot = stock
    files["boot.fat"] = boot
    return archive_files(files)


def archive_files(files):
    files["SHA256SUMS"] = "".join(
        f"{checksum(data)}  {name}\n" for name, data in files.items()
    ).encode()
    buffer = io.BytesIO()
    with tarfile.open(fileobj=buffer, mode="w") as archive:
        for name, data in files.items():
            item = tarfile.TarInfo(name)
            item.mode = 0o700 if name == "send" else 0o600
            item.size = len(data)
            archive.addfile(item, io.BytesIO(data))
    return buffer.getvalue()


def flash(args):
    data = bundle(args)
    remote = """set -eu
umask 077
dir=$(mktemp -d /run/firmware.XXXXXX)
cd "$dir"
trap 'cd /; rmdir "$dir/history" 2>/dev/null || :; rm -f "$dir"/*; rmdir "$dir"' EXIT
tar xf -
sha256sum -c SHA256SUMS
test "$(cat cid)" = "$(cat /sys/block/mmcblk1/device/cid)"
"""
    if args.write:
        remote += "sh flash " + ("install" if args.action == "install" else "restore")
    elif args.action == "install":
        remote += "sha256sum -c original.sha256"
    sp.run(connection(args) + [remote], input=data, check=True)
    if not args.write:
        print("Preflight passed. No partitions written.")


def site(args):
    """Capture read-only room settings from the same board as the verified backup."""
    from ipaddress import IPv4Address
    import re
    import shutil
    from .mixed.inventory import identities
    from .migration import stock_pan

    bind = str(IPv4Address(args.bind))
    peer = str(IPv4Address(args.peer)) if args.peer else None
    if bind == peer or not re.fullmatch(r"(?:[0-9a-f]{2}:){5}[0-9a-f]{2}", args.mac):
        raise ValueError("Check reserved addresses and original MAC")
    manifest = inspect(args.folder, args.key)
    root = args.site.resolve()
    if root.is_relative_to(ROOT):
        raise ValueError("Keep site outside checkout")
    root.mkdir(mode=0o700)
    board = root / "site"
    board.mkdir()
    for name in ("zones", "devices", "tcm2"):
        data = sp.check_output(
            ["age", "-d", "-i", args.key, args.folder / (name + ".age")]
        )
        if checksum(data) != manifest[name][1]:
            raise ValueError("Changed backup")
        if name == "tcm2":
            (root / "stock-pan").write_text(stock_pan(data).hex())
        else:
            (root / name).write_bytes(data)
    inventory = json.loads((root / "zones").read_bytes())
    addresses = list(identities(root, inventory).values())
    mapping = dict(inventory=inventory, migrated={}, writes=True, finalised=False)
    (board / "mapping.json").write_text(json.dumps(mapping))
    (board / "mac").write_text(args.mac + "\n")
    hashes = sp.check_output(
        connection(args)
        + [
            """set -eu
test "$(blockdev --getro /dev/mmcblk1)" = 1
test "$(cat /sys/block/mmcblk0/device/type)" = SD
sha256sum /sys/block/mmcblk1/device/cid /run/config/serialNumber /run/config/devices /run/config/zones"""
        ],
        text=True,
    )
    cid, serial, devices, zones = [line.split()[0] for line in hashes.splitlines()]
    if [cid, devices, zones] != [manifest[k][1] for k in ("cid", "devices", "zones")]:
        raise ValueError("Wrong board or stale backup")
    (board / "board.sha256").write_text(hashes)
    with (root / "state.tar").open("xb") as out:
        sp.run(
            connection(args)
            + [
                """set -eu
mkdir /run/config-history
trap 'umount /run/config-history; rmdir /run/config-history' EXIT
mount -t ext4 -o ro,noload,nodev,nosuid,noexec /dev/mmcblk1p4 /run/config-history
test -s /run/config-history/dcb100
test ! -e /run/config-history/.neostat
mkdir -p /run/site-copy/often
trap 'rm -r /run/site-copy; umount /run/config-history; rmdir /run/config-history' EXIT
cp -a /run/config/. /run/site-copy/
cp -a /run/config-history/. /run/site-copy/often/
cd /run/site-copy
tar cf - ."""
            ],
            stdout=out,
            check=True,
        )
    with tarfile.open(root / "state.tar") as tar:
        hashes = []
        for item in tar:
            path = Path(item.name)
            if (
                path.is_absolute()
                or ".." in path.parts
                or not (item.isfile() or item.isdir())
            ):
                raise ValueError("Unexpected live state entry")
            if item.isfile():
                hashes.append(f"{checksum(tar.extractfile(item).read())}  {path}\n")
        (root / "state.sha256").write_text("".join(hashes))
    (root / "original.fat").write_bytes(stock_boot(args))
    shutil.copyfile(args.hostkey, root / "hostkey")
    shutil.copyfile(args.client, root / "client.pub")
    sp.run(["sh", MIXED / "issue.sh", root / "tls"], check=True)
    for role, config in [
        ("hub", dict(bind=bind, peer=peer, addresses=addresses, writes=True)),
        ("converter", dict(host=bind)),
    ]:
        (root / "tls" / role / "direct.json").write_text(
            json.dumps(dict(config, port=8443))
        )
    if peer:
        from .mixed.compose import compose
        from zigbee2mqtt.render import render_devices

        (root / "neostat.mjs").write_text(compose(render_devices(addresses, {})))
    for zone, address in zip(inventory, addresses):
        print(zone, address)
