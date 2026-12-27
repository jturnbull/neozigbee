#!/bin/bash
# Synthetic state for an isolated QEMU rehearsal only.
set -euo pipefail
export PATH=/usr/sbin:$PATH
umask 077
dir=$(realpath "$1")
sh "$(dirname "$0")/mixed/issue.sh" "$dir/tls"
cd "$dir"
mkdir -p site live/often
printf '%s\n' '{"finalised":false,"inventory":{"Kitchen":1},"migrated":{"Kitchen":"0x0000000000000001"},"writes":true}' >site/mapping.json
printf '%s\n' '{"addresses":["0x0000000000000001"],"bind":"192.0.2.1","peer":"192.0.2.2","port":8443,"writes":true}' >tls/hub/direct.json
echo 02:00:00:00:00:01 >site/mac
echo '{"Kitchen":1}' >live/zones
echo '{"devices":{"1":[12,"1"]},"revdev":{"12":"1"}}' >live/devices
echo fixture >live/often/dcb100
echo fixture | sha256sum | sed 's|  -$|  /sys/block/mmcblk1/device/cid|' >site/board.sha256
(cd live && sha256sum zones devices often/dcb100 >../state.sha256 && tar cf ../state.tar .)
truncate -s 8M original.fat
mkfs.fat original.fat
touch empty
mcopy -i original.fat empty ::zImage
mcopy -i original.fat empty ::imx6ul-14x14-evk.dtb
