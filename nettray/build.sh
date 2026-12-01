#!/bin/sh
# Build nettray.exe (Win32, runs on Windows 98) and run the host-side tests.
# Needs: i686-w64-mingw32-gcc (brew install mingw-w64), clang, python3, openssl.
# W98WIFI.VXD (the kernel helper the exe loads) is built by vxd/build.sh.
set -eu
here=$(cd "$(dirname "$0")" && pwd)
out=${1:-$here/build}
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
mkdir -p "$out"

# ---- host tests: crypto vectors + WPA2 handshake against a simulated AP
clang -O1 -Wall -Wextra -o "$work/test_crypto" "$here/tests/test_crypto.c" "$here/src/crypto.c"
"$work/test_crypto" >/dev/null && echo "crypto tests: ok"
clang -O1 -Wall -Wextra -o "$work/test_wpa" "$here/tests/test_wpa.c" "$here/src/wpa.c" "$here/src/crypto.c"
python3 -I "$here/tests/sim_ap.py" "$work/test_wpa" | tail -1

# ---- Win32 build (no CRT, Windows 4.0 subsystem, ANSI APIs only)
CC=i686-w64-mingw32-gcc
CFLAGS="-Os -march=i586 -mno-sse -mno-mmx -fno-stack-protector -fno-asynchronous-unwind-tables
        -mno-stack-arg-probe -fno-builtin -Wall -Wextra -Wno-unused-parameter -Wno-cast-function-type
        -DWINVER=0x0400 -D_WIN32_WINNT=0x0400 -D_WIN32_IE=0x0400
        -I$here/vxd/src"
LDFLAGS="-nostdlib -mwindows -Wl,--subsystem,windows:4.0 -Wl,--major-os-version,4
         -Wl,--minor-os-version,0 -Wl,--disable-dynamicbase -Wl,--disable-nxcompat -Wl,--no-insert-timestamp -Wl,--strip-all
         -e _WinMainCRTStartup"
LIBS="-lcomctl32 -lshell32 -ladvapi32 -lgdi32 -luser32 -lkernel32 -lgcc"

# Win98-style program icon (original artwork)
printf '1 ICON "%s"\n' "$here/nettray.ico" > "$work/nettray.rc"
i686-w64-mingw32-windres "$work/nettray.rc" -O coff -o "$work/nettray_res.o"

COMMON="$here/src/ui.c $here/src/wifi.c $here/src/eth.c $here/src/iphlp.c $here/src/wpa.c $here/src/crypto.c $here/src/log.c $here/src/rt.c"
# shellcheck disable=SC2086
$CC $CFLAGS -o "$out/NETTRAY.EXE" $COMMON "$here/src/vxdio.c" "$work/nettray_res.o" $LDFLAGS $LIBS
ls -l "$out/NETTRAY.EXE"
