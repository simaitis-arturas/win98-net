#!/bin/sh
# Builds everything here and runs the host tests. The results go to build/.
# Needs clang, python3, perl, openssl and mingw-w64 (i686-w64-mingw32-gcc).
set -eu
here=$(cd "$(dirname "$0")" && pwd)
mkdir -p "$here/build/wifi" "$here/build/ethernet" "$here/build/nettray"
echo "== Wi-Fi driver"
"$here/wifi/build.sh" "$here/build/wifi"
echo "== Ethernet driver"
"$here/ethernet/build.sh" "$here/build/ethernet"
echo "== Bluetooth"
mkdir -p "$here/build/bluetooth"
"$here/bluetooth/driver/build.sh" "$here/build/bluetooth"
"$here/bluetooth/tray/build.sh" "$here/build/bluetooth"
echo "== Network Tray"
"$here/nettray/build.sh" "$here/build/nettray"
"$here/nettray/vxd/build.sh" "$here/build/nettray"
