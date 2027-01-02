# Building the neoHub images

The maintenance card boots a temporary Linux system from microSD. The internal image uses the hub’s original bootloader and the settings captured from your installation. The VM needs access to the hub’s network throughout installation.

## Set up the build machine

Start with a [Debian 13 ARM64](https://www.debian.org/releases/trixie/arm64/) VM with internet access and about 12 GB of free space for the builds and backup. The card image uses a different compiler from the thermostat. The Debian packages below supply it.

Copy `neozigbee-source.zip` and `SHA256SUMS` into your home directory in the VM. Run the setup once as a regular user with sudo access.

```sh
sudo dpkg --add-architecture armhf
sudo apt-get update
sudo apt-get install unzip build-essential gcc-arm-linux-gnueabihf bison flex bc \
  libssl-dev libelf-dev libgnutls28-dev device-tree-compiler mtools dosfstools \
  fdisk e2fsprogs openssl qemu-system-arm python3-dev python3-setuptools \
  python3-pyelftools swig curl ca-certificates xz-utils bzip2 patch \
  age dropbear-bin openssh-client
cd "$HOME"
sha256sum -c SHA256SUMS
unzip neozigbee-source.zip
cd neozigbee-0.1.3
mkdir -p build/bb build/firmware
(cd build/bb && apt-get download busybox-static:armhf && dpkg-deb -x busybox-static*.deb .)
bash hub/sd/packages.sh
```

Extract the Linux 6.12.121 sources from the [Debian snapshot](https://snapshot.debian.org/file/5759a64cdee76c7f385370fceed90a82633839b8). The card and internal image builds use the same source tree.

```sh
curl -fsSL https://snapshot.debian.org/file/5759a64cdee76c7f385370fceed90a82633839b8 -o build/linux.deb
echo '22bc7e8374699d49d9ecbc294848d6e92c37d59ab5fee40cf3cd6e6f51909fb4  build/linux.deb' | sha256sum -c -
dpkg-deb -x build/linux.deb build/kernel
tar -C build -xf build/kernel/usr/src/linux-source-6.12.tar.xz
```

Run these exports from the extracted directory in each new shell. Keep the path free of spaces. `P` holds the backup, keys and room settings outside the checkout.

```sh
umask 077
export P="$HOME/neo-private"
export DEPS="$PWD/hub/sd/deps"
export KERNEL="$PWD/build/linux-source-6.12"
export BUSYBOX="$PWD/build/bb/usr/bin/busybox"
```

Generate the hub and client keys once. Both the card and the installed system use the same hub key.

```sh
mkdir -p "$P/management"
dropbearkey -t ed25519 -f "$P/management/hostkey"
ssh-keygen -q -t ed25519 -N '' -f "$P/management/client"
dropbearkey -y -f "$P/management/hostkey" | awk '/^ssh-ed25519 / {print "neo-sd", $1, $2}' > "$P/known_hosts"
```

[Build and boot the card](../README.md#build-the-microsd-card) before continuing.

## Connect to the hub

The hub needs Ethernet with DHCP, a default gateway and DNS. The card requests a DHCP lease as `neo-sd` using `02:4e:45:4f:22:18`. The installed system uses the hub’s original MAC address. Replace the example values below with the card’s current IP, the original hub MAC in lower case, the hub’s reserved IP and the Zigbee2MQTT host’s IP. The installed system checks that its DHCP lease matches `HUB_IP`. Both the card and installed hub accept SSH on TCP port 2222.

```sh
SD_IP=192.0.2.10
ORIGINAL_MAC=00:11:22:33:44:55
HUB_IP=192.0.2.11
ZIGBEE_IP=192.0.2.12

cat > "$P/ssh" <<EOF
Host neo-sd
    HostName $SD_IP
    User root
    Port 2222
    IdentityFile "$P/management/client"
    IdentitiesOnly yes
    HostKeyAlias neo-sd
    UserKnownHostsFile "$P/known_hosts"
    StrictHostKeyChecking yes
EOF
ssh -F "$P/ssh" neo-sd hostname
```

The command should print `neo-sd`. The backup checks for the `004GA0` storage layout, software 2218, the original application files and a known copy of the stock thermostat firmware. [Back up and install the hub software](../README.md#back-up-and-install-the-hub-software). You’ll need both `$P/identity` and `$P/backup` to restore the original boot files.

## Switch back to internal storage

After the hub restarts without the card, change the address in the SSH configuration. The alias remains `neo-sd`. If you opened another shell, set `HUB_IP` to the reserved address again.

```sh
sed -i "s/^    HostName .*/    HostName $HUB_IP/" "$P/ssh"
./neozigbee status --ssh-config "$P/ssh"
```

The hub needs a working Heatmiser cloud connection during migration. Startup uses `ntp.ubuntu.com` if the clock predates the build. The status command looks for an established connection to TCP port 8000 and reports `Cloud connected True` when it finds one. Once the stock rooms are online, [set up Zigbee2MQTT](../README.md#set-up-zigbee2mqtt).

## Files used after installation

Keep the private directory outside the checkout. The card image contains the SSH host key, and the site directory contains credentials and household settings.

| Path under `$P` | Purpose |
| --- | --- |
| `identity` and `backup/` | Decryption key and encrypted backup. The key is needed to read any saved data. |
| `ssh` and `management/`, plus `known_hosts` | SSH configuration, keys and pinned host identity for both boot modes. |
| `site/` | Room inventory, converter, certificates and a receipt for each room that has left the original network. |
| `card/maintenance.img` | Bootable card for maintenance and [hub recovery](recovery.md#if-you-need-the-original-hub-boot-files). |
| `image/` | Internal boot partition and state archive created for this hub. |

To resume in a new shell, restore the exports above and set `ROOM` to the original room name. Keep the existing keys and site directory. The backup and site commands create new directories and will fail if those names already exist.

```sh
./neozigbee verify --folder "$P/backup" --key "$P/identity"
./neozigbee status --ssh-config "$P/ssh"
```

## When the certificates expire

The `site` command issues the certificates for the connection between the hub and Zigbee2MQTT. They last 1,095 days, about three years. After that the bridge can’t connect and neoApp loses the migrated rooms. The thermostats keep running their programmes. To see the expiry date, run

```sh
openssl x509 -noout -enddate -in "$P/site/tls/converter/converter.crt"
```

There’s no renewal command in this release. The signing key is deleted once the certificates are issued, and the hub’s copy is inside the installed image, so replacing the files in Zigbee2MQTT isn’t enough. The installer [can’t run a second time](recovery.md#if-you-need-to-reinstall-the-hub-software).

## How the card boots

The [loader build](../hub/uboot/build.sh) downloads Debian’s U-Boot 2025.01-3+deb13u1 source package and verifies each file against [SHA256SUMS](../hub/uboot/SHA256SUMS). The Rev C board uses USDHC1 for microSD and USDHC2 for eMMC. The [board configuration](../hub/uboot/neobackup_defconfig) loads `zImage` and `neo.dtb` from the card’s FAT partition.

The builder reproduces the timestamps in the tested loader and verifies all 427,896 bytes before and after placing it at offset 1,024 in the image. I built the reference loader on Debian ARM64 with GCC 14.2.0-19 and GNU binutils 2.44. A different toolchain can change the binary and fail the checksum.

## Boot a fictional room

This optional QEMU test uses a fictional room and disposable keys. The image is only for the emulator.

```sh
mkdir build/site
printf 'synthetic\n' >build/site/hostkey
printf 'synthetic\n' >build/site/client.pub
bash hub/example.sh build/site
./neozigbee hub build/site build/image build/site/original.fat
```

Look for `Internal boot rehearsal passed` in `build/image/rehearse.log`. QEMU may wait for its 50-second timeout after printing that line. Use a new output directory for each build.

The rehearsal checks the archive checksum, read-only partitions, persistent storage and room mapping. It stops before the hub checks its physical identity or starts networking. It cannot test a thermostat, the original radio or the phone app.
