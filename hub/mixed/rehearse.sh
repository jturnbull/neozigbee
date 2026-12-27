#!/bin/bash
# The EVK only models SD cards. Test p1 and p4 with an isolated second controller.
set -euo pipefail
umask 077
export PATH=/usr/sbin:$PATH
cd "$(dirname "$0")"
dir=$(realpath "$1")
(cd "$dir" && sha256sum -c SHA256SUMS)
testdir=$(mktemp -d)
trap 'rm -rf "$testdir"' EXIT
tar xf "$dir/state.tar" -C "$testdir"
# Replace only the card type and physical identity test. Stop before networking.
sed -e 's/ = MMC$/ = SD/' -e '/^head -1 /,$d' internal-init >"$testdir/test-init"
cat >>"$testdir/test-init" <<'END'
test ! -b /dev/mmcblk0
test -s /state/live/often/dcb100
test -s /run/direct/hub.key
test -x /run/link/send
test "$(blockdev --getro /dev/mmcblk1p1)" = 1
test "$(blockdev --getro /dev/mmcblk1p2)" = 1
test "$(blockdev --getro /dev/mmcblk1p3)" = 1
echo check >/state/check
sync
test "$(cat /state/check)" = check
cd /run/link
python3.13 -B -c 'import json,inventory,pathlib; m=json.load(open("/state/mapping.json")); inventory.check_mapping(pathlib.Path("/state/live"),m)'
echo "Internal boot rehearsal passed"
reboot -f
END
bash build.sh "$testdir/.neostat/system.tgz" "$testdir/test-init"
cp test.dtb "$testdir/"
cd "$testdir"
node=$(fdtget test.dtb /aliases mmc1)
fdtput -d test.dtb "$node" no-sd
fdtput -d test.dtb "$node" non-removable
fdtput test.dtb "$node" broken-cd
mkdir data
mv .neostat data/
truncate -s 128M history
mkfs.ext4 -q -F -d data history
truncate -s 1G disk
printf 'start=8192,size=16384,type=c\nstart=24576,size=1048576\nstart=1073152,size=206848\nstart=1280000,size=262144\n' | sfdisk disk >/dev/null
dd if="$dir/boot.fat" of=disk bs=1M seek=4 conv=notrunc status=none
dd if=history of=disk bs=1M seek=625 conv=notrunc,sparse status=none
timeout 50 qemu-system-arm -M mcimx6ul-evk -m 512M -nographic -no-reboot -nic none \
    -kernel "$OLDPWD/zImage" -dtb test.dtb -append "console=ttymxc0,115200 root=/dev/mmcblk1p2 rootwait rw" \
    -drive if=sd,index=1,file=disk,format=raw >"$dir/rehearse.log" 2>&1 || :
grep 'Internal boot rehearsal passed' "$dir/rehearse.log"
