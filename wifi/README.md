# Wi-Fi: an open driver for the AR9285

A Wi-Fi driver for the Atheros AR9285 (PCI 168C:002B) on Windows 98 SE, made
from FreeBSD's driver. It replaced `ATHW.SYS`, Atheros' closed Windows XP
driver with a shim under it, which earlier test builds of VAIO98 installed.
`ATHW.SYS` is Atheros' property and cannot be published; this driver can.

VAIO98's Setup, in the [win98-pc](https://github.com/simaitis-arturas/win98-pc) repository, installs it.

## Where the code comes from

FreeBSD's Atheros driver, `sys/dev/ath` and `sys/net80211`
(<https://github.com/freebsd/freebsd-src>, commit `493c847`, 2026-11-30).
Atheros released the chip-level part itself in 2008. Licences: ISC and
2-clause BSD, both of which allow changing and publishing it; every imported
file keeps its copyright header.

`freebsd/` holds the imported files **unchanged**, in FreeBSD's own folder
layout, so a later FreeBSD version can be dropped in and compared. Everything
we write is outside it.

| Part | In FreeBSD | Here |
|---|---|---|
| The chip (`ath_hal`): registers, reset, calibration, EEPROM, keys | about 52,000 lines for the AR9285 (4,500 of them register tables) | `freebsd/`: **imported unchanged** |
| The driver (`if_ath*`): send and receive, interrupts, DMA buffers, 802.11n aggregation | about 32,000 lines | `freebsd/`: **imported unchanged** |
| The Wi-Fi protocol (`net80211`): scan, join, keys, ciphers | about 28,000 lines for a station | `freebsd/`: **imported unchanged** |
| Rate control (`ath_rate/sample`) | about 3,000 lines | `freebsd/`: **imported unchanged** |
| FreeBSD's kernel, as far as that code needs it | | `../bsd/`, about 3,000 lines: **our own** stand-in, shared with the Ethernet driver |
| What Windows asks an adapter | | `full/wifi_full.c`, 1,700 lines: the 802.11 requests of Windows XP, which is what Network Tray speaks |
| The Windows 98 side | | `win98/w98ath.c`, 800 lines: an NDIS 5.0 miniport |

A smaller driver of our own (about 2,000 lines in place of FreeBSD's driver
and protocol, 54 Mbit/s, WPA2 only) was written first and removed once this
one ran on the VAIO. It is in the history (`drv/ath.c`, `drv/sta.c`,
`drv/oid.c`).

## The parts (`full/`)

- `../../bsd/` (at the top of the repository, shared with the Ethernet
  driver): what FreeBSD's kernel gives its drivers, for one thread and no
  sleeping: packet buffers (mbufs) from memory the card can reach, bus_dma,
  timers (callouts), deferred work (task queues), a minimal network
  interface, printf, memory, random numbers, and the card's PCI
  configuration header kept and put back (`bsd_pcicfg.c`, for standby). What
  the Ethernet driver added to it is behind switches this driver's build
  does not set.
- `bsd/`: what only Wi-Fi needs of that layer: `bsd_init.c`, which does by
  hand the registrations FreeBSD's loader would do (ciphers, the scanner,
  rate control; the build fails if an imported file registers something
  this function does not name), and the two option headers of the Atheros
  driver and net80211.
- `ieee80211_port.c`: replaces `net80211/ieee80211_freebsd.c`.
- `chip.h`: what the rest needs from the driver of one kind of card: attach
  and detach, the interrupt in two halves, polling, standby, room to send,
  counters.
- `ath_glue.c`: `chip.h` for the Atheros driver; replaces `if_ath_pci.c`. The
  only file of ours here that names that driver; the build checks it.
- `wlan.c`: the station interface up and down, its requests, sending, the
  time. The same for every card.
- `wifi_full.c`: `drv/wifi.h`, the interface the Windows 98 side and the
  tests use. The 802.11 requests are turned into net80211's own
  (`ieee80211req`), the way wpa_supplicant drives FreeBSD; which access
  point to join, and joining again, is decided here.
