#!/bin/sh
# FreeBSD's Atheros driver (if_ath) and 802.11 stack (net80211), unchanged,
# on a layer that stands in for FreeBSD's kernel (../bsd, which the Ethernet
# driver shares, and what only Wi-Fi needs of it in full/bsd): compiled for
# the host and linked with a test against the simulated card, and compiled
# for Windows 98 into one object whose only open ends are the functions the
# Windows 98 side (../win98/w98ath.c) has to supply. The top of it is
# full/wifi_full.c: the interface of ../drv/wifi.h.
# Usage: build.sh OUT_DIR
# Needs clang and i686-w64-mingw32-gcc.
set -eu
here=$(cd "$(dirname "$0")" && pwd)
out=$(cd "$1" && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
cd "$here/.."

hal="freebsd/dev/ath/ath_hal"
ath="freebsd/dev/ath"
n="freebsd/net80211"
# the HAL and its layer, as ../build.sh builds them
halsrc="$hal/ah.c $hal/ah_regdomain.c $hal/ah_eeprom_v3.c $hal/ah_eeprom_v14.c $hal/ah_eeprom_v4k.c
        $(ls $hal/ar5212/*.c $hal/ar5416/*.c $hal/ar9002/*.c) port/ah_port.c port/look.c"
# the driver. Not built: if_ath_pci.c (full/ath_glue.c stands in for it, behind full/chip.h).
# if_ath_alq.c, if_ath_debug.c and if_ath_tdma.c are empty without their options.
drvsrc="$ath/if_ath.c $ath/if_ath_alq.c $ath/if_ath_beacon.c $ath/if_ath_btcoex.c $ath/if_ath_btcoex_mci.c
        $ath/if_ath_debug.c $ath/if_ath_descdma.c $ath/if_ath_dfs.c $ath/if_ath_drv.c $ath/if_ath_ioctl.c
        $ath/if_ath_keycache.c $ath/if_ath_led.c $ath/if_ath_lna_div.c $ath/if_ath_rate.c $ath/if_ath_rx.c
        $ath/if_ath_rx_edma.c $ath/if_ath_spectral.c $ath/if_ath_sysctl.c $ath/if_ath_tdma.c $ath/if_ath_tx.c
        $ath/if_ath_tx_edma.c $ath/if_ath_tx_ht.c $ath/ath_rate/sample/sample.c $ath/ath_dfs/null/dfs_null.c"
# net80211 for a station. Not imported: ieee80211_freebsd.c (full/ieee80211_port.c
# stands in for it), access point, ad hoc, WDS, mesh, TDMA, fast frames, ddb, alq, acl
netsrc="$n/ieee80211.c $n/ieee80211_action.c $n/ieee80211_ageq.c $n/ieee80211_amrr.c $n/ieee80211_crypto.c
        $n/ieee80211_crypto_ccmp.c $n/ieee80211_crypto_none.c $n/ieee80211_crypto_tkip.c $n/ieee80211_crypto_wep.c
        $n/ieee80211_dfs.c $n/ieee80211_ht.c $n/ieee80211_input.c $n/ieee80211_ioctl.c $n/ieee80211_monitor.c
        $n/ieee80211_node.c $n/ieee80211_output.c $n/ieee80211_phy.c $n/ieee80211_power.c $n/ieee80211_proto.c
        $n/ieee80211_radiotap.c $n/ieee80211_ratectl.c $n/ieee80211_ratectl_none.c $n/ieee80211_regdomain.c
        $n/ieee80211_scan.c $n/ieee80211_scan_sta.c $n/ieee80211_scan_sw.c $n/ieee80211_sta.c $n/ieee80211_vht.c
        $n/ieee80211_xauth.c
        freebsd/crypto/rijndael/rijndael-alg-fst.c freebsd/crypto/rijndael/rijndael-api.c
        freebsd/crypto/rijndael/rijndael-api-fst.c freebsd/net/if_media.c"
# ours
own="../bsd/bsd_libc.c ../bsd/bsd_kern.c ../bsd/bsd_mbuf.c ../bsd/bsd_ifnet.c ../bsd/bsd_pcicfg.c full/bsd/bsd_init.c
     full/ieee80211_port.c full/wlan.c"
# the card's driver under full/chip.h: the one file of ours that knows it is
# the Atheros driver. Another maker's card: another file here, and drvsrc
# and halsrc above
own="$own full/ath_glue.c"
# the interface of drv/wifi.h on top of it all
top="full/wifi_full.c"
# what does not depend on the card must not reach into its driver
if grep -nE 'dev/ath|opt_ath|ath_|HAL_|sc_' full/wifi_full.c full/wlan.c full/wlan.h; then
    echo "full/wifi_full.c, wlan.c and wlan.h must not name the Atheros driver: only full/ath_glue.c does" >&2
    exit 1
fi

halinc="-Iport/bsd -Iport -Ifreebsd -I$hal -Ifreebsd/dev/ath"
# for the driver and net80211, FreeBSD's kernel headers are ../bsd/include
# (and the two option headers of full/bsd/include)
inc="-I../bsd/include -I../bsd -Ifull/bsd/include -Ifull -Iport -Ifreebsd -I$hal -Ifreebsd/dev/ath"
# BSD_BASE_IS_AH_OSDEP: the layer's base types are the HAL's own (port/ah_osdep.h)
# BSD_MEM_RELEASE: the layer forgets the card's memory when the driver is
# taken down, so that the system side can give it back (wifi_destroy())
def="-D_KERNEL -D__FreeBSD__=16 -DBSD_BASE_IS_AH_OSDEP -DBSD_MEM_RELEASE"
# our own files see the imported headers as system headers: their warnings are FreeBSD's
owninc="-I../bsd/include -I../bsd -Ifull/bsd/include -Ifull -Iport -Idrv -isystem freebsd -isystem $hal -isystem freebsd/dev/ath"
ownwarn="-Wall -Wextra -Wno-unused-parameter"
# -fwrapv -fno-strict-aliasing: FreeBSD compiles its kernel so, and the code
# counts on it (net80211 compares tick counts that wrap around)
kern="-fwrapv -fno-strict-aliasing"
hostcc="clang -O1 -ffreestanding -fno-builtin -fno-stack-protector $kern -DPORT_HAVE_LIBC"
# -mno-ms-bitfields: mingw otherwise lays out structures as Microsoft's
# compiler does, which FreeBSD's packed structures with bit fields are not made for
w98cc="i686-w64-mingw32-gcc -Os -march=i586 -mno-sse -mno-mmx -mno-ms-bitfields -ffreestanding -fno-builtin
       -fno-stack-protector -fno-asynchronous-unwind-tables -mno-stack-arg-probe $kern -fstack-usage"

# The shared layer's objects keep the names they had when it was in full/bsd:
# the objects are linked in the order of their names, and so W98ATH.SYS
# stays, byte for byte, what it was before the layer moved.
obj() { echo "$1/$(echo "$2" | sed 's|^\.\./bsd/|full/bsd/|; s|/|_|g; s|\.c$|.o|')"; }

echo "== full: for the host"
mkdir "$work/host" "$work/w98"
# shellcheck disable=SC2086
for f in $halsrc; do $hostcc -std=gnu99 -w $halinc -c "$f" -o "$(obj "$work/host" "$f")"; done
# shellcheck disable=SC2086
for f in $drvsrc $netsrc; do $hostcc -std=gnu99 -w $def $inc -c "$f" -o "$(obj "$work/host" "$f")"; done
# shellcheck disable=SC2086
for f in $own; do $hostcc -std=gnu11 $ownwarn $def $owninc -c "$f" -o "$(obj "$work/host" "$f")"; done
# shellcheck disable=SC2086
for f in $top; do $hostcc -std=gnu11 $ownwarn $def $owninc -c "$f" -o "$work/$(basename "$f" .c).o"; done

# What FreeBSD's loader would have run or collected (SYSINIT, DECLARE_MODULE,
# TEXT_SET: each leaves a global, see ../bsd/include/bsd_compat.h) must be
# exactly what full/bsd/bsd_init.c names.
nm -g "$work"/host/freebsd_*.o | awk '$2 ~ /^[TDSR]$/ { print $3 }' |
    grep -E '^_?bsd_(sysinit|sysuninit|module|set)_' | sort -u > "$work/left.txt"
nm -u "$work/host/full_bsd_bsd_init.o" | awk '{ print $NF }' |
    grep -E '^_?bsd_(sysinit|sysuninit|module|set)_' | sort -u > "$work/named.txt"
if ! diff "$work/left.txt" "$work/named.txt" > "$work/reg.diff"; then
    echo "full/bsd/bsd_init.c and the imported files disagree (< left by the files, > named in bsd_init.c):" >&2
    cat "$work/reg.diff" >&2
    exit 1
fi
echo "$(wc -l < "$work/named.txt" | tr -d ' ') registrations (SYSINIT, modules, set entries), all named in bsd_init.c"

# shellcheck disable=SC2086
clang -std=gnu11 -O1 $ownwarn -DPORT_HOST_TEST -Iport -Ifreebsd -I$hal -Ifreebsd/dev/ath -Itests -c tests/simcard.c -o "$work/simcard.o"
# shellcheck disable=SC2086
clang -std=gnu11 -O1 $ownwarn -Iport -Itests -Ifull -I../bsd -c full/tests/test_link.c -o "$work/test_link.o"
# shellcheck disable=SC2086
$hostcc -std=gnu11 $ownwarn $def $owninc -c full/tests/test_bsd.c -o "$work/test_bsd.o"
clang -o "$work/test_link" "$work/test_link.o" "$work/test_bsd.o" "$work/simcard.o" "$work"/host/*.o
"$work/test_link"
# the whole driver through drv/wifi.h, with simulated access points
# shellcheck disable=SC2086
clang -std=gnu11 -O1 $ownwarn -Iport -Idrv -Itests -c full/tests/test_sta_full.c -o "$work/test_sta_full.o"
clang -o "$work/test_sta_full" "$work/test_sta_full.o" "$work/wifi_full.o" "$work/simcard.o" "$work"/host/*.o
"$work/test_sta_full"

echo "== full: for Windows 98"
# shellcheck disable=SC2086
for f in $halsrc; do $w98cc -std=gnu99 -w $halinc -c "$f" -o "$(obj "$work/w98" "$f")"; done
# shellcheck disable=SC2086
for f in $drvsrc $netsrc; do $w98cc -std=gnu99 -w $def $inc -c "$f" -o "$(obj "$work/w98" "$f")"; done
# shellcheck disable=SC2086
for f in $own $top; do $w98cc -std=gnu11 $ownwarn $def $owninc -c "$f" -o "$(obj "$work/w98" "$f")"; done
i686-w64-mingw32-ld -r -o "$work/ATHFULL.O" "$work"/w98/*.o
i686-w64-mingw32-size "$work/ATHFULL.O"
# The Windows 98 kernel's stack is small. What each function takes of it
# (the compiler's own count, -fstack-usage): the biggest, and none of ours
# may be above 512 bytes.
echo "the 15 biggest stack frames (bytes, function, file):"
cat "$work"/w98/*.su | awk -F'\t' '{ n = split($1, a, ":"); print "  " $2, a[n], a[1] }' | sort -k1,1nr | head -15
ours=$(cat "$work"/w98/full_*.su | awk -F'\t' '$2 > 512 { n = split($1, a, ":"); print a[n] " (" $2 ")" }')
if [ -n "$ours" ]; then
    echo "stack frames above 512 bytes in full/: $ours" >&2
    exit 1
fi
# What is still open: port/port.h's twelve functions, memset (the miniport,
# ../win98/w98ath.c, has it) and the compiler's own helpers (64-bit
# division: libgcc). Anything else would be a function of FreeBSD's kernel
# or of a C library that nobody supplies.
i686-w64-mingw32-nm -u "$work/ATHFULL.O" | awk '{ print $NF }' | sed 's/^_//' | sort -u > "$work/undef.txt"
echo "undefined in ATHFULL.O:" $(cat "$work/undef.txt")
allowed="port_alloc port_free port_delay port_log port_panic port_reg_read port_reg_write port_dma_alloc
         port_rx port_link port_pci_read port_pci_write memset
         __udivdi3 __umoddi3 __divdi3 __moddi3 __udivmoddi4 __divmoddi4"
bad=0
for s in $(cat "$work/undef.txt"); do
    case " $(echo $allowed) " in
    *" $s "*) ;;
    *) echo "ATHFULL.O needs $s, which nothing supplies" >&2; bad=1 ;;
    esac
done
[ "$bad" = 0 ]
mkdir -p "$out/full"
cp "$work/ATHFULL.O" "$out/full/"
ls -l "$out/full"
