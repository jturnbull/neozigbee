#!/bin/bash
# Build the Rev C SD loader in a disposable directory.
set -euo pipefail
board=$(realpath "$(dirname "$0")")
cd "$1"
base=https://deb.debian.org/debian/pool/main/u/u-boot
while read -r hash file; do
    curl -fsSLO "$base/$file"
    echo "$hash  $file" | sha256sum -c -
done < "$board/SHA256SUMS"
dpkg-source --no-check -x u-boot_2025.01-3+deb13u1.dsc src
cd src
cp "$board"/neobackup*.dts* arch/arm/dts/
echo 'dtb-$(CONFIG_MX6UL) += neobackup.dtb' >> arch/arm/dts/Makefile
cp "$board/neobackup_defconfig" configs/
# The Rev C card slot uses USDHC1. USDHC2 is the internal eMMC.
evk=board/freescale/mx6ul_14x14_evk
sed -e 's/NAND_RE_B/SD1_CLK/g; s/NAND_WE_B/SD1_CMD/g; s/NAND_DATA0\([0-3]\)/SD1_DATA\1/g' \
    -e 's/USDHC2/USDHC1/g; s/ESDHC2_CLK/ESDHC_CLK/g; s/usdhc2_pads/usdhc1_pads/g' \
    "$evk/mx6ul_14x14_evk.c" > "$evk/neobackup.c"
sed -i 's/mx6ul_14x14_evk.o/neobackup.o/' "$evk/Makefile"

# The tested loader's image header was generated one second after compilation.
export ARCH=arm CROSS_COMPILE=arm-linux-gnueabihf- SOURCE_DATE_EPOCH=1797431790
make neobackup_defconfig
make -j4 u-boot-with-spl.imx
SOURCE_DATE_EPOCH=1797431791 tools/mkimage -A arm -T firmware -C none -O u-boot \
    -a 0x87800000 -e 0x87800000 -n 'U-Boot 2025.01 for mx6ul_14x14_evk board' \
    -d u-boot.bin u-boot.img
dd if=u-boot.img of=u-boot-with-spl.imx bs=1024 seek=68 conv=notrunc
echo 'c14bb04477440671e04cf43bba2a520773bbc22201a05ea51fbcacb40c0b92f1  u-boot-with-spl.imx' | sha256sum -c -
