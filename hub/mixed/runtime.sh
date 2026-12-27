# Shared private runtime for installation media and internal boot.
root="$out/root"
mkdir "$root"
deps=${DEPS:?}
mkdir -p "$root"/{etc,lib,usr/bin,usr/lib,tmp,run,var/run}
cp -a "$deps/usr/lib/python3.13" "$root/usr/lib/"
cp "$deps/usr/bin/"{ip,python3.13} "$deps/usr/sbin/dropbear" "$root/usr/bin/"
cp -a "$deps"/usr/lib/arm-linux-gnueabihf/*.so* "$root/lib/"
install -d -m700 "$root/root/.ssh"
install -m600 "$site/client.pub" "$root/root/.ssh/authorized_keys"
install -m600 "$site/hostkey" "$root/etc/hostkey"
echo /bin/sh >"$root/etc/shells"
echo 'root:x:0:0:root:/root:/bin/sh' >"$root/etc/passwd"
echo 'root:x:0:' >"$root/etc/group"
echo '127.0.0.1 localhost' >"$root/etc/hosts"
chmod 1777 "$root/tmp"
mkdir -p "$root/run/"{direct,link,site}
