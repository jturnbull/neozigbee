"""Run from a private RAM directory on the internal bridge."""

import os
import json
from pathlib import Path
import signal
import subprocess as sp
import sys
import time


if __package__:
    from ..mixed.inventory import check_mapping
    from ..mixed.observe import owner
else:
    sys.path.insert(0, "/run/link")
    from inventory import check_mapping
    from observe import owner


def processes():
    for path in Path("/proc").glob("[0-9]*"):
        try:
            parent = int((path / "status").read_text().split("PPid:")[1].split()[0])
            yield int(path.name), (parent, (path / "cmdline").read_bytes().split(b"\0"))
        except FileNotFoundError:
            pass


def check_ownership(namespace, app, owners, *, routing):
    if namespace.samefile("/proc/1/ns/pid") or not namespace.samefile(
        f"/proc/{app}/ns/pid"
    ):
        raise RuntimeError("Unexpected application namespace")
    # The old radio worker can exit while a device is joining elsewhere.
    # Routing only updates the map after the entire application has stopped.
    if not owners and routing:
        return
    if len(owners) != 1 or not namespace.samefile(f"/proc/{owners[0]}/ns/pid"):
        raise RuntimeError("Expected one active radio in the application namespace")


def check_input(data, args):
    network, target, wire = data[:8], data[8:16], data[16:]
    if len(network) != 8 or network in (bytes(8), b"\xff" * 8):
        raise ValueError("Invalid hub network")
    if args or len(target) != 8 or target in (bytes(8), b"\xff" * 8):
        raise ValueError("Expected one unicast target")
    from ota import verify_shared

    verify_shared(wire, Path("application").read_bytes())


def switch(mapping, zone, address, folder):
    if mapping["finalised"]:
        raise ValueError("Already finalised")
    if zone is None:
        mapping["finalised"] = True
    elif zone in mapping["migrated"]:
        raise ValueError("Room already migrated")
    else:
        mapping["migrated"][zone] = address
    check_mapping(folder, mapping)
    return mapping


def main():
    import fcntl

    lock = open("/run/room.lock", "a")
    fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
    data = Path("input").read_bytes()
    checking = sys.argv[1:] == ["--check"]
    from verify import verify

    mapping = verify(Path("/run/config"), Path("/state/live"), Path("/run/direct"))
    if mapping["finalised"] or mapping != json.loads(
        Path("/run/zone/mix/run/mapping.json").read_bytes()
    ):
        raise ValueError("Inactive stock radio or stale routes")
    change = sys.argv[1:] == ["--route"]
    if change:
        request = json.loads(data)
        if request["before"] != mapping:
            raise ValueError("Routes changed")
        switch(mapping, request["zone"], request["address"], Path("/state/live"))
    else:
        check_input(data, [] if checking else sys.argv[1:])
        from inventory import identities

        address = "0x" + data[8:16][::-1].hex()
        if (
            address
            not in identities(Path("/run/config"), mapping["inventory"]).values()
            or address in mapping["migrated"].values()
        ):
            raise ValueError("Not a stock room")
    if not os.access("/run/link/send", os.X_OK):
        raise RuntimeError("Missing sender")
    if not change:
        from ota import REVISION

        if (
            sp.check_output(["/run/link/send", "--revision"]).strip()
            != str(REVISION).encode()
        ):
            raise ValueError("Update the hub sender before migrating")
    table = dict(processes())
    (boot,) = [
        p for p, (_, cmd) in table.items() if cmd[:2] == [b"sh", b"/run/link/boot"]
    ]
    (launcher,) = [
        p
        for p, (parent, cmd) in table.items()
        if parent == boot and cmd[0] == b"unshare"
    ]
    (init,) = [p for p, (parent, _) in table.items() if parent == launcher]
    (app,) = [
        p
        for p, (parent, cmd) in table.items()
        if parent == init and cmd[0] == b"/usr/bin/heatmiserapp"
    ]
    namespace = Path(f"/proc/{init}/ns/pid")
    check_ownership(namespace, app, list(owner()), routing=change)
    marker = Path("/run/neostat-maintenance")
    if checking:
        print(
            "Verified private update, hub inventory and radio owner. No transmission."
        )
        return
    marker.mkdir(mode=0o700)
    try:
        os.kill(boot, signal.SIGSTOP)
        os.sync()
        os.kill(app, signal.SIGTERM)
        for _ in range(30):
            if not namespace.exists():
                break
            time.sleep(0.1)
        if namespace.exists():
            os.kill(init, signal.SIGKILL)  # Tear down this PID namespace only.
        for _ in range(50):
            if not Path(f"/proc/{init}").exists():
                break
            time.sleep(0.1)
        if list(owner()) or namespace.exists():
            raise RuntimeError("Radio still in use")
        if change:
            temp = Path("/state/mapping.new")
            temp.write_text(json.dumps(mapping))
            os.sync()
            temp.replace("/state/mapping.json")
            os.sync()
        else:
            sp.run(["/run/link/send"], input=data, timeout=1200, check=True)
    finally:
        os.kill(boot, signal.SIGCONT)
        marker.rmdir()
        print("Bridge supervisor resumed", flush=True)


if __name__ == "__main__":
    main()
