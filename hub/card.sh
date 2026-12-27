#!/bin/bash
# Build files only. Do not identify or open host block devices.
set -euo pipefail
export PATH=/usr/sbin:$PATH
umask 077
if [ "$#" -ne 2 ]; then
    echo "Usage: bash hub/card.sh MANAGEMENT_DIR OUTPUT_DIR" >&2
    exit 2
fi
site=$(realpath "$1")
out=$(realpath -m "$2")
test -s "$site/hostkey" && test -s "$site/client.pub" || {
    echo "Expected hostkey and client.pub in $site" >&2
    exit 1
}
mkdir "$out"
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
cp -a "$(dirname "$0")" "$work/hub"
bash "$work/hub/uboot/build.sh" "$work"
boot="$work/src/u-boot-with-spl.imx"
cd "$work/hub/mixed"
. ./runtime.sh
cp lease vendor.sha256 "$root/run/link/"
tar --owner=0 --group=0 --numeric-owner -czf "$out/lab.tgz" -C "$root" .
bash build.sh "$out/lab.tgz" card-init
cp zImage neo.dtb "$out/"
cd "$out"
img=maintenance.img
truncate -s 256M "$img"
echo 'start=8192, type=c, bootable' | sfdisk "$img"
dd if="$boot" of="$img" bs=1024 seek=1 conv=notrunc
mkfs.fat -F32 -n NEOLAB --offset=8192 "$img"
mcopy -i "$img"@@4194304 zImage neo.dtb lab.tgz ::
for f in zImage neo.dtb lab.tgz; do mtype -i "$img"@@4194304 "::$f" | cmp - "$f"; done
cmp -n "$(stat -c %s "$boot")" "$boot" "$img" 0 1024
sha256sum "$img" > "$img.sha256"
