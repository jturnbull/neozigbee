#!/bin/bash
# In a clean Debian 13 build directory with ARM hard-float package lists.
set -euo pipefail
cd "$(dirname "$0")"
mkdir pkgs deps
cd pkgs
apt-get download \
    {dropbear-bin,libcrypt1,libgmp10,libtomcrypt1,libtommath1}:armhf \
    {python3.13-minimal,libpython3.13-minimal,libpython3.13-stdlib}:armhf \
    {libc6,libgcc-s1,libatomic1,zlib1g,libssl3t64,libexpat1,libbz2-1.0,liblzma5,libffi8}:armhf \
    {iproute2,libbpf1,libelf1t64,libmnl0,libxtables12,libselinux1,libpcre2-8-0}:armhf \
    {libcap2,libtirpc3t64,libgssapi-krb5-2,libkrb5-3,libk5crypto3}:armhf \
    {libcom-err2,libkrb5support0,libkeyutils1,libzstd1}:armhf
for package in *.deb; do dpkg-deb -x "$package" ../deps; done
