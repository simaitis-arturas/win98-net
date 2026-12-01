#!/bin/sh
# Build the Bluetooth programs for Windows 98 and run the host tests:
#
#   BTTRAY.EXE     tray icon, device search, pairing, mice and keyboards
#   BTTEST.EXE     radio test (console), writes BTTEST.LOG - built for
#                  troubleshooting, not part of the release
#
#   ./build.sh [outdir]       default outdir: ./build
#
# Needs: i686-w64-mingw32-gcc (brew install mingw-w64), clang, python3, perl.
set -eu
here=$(cd "$(dirname "$0")" && pwd)
drv=$here/../driver/src
out=${1:-$here/build}
mkdir -p "$out"
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

# the Bluetooth stack: plain C with no OS calls, the same files for Windows
# and for the tests
STACK="$here/src/host.c $here/src/pair.c $here/src/l2cap.c $here/src/sdp.c $here/src/hidp.c
       $here/src/input.c $here/src/mgr.c $here/src/btfmt.c $here/src/hidparse.c $here/src/keymap.c
       $here/src/hci.c $here/src/devlist.c"

# ---- host tests: packet reassembly (the driver's) and HCI parsing
clang -O1 -Wall -Wextra -I"$drv" -I"$here/src" -o "$work/test_bt" \
      "$here/tests/test_bt.c" "$drv/bt_reasm.c" "$here/src/hci.c" "$here/src/devlist.c"
"$work/test_bt"
# ---- host tests: the stack against a simulated controller and simulated
# devices; once as it is built for Windows (optimised), once with the
# address and undefined-behaviour sanitizers
# shellcheck disable=SC2086
clang -Os -Wall -Wextra -I"$drv" -I"$here/src" -o "$work/test_stack" \
      "$here/tests/test_stack.c" "$here/tests/sim.c" $STACK
"$work/test_stack"
# shellcheck disable=SC2086
clang -O1 -g -Wall -Wextra -fsanitize=address,undefined -fno-sanitize-recover=undefined \
      -I"$drv" -I"$here/src" -o "$work/test_stack_san" \
      "$here/tests/test_stack.c" "$here/tests/sim.c" $STACK
"$work/test_stack_san" > "$work/san.txt" || { cat "$work/san.txt"; exit 1; }
sed 's/$/ (with sanitizers)/' "$work/san.txt"

CC=i686-w64-mingw32-gcc
# ---- BTTEST.EXE: Win32 console program, no C runtime, runs on Windows 98
UCFLAGS="-Os -march=i586 -mno-sse -mno-mmx -fno-stack-protector -fno-asynchronous-unwind-tables
         -mno-stack-arg-probe -fno-builtin -Wall -Wextra -Wno-unused-parameter
         -DWINVER=0x0400 -D_WIN32_WINNT=0x0400 -I$drv -I$here/src"
ULDFLAGS="-nostdlib -mconsole -Wl,--subsystem,console:4.0 -Wl,--major-os-version,4
          -Wl,--minor-os-version,0 -Wl,--disable-dynamicbase -Wl,--disable-nxcompat -Wl,--no-insert-timestamp -Wl,--strip-all
          -e _mainCRTStartup"
# shellcheck disable=SC2086
$CC $UCFLAGS -o "$out/BTTEST.EXE" "$here/src/bttest.c" "$here/src/hci.c" \
    "$here/src/btio.c" "$here/src/rt.c" $ULDFLAGS -luser32 -lkernel32 -lgcc

# ---- BTTRAY.EXE: Win32 GUI tray program
printf '1 ICON "%s"\n' "$here/bttray.ico" > "$work/bttray.rc"
i686-w64-mingw32-windres "$work/bttray.rc" -O coff -o "$work/bttray_res.o"
GLDFLAGS="-nostdlib -mwindows -Wl,--subsystem,windows:4.0 -Wl,--major-os-version,4
          -Wl,--minor-os-version,0 -Wl,--disable-dynamicbase -Wl,--disable-nxcompat -Wl,--no-insert-timestamp -Wl,--strip-all
          -e _WinMainCRTStartup"
# shellcheck disable=SC2086
$CC $UCFLAGS -D_WIN32_IE=0x0400 -DRT_GUI -o "$out/BTTRAY.EXE" \
    "$here/src/bttray.c" "$here/src/engine.c" "$here/src/store.c" "$here/src/inject.c" \
    $STACK "$here/src/btio.c" "$here/src/btlog.c" \
    "$here/src/rt.c" "$work/bttray_res.o" \
    $GLDFLAGS -lcomctl32 -lshell32 -ladvapi32 -lgdi32 -luser32 -lkernel32 -lgcc
ls -l "$out/BTTRAY.EXE" "$out/BTTEST.EXE"
