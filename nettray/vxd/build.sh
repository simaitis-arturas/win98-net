#!/bin/sh
# Build W98WIFI.VXD (dynamic NDIS protocol VxD for Windows 98).
# usage: vxd/build.sh [outdir]
set -eu
here=$(cd "$(dirname "$0")" && pwd)
out=${1:-$here/build}
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
mkdir -p "$out"
clang -target i686-pc-windows-msvc -march=i486 -mno-sse -mno-mmx -O2 \
      -ffreestanding -fno-builtin -fno-stack-protector \
      -fno-asynchronous-unwind-tables -fno-ident -Wall -Wextra \
      -c "$here/src/w98wifi.c" -o "$work/w98wifi.obj"
python3 -I "$here/../../tools/mkvxd.py" "$work/w98wifi.obj" "$out/W98WIFI.VXD" W98WIFI "W98WIFI wireless control VxD"
