"""Validate the full stock and persistent routing tables before opening the radio."""

from pathlib import Path
import json
import sys
import subprocess
from inventory import check_mapping, identities


def verify(stock, state, direct):
    mapping = json.loads((state.parent / "mapping.json").read_text())
    config = json.loads((direct / "direct.json").read_text())
    if config["writes"] is not True or set(config["addresses"]) != set(
        identities(stock, mapping["inventory"]).values()
    ):
        raise ValueError("Inconsistent zone configuration")
    if check_mapping(stock, mapping) != check_mapping(state, mapping):
        raise ValueError("Wrong zone address")
    for name in ("devices", "zones", "serialNumber"):
        if (stock / name).read_bytes() != (state / name).read_bytes():
            raise ValueError("Persistent inventory mismatch")
    for name in ("profiles", "groups", "holidays", "holds", "recipes", "often/dcb100"):
        if not (state / name).stat().st_size:
            raise ValueError("Incomplete persistent state")
    if config["bind"] != Path("/run/leased").read_text().strip():
        raise ValueError("Unexpected DHCP address")
    return mapping


if __name__ == "__main__":
    config = verify(Path("/run/config"), Path("/state/live"), Path("/run/direct"))
    if sys.argv[1:] == ["--prepare"]:
        marker = Path("/run/link/radio-off")
        if config["finalised"]:
            subprocess.run(["/run/link/send", "--quiesce"], check=True)
            marker.touch()
        else:
            marker.unlink(missing_ok=True)
