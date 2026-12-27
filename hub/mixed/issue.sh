#!/bin/sh
# Create an installation-specific trust root. Keep all material outside Git.
set -eu
umask 077
mkdir "$1"
cd "$1"
mkdir hub converter
trap 'rm -f ca.key' EXIT
openssl req -x509 -newkey ec -pkeyopt ec_paramgen_curve:P-256 -nodes -days 3650 \
    -subj /CN=neoHub-local -addext basicConstraints=critical,CA:TRUE -addext keyUsage=critical,keyCertSign,cRLSign \
    -keyout ca.key -out hub/ca.crt
cp hub/ca.crt converter/
for role in hub converter; do
    usage=clientAuth
    test "$role" != hub || usage=serverAuth
    printf 'basicConstraints=critical,CA:FALSE\nextendedKeyUsage=%s\nsubjectAltName=DNS:%s.local\n' "$usage" "$role" >extensions
    openssl req -new -newkey ec -pkeyopt ec_paramgen_curve:P-256 -nodes \
        -subj "/CN=$role.local" -keyout "$role/$role.key" -out request
    openssl x509 -req -in request -CA hub/ca.crt -CAkey ca.key -CAcreateserial \
        -extfile extensions -days 1095 -out "$role/$role.crt"
done
rm -f request extensions hub/ca.srl
