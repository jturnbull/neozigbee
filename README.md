# neoZigbee

Zigbee is a wireless standard that lets devices such as light bulbs and thermostats form a mesh network around your house. Heatmiser’s neoStat thermostats use Zigbee to talk to the neoHub, which lets you control the heating from your phone using neoApp.

If you already have a Zigbee network, you might expect to be able to add your neoStats to it. However, Heatmiser’s firmware only lets them join the neoHub’s own network, so you end up running two Zigbee networks in the same house.

**neoZigbee lets you move your neoStat V2s to your own Zigbee network, one room at a time.** The new firmware uses standard Zigbee pairing, so the thermostats can join a compatible network without Zigbee2MQTT.

To keep using neoApp, you’ll need [Zigbee2MQTT](docs/zigbee2mqtt.md), which is software that manages a Zigbee network through a device called a coordinator. Once a thermostat leaves the neoHub’s network, the hub can’t reach it using its own radio. Our converter runs inside Zigbee2MQTT so the hub can read the temperature and change the heating programme through your coordinator instead. Without it, a thermostat you move still runs its programme and works from the panel, but you lose neoApp control of that room. neoZigbee doesn’t include a converter for other Zigbee software.

## How it works

The neoHub can boot from a microSD card, so we’ll run a temporary Linux system on it to back up the hub and install the new software. Once the hub is running from its own storage again, we’ll use its Zigbee radio to send new firmware to the thermostats without taking them off the wall.

When the thermostat restarts, the hub asks it to leave Heatmiser’s network and you open pairing on your own coordinator. The thermostat still runs its heating programme locally. A bridge on the hub exchanges commands and readings directly with the converter over an encrypted connection, so the room stays where it was in the app.