- Places where behaviour is missing are marked `/* STUB:` (no sysctl tree, no
  bpf, no wall clock, access point and ad hoc modes empty).
- Two faults of the imported code are worked around from outside, not
  patched: TKIP keys set through the ioctl lose their first half (so TKIP
  keys are set with the same calls in another order), and a frame the chip
  found no key for would be passed up undecrypted (so it is turned into a
  decrypt error).
- Standby goes through FreeBSD's own `ath_suspend()` and `ath_resume()`.
  Around them, from outside (`ath_glue.c` says why at each): the chip is
  woken before the suspend, because a chip that lost power unnoticed is not
  awake though the driver believes so; the driver's "the card is gone" mark
  is set for the time of the sleep, as FreeBSD's own note there asks; the
  one byte of PCI configuration that FreeBSD's `if_ath_pci.c` writes at a
  resume is written.

## Who does what

| Part | File | Responsible for |
|---|---|---|
| Network Tray | `NETTRAY.EXE` (`../nettray/`) | What the user sees and decides: the list of networks, choosing one, the password, saved profiles. Runs the WPA2 handshake (password to keys) and hands the keys to the driver. Asks for an IP address; switches Wi-Fi off while the cable is in. Never touches the card |
| The helper | `W98WIFI.VXD` (`../nettray/vxd/`) | A pipe: Windows 98 gives a program no way to talk to a network driver, so it carries Network Tray's requests to the driver and the handshake's frames both ways |
| The Wi-Fi driver | `ATHW.SYS` today; `W98ATH.SYS` here | Being a station: scanning, joining and leaving an access point, noticing it is gone, Ethernet frames to Wi-Fi frames and back, the transmit rate, loading the keys it is given into the chip. Decides nothing about which network or password |
| The chip layer | inside the driver (`freebsd/`, the HAL) | The AR9285 itself: registers, reset, calibration, the EEPROM, the key table, the ciphers |
| Windows | NDIS, TCP/IP | Loads the driver, gives it its interrupt and memory; everything above Ethernet |
| Setup | `VAIOSETUP.EXE` | Puts the files on the computer and lets Windows install the driver. Not involved once things run |

The line between Network Tray and the driver is the set of 802.11 requests
of Windows XP (scan, list, network name, security mode, add key). This
driver answers the same set as the Atheros driver, which is why Network Tray
works with either unchanged.

## State

**The driver passes its tests on a simulated card and has started on the
VAIO** (all stages done, interrupt connected, radio on; reported working
with Network Tray). What has not been measured there yet: a long run under
traffic, a restart, standby, the speed against `ATHW.SYS`. **Standby is
handled in the code and tested on the simulated card only** (see "Standby"
below); the driver has not been through one on the VAIO.

What it does:

- brings the chip up, reads its EEPROM, calibrates, keeps it calibrated;
- scans, also while connected (about two seconds off the network);
- joins an access point: open networks, WEP, WPA and WPA2 Personal with
  TKIP or AES, mixed mode. The keys come down from Network Tray, which runs
  the handshake;
