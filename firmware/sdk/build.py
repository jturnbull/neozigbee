"""Compile EM357 application objects from source and link the SDK's IAR libraries."""

from pathlib import Path
from hub.mixed.revision import REVISION
import os
import time
import subprocess
import re

HERE = Path(__file__).resolve().parent
WORK = HERE.parent
SDK = Path(os.environ["EM35X"]).resolve()
OUT = WORK.parent / "build" / "firmware"
PREFIX = str(Path(os.environ["ARM_BIN"]).resolve() / "arm-none-eabi-")
ELF = OUT / "neostat.elf"


def call(args):
    subprocess.run(args, cwd=SDK, check=True)


def build():
    from sdk.origins import INTEGRATION, report

    config = (SDK / "stack/config/config.h").read_text()
    for name, version in (
        ("MAJOR_VERSION", 5),
        ("MINOR_VERSION", 0),
        ("PATCH_VERSION", 0),
        ("BUILD_NUMBER", 95),
    ):
        if not re.search(rf"^#define\s+EMBER_{name}\s+{version}\s*$", config, re.M):
            raise SystemExit("Expected EmberZNet 5.0.0 build 95 for EM35x")
    OUT.mkdir(parents=True, exist_ok=True)
    project = Path("app/sensor/ewb-em357/sensor.ewp")

    def files(ext):
        for path in re.findall(
            r"<name>\$PROJ_DIR\$(.*?\." + ext + r")</name>", (SDK / project).read_text()
        ):
            yield Path(os.path.normpath(str(project.parent) + path.replace("\\", "/")))

    arch = ["-mthumb", "-mcpu=cortex-m3", "-fshort-enums", "-fshort-wchar"]
    epoch = int(os.environ.get("SOURCE_DATE_EPOCH", time.time())) - 946684800
    if not 0 < epoch < 3155760000:
        raise ValueError("Build date outside RTC range")
    flags = [
        f"-DNEO_BUILD_TIME={epoch}u",
        f"-ffile-prefix-map={WORK.parent}=.",
        f"-DNEO_REVISION={REVISION}",
        "-std=gnu11",
        "-Os",
        "-ffunction-sections",
        "-fdata-sections",
        "-fno-strict-aliasing",
        "-I.",
        "-Istack",
        "-Iapp",
        "-Ihal",
        "-I" + str(HERE),
        "-I" + str(WORK),
        '-DPLATFORM_HEADER="platform.h"',
        '-DCONFIGURATION_HEADER="configuration.h"',
        '-DBOARD_HEADER="board.h"',
        "-DHAL_MICRO",
        "-DCORTEXM3",
        "-DCORTEXM3_EM357",
        "-DPHY_EM3XX",
        "-DEMBER_SERIAL1_MODE=EMBER_SERIAL_FIFO",
        "-DEMBER_SERIAL1_TX_QUEUE_SIZE=128",
        "-DEMBER_SERIAL1_RX_QUEUE_SIZE=16",
        "-DEMBER_SERIAL0_DEBUG",
    ]
    src = [
        x
        for x in files("c")
        if not str(x).startswith(("app/sensor", "app/util/bootload"))
        and not x.name.startswith("form-and-join")
        and x.name not in {"button.c", "buzzer.c", "led.c"}
    ]
    objs = []
    for path in src + sorted(WORK.glob("*.c")) + sorted(HERE.glob("*.c")):
        if path.name == "adc.c":
            # Match the neoStat V2 input range before the SDK queues a conversion.
            # SDK 5 masks this board-specific bit out of its public channel field.
            text = (SDK / path).read_text()
            old = "adcStaticConfig = ADC_1MHZCLK | ADC_ENABLE;"
            if text.count(old) != 1:
                raise ValueError("Unsupported SDK ADC initialisation")
            path = OUT / path.name
            path.write_text(
                text.replace(
                    old, "adcStaticConfig = ADC_1MHZCLK | ADC_ENABLE | 0x1000u;"
                )
            )
        if path.name == "sim-eeprom.c":
            text = (SDK / path).read_text()
            old = "__root __no_init int8u simulatedEepromStorage[SIMEE_SIZE_B] @ __SIMEE__;"
            if text.count(old) != 1:
                raise ValueError("Unsupported SDK EEPROM declaration")
            path = OUT / path.name
            path.write_text(
                text.replace(
                    old,
                    'VAR_AT_SEGMENT(int8u simulatedEepromStorage[SIMEE_SIZE_B], "SIMEE");',
                )
            )
        if path.name == "cstartup-iar-common.c":
            text = (SDK / path).read_text()
            path = OUT / "reset.c"
            path.write_text(
                text[: text.index("// Define the CUSTOMER_APPLICATION_VERSION")]
                + text[
                    text.index("static int16u savedResetCause;") : text.index(
                        "#ifdef INTERRUPT_DEBUGGING",
                        text.index("static int16u savedResetCause;"),
                    )
                ]
            )
        # Keep the thermostat routines together in the linker script.
        app = path.parent in (WORK, HERE) and path.stem not in INTEGRATION
        obj = OUT / (("neo_" if app else "") + path.stem + ".o")
        call([PREFIX + "gcc", *arch, *flags, "-c", path, "-o", obj])
        objs.append(obj)
    libs = [str(x).replace("-em3xx-debug", "-em3xx") for x in files("a")]
    for lib in ("security-library-link-keys", "install-code-library"):
        libs = [name.replace(lib + "-stub", lib) for name in libs]
    keep = [
        "neo_join_start",
        "emberInit",
        "emberTick",
        "halStackSeedRandom",
        "halCommonGetRandom",
        "halCommonCrc16",
        "halCommonCrc32",
        "neo_report",
        "update_schedule",
        "regulate",
    ]
    call(
        [
            PREFIX + "gcc",
            *arch,
            "-nostdlib",
            "-T",
            HERE / "em357.ld",
            "-Wl,--gc-sections,-Map," + str(OUT / "neostat.map"),
            *["-Wl,-u," + f for f in keep],
            *objs,
            "-Wl,--start-group",
            *libs,
            "-lc",
            "-lgcc",
            "-Wl,--end-group",
            "-o",
            ELF,
        ]
    )
    call([PREFIX + "size", ELF])
    call(
        [
            PREFIX + "objcopy",
            "-O",
            "binary",
            "--gap-fill",
            "0xff",
            ELF,
            OUT / "neostat.bin",
        ]
    )
    report(OUT)
    origins = (OUT / "origins.csv").read_text()
    for lib in (
        "security-library-link-keys",
        "install-code-library",
        "zigbee-pro-stack",
    ):
        if lib + ".a(" not in origins or lib + "-stub.a(" in origins:
            raise ValueError("Unexpected SDK linkage: " + lib)


if __name__ == "__main__":
    build()
