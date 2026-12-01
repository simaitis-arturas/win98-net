# Network Tray

`NETTRAY.EXE`: the Wi-Fi program in the Windows 98 tray. It lists networks,
connects (open, WEP, WPA2 Personal), keeps profiles, asks for an IP address
and switches Wi-Fi off while the Ethernet cable is in.

It never touches the card. It speaks the 802.11 requests of Windows XP to
whatever Wi-Fi driver is installed, through `W98WIFI.VXD` (`vxd/`, see its
README): Windows 98 gives a program no other way to reach a network driver.
The WPA2 handshake (password to keys) runs here, in `src/wpa.c`; the driver
is only handed the keys.

- `src/`: the program. `ui.c` the tray and windows, `wifi.c` scan, connect
  and profiles, `wpa.c` and `crypto.c` the handshake, `eth.c` and `iphlp.c`
  the cable and addresses, `vxdio.c` the way to the helper.
- `vxd/`: `W98WIFI.VXD`.
- `tests/`: the ciphers against published vectors, and the handshake against
  a simulated access point.

`./build.sh OUT` runs the tests and writes `NETTRAY.EXE`; `vxd/build.sh OUT`
writes `W98WIFI.VXD`. To see what it does on the computer, start it as
`NETTRAY.EXE /debug /log`: it writes `NETTRAY.LOG` next to itself.

[win98-pc](https://github.com/simaitis-arturas/win98-pc) keeps the built files from here and
its Setup installs them.