Once you’ve checked that every room works through the bridge, you can [retire the original Zigbee network](#retire-the-original-network). The neoHub then talks to Zigbee2MQTT over Ethernet and your coordinator handles the radio traffic.

## What you need

* Heatmiser neoStat V2 thermostats running stock v35 with Celsius selected and a [neoHub V2 Rev C](docs/hardware.md) running 2218 with `004GA0` storage.
* A microSD card of at least 256 MiB and a card reader.
* A Zigbee PRO coordinator that accepts standard joining.
* [Zigbee2MQTT](docs/zigbee2mqtt.md) and an MQTT broker to keep using neoApp. This guide assumes you have both.
* A computer to build the firmware and a [Debian 13 ARM64 VM](docs/hub.md) to build the card and install the hub software.

## Before opening the hub

Download `neozigbee-source.zip` and `SHA256SUMS` from [Releases](https://github.com/jturnbull/neozigbee/releases). From the download directory, verify and extract the source on your build computer. Use the same ZIP for the VM.

```sh
shasum -a 256 -c SHA256SUMS
unzip neozigbee-source.zip
cd neozigbee-0.1.3
```

Run the rest of the commands from the directory containing `./neozigbee`. The build computer needs Python 3.10 or later with venv and pip, a C compiler, Node 22 and npm.

While the original hub is online, find its Ethernet MAC address in your router’s DHCP leases and reserve its current IPv4 address. Reserve the Zigbee2MQTT host’s address too. Both are built into the hub image and [can’t be changed after installation](docs/recovery.md#if-you-need-to-reinstall-the-hub-software). We’ll use them when we [prepare the hub configuration](docs/hub.md#connect-to-the-hub).

## Build the thermostat firmware

The neoStat uses a Silicon Labs EM357. You’ll need [EmberZNet PRO](https://www.silabs.com/software-and-tools/zigbee-emberznet) **5.0.0 build 95 for EM35x** and [Arm GNU Toolchain 16.2.Rel1](https://developer.arm.com/downloads/-/arm-gnu-toolchain-downloads) for `arm-none-eabi`. The [EM35x directory in this third-party archive](https://github.com/yqyunjie/Zigbee-Project/tree/2bb294718ac2652fc98c5de08fb4bbd417680e1a/firmware/EmberZNet/EM35x) contains the SDK. The [firmware notes](docs/firmware.md) explain how to identify the right SDK.

Replace both paths with the directories you extracted.

```sh
./neozigbee setup --sdk /path/to/EmberZNet/EM35x --arm /path/to/arm-toolchain/bin
./neozigbee build
./neozigbee test
```

The build prints `Built v40`. The tests run locally without connecting to the heating system. The [hardware test results](docs/firmware.md#what-i-tested) cover the firmware on one thermostat and the bridge on a 12-zone installation. After a power cut, [check the thermostat clocks](docs/recovery.md#after-a-power-cut).

## Build the microSD card

[Set up the VM and SSH keys](docs/hub.md#set-up-the-build-machine), then copy `build/firmware/neostat.bin` and `build/firmware/neostat.ota` to the same paths in the VM’s checkout. Run the remaining commands in the VM.

The card builder downloads and compiles U-Boot for the Rev C board, builds Linux and puts both on the card image.

```sh
bash hub/card.sh "$P/management" "$P/card"
(cd "$P/card" && sha256sum -c maintenance.img.sha256)
```

Copy `$P/card/maintenance.img` and `maintenance.img.sha256` from the VM to the computer with the card reader. Run `shasum -a 256 -c maintenance.img.sha256` there. In your disk imaging tool select `maintenance.img` as the source and the whole microSD card as the destination. Writing the image replaces the contents of the card.

## Boot the neoHub from the card

1. Disconnect power and open the neoHub case.
2. Move **both DIP switches on SW2 towards ON** and insert the microSD card.
3. Connect Ethernet and power. The hub starts Linux from the card and appears on your network as `neo-sd`.

[Configure SSH](docs/hub.md#connect-to-the-hub) using the address assigned to `neo-sd`. The card mounts the hub’s original system read-only. While it’s running, neoApp is offline and the thermostats continue to run their programmes.

## Back up and install the hub software

We’ll back up the hub’s internal storage, including the original thermostat firmware. The backup command also checks the board, software and backup contents. It should finish with `Verified eMMC, both boot regions, device identity, zone map and v35 OTA`.

```sh
age-keygen -o "$P/identity"
./neozigbee backup --ssh-config "$P/ssh" --folder "$P/backup" --key "$P/identity"
```

The `site` command prints the room names and device addresses and generates the Zigbee2MQTT converter. The hub accepts connections from the address given by `--peer`, which is the machine running Zigbee2MQTT.

```sh
./neozigbee site --ssh-config "$P/ssh" --folder "$P/backup" --key "$P/identity" \
  --site "$P/site" --client "$P/management/client.pub" --hostkey "$P/management/hostkey" \
  --mac "$ORIGINAL_MAC" --bind "$HUB_IP" --peer "$ZIGBEE_IP"
```

Leave the hub running from the card while we build the internal image from its settings and boot partition. The build tests the image in QEMU.

```sh
./neozigbee hub "$P/site" "$P/image" "$P/site/original.fat"
```

After `Internal boot rehearsal passed`, check the image against the hub.

```sh
./neozigbee install --ssh-config "$P/ssh" --folder "$P/backup" --key "$P/identity" --image "$P/image"
```

After `Preflight passed`, run the installer with `--write`.

```sh
./neozigbee install --ssh-config "$P/ssh" --folder "$P/backup" --key "$P/identity" --image "$P/image" --write
```

When the command finishes with `Internal boot partition readback passed`, disconnect power, remove the card and move **both SW2 switches away from ON**. Power the hub back up. It now uses its original Ethernet address, so [switch SSH to the hub’s reserved IP](docs/hub.md#switch-back-to-internal-storage). At this point every thermostat still runs its original firmware.

## Set up Zigbee2MQTT

[Install the generated converter](docs/zigbee2mqtt.md#install-the-converter) from `$P/site/neostat.mjs` before moving the first room. The bridge also needs the four files in `$P/site/tls/converter/` at `/config/neostat/` inside Zigbee2MQTT.

## Move a room

Set `ROOM` to the exact name printed by `site`. Choose a time when the target and heating output are stable, as the hub checks both during the move. The first command should show `Cloud connected True` and the room as `stock online`. The second checks the firmware file and hub, then prints the thermostat’s address without sending an update.

```sh
ROOM="Kitchen"
./neozigbee status --ssh-config "$P/ssh"
./neozigbee migrate --ssh-config "$P/ssh" --site "$P/site" --zone "$ROOM"
```

The wireless transfer pauses neoApp for every room for about ten minutes. The sender checks for an idle v35 thermostat before offering the update. Leave joining closed until the terminal says **Open pairing**.

```sh
./neozigbee migrate --ssh-config "$P/ssh" --site "$P/site" --zone "$ROOM" --write
```

At the prompt click [Permit join](https://www.zigbee2mqtt.io/guide/usage/pairing_devices.html) in Zigbee2MQTT. The thermostat searches for two minutes. Close pairing when the printed device address appears or the search ends. If the transfer stops or the thermostat doesn’t appear, see [recovery and manual pairing](docs/recovery.md).

Wait for Zigbee2MQTT to identify the thermostat as `neoStat-V2-standalone`, then [request a fresh reading](docs/zigbee2mqtt.md#check-a-room). This can take a few minutes.

We can now reconnect the room to neoApp. Check the bridge can read the thermostat first.

```sh
./neozigbee connect --ssh-config "$P/ssh" --site "$P/site" --zone "$ROOM"
```

After `Direct link verified`, save the route. This restarts the hub application.

```sh
./neozigbee connect --ssh-config "$P/ssh" --site "$P/site" --zone "$ROOM" --write
```

The command should finish with the room listed as `direct online`. Compare the temperature, target and programme in neoApp with the panel, then repeat this section for each remaining room. Keep `$P/site` between rooms because it contains the handover records.

## Retire the original network

This step requires a bridge connection for every entry in the hub’s inventory, including timeclocks. If any rooms still use the original radio, leave it running. Once all rooms are connected, run the check below. It should report `All rooms verified`.

```sh
./neozigbee finalise --ssh-config "$P/ssh"
```

To stop the neoHub running its own Zigbee network and check the new connections, run

```sh
./neozigbee finalise --ssh-config "$P/ssh" --write
./neozigbee status --ssh-config "$P/ssh" --check
```

The final check should report that it read all ten blocks from each migrated device. The neoHub stays connected to Ethernet for neoApp. The [recovery notes](docs/recovery.md) cover interrupted transfers and what restoring the hub can undo.

## Other devices

Parts of the firmware may be useful for other thermostats with the same Silicon Labs radio, although the display, temperature inputs and relay connections are specific to this board. The [hardware notes](docs/hardware.md#neostat-v2) identify the tested board.

## Source and licence

This is an independent project. The thermostat application was reconstructed from v35 machine code and adapted to EmberZNet. The [MIT licence](LICENSE) covers original contributions to neoZigbee. Third-party rights remain with their owners. The SDK and U-Boot retain their own licences.
