#!/bin/bash
# Work on a private copy of p1. No block devices or partition table writes.
set -euo pipefail
umask 077
cd "$(dirname "$0")"
site=$(realpath "$1")
out=$(realpath -m "$2")
fat=$(realpath "$3")
test -f "$fat" && test "$(stat -c %s "$fat")" = 8388608
mkdir "$out"
. ./payload.sh
bash build.sh "$out/lab.tgz" internal-init
cp zImage neo.dtb test.dtb "$out/"
cd "$out"
cp "$fat" boot.fat
for name in zImage imx6ul-14x14-evk.dtb; do
    file=neo.dtb
    if test "$name" = zImage; then file=zImage; fi
    mdir -i boot.fat "::$name" >/dev/null
    mcopy -o -i boot.fat "$file" "::$name"
    mtype -i boot.fat "::$name" | cmp - "$file"
done
mkdir -p .neostat/live
cp "$site/site/mapping.json" .neostat/mapping.json
mv lab.tgz .neostat/system.tgz
tar xf "$site/state.tar" -C .neostat/live
(cd .neostat/live && sha256sum -c "$site/state.sha256")
tar --owner=0 --group=0 --numeric-owner -cf state.tar .neostat
sha256sum boot.fat state.tar >SHA256SUMS
