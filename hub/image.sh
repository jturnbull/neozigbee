#!/bin/bash
# Build in a disposable tree so neither credentials nor generated files enter the checkout.
set -euo pipefail
export PATH=/usr/sbin:$PATH
umask 077
site=$(realpath "$1")
out=$(realpath -m "$2")
fat=$(realpath "$3")
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
cp -a "$(dirname "$0")" "$work/hub"
cd "$work/hub/mixed"
bash internal.sh "$site" "$out" "$fat"
bash rehearse.sh "$out"
