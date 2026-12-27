import json


def resolve(folder, zone, ieee, inventory):
    table = json.loads((folder / "devices").read_text())
    zones = json.loads((folder / "zones").read_text())
    devices = table["devices"]
    if (
        not zones
        or len(devices) != len(zones)
        or {str(v) for v in zones.values()} != set(devices)
        or zones != inventory
    ):
        raise ValueError("Zone map changed")
    reverse = {}
    for slot, (node, identity) in devices.items():
        if type(node) is not int or not 0 < node < 0xFFF8 or str(node) in reverse:
            raise ValueError("Invalid or duplicate radio address")
        reverse[str(node)] = slot
    if table["revdev"] != reverse:
        raise ValueError("Radio reverse index mismatch")
    node, saved = devices[str(zones[zone])]
    if (
        saved != str(int(ieee, 16))
        or sum(row[1] == saved for row in devices.values()) != 1
    ):
        raise ValueError("Pilot identity mismatch")
    return node


def routes(folder, inventory, migrated):
    if not isinstance(migrated, dict) or not migrated.keys() <= inventory.keys():
        raise ValueError("Unknown zone")
    result = {}
    for zone, ieee in migrated.items():
        if ieee != f"0x{int(ieee, 16):016x}" or not 0 < int(ieee, 16) < 2**64 - 1:
            raise ValueError("Invalid IEEE address")
        result[resolve(folder, zone, ieee, inventory)] = ieee
    return result


def identities(folder, inventory):
    table = json.loads((folder / "devices").read_text())["devices"]
    result = {
        zone: f"0x{int(table[str(slot)][1]):016x}" for zone, slot in inventory.items()
    }
    routes(folder, inventory, result)
    return result


def check_mapping(folder, mapping):
    inventory = mapping["inventory"]
    migrated = mapping["migrated"]
    if mapping["writes"] is not True or type(mapping["finalised"]) is not bool:
        raise ValueError("Invalid bridge configuration")
    if mapping["finalised"] and migrated.keys() != inventory.keys():
        raise ValueError("Unmigrated rooms remain")
    return routes(folder, inventory, migrated)