- 802.11n: aggregates both ways, 20 MHz, one stream on this card;
- chooses the transmit rate from how sends go (FreeBSD's `sample`);
- antenna diversity and Bluetooth coexistence of the AR9285, as FreeBSD has
  them;
- notices a lost access point and joins it again.

Two things the first run on the VAIO raised, both covered by tests now:

- The VAIO's card names regulatory domain 0x65 in its EEPROM. With it the
  driver offers channels 1 to 13.
- When the driver is halted and started again without being loaded anew
  (the adapter disabled and enabled), it asks for new memory for the card;
  it used to keep what Windows had already taken back.

What it does not do: WPA2 Enterprise, ad hoc networks, access point mode,
power saving (the radio is always on), waking the computer from standby.
HT40, short guard interval and A-MSDU are in the code but not exercised by
the tests.

## Standby

At standby the card loses power: its registers come back blank, and
possibly its PCI configuration too. **What Windows 98 SE's NDIS does to
this driver at standby is not known**; it has not been observed on the
VAIO. There are three possibilities, and the driver is written to come
through each. All of it is tested on the simulated card only.

1. **Windows asks through the power requests** of NDIS 5.0. The driver
   answers `OID_PNP_CAPABILITIES` (no wake-up of any kind) and
   `OID_PNP_QUERY_POWER`, and takes `OID_PNP_SET_POWER`: any state but D0
   puts it to sleep, D0 wakes it.
2. **Windows halts the adapter and starts it again.** That worked before
   (the second start in the tests) and still does, also if the halt comes
   while the driver is asleep.
3. **Windows does nothing**, and the card has lost power behind the
   driver's back. Once a second the driver looks: does the chip's station
   address register (`AR_STA_ID1`) no longer hold what every reset writes
   there? (With the PCI configuration gone the register reads as all ones,
   which counts too.) Then it does by itself what sleep and wake do, and
   counts a "recovery".

Asleep, the driver tells Windows the link is gone (the access point is
told too, if the chip still works) and keeps away from the card: the
interrupt handler says "not mine" without reading a register, the timer
does no work on the card, frames from Windows are taken and dropped,
requests are answered from what is kept. Waking: the PCI configuration
header (kept since the start) is put back where it differs, the driver asks
whether the chip answers, and FreeBSD's own resume brings it up from
blank. The network that was wanted is then joined again as after a lost
access point. The keys are not kept: Network Tray sees the new association
and runs the WPA handshake again. If the card does not answer (no power
yet), nothing is done to it and the driver asks again once a second.

Which of the three it was is told by two lines of the report, `Starts` and
`Power`. The driver can write its report only while it starts, so they say
what happened **before the start that wrote them**, since the driver was
loaded: how many times Windows started the adapter, how many times it put
the driver to sleep and woke it with the power requests, and how many
times the driver recovered a card by itself.

After a standby and a resume, run `ATHLOOK.EXE`:

| Seen | Meaning |
|---|---|
| `Starts: 2` (it was 1 before), `Power: 0 sleeps, 0 wakes, 0 recoveries` | possibility 2: Windows halted the adapter and started it again |
| `Starts: 1` as before | no new start, so the lines are still those of the boot. Disable and enable the adapter in Device Manager (a halt and a start; the driver stays loaded) and look again: |
| then `Starts: 2`, `Power: 1 sleeps, 1 wakes, 0 recoveries` | possibility 1: the power requests |
| then `Starts: 2`, `Power: 0 sleeps, 0 wakes, 1 recoveries` | possibility 3: nobody said anything, the driver noticed |
| then `Starts: 2`, all three 0, and Wi-Fi worked after the resume | the card kept its power and nothing was asked |
| then `Starts: 2`, all three 0, and Wi-Fi was dead after the resume | the driver's look did not see the loss: the register it reads does not behave on the real chip as assumed |
| then `Starts: 1`, all three 0 | Windows loaded the driver anew: the counts are gone, nothing can be said |
| more sleeps than wakes | Windows put the driver to sleep and did not wake it with a request |

To rule the once-a-second look out when testing: `LOSS_CHECK_MS` in
`full/wifi_full.c`, 0 turns it off. It reads one of the chip's registers;
the PCI configuration is read only after a loss was found.

## How it is built

- `freebsd/`: the HAL, 50 source files with their headers and register
  tables, **unchanged**, in FreeBSD's own folder layout, so a later FreeBSD
  version can be dropped in and compared.
- `port/`: what stands in for FreeBSD's kernel under the HAL. `ah_osdep.h`,
  `opt_ah.h`, `port_cdefs.h`, `bsd/sys/cdefs.h` (types and macros),
  `ah_port.c` (the list of chips built in: the AR9285 and its radio only),
  and `port.h`: the twelve functions that need a system (memory, memory for
  DMA, a delay, a log, a stop, the card's registers, its PCI configuration
  space, a frame for Windows, the link state). `look.c`: how the start went,
  as a structure and as text.
- `drv/wifi.h`: the driver without the system, as an interface. The
  Windows 98 side and the host tests are two users of it.
- `win98/`: `w98ath.c` (`W98ATH.SYS`), `W98ATH.INF`, `athlook.c`
  (`ATHLOOK.EXE`). `ndis98.h` is in `../win98/`, shared with the Ethernet
  driver: our own declarations of the NDIS functions used (mingw's
  `ddk/ndis.h` does not compile for an NDIS 5.0 miniport) and Windows 98's
  layout of packets and buffers.
- `../tools/check_imports.py`: the build fails if `W98ATH.SYS` imports
  anything the two working network drivers do not import. With standby one
  import came new to this driver, `NdisWritePciSlotInformation` (to put the
  card's PCI configuration back at a wake); the tool says why it is taken
  to exist on Windows 98. It has not been called there by a driver of ours.
- `tests/simcard.c`: a simulated AR9285: identity, reset, the EEPROM, frames
  out through the transmit descriptors, frames in through the receive ring,
  the interrupt registers, a PCI configuration header, and "power lost":
  every register blank, the chip not awake, the header blank too if asked.
  No radio and no ciphers.
- `tests/test_hal.c`: the HAL alone: attach, the channel list, resets onto
  channels, a damaged EEPROM.
- `full/tests/test_sta_full.c`: the driver with simulated access points:
  the list of networks as Network Tray reads it, joining an open network,
  data both ways, a scan while connected, the access point lost and found
  again, being thrown out, WPA2 with the keys handed down in Network Tray's
  order (packet numbers, replays, the group key), "disconnect", WEP, WPA
  with TKIP, 802.11n aggregates, the rate going down and up, a receive ring
  that runs full, no interrupt line. Standby: put to sleep and woken by the
  power requests with the card's power lost in between (with and without
  its PCI configuration), a WPA2 network joined again and its keys handed
  down again; asleep, no register and no configuration access is counted;
  power lost without notice, noticed within two seconds; a card that stays
  away for a while; a halt while asleep and a new start; all of it also
  without an interrupt line.

`./build.sh OUT` runs the tests and writes `W98ATH.SYS`, `W98ATH.INF` and
`ATHLOOK.EXE` to `OUT`.

## The test on the VAIO

`./build.sh` at the top of the repository writes `build/wifi/`: the driver,
its INF and `ATHLOOK.EXE`. Have them on a USB stick, not on the network.

The open driver takes the place of the Atheros driver on the card; only one
of the two is installed at a time. Network Tray stays as it is.

1. Copy the folder to the VAIO.
2. Device Manager, Network adapters, the Atheros adapter, Properties, Driver,
   Update Driver, "Display a list of all the drivers in a specific
   location", Have Disk, the folder, "Atheros AR9285 Wi-Fi NET98". Restart
   when asked, or by hand if Windows does not ask.
3. Optional, for the case that Windows stops while starting: press Esc on the
   Windows 98 logo. The driver writes each stage to the text screen
   (`W98ATH: the card`, ...); the last line shown is where it was.
4. When the desktop is there, run `ATHLOOK.EXE` from the folder. It
   shows how the start went and saves it as `ATHLOOK.TXT`. A good start:

        Driver:  W98ATH.SYS, from FreeBSD's driver
        Result:  all stages done
        Card:  PCI 168C:002B rev 01, subsystem 105B:E017
        Resources:  memory ........ length 10000, IRQ ..
        Interrupt:  connected
        Revision:  register 000C02FF
        Chip:  AR9285
        Address:  (the card's MAC address)
        Channels:  .. entries, 2412 to .... MHz, domain ....
        Supports:  802.11b/g/n, 2.4 GHz, 1 stream, 20 MHz, up to 72 Mbit/s
        Security:  open, WEP, WPA (TKIP), WPA2 (AES)
        Radio:  on, 2412 MHz
        Starts:  1
        Power:  0 sleeps, 0 wakes, 0 recoveries

5. Exit Network Tray and start it as
   `"C:\Program Files\VAIO98\NETTRAY.EXE" /debug /log`, then use it as
   always: look at the list of networks, connect. Its `NETTRAY.LOG` says how
   many networks the scan found, how the connection went and the driver's
   counters.
6. Standby, when the rest works: connect, put the VAIO to standby, wake
   it, see whether Wi-Fi comes back by itself and how long it takes; then
   run `ATHLOOK.EXE` again and read `Starts` and `Power` as "Standby" above
   says (disable and enable the adapter first if `Starts` is still 1).
7. Send back `ATHLOOK.TXT` and `NETTRAY.LOG` (or photos).
8. To go back to an earlier build of this driver: Update Driver again, from
   the folder that has it.

What each result means:

| Seen | Meaning |
|---|---|
| `Result: FAILED at: ...` | the stage named did not work; the HAL status says why |
| start fine, the list of networks stays empty | the receiver or the receive ring |
| networks listed, connecting fails | sending, or the join; the log shows where |
| open network works, WPA2 does not | the key cache or the protected frames |
| connected, but slow or dropping | rates, calibration, interrupts |
| the link drops about once a second | the look for a card that lost power (`LOSS_CHECK_MS`) takes a healthy chip for a blank one |
| fine until standby, dead or frozen after it | see "Standby": which path Windows took, and whether the chip came back |

Things to rule out first if the driver does not start: the stack of its own
that the Windows 98 side switches to (`OWN_STACK` in `win98/w98ath.c`) and
the memory for the card (pieces of up to 64 KB in one stretch).

If Windows does not start: start in Safe Mode (F8), remove the adapter in
Device Manager, restart, and run Setup for the Wi-Fi driver. If a check
inside the HAL fails the driver stops on purpose with `W98ATH stopped:` and
the reason on the text screen, instead of running on with bad data.

## What comes next

1. The measurements listed under State, and fixing what they show.
2. Other Atheros chips: import their HAL files and add them to
   `port/ah_port.c` and the INF.

## Maybe later

Nothing here is decided or started. It is what FreeBSD has that was not
brought over, and what is in the code but not in use.

| What | State | Notes |
|---|---|---|
| Other Atheros chips (AR9280, AR9287, AR5416, AR5212 class) | chip-layer files not imported | a small import each; needs such a card to test |
| AR93xx and later | its chip layer (`ar9300`) not imported | the full port's driver already has the send and receive scheme for it |
| Power saving | FreeBSD's code is in the full port, nothing turns it on | the radio is always on; the chip's beacon timers are not used |
| 40 MHz channels, short guard interval, A-MSDU | in the full port, not exercised by the tests | to be checked on a real access point |
| Access point mode (a hotspot) | `ieee80211_hostap.c` not imported | Network Tray would need a way to set it up |
| Ad hoc mode | `ieee80211_adhoc.c` not imported | |
| Chips of other makers | nothing | a new driver each, from FreeBSD (`iwn`, `rtwn`, `ral`, `bwn`); each needs its own file for `full/chip.h`, as `ath_glue.c` is; `../bsd/`, `wlan.c`, `wifi_full.c` and FreeBSD's `net80211` carry over. Many need a firmware file, which is the maker's property |

Not planned: mesh, bridging (WDS, TDMA), Atheros "Super G", the GCMP
cipher (the AR9285 cannot do it), FreeBSD's debugging and capture tools.

The Windows 98 lessons from the shims that earlier VAIO98 test builds had
for the two Atheros drivers are used here: NDIS version 5.0 exactly, Send and TransferData present, Unicode
strings, no error log, no `NdisMSleep`, no `.bss` section, Windows 98's own
packet and buffer layout, received packets through the miniport block, a
status board on the text screen instead of a log file.

## Updating the import

Copy the same files from a newer FreeBSD `sys/dev/ath/ath_hal`,
`sys/net80211` and `sys/sys/queue.h` over `freebsd/`, change the commit
above, run `./build.sh`. The radio back ends of other chips
(`ar5212/ar2316.c`, `ar2317.c`, `ar2413.c`, `ar2425.c`, `ar5111.c`,
`ar5112.c`, `ar5413.c`) and the `ar9287`/`ar9300` chips are left out on
purpose.
