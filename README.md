# win98-net: open network drivers for Windows 98 SE

Network drivers for Windows 98 SE made from FreeBSD's drivers, to replace
closed vendor drivers. Unofficial: not made or supported by Atheros,
Microsoft or the FreeBSD project.

| Folder | What | State |
|---|---|---|
| `wifi/` | Wi-Fi for the Atheros AR9285 (PCI 168C:002B): FreeBSD's `ath` driver and 802.11 stack (802.11n, WPA and WPA2) on a stand-in for FreeBSD's kernel | passes its tests on a simulated card; runs on a Sony VAIO VPCW11S1E |
| `nettray/` | Network Tray (`NETTRAY.EXE`): the Wi-Fi program in the tray, with the WPA2 handshake, and its helper `W98WIFI.VXD` | works on the VAIO with the Atheros driver and with `wifi/` |
| `bluetooth/` | Bluetooth for a USB radio (the VAIO's Broadcom BCM2046): `driver/` is `W98BT.SYS`, our own USB transport driver; `tray/` is BtTray with the whole stack in it (connections, pairing, L2CAP, service lookup, mouse and keyboard) | the driver loads and devices are found on the VAIO; pairing and input pass 64 scenarios against a simulated radio, mouse and keyboard, and have never run on real hardware |
| `ethernet/` | Ethernet for the Atheros AR8132 (PCI 1969:1062): FreeBSD's `alc` driver and its PHY driver on the same stand-in | passes its tests on a simulated card; has run on the VAIO (the port worked; nothing measured yet) |
| `bsd/` | the stand-in for FreeBSD's kernel that both drivers are built on | |
| `win98/` | `ndis98.h`: NDIS 5.0 as Windows 98 SE has it, for both drivers | |
| `tools/` | build tools the drivers share (`pefix.py`, `check_imports.py`, `mkvxd.py`) | |

Each driver's own README says how it is made, how it is tested and what is
missing.

## Build

    ./build.sh

builds the drivers and runs the host tests; the results are in `build/`.
Needs `clang`, `python3`, `perl`, `openssl` and `mingw-w64` (macOS with Homebrew, or
Ubuntu as in `.github/workflows/build.yml`).

## What is not here

`SETUP.EXE`, which installs all this on the computer, is in the
[win98-pc](https://github.com/simaitis-arturas/win98-pc) repository, which keeps the built drivers and the two
tray programs from here (`machines/<model>/win98-net/`). No vendor file is in
this repository, and none may be added.

## Licences

MIT: see `LICENSE`. The imported FreeBSD files (`wifi/freebsd/`,
`ethernet/freebsd/`) keep their own licences (ISC and BSD), stated at the
top of each file.
