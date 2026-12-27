# How the thermostat build works

## EmberZNet SDK

I built the firmware with EmberZNet PRO 5.0.0 build 95 for EM35x and Arm GNU Toolchain 16.2.Rel1. I used the [EM35x directory in the Zigbee-Project archive](https://github.com/yqyunjie/Zigbee-Project/tree/2bb294718ac2652fc98c5de08fb4bbd417680e1a/firmware/EmberZNet/EM35x). This is a third-party copy. If you have the original installer, the package is `ember-stack-Z5.0.0.0-em35x-dev.exe`. The similarly named EZSP package is for a separate host processor.

Extract the archive and point `--sdk` at `firmware/EmberZNet/EM35x` inside it. For `--arm`, select the Arm bare-metal toolchain for your build computer’s operating system and processor and use its `bin` directory. It contains `gcc`, `objcopy`, `nm` and `size`, all with the `arm-none-eabi-` prefix.

The SDK directory contains `stack/config/config.h`, `app/sensor/ewb-em357/sensor.ewp` and the project’s IAR libraries. Setup records the paths to the SDK and toolchain without downloading either. The build checks the version in `config.h` and writes the adapted sources under `build/firmware/`.

Silicon Labs [removed EM35x support in 6.9.0](https://www.silabs.com/documents/public/release-notes/emberznet-release-notes-6.9.0.0.pdf#page=13).

## Build checks

The build sets the neoStat V2 input range in a temporary copy of the SDK ADC driver. The tests check the register value for all six inputs and replay signed samples through the temperature report. The emulator exercises reset, the main loop, temperature sampling, display activity and network selection. Radio calls are simulated. The Python and Node tests cover routing and converter transactions.

## Wireless updates

The firmware erases the update area in 4 KiB sectors. The first sector starts at 0xe000, immediately after the settings area. The emulator checks each erase command and address against those boundaries.

The client accepts a unicast Image Notify with payload type 0 and jitter 100 from the coordinator on profile `0xc001`, cluster `0x0019`, endpoint 1. It requests up to 40 bytes per block and checks the sender endpoint, transaction number, image identity and offset. It supports newer versions of the shared 166,718-byte format with 36 blank bytes in the reserved area on page 85. It does not accept a stock downgrade or resume interrupted downloads.

The migration command only handles the initial move from Heatmiser’s v35 firmware. To test wireless updates during development on a detached thermostat, I used a separate sender to install a temporary test image and then send the original application again. The thermostat checks the package number, so the second transfer needed a higher number even though it contained the original application.

Each write is read back. The application uses the bootloader's EBL verifier before committing the OTA header or requesting Upgrade End. A valid response schedules the bootloader reset. The client trusts the coordinator for the source of updates. The checksums detect corruption and do not authenticate the publisher.

The standard test uses simulated storage and a stand-in verifier. With the original pilot's archived 8 KiB bootloader, run `./neozigbee test --bootloader /private/path/to/first.boot` to exercise its own verifier in Unicorn. The test checks the loader digest before execution. It sends a simulated v41 offer carrying the built v40 application, rejects a damaged payload, checks cancellation after three retries, then completes a fresh transfer and intercepts reset request `0x0202`. A separate emulator reconstructs flash from the staged page records and runs the archived loader up to the SDK reset vector. Radio and flash electronics are simulated throughout. The thermostat bootloader is separate from the neoHub’s SD card loader and isn’t included.

## How the thermostat changes networks

The hub looks up the room’s address in its inventory and checks it against the radio’s address table before sending the update. The destination network is chosen during pairing.

After reboot the thermostat first restores its saved network. A normal restart or later firmware update does not initiate migration. During a move, the old coordinator checks the new revision and sends a separate, addressed request on the manufacturer's cluster. The device checks the sender, revision and its own IEEE address. It acknowledges the request before leaving and starts a two-minute search. The request contains no destination. A successful join, timeout or reboot ends the automatic search. The stack stores membership after pairing.

Automatic and panel pairing scan channels 11 to 26 for open Zigbee PRO networks. This uses the public Zigbee interoperability link key. It offers less protection during joining than unique installation codes. Keep joining brief and check that only the intended device arrived. See [Silicon Labs on Zigbee joining security](https://docs.silabs.com/zigbee/9.1.2/zigbee-concepts-network/zb-3-security).

## What I tested

I installed this application wirelessly on one neoStat V2. I changed the transfer version to 44 for the test. The application still reports v40. The thermostat kept its pairing, programme and installer settings. To reproduce the package before I changed the transfer version, run `SOURCE_DATE_EPOCH=1798392000 ./neozigbee build` with the toolchain above. Its SHA-256 is `cac3aa1927e1056fd4799064584d99b72600437d3ad1e859530c14ad816e8236`.

The clock was within two seconds of the hub after the wireless restart. After a power cut, the display came back but the clock started from the build time. I corrected the clocks manually, then updated the bridge. I saw the hub receive clock reports and checked that the programmes still matched across all 12 zones. I tested automatic correction in simulation. I haven’t repeated the power cut with the updated bridge or checked the physical relay contacts.

## Where the source came from

The thermostat application was reconstructed from v35 machine code and adapted to the EmberZNet API. The application reports v40.
