#!/bin/sh
# The open Ethernet driver for the AR8132 (see README.md): FreeBSD's alc
# driver and its PHY driver, unchanged, on the stand-in for FreeBSD's kernel
# that the Wi-Fi driver uses too (../bsd), with a Windows 98 side around it.
# The driver is built for the host and run against a simulated card; then
# it is built for Windows 98 into one object whose only open ends are the
# functions the Windows 98 side has to supply, and W98ALC.SYS, its INF and
# ALCLOOK.EXE are written to OUT_DIR.
# Usage: build.sh OUT_DIR
# Needs clang and i686-w64-mingw32-gcc.
set -eu
here=$(cd "$(dirname "$0")" && pwd)
out=$(cd "$1" && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
cd "$here"
tools=$here/../tools

# the imported files: the driver, the PHY's driver with FreeBSD's MII code
# under it, the media words
imp="freebsd/dev/alc/if_alc.c freebsd/dev/mii/mii.c freebsd/dev/mii/mii_physubr.c freebsd/dev/mii/atphy.c
     freebsd/net/if_media.c"
# the layer both drivers share, and the parts of it only this driver has
# (the device tree with PCI; the send queue)
bsd="../bsd/bsd_libc.c ../bsd/bsd_kern.c ../bsd/bsd_mbuf.c ../bsd/bsd_ifnet.c ../bsd/bsd_newbus.c ../bsd/bsd_pcicfg.c
     ../bsd/bsd_ether.c"
# ours: the card's driver under drv/nic.h (the one file that knows it is
# alc), and the interface of drv/eth.h on top
own="drv/alc_glue.c drv/eth.c drv/look.c"
# what does not depend on the card must not reach into its driver
if grep -nE 'dev/alc|dev/mii|alc_|ALC_|mii_' drv/eth.c drv/eth.h drv/look.c drv/look.h; then
    echo "drv/eth.c and drv/look.c must not name the alc driver: only drv/alc_glue.c does" >&2
    exit 1
fi

# FreeBSD makes miidevs.h from its list of PHYs when it builds; so do we
mkdir "$work/gen" "$work/host" "$work/w98"
awk -f tools/miidevs2h.awk freebsd/dev/mii/miidevs > "$work/gen/miidevs.h"

# for the imported files, FreeBSD's kernel headers are ../bsd/include
inc="-I../bsd/include -I../bsd -Iport -I$work/gen -Ifreebsd"
# BSD_NEWBUS, BSD_IF_SENDQ, BSD_MEM_RELEASE: the parts of the layer this
# driver needs and Wi-Fi does not (../bsd/include/bsd_compat.h).
# BSD_MBUF_MAX: packet buffers. The driver's receive ring always holds 256;
# up to 160 frames may be on their way out (drv/alc_glue.c's NIC_TX_MAX: the
# driver takes sent ones back when 153 have gathered, or once a second);
# 14 blocks of 30, 914 KB
def="-D_KERNEL -D__FreeBSD__=16 -DBSD_NEWBUS -DBSD_IF_SENDQ -DBSD_MEM_RELEASE -DBSD_MBUF_MAX=420"
# our own files see the imported headers as system headers: their warnings are FreeBSD's
owninc="-I../bsd/include -I../bsd -Iport -Idrv -I$work/gen -isystem freebsd"
ownwarn="-Wall -Wextra -Wno-unused-parameter"
# as the Wi-Fi driver's build: FreeBSD compiles its kernel with -fwrapv
# -fno-strict-aliasing; -mno-ms-bitfields keeps mingw from laying out
# structures as Microsoft's compiler does
kern="-fwrapv -fno-strict-aliasing"
hostcc="clang -O1 -ffreestanding -fno-builtin -fno-stack-protector $kern -DPORT_HAVE_LIBC"
w98cc="i686-w64-mingw32-gcc -Os -march=i586 -mno-sse -mno-mmx -mno-ms-bitfields -ffreestanding -fno-builtin
       -fno-stack-protector -fno-asynchronous-unwind-tables -mno-stack-arg-probe $kern -fstack-usage"

obj() { echo "$1/$(echo "$2" | sed 's|^\.\./||; s|/|_|g; s|\.c$|.o|')"; }

echo "== the driver: for the host, against the simulated card"
# shellcheck disable=SC2086
for f in $imp; do $hostcc -std=gnu99 -w $def $inc -c "$f" -o "$(obj "$work/host" "$f")"; done
# shellcheck disable=SC2086
for f in $bsd $own; do $hostcc -std=gnu11 $ownwarn $def $owninc -c "$f" -o "$(obj "$work/host" "$f")"; done

# What FreeBSD's loader would have collected (DRIVER_MODULE: each leaves a
# global, see ../bsd/include/bsd_newbus.h) must be exactly what
# drv/alc_glue.c names. Nothing else may be left for a loader: the stand-in
# has no SYSINIT, module or linker set that somebody would run for this driver.
nm -g "$work"/host/freebsd_*.o | awk '$2 ~ /^[TDSR]$/ { print $3 }' |
    grep -E '^_?bsd_(driver_.*_on|sysinit|sysuninit|module|set)_' | sort -u > "$work/left.txt"
nm -u "$work/host/drv_alc_glue.o" | awk '{ print $NF }' |
    grep -E '^_?bsd_(driver_.*_on|sysinit|sysuninit|module|set)_' | sort -u > "$work/named.txt"
if ! diff "$work/left.txt" "$work/named.txt" > "$work/reg.diff"; then
    echo "drv/alc_glue.c and the imported files disagree (< left by the files, > named in alc_glue.c):" >&2
    cat "$work/reg.diff" >&2
    exit 1
fi
echo "$(wc -l < "$work/named.txt" | tr -d ' ') drivers registered by the imported files, all named in alc_glue.c"

clang -std=gnu11 -O1 $ownwarn -Itests -Ifreebsd -c tests/simalc.c -o "$work/simalc.o"
clang -std=gnu11 -O1 $ownwarn -Iport -Idrv -Itests -I../bsd -Ifreebsd -c tests/test_alc.c -o "$work/test_alc.o"
clang -o "$work/test_alc" "$work/test_alc.o" "$work/simalc.o" "$work"/host/*.o
"$work/test_alc"

echo "== the driver: for Windows 98"
# shellcheck disable=SC2086
for f in $imp; do $w98cc -std=gnu99 -w $def $inc -c "$f" -o "$(obj "$work/w98" "$f")"; done
# shellcheck disable=SC2086
for f in $bsd $own; do $w98cc -std=gnu11 $ownwarn $def $owninc -c "$f" -o "$(obj "$work/w98" "$f")"; done
i686-w64-mingw32-ld -r -o "$work/ALCFULL.O" "$work"/w98/*.o
i686-w64-mingw32-size "$work/ALCFULL.O"
# The Windows 98 kernel's stack is small. What each function takes of it
# (the compiler's own count, -fstack-usage): the biggest, and none of ours
# (drv/ and the shared layer) may be above 512 bytes.
echo "the 15 biggest stack frames (bytes, function, file):"
cat "$work"/w98/*.su | awk -F'\t' '{ n = split($1, a, ":"); print "  " $2, a[n], a[1] }' | sort -k1,1nr | head -15
ours=$(cat "$work"/w98/drv_*.su "$work"/w98/bsd_*.su | awk -F'\t' '$2 > 512 { n = split($1, a, ":"); print a[n] " (" $2 ")" }')
if [ -n "$ours" ]; then
    echo "stack frames above 512 bytes in drv/ or ../bsd: $ours" >&2
    exit 1
fi
# What is still open: port/port.h's functions, memset (the miniport,
# win98/w98alc.c, has it) and the compiler's own helpers (64-bit division:
# libgcc). Anything else would be a function of FreeBSD's kernel or of a C
# library that nobody supplies.
i686-w64-mingw32-nm -u "$work/ALCFULL.O" | awk '{ print $NF }' | sed 's/^_//' | sort -u > "$work/undef.txt"
echo "undefined in ALCFULL.O:" $(cat "$work/undef.txt")
allowed="port_alloc port_free port_delay port_log port_panic port_reg_read port_reg_write port_reg_read16
         port_reg_write16 port_pci_read port_pci_write port_dma_alloc port_rx port_link memset
         __udivdi3 __umoddi3 __divdi3 __moddi3 __udivmoddi4 __divmoddi4"
bad=0
for s in $(cat "$work/undef.txt"); do
    case " $(echo $allowed) " in
    *" $s "*) ;;
    *) echo "ALCFULL.O needs $s, which nothing supplies" >&2; bad=1 ;;
    esac
done
[ "$bad" = 0 ]

echo "== W98ALC.SYS, ALCLOOK.EXE"
i686-w64-mingw32-gcc -std=gnu11 -Os -march=i586 -mno-sse -mno-mmx -ffreestanding -fno-builtin \
    -fno-stack-protector -fno-asynchronous-unwind-tables -mno-stack-arg-probe -fno-ident -fno-jump-tables \
    -Wall -Wextra -Wno-unused-parameter -Iport -Idrv -I../win98 -c win98/w98alc.c -o "$work/w98alc.o"
# Variables without a start value would go to a .bss section, which has no
# bytes in the file. No driver that works on Windows 98 here has one, so they
# are given their zeros in the file, as part of .data.
i686-w64-mingw32-ld -r -o "$work/all0.o" "$work/w98alc.o" "$work/ALCFULL.O"
i686-w64-mingw32-objcopy --set-section-flags .bss=alloc,load,contents,data --rename-section .bss=.data \
    "$work/all0.o" "$work/all.o"
i686-w64-mingw32-gcc -nostdlib -nostartfiles -shared \
    -Wl,--subsystem,native -Wl,--entry,_DriverEntry@8 \
    -Wl,--image-base,0x10000 -Wl,--file-alignment,0x200 -Wl,--section-alignment,0x1000 \
    -Wl,--no-insert-timestamp -Wl,--disable-auto-import -Wl,--exclude-all-symbols -Wl,--strip-all \
    -o "$work/W98ALC.SYS" "$work/all.o" -lndis -lhal -lgcc
python3 -I "$tools/pefix.py" "$work/W98ALC.SYS" --only-import NDIS.SYS HAL.DLL
python3 -I "$tools/check_imports.py" "$work/W98ALC.SYS"
if i686-w64-mingw32-objdump -h "$work/W98ALC.SYS" 2>/dev/null | grep -q '\.bss'; then
    echo "W98ALC.SYS has a .bss section" >&2; exit 1
fi
i686-w64-mingw32-gcc -Os -march=i586 -mno-sse -mno-mmx -fno-stack-protector -fno-asynchronous-unwind-tables \
    -mno-stack-arg-probe -fno-builtin -Wall -Wextra -DWINVER=0x0400 -D_WIN32_WINNT=0x0400 \
    -o "$work/ALCLOOK.EXE" win98/alclook.c \
    -nostdlib -mwindows -Wl,--subsystem,windows:4.0 -Wl,--major-os-version,4 -Wl,--minor-os-version,0 \
    -Wl,--disable-dynamicbase -Wl,--disable-nxcompat -Wl,--no-insert-timestamp -Wl,--strip-all \
    -e _WinMainCRTStartup@0 -ladvapi32 -luser32 -lkernel32 -lgcc

cp "$work/W98ALC.SYS" "$work/ALCLOOK.EXE" "$out/"
perl -pe 's/\r?\n/\r\n/' win98/W98ALC.INF > "$out/W98ALC.INF"     # Windows 98 wants CRLF
ls -l "$out"
