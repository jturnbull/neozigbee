#!/bin/bash
# Embed the digest of the exact private SD payload.
set -euo pipefail
umask 077
cd "$(dirname "$0")"
lab=$PWD
payload="$1"
hash=$(sha256sum "$payload" | cut -d' ' -f1)
sed "s/PAYLOAD_SHA256/$hash/" "$2" >boot-init
cat >contents <<END
dir /bin 755 0 0
dir /dev 755 0 0
dir /sys 755 0 0
dir /card 755 0 0
dir /proc 755 0 0
nod /dev/console 600 0 0 c 5 1
nod /dev/null 666 0 0 c 1 3
file /bin/busybox ${BUSYBOX:?} 755 0 0
file /init $lab/boot-init 755 0 0
END
export ARCH=arm CROSS_COMPILE=arm-linux-gnueabihf-
cd "${KERNEL:?}"
cp "$lab/../sd/lab.config" .config
scripts/config --set-str INITRAMFS_SOURCE "$lab/contents" -e GPIO_SYSFS -e GPIO_CDEV -e INOTIFY_USER -e OVERLAY_FS -e TMPFS_XATTR -e FHANDLE -e EXT4_FS_POSIX_ACL -e RTC_CLASS -e RTC_DRV_SNVS -e RTC_HCTOSYS
# Stock U-Boot replaces the device tree command line with a writable p2 root.
# Always boot the embedded init, including when the SD slot is empty.
scripts/config --set-str CMDLINE "console=ttymxc0,115200 panic=0 clk_ignore_unused" \
    -d CMDLINE_FROM_BOOTLOADER -e CMDLINE_FORCE
make olddefconfig
make -j6 zImage
cp arch/arm/boot/zImage .config "$lab/"
for flag in CMDLINE_FORCE GPIO_SYSFS EXT4_FS OVERLAY_FS NET_NS FEC MICREL_PHY; do grep -qx "CONFIG_$flag=y" .config; done
compile_tree() {
    local output=$1
    shift
    cpp -nostdinc -I include -I arch/arm/boot/dts/nxp/imx -undef -D__DTS__ "$@" -x assembler-with-cpp "$lab/mixed.dts" |
        dtc -q -I dts -O dtb -o "$lab/$output"
}
compile_tree neo.dtb
compile_tree test.dtb -DQEMU
cd "$lab"
for alias in ethernet0 mmc0 mmc1 serial1; do
    test "$(fdtget neo.dtb "$(fdtget neo.dtb /aliases "$alias")" status)" = okay
done
sha256sum zImage neo.dtb
