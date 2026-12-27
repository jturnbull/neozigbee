import json
from hub.mixed.revision import REVISION
from pathlib import Path

HERE = Path(__file__).resolve().parent


def render_devices(addresses, library):
    import re

    if (
        not addresses
        or len(set(addresses)) != len(addresses)
        or any(
            not re.fullmatch(r"0x[0-9a-f]{16}", addr)
            or not 0 < int(addr, 16) < 2**64 - 1
            for addr in addresses
        )
    ):
        raise ValueError("Expected distinct device addresses")
    source = (HERE / "neostat.mjs").read_text()
    for marker, value in [
        ('"PROFILE_LIBRARY"', library),
        ('"DEVICE_ADDRESSES"', addresses),
    ]:
        if source.count(marker) != 1:
            raise ValueError("Invalid converter template")
        source = source.replace(marker, json.dumps(value))
    return source.replace("NEO_REVISION", str(REVISION))
