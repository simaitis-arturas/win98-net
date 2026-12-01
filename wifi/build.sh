#!/bin/sh
# The open Wi-Fi driver for the AR9285 (see README.md): FreeBSD's Atheros
# driver and 802.11 stack on a stand-in for FreeBSD's kernel, with a Windows
# 98 side around it. The chip layer alone and then the whole driver are built
# for the host and run against a simulated card with simulated access
# points; then W98ATH.SYS, its INF and ATHLOOK.EXE are written to OUT_DIR.
# Usage: build.sh OUT_DIR
# Needs clang and i686-w64-mingw32-gcc.
set -eu
here=$(cd "$(dirname "$0")" && pwd)
out=$(cd "$1" && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
cd "$here"

hal="freebsd/dev/ath/ath_hal"
src="$hal/ah.c $hal/ah_regdomain.c $hal/ah_eeprom_v3.c $hal/ah_eeprom_v14.c $hal/ah_eeprom_v4k.c
     $(ls $hal/ar5212/*.c $hal/ar5416/*.c $hal/ar9002/*.c) port/ah_port.c port/look.c"
inc="-Iport -Idrv -Ifreebsd -I$hal -Ifreebsd/dev/ath"
bsd="-Iport/bsd"            # FreeBSD's system headers, for the imported files only
# the imported code is built as it is: its warnings are FreeBSD's to fix
warn="-w"

echo "== the chip layer alone, against the simulated card"
mkdir "$work/host"
for f in $src; do
    # shellcheck disable=SC2086
    clang -std=gnu99 -O1 -ffreestanding -fno-builtin -fno-stack-protector -DPORT_HAVE_LIBC $warn $bsd $inc \
          -c "$f" -o "$work/host/$(basename "$f" .c).o"
done
# shellcheck disable=SC2086
clang -std=gnu11 -O1 -Wall -Wextra -Wno-unused-parameter -DPORT_HOST_TEST $inc -Itests -c tests/simcard.c -o "$work/simcard.o"
# shellcheck disable=SC2086
clang -std=gnu11 -O1 -Wall -Wextra -Wno-unused-parameter -DPORT_HOST_TEST $inc -Itests -c tests/test_hal.c -o "$work/test_hal.o"
clang -o "$work/test_hal" "$work/test_hal.o" "$work/simcard.o" "$work"/host/*.o
"$work/test_hal"

echo "== the driver: tests, then for Windows 98"
"$here/full/build.sh" "$work"

echo "== W98ATH.SYS, ATHLOOK.EXE"
tools=$here/../tools
i686-w64-mingw32-gcc -std=gnu11 -Os -march=i586 -mno-sse -mno-mmx -ffreestanding -fno-builtin \
    -fno-stack-protector -fno-asynchronous-unwind-tables -mno-stack-arg-probe -fno-ident -fno-jump-tables \
    -Wall -Wextra -Wno-unused-parameter -Iport -Idrv -I../win98 -c win98/w98ath.c -o "$work/w98ath.o"
# Variables without a start value would go to a .bss section, which has no
# bytes in the file. No driver that works on Windows 98 here has one, so they
# are given their zeros in the file, as part of .data.
i686-w64-mingw32-ld -r -o "$work/all0.o" "$work/w98ath.o" "$work/full/ATHFULL.O"
i686-w64-mingw32-objcopy --set-section-flags .bss=alloc,load,contents,data --rename-section .bss=.data \
    "$work/all0.o" "$work/all.o"
i686-w64-mingw32-gcc -nostdlib -nostartfiles -shared \
    -Wl,--subsystem,native -Wl,--entry,_DriverEntry@8 \
    -Wl,--image-base,0x10000 -Wl,--file-alignment,0x200 -Wl,--section-alignment,0x1000 \
    -Wl,--no-insert-timestamp -Wl,--disable-auto-import -Wl,--exclude-all-symbols -Wl,--strip-all \
    -o "$work/W98ATH.SYS" "$work/all.o" -lndis -lhal -lgcc
python3 -I "$tools/pefix.py" "$work/W98ATH.SYS" --only-import NDIS.SYS HAL.DLL
python3 -I "$tools/check_imports.py" "$work/W98ATH.SYS"
if i686-w64-mingw32-objdump -h "$work/W98ATH.SYS" 2>/dev/null | grep -q '\.bss'; then
    echo "W98ATH.SYS has a .bss section" >&2; exit 1
fi
i686-w64-mingw32-gcc -Os -march=i586 -mno-sse -mno-mmx -fno-stack-protector -fno-asynchronous-unwind-tables \
    -mno-stack-arg-probe -fno-builtin -Wall -Wextra -DWINVER=0x0400 -D_WIN32_WINNT=0x0400 \
    -o "$work/ATHLOOK.EXE" win98/athlook.c \
    -nostdlib -mwindows -Wl,--subsystem,windows:4.0 -Wl,--major-os-version,4 -Wl,--minor-os-version,0 \
    -Wl,--disable-dynamicbase -Wl,--disable-nxcompat -Wl,--no-insert-timestamp -Wl,--strip-all \
    -e _WinMainCRTStartup@0 -ladvapi32 -luser32 -lkernel32 -lgcc

cp "$work/W98ATH.SYS" "$work/ATHLOOK.EXE" "$out/"
perl -pe 's/\r?\n/\r\n/' win98/W98ATH.INF > "$out/W98ATH.INF"     # Windows 98 wants CRLF
ls -l "$out"
