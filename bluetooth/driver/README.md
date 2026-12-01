# Bluetooth: W98BT.SYS

A USB Bluetooth driver for Windows 98 SE, written for the VAIO's built-in
Alps module (Broadcom BCM2046, Bluetooth 2.1, `USB\VID_044E&PID_3017`). The
Widcomm 1.4.2 stack installed there but never found a device, so this
replaces it. BtTray (`../tray`) is the program that uses it; its
install code is `setup/src/bt.c` in the [win98-pc](https://github.com/simaitis-arturas/win98-pc) repository.

## What works, and what does not

- **Driver:** HCI reset, version and address all answer, with no USB errors.
- **Device search:** BtTray finds devices and shows name, type and signal.
- **Above the driver:** pairing, L2CAP, SDP and HID are in BtTray
  (`../README.md`). They pass their tests on a simulated controller; none of
  it has run on this radio yet. The driver's ACL path (bulk endpoints) has
  therefore never carried data on real hardware either.
- The radio is Bluetooth 2.1 and cannot see Bluetooth Low Energy-only
  devices.

## Pieces

```
src/w98bt.c        WDM USB driver: HCI commands on the control endpoint,
                   events from the interrupt endpoint, ACL over bulk;
                   programs reach it through \\.\W98BT (src/w98bt_api.h)
src/bt_reasm.c     HCI packet reassembly (host-tested with BtTray's tests)
usbd98.def         Windows 98's USBD.SYS exports stdcall-decorated names
win98/W98BT.INF    install script
build.sh           -> W98BT.SYS, W98BT.INF
```

## Other radios

`W98BT.SYS` is a plain USB HCI transport, not specific to the BCM2046. The
installer finds the radio by its USB class (`E0/01/01`, on the device or on
interface 0 of a device Windows' composite driver has split) and adds that
device's own `USB\VID_xxxx&PID_xxxx` to the INF it registers. `W98BT.INF`
by hand (Have Disk) matches only radios that are one device to Windows.
Untested on anything but the VAIO; radios that need firmware loaded at start
(many later Broadcom, Intel and Realtek ones) will not work.

## Windows 98 notes

- The driver binds to the whole USB device: Windows 98 must not load its
  composite-device driver for it.
- No `.bss` section, all callbacks `NTAPI`, DMA buffers from pool.
- WDM drivers live in `Windows\SYSTEM32\DRIVERS`; the INF uses
  `DevLoader=*ntkern` and `NTMPDriver=W98BT.SYS`.
- `../../tools/check_wdm_imports.py` fails the build if the driver imports
  anything Windows 98 SE does not export.
