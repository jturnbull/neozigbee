. ./runtime.sh
revision=$(python3 -c 'from revision import REVISION; print(REVISION)')
arm-linux-gnueabihf-gcc -static -Os -Wall -Wextra -Werror -DNEO_REVISION="$revision" ../ota/send.c -o "$root/run/link/send"
cp auto-init lease radio boot serve router.py revision.py inventory.py verify.py vendor.sha256 "$root/run/link/"
cp ../adapter.py direct.py supervise "$site/tls/hub/"{ca.crt,hub.key,hub.crt,direct.json} "$root/run/direct/"
cp "$site/site/"{board.sha256,mac} "$root/run/site/"
date +%s >"$root/run/site/built"
tar --owner=0 --group=0 --numeric-owner -czf "$out/lab.tgz" -C "$root" .
