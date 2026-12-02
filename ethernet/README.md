# Ethernet: an open driver for the AR8132

An Ethernet driver for the Atheros AR8132 (PCI 1969:1062, the "L2C" Fast
Ethernet chip) on Windows 98 SE, made from FreeBSD's `alc` driver, to
replace `L1C98.SYS`: Atheros' closed Windows XP driver with a shim under it,
which earlier test builds of WIN98PC installed. The Atheros driver is
Atheros' property and cannot be published; this driver can.

**It passes its tests on a simulated card, and it has run on the VAIO: the
port worked.** Nothing was measured there, and no report of its start
(`ALCLOOK.TXT`) has come back yet. WIN98PC's Setup, in the [win98-pc](https://github.com/simaitis-arturas/win98-pc)
repository, installs it.

## Where the code comes from

FreeBSD's `alc` driver, `sys/dev/alc`, and its PHY code, `sys/dev/mii`
(<https://github.com/freebsd/freebsd-src>, commit `493c847`, 2026-11-30, the
same commit as the Wi-Fi driver's import). Licences: 2-clause and 3-clause
BSD, which allow changing and publishing it; every imported file keeps its
copyright header.

`freebsd/` holds the imported files **unchanged**, in FreeBSD's own folder
layout, so a later FreeBSD version can be dropped in and compared.
Everything we write is outside it.

| Part | In FreeBSD | Here |
|---|---|---|
| The driver: reset, rings, send and receive, interrupts, statistics | `dev/alc/if_alc.c`, `if_alcreg.h`, `if_alcvar.h`, 6,300 lines | `freebsd/`: **imported unchanged** |
| The PHY: finding it, autonegotiation, link, speed and duplex | `dev/mii/mii.c`, `mii_physubr.c`, `atphy.c`, `mii.h`, `miivar.h`, `atphyreg.h`, `miidevs`, 2,400 lines without the list | `freebsd/`: **imported unchanged** |
| Media words; PCI, Ethernet, IP and TCP headers the driver includes | `net/if_media.c` and 15 headers of `net/`, `netinet/`, `sys/`, `dev/pci/` | `freebsd/`: **imported unchanged** |
| FreeBSD's kernel, as far as that code needs it | | `../bsd/`: **our own** stand-in, shared with the Wi-Fi driver |
| FreeBSD's bus code: handing the card to the driver | `dev/pci`, `kern/subr_bus.c` | `../bsd/bsd_newbus.c` and `drv/alc_glue.c`: **our own** |
| What Windows asks an adapter | | `drv/eth.c`: the general and 802.3 requests of NDIS |
| The Windows 98 side | | `win98/w98alc.c`: an NDIS 5.0 miniport |

`freebsd/dev/mii/miibus_if.m` is imported too, for reference: FreeBSD
generates `miibus_if.h` from it, ours is written by hand
(`../bsd/include/miibus_if.h`).

`alc` drives the whole AR813x/AR815x/AR816x family, and all of it is
compiled in. Only the AR8132 is in the INF, in the simulated card and in the
tests.

## The parts

- `../bsd/`: the stand-in for FreeBSD's kernel (see `../wifi/README.md`).
  This driver brought four additions, each behind a switch that only this
  driver's build sets, so that the Wi-Fi driver's code did not change:
  - `bsd_newbus.c`, `include/bsd_newbus.h` (`BSD_NEWBUS`): FreeBSD's device
    tree as far as `alc` and its PHY need it: devices with children, drivers
    with their tables of methods, probe and attach, the card's resources,
    PCI configuration space. `alc_attach()`, `mii_attach()` and
    `atphy_attach()` run on it as they are.
  - `bsd_ether.c` (`BSD_IF_SENDQ`): the send queue of an interface whose
    driver takes its frames with `if_start`, and the CRC of the multicast
    filter.
  - `bsd_mem_release()` (`BSD_MEM_RELEASE`): the layer forgets the memory it
    was given for the card, so that the Windows 98 side can free it when
    the adapter is halted.
  - `BSD_MBUF_MAX=420`: more packet buffers (the receive ring alone always
    holds 256).

  Standby added, in `bsd_newbus.c`, the two calls that reach a driver's
  suspend and resume methods, and for both drivers `bsd_pcicfg.c`: the
  card's PCI configuration header kept and put back.
- `port/port.h`: the fourteen functions that need a system: the Wi-Fi
  driver's twelve and 16-bit register access.
- `drv/nic.h`: what the rest needs from the driver of one kind of card:
  attach and detach, the interrupt in two halves, polling, standby, room to
  send, counters.
- `drv/alc_glue.c`: `nic.h` for `alc`. It stands in for FreeBSD's PCI bus
  code: the card, found and mapped by the caller, is put on a bus of the
  stand-in and `alc`'s own probe and attach run. The only file of ours here
  that names that driver; the build checks it.
- `drv/eth.c`, `drv/eth.h`: the interface the Windows 98 side and the tests
  use: create and destroy, start and stop, quiet, the interrupt, the tick,
  send, the address, the link, the requests of NDIS (standby is among
  them). It reaches the driver
  through its network interface, as FreeBSD's `ifconfig` and network stack
  do.
- `drv/look.c`: how the start went, as a structure and as text.
- `win98/`: `w98alc.c` (`W98ALC.SYS`), `W98ALC.INF`, `alclook.c`
  (`ALCLOOK.EXE`). `../win98/ndis98.h` is shared with the Wi-Fi driver.
- `tools/miidevs2h.awk`: makes `miidevs.h` from FreeBSD's list of PHYs when
  the driver is built, as FreeBSD's build does.
- `tests/simalc.c`: a simulated AR8132 (see below). `tests/test_alc.c`: the
  driver through `drv/eth.h` against it.

### The PHY

`alc` reaches its PHY through FreeBSD's `miibus`. That code is imported
unchanged, with the Atheros PHY driver `atphy.c`: the stand-in has the few
functions of FreeBSD's device tree they call (`bsd_newbus.c`), and
`miibus_if.h` looks a method up in the driver's table by its name. No PHY
code of our own was written. FreeBSD's fallback for a PHY nobody knows,
`ukphy`, is not imported: a card whose PHY is not one of the four `atphy`
knows fails at attach ("attaching PHYs failed").

### Where it differs from what FreeBSD does

Nothing in `freebsd/` is changed. From outside:

- **The interrupt handler.** FreeBSD's `alc_intr()` queues a task. On
  Windows 98 an interrupt handler may come in the middle of anything, and
  the stand-in's task queues have no lock. So `alc_intr()` is never called:
  `nic_isr()` does its two register accesses, and `nic_dpc()` queues the
  task later. Because the line is shared, `nic_isr()` says "not mine" from
  the moment it took an interrupt until the work for it begins (a mark of
  its own), and while the chip's status register shows the "held off" bit.
  Whether that bit reads back on the AR8132 is not known; the handler works
  either way, and the tests run it both ways.
- **A poll every tick.** `alc`'s task clears every interrupt reason when it
  turns the interrupts on again; a frame that arrived just then would wait
  for the next one. Every 10 ms the task is run once more with the driver's
  own "look at the receive ring again" mark set. For a card without an
  interrupt line this is all there is, and the interrupt mask is kept at 0.
- **Sent frames are taken back late.** `alc` frees a sent frame's buffer
  when 153 have gathered or once a second, not when the chip says "sent".
  So it must be allowed to hold 160 frames, or it would be full for a
  second at a time.
- **No offloading.** The driver offers checksums, TSO and VLAN tags done by
  the chip and turns most of it on. All of it is turned off after the
  attach. The stand-in tells the driver the card has no power management
  (so no wake-on-LAN) and no MSI.
- **The link at a stop.** `alc_stop()` forgets the link without telling
  anybody; `eth_stop()` reports it as gone.
- **Going down.** FreeBSD's shutdown stops the chip, frees its buffers and
  powers the PHY down, with waits. `eth_quiet()` only turns the interrupts,
  the queues and the MAC off, and nothing touches the card after it.
- **Standby.** `alc`'s own `alc_suspend()` and `alc_resume()` are called
  as its device methods, through the stand-in. Because the stand-in says
  the card has no power management, the suspend sets up no wake-on-LAN: it
  clears the chip's wake-up register and powers the PHY down. What
  FreeBSD's PCI bus code does around the two, keeping the card's
  configuration header and putting it back, is done by `eth.c`. The link is
  reported as gone at the suspend, which `alc` does not do. `alc_resume()`
  does not load again what only `alc_attach()` loads (the chip's PCI Express
  error and link registers); neither does this driver.

Places where behaviour is missing are marked `/* STUB:`: no MSI, no PCI
power management (so nothing wakes the computer), no device hints for PHYs,
no bpf, no debugnet, no VLANs above the interface.

## State

**The driver passes its tests on a simulated card, and it has run on the
VAIO, where the port worked.** That is all that is known from there: nothing
was measured, and the report of its start has not been read yet. Everything
below about the VAIO is still to be checked on it.

What the tests show, on the simulated card:

- the attach: the chip and its PHY found, the reset, the address (set by
  the BIOS, or loaded from an EEPROM), "bus master" turned on;
- the link at 100 Mbit/s full duplex, and at 10 Mbit/s half duplex against
  a partner that can do no more; the MAC set to match;
- frames out, byte for byte, short ones padded by the chip, 2,000 in a row
  around the transmit ring, in order;
- frames in, byte for byte; the address filter, the multicast list, "all
  multicast", promiscuous; bursts around the receive ring; more at once
  than the ring holds; a frame longer than 1514 bytes dropped;
- the cable out and in again; a transmitter that hangs and the driver's
  watchdog; a card without an interrupt line;
- stop, start again, quiet, destroy: every allocation freed, every packet
  buffer back;
- standby (see below): put to sleep and woken by the power requests with
  the card's power lost in between, with and without its PCI configuration;
  asleep, no register, PHY or configuration access is counted; power lost
  without notice, noticed within two seconds; a card that stays away for a
  while; a halt while asleep and a new start; all of it also without an
  interrupt line. Afterwards the link is up again and frames pass both ways.

What it does not do: checksum offload, TSO, VLAN tags done by the chip,
jumbo frames, wake-on-LAN, MSI, a fixed speed (it always negotiates), flow
control settings, power saving of the PCI Express link beyond what `alc`
sets by itself.

Link speed is answered through `OID_GEN_LINK_SPEED`. NDIS 5.0 has no request
for the duplex; it is in `eth_link()` and on the text screen ("link up, 100
Mbit/s, full duplex"). Windows is told of every change of the link
(`NDIS_STATUS_MEDIA_CONNECT`, `_DISCONNECT`); after the start it is told
"disconnected" only if there is still no link after 5 seconds, since it
takes a new adapter for connected and the PHY needs a moment to negotiate.

### Standby

At standby the card loses power: its registers come back blank, and
possibly its PCI configuration too. **What Windows 98 SE's NDIS does to
this driver at standby is not known** (the VAIO, as its Windows is
installed, has no standby). There are three possibilities, and the driver is
written to come through each. All of it is tested on the simulated card
only.

1. **Windows asks through the power requests** of NDIS 5.0. The driver
   answers `OID_PNP_CAPABILITIES` (no wake-up of any kind) and
   `OID_PNP_QUERY_POWER`, and takes `OID_PNP_SET_POWER`: any state but D0
   puts it to sleep, D0 wakes it.
2. **Windows halts the adapter and starts it again.** That worked before
   and still does, also if the halt comes while the driver is asleep.
3. **Windows does nothing**, and the card has lost power behind the
   driver's back. Once a second the driver looks: does the chip no longer
   know where its transmit ring is (a register the driver loads every time
   it starts the chip; 0 on a blank chip, all ones with the PCI
   configuration gone)? Then it does by itself what sleep and wake do, and
   counts a "recovery".

Asleep, the driver tells Windows the link is gone and keeps away from the
card: the interrupt handler says "not mine" without reading a register,
the timer does no work on the card, frames from Windows are taken and
dropped, requests are answered from what is kept. Waking: the PCI
configuration header (kept since the start) is put back where it differs,
the driver asks whether the chip answers, and `alc`'s own resume starts it
from blank: PHY reset, chip reset, station address, rings, filter. The PHY
negotiates and Windows is told when the link is there. If the card does
not answer (no power yet), nothing is done to it and the driver asks again
once a second.

Which of the three it was is told by two lines of the report, `Starts` and
`Power`. The driver can write its report only while it starts, so they say
what happened **before the start that wrote them**, since the driver was
loaded: how many times Windows started the adapter, how many times it put
the driver to sleep and woke it with the power requests, and how many
times the driver recovered a card by itself.

After a standby and a resume, run `ALCLOOK.EXE`:

| Seen | Meaning |
|---|---|
| `Starts: 2` (it was 1 before), `Power: 0 sleeps, 0 wakes, 0 recoveries` | possibility 2: Windows halted the adapter and started it again |
| `Starts: 1` as before | no new start, so the lines are still those of the boot. Disable and enable the adapter in Device Manager (a halt and a start; the driver stays loaded) and look again: |
| then `Starts: 2`, `Power: 1 sleeps, 1 wakes, 0 recoveries` | possibility 1: the power requests |
| then `Starts: 2`, `Power: 0 sleeps, 0 wakes, 1 recoveries` | possibility 3: nobody said anything, the driver noticed |
| then `Starts: 2`, all three 0, and the network worked after the resume | the card kept its power and nothing was asked |
| then `Starts: 2`, all three 0, and the network was dead after the resume | the driver's look did not see the loss: the register it reads does not behave on the real chip as assumed |
| then `Starts: 1`, all three 0 | Windows loaded the driver anew: the counts are gone, nothing can be said |
| more sleeps than wakes | Windows put the driver to sleep and did not wake it with a request |

To rule the once-a-second look out when testing: `LOSS_CHECK_MS` in
`drv/eth.c`, 0 turns it off. It reads one of the chip's registers; the PCI
configuration is read only after a loss was found.

## How it is built

`./build.sh OUT` (or `../build.sh`, which writes `../build/ethernet/`):

1. the driver for the host, linked with the test and the simulated card, and
   run;
2. the driver for Windows 98 as one object. The build fails if the imported
   files register a driver that `alc_glue.c` does not name, if a function of
   ours takes more than 512 bytes of stack, or if anything is undefined
   besides `port.h`'s functions, `memset` and the compiler's helpers;
3. `W98ALC.SYS`, with the same checks as `W98ATH.SYS`: only `NDIS.SYS` and
   `HAL.DLL`, only functions the working drivers import, no `.bss`.

One import is new to our own drivers: `NdisWritePciSlotInformation`, for the
card's PCI command register, and for the rest of its configuration header
at a wake from standby. `../tools/check_imports.py` says why it is taken to
exist on Windows 98 (the Atheros Wi-Fi driver imports it).

### The simulated card (`tests/simalc.c`)

PCI configuration space with its capability list; the master reset; the
station address; MDIO with an Atheros F1 PHY that negotiates against a link
partner and takes 1.5 seconds for it; the transmit ring; the receive ring
and the return ring, with long frames in several buffers; the address
filter with the multicast hash; the interrupt status and mask with the
"held off" bit; two counters of the statistics block; "power lost": every
register at its reset value (the station address gone), the PHY as after
its reset, the configuration header blank too if asked, and no answer at
the registers while "memory" is off or the BAR is not set. Its registers and
bits are FreeBSD's names; what the chip does with them is taken from how
the driver uses them. **It is our reading of the driver, not of the chip**:
where the driver and the real chip disagree, the simulated card sides with
the driver.

## The test on the VAIO

`../build.sh` writes `build/ethernet/`: `W98ALC.SYS`, `W98ALC.INF` and
`ALCLOOK.EXE`. Have them on a USB stick, and have Wi-Fi or another way to
the VAIO that does not need this port.

The open driver takes the place of `L1C98.SYS` on the card; only one of the
two is installed at a time.

1. Copy the folder to the VAIO.
2. Device Manager, Network adapters, the Atheros Ethernet adapter,
   Properties, Driver, Update Driver, "Display a list of all the drivers in
   a specific location", Have Disk, the folder, "Atheros AR8132 Ethernet
   NET98". Restart when asked, or by hand if Windows does not ask.
3. Press Esc on the Windows 98 logo. The driver writes each stage to the
   text screen (`W98ALC: the card`, `W98ALC: interrupt`, `W98ALC: interface
   up`), then its report, then the link (`W98ALC: link up, 100 Mbit/s, full
   duplex`). The last line shown is where it was.
4. When the desktop is there, run `ALCLOOK.EXE` from the folder. It shows
   how the start went and saves it as `ALCLOOK.TXT`. A good start:

        Driver:  W98ALC.SYS, from FreeBSD's alc driver
        Result:  all stages done
        Card:  PCI 1969:1062 rev C0, subsystem 104D:9064
        Resources:  memory ........ length ....., IRQ 11
        Interrupt:  connected
        Chip:  Atheros AR8132 PCIe Fast Ethernet
        Revision:  chip ....
        Address:  (the card's MAC address)
        PHY:  atphy0, OUI 00C82E model .. rev ..
        Supports:  10 and 100 Mbit/s, half and full duplex, autonegotiation
        Starts:  1
        Power:  0 sleeps, 0 wakes, 0 recoveries

5. With the cable in: `winipcfg` should show an address from DHCP; then
   `ping` the router, and copy a large file both ways.
6. Pull the cable and put it back: the text screen (and `winipcfg`) should
   follow. Shut down and restart with the cable in.
7. Standby, when the rest works: with the cable in, put the VAIO to
   standby, wake it, see whether the link and the address come back; then
   run `ALCLOOK.EXE` again and read `Starts` and `Power` as "Standby" above
   says (disable and enable the adapter first if `Starts` is still 1).
8. Send back `ALCLOOK.TXT` and what was seen (or photos).
9. To go back to an earlier build of this driver: Update Driver again, from
   the folder that has it.

What each result means:

| Seen | Meaning |
|---|---|
| Windows stops at `W98ALC: the card` | the attach: a register access, a wait that does not end, or the stack |
| `Result: FAILED at: identify` | the PCI IDs are not a chip `alc` knows |
| `Result: FAILED at: attach, error 6` | most likely the PHY: it did not answer, or is not one `atphy` knows |
| `Result: FAILED at: attach, error 12` | no memory for the rings |
| `Result: FAILED at: start` | no packet buffers: memory for the card (pieces of 64 KB in one stretch) |
| `Address` is all zeros or all FF | the BIOS did not set it and no EEPROM was found |
| all stages done, never `link up` | the PHY: reset, negotiation, or the once-a-second tick is not running |
| link up, nothing received, sending counts | the receive ring, the address filter, or the interrupt |
| link up, works for a while, then stops | interrupts (the shared line), or the transmit watchdog |
| Windows freezes when traffic starts | the interrupt handler says "not mine" while the card asks, or the other way round |
| the link drops about once a second | the look for a card that lost power (`LOSS_CHECK_MS`) takes a healthy chip for a blank one |
| fine until standby, dead or frozen after it | see "Standby": which path Windows took, and whether the chip came back |

Things to rule out first if the driver does not start: the stack of its own
that the Windows 98 side switches to (`OWN_STACK` in `win98/w98alc.c`), and
the interrupt (make `nic_set_polled(…, 1)` unconditional in `eth_start()`:
the driver then never asks for one).

If Windows does not start: start in Safe Mode (F8), remove the adapter in
Device Manager, restart, and run Setup for the Ethernet driver. A boot that
froze while the adapter started makes Windows 98 skip it afterwards
(Automatic Skip Driver): delete `Prob` and `List` under
`HKLM\System\CurrentControlSet\Control\ASD`. If a check inside the driver
fails it stops on purpose with `W98ALC stopped:` and the reason on the text
screen.

## What is missing

1. A run on the VAIO. Everything under State is from a simulated card.
2. Whatever that run shows. The places most likely to be wrong, in order:
   - the interrupt on the shared line: how Windows 98 takes a handler that
     says "not mine";
   - the chip's start as `alc` does it, which is written for a card FreeBSD
     found itself: the PCI Express registers through the first 256 bytes of
     the memory range, the PHY's reset sequence, the EEPROM reload;
   - memory for the card: 5 pages for the rings and 14 pieces of 64 KB for
     packet buffers, about 920 KB, all taken while the adapter starts
     (`NdisMAllocateSharedMemory`); more than the Wi-Fi driver takes;
   - `NdisWritePciSlotInformation`, if "bus master" is off when the driver
     starts, and at a wake from standby if the configuration was lost;
   - `NdisReadPciSlotInformation` from the timer, once a second (the look
     for a card that lost power);
   - time: the tick is asked for every 10 ms; if Windows 98 gives it less
     often, the driver's seconds are longer.
3. Speed. Every frame is copied once on the way in and twice on the way
   out, one byte at a time.
4. Standby on real hardware: everything under "Standby" is from the
   simulated card, and which of the three paths Windows 98 takes is not
   known. Wake-on-LAN is not offered.
5. The other chips `alc` knows (AR8131, AR8151, AR8152, AR8161, AR8162,
   AR8171, AR8172, Killer E2200/E2400/E2500): an INF line each and a card to
   test with. An AR8151 on which the driver sets its "MT" flag would have to
   be polled (see `drv/alc_glue.c`).
6. A fallback for an unknown PHY (FreeBSD's `ukphy`).

## Updating the import

Copy the same files from a newer FreeBSD `sys/dev/alc`, `sys/dev/mii`,
`sys/net`, `sys/netinet`, `sys/sys` and `sys/dev/pci/pcireg.h` over
`freebsd/`, change the commit above, run `./build.sh`. To check that
nothing in `freebsd/` was changed:

    diff -r freebsd /path/to/freebsd-src/sys | grep -v '^Only in /path'
