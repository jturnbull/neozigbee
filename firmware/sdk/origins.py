"""Account for every loadable byte of the new ELF using GNU ld's map."""

from collections import Counter
from pathlib import Path
import csv
import re


INTEGRATION = {"application", "ota_client", "main", "startup", "peripherals", "board", "lcd"}


def report(directory):
    lines = (
        (directory / "neostat.map")
        .read_text()
        .split("Linker script and memory map\n")[1]
    )
    totals = Counter()
    rows = []
    for section in ("text", "data"):
        header = re.search(r"^\." + section + r"\s+(0x\w+)\s+(0x\w+)", lines, re.M)
        start, size = [int(i, 16) for i in header.groups()]
        pos = start
        for line in lines[header.end() :].splitlines():
            if pos == start + size:
                break
            m = re.match(r"^ (?:\S+\s+|\s+)(0x[0-9a-f]+)\s+(0x[0-9a-f]+)\s*(.*)", line)
            if not m:
                continue
            addr, n = [int(i, 16) for i in m.groups()[:2]]
            if not n:
                continue
            if addr != pos:
                raise ValueError(hex(pos), line)
            path = m[3]
            name = Path(path).name
            if "*fill*" in line:
                kind = "Alignment"
            elif path.startswith("build/"):
                kind = "SDK archive"
            elif ".a(" in name:
                kind = "GNU runtime"
            elif name.startswith("neo_"):
                kind = "Reconstructed C"
            elif Path(name).stem in INTEGRATION:
                kind = "Integration C"
            elif name.endswith(".o"):
                kind = "SDK C"
            else:
                raise ValueError(line)
            totals[kind] += n
            rows.append((section, hex(pos), n, kind, name))
            pos += n
        if pos != start + size:
            raise ValueError(section, pos - start, size)
    with (directory / "origins.csv").open("w") as f:
        w = csv.writer(f, lineterminator="\n")
        w.writerow(["section", "address", "bytes", "origin", "object"])
        w.writerows(rows)
    total = sum(totals.values())
    if total != (directory / "neostat.bin").stat().st_size:
        raise ValueError("unaccounted flash contents")
    for name, count in totals.most_common():
        print(f"{name}: {count:,} bytes ({count / total:.2%})")
    print("Total loaded bytes", total)
