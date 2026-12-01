#!/bin/sh
# Build the Bluetooth driver for Windows 98:
#
#   W98BT.SYS + W98BT.INF     USB Bluetooth HCI transport (WDM)
#
#   ./build.sh [outdir]       default outdir: ./build
#
# Its host tests (packet reassembly) run with the tray program's: ../tray/build.sh.
# Needs: i686-w64-mingw32-gcc (brew install mingw-w64), python3, perl.
set -eu
here=$(cd "$(dirname "$0")" && pwd)
tools=$here/../../tools
out=${1:-$here/build}
mkdir -p "$out"
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

CC=i686-w64-mingw32-gcc
# the DDK headers live next to the normal mingw headers
ddk=""
for d in $(echo | $CC -xc -E -v - 2>&1 | sed -n '/^#include <...> search starts here:/,/^End of search list./p' | grep '^ '); do
    [ -f "$d/ddk/ntddk.h" ] && ddk="$d/ddk" && break
done
[ -n "$ddk" ] || { echo "mingw DDK headers (ddk/ntddk.h) not found" >&2; exit 1; }

# freestanding WDM PE, imports from NTOSKRNL / HAL / USBD only
KCFLAGS="-Os -march=i486 -mno-sse -mno-mmx -ffreestanding -fno-builtin
         -fno-stack-protector -fno-asynchronous-unwind-tables -fno-ident -fno-jump-tables -fno-zero-initialized-in-bss
         -Wall -Wextra -Wno-unused-parameter -I$ddk -I$here/src"
# Win98's USBD.SYS exports decorated names (mingw's libusbd.a uses plain ones)
i686-w64-mingw32-dlltool -d "$here/usbd98.def" -l "$work/libusbd98.a"
for f in w98bt bt_reasm; do
    # shellcheck disable=SC2086
    $CC $KCFLAGS -c "$here/src/$f.c" -o "$work/$f.o"
done
$CC -nostdlib -nostartfiles -shared \
    -Wl,--subsystem,native -Wl,--entry,_DriverEntry@8 \
    -Wl,--image-base,0x10000 -Wl,--file-alignment,0x200 -Wl,--section-alignment,0x1000 \
    -Wl,--no-insert-timestamp -Wl,--disable-auto-import -Wl,--exclude-all-symbols -Wl,--strip-all \
    -o "$work/W98BT.SYS" "$work/w98bt.o" "$work/bt_reasm.o" "$work/libusbd98.a" -lntoskrnl -lhal -lgcc
python3 -I "$tools/pefix.py" "$work/W98BT.SYS" --only-import NTOSKRNL.EXE HAL.DLL USBD.SYS
python3 -I "$tools/check_wdm_imports.py" "$work/W98BT.SYS"
cp "$work/W98BT.SYS" "$out/"
perl -pe 's/\r?\n/\r\n/' "$here/win98/W98BT.INF" > "$out/W98BT.INF"     # Win98 wants CRLF
