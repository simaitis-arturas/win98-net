# Bluetooth: mice and keyboards on Windows 98 SE

A Bluetooth stack for Windows 98 SE, for the Sony VAIO VPCW11S1E's built-in
radio (Broadcom BCM2046, Bluetooth 2.1 + EDR, `USB\VID_044E&PID_3017`). It
pairs with a classic Bluetooth mouse or keyboard, connects it and turns what
it sends into mouse and keyboard input.

**State, exactly.** On the VAIO the driver loads, the radio answers (reset,
version, address) and a search finds devices. That is all that has run on
real hardware. Everything above it (links, pairing, L2CAP, SDP, HID, input)
is new, passes its tests against a simulated controller and simulated
devices on the build machine, and **has never talked to a real radio or a
real mouse or keyboard**. The Windows side (the window, the registry, the
calls that inject input) is compiled and has not been run at all. Expect the
first runs on the VAIO to find mistakes; the log is made for that.

## The parts

```
driver/            W98BT.SYS: the USB driver (see driver/README.md). A dumb
                   pipe: HCI commands and ACL data in, HCI events and ACL
                   data out, through \\.\W98BT. Unchanged by this work.
tray/              BTTRAY.EXE and BTTEST.EXE
  src/bt.h         the stack's one header: tables, limits, the calls between
                   the layers
  src/host.c       HCI host: bring-up, commands one at a time, links, ACL
                   fragments and their flow control, the device search
  src/pair.c       pairing: PIN, and simple pairing as Just Works, Passkey
                   Entry and Numeric Comparison; link keys
  src/l2cap.c      L2CAP: signalling, channels in basic mode, both directions
  src/sdp.c        SDP client: the HID record and the Device ID record
  src/hidp.c       HID over Bluetooth: control and interrupt channel
  src/hidparse.c   HID report descriptors, and values out of reports
  src/input.c      reports to mouse movement and key presses; key repeat;
                   lock LEDs
  src/keymap.c     HID usages to PC scan codes and virtual keys
  src/mgr.c        the devices: adding, reconnecting, removing
  src/btfmt.c      text for the log
  src/hci.c        building commands, reading events, names for codes
  src/devlist.c    the list of found devices
  src/engine.c     Win32: the thread that reads the driver and runs the stack
  src/store.c      Win32: the paired devices in the registry
  src/inject.c     Win32: mouse_event and keybd_event
  src/bttray.c     Win32: tray icon, window, pairing questions
  src/btio.c, btlog.c, rt.c, bttest.c   the pipe, the log file, the bits of
                   C runtime, the console diagnostic
  tests/sim.c      a simulated controller with a simulated mouse and keyboard
  tests/test_stack.c, test_bt.c   the host tests
```

## The design, and why

**User mode.** The driver is a pipe; everything Bluetooth runs in BtTray, in
one thread. A stack in the kernel of Windows 98 would be a second driver to
debug with no debugger, on a machine where a mistake is a blue screen. In a
program a mistake is a line in a log. The cost is that Bluetooth devices
work only while BtTray runs: not at the logon box before the tray starts,
not in Safe Mode, not in MS-DOS mode.

**One thread, no memory allocation.** The thread reads one packet from the
driver with a 20 ms timeout, hands it to the stack, lets the stack look at
the clock, and repeats. The stack's layers have no Windows calls in them:
they are driven by "a packet arrived", "time passed" and "the user asked",
and what they want done goes out through a table of functions (`struct
bt_ops`). That is what lets the same files run in the tests. The tables are
fixed: 4 paired devices, 4 links, 16 channels.

**Injected input, and its limit.** Mouse movement goes into Windows with
`mouse_event`, keys with `keybd_event`: the place where USER takes input
from the real mouse and keyboard drivers. Windows and normal programs
cannot tell the difference. Programs that read the mouse or keyboard below
USER can: **a DOS program in a full-screen DOS box, and a game that uses
DirectInput in exclusive mode, may not see a Bluetooth mouse or keyboard at
all.** Mending that needs a kernel driver (a virtual mouse and keyboard
under VMOUSE and VKD); it is not here.

**Who may pair, who may connect.** A device can pair only while the user is
adding it. A device can connect to this computer only if it is paired. The
computer answers pages and does not answer searches: paired devices find it,
nobody else sees it. Keyboards must encrypt; a mouse that cannot (old ones)
is used without, as the HID profile allows.

**Report protocol first.** The device's own report descriptor, read once by
SDP and stored, says where X, Y, the wheel, the buttons and the keys are in
its reports. Boot protocol (fixed reports, no wheel) is used only when there
is no descriptor or it does not describe a mouse or keyboard.

**Key repeat and LEDs are ours.** A Bluetooth keyboard sends a key once.
The stack repeats the last key held, with the delay and rate set in Control
Panel, and sends the keyboard its Num, Caps and Scroll Lock LEDs.

What is stored for a paired device, under
`HKEY_LOCAL_MACHINE\Software\NET98\Bluetooth\Devices\<address>`: address,
name, class, link key and its type, what SDP said, the HID descriptor. With
these a device that connects later needs no questions. The link key is the
device's password for this computer, and on Windows 98 every program can
read the registry.

## Where the code comes from

Everything here is our own, written from the specifications as remembered:
no specification text and no FreeBSD source was at hand (the FreeBSD
checkout next to this repository has no Bluetooth code in it), and nothing
was copied from any other stack. The section numbers below are from memory
too and may be off by one.

| File | Written from |
|---|---|
| `host.c`, `hci.c` | Bluetooth Core 2.1 + EDR, volume 2 part E (HCI): commands and events of section 7, flow control of 4.1 and 4.3, ACL packets of 5.4.2 |
| `pair.c` | the same, 7.1.10-7.1.14 and 7.1.29-7.1.36, 7.7.22-7.7.24, 7.7.40-7.7.45; the choice of pairing method, volume 3 part C 5.2.2.6 |
| `l2cap.c` | volume 3 part A (L2CAP): signalling of section 4, options of 5, state machine of 6 |
| `sdp.c` | volume 3 part B (SDP): data elements of 3, ServiceSearchAttribute of 4.7; HID profile 1.0 section 7.11 (attributes); Device ID profile |
| `hidp.c` | HID profile 1.0, section 7.4 (messages) and 7.2-7.3 (who opens what) |
| `hidparse.c` | USB HID 1.11, section 6.2.2 (report descriptors) and appendix B (boot reports) |
| `keymap.c` | HID Usage Tables, keyboard and consumer pages; PC scan code set 1 |

Two things follow what FreeBSD does, from memory of its behaviour and not
from its code: an incoming link is accepted with a request to become master
(`ng_hci`), and keyboard LEDs go out as an output report on the interrupt
channel (`bthidd`).

## What is tested

`tray/build.sh` (run by the top `build.sh`) builds the tests twice, once
optimised and once with clang's address and undefined-behaviour sanitizers,
and runs both. `test_stack -v` prints the log the stack writes.

The simulated controller speaks HCI at the packet level: commands in, events
out, ACL both ways, cut to a small ACL size (20 bytes to it, 9 from it, and
down to 5 and 3 in one scenario) so that every L2CAP frame is reassembled.
It checks the host: every command's length, one command at a time, never
more ACL packets than it has buffers, no HID channel on a link that is not
encrypted. Behind it are a mouse (report IDs, 12-bit X and Y, wheel, 5
buttons; Just Works or PIN 0000) and a keyboard (the standard 8-byte report
with LEDs, and a consumer-control report; Passkey Entry, Numeric Comparison
or PIN) that speak L2CAP, SDP and HID from the device side. What two radios
do between them (LMP) is not simulated, only its results.

Scenarios:

- bring-up, also on a controller without simple pairing, one that refuses
  the event mask, and one that says nothing;
- the search as it was: 30 seconds, names, stopping, a radio that ends
  inquiries early or never;
- add a mouse: Just Works, PIN 0000 tried without asking, another PIN asked
  for after 0000 failed; movement, wheel and buttons come out right; the
  same with the BCM2046's buffer sizes and with one 5-byte buffer;
- add a keyboard: the passkey is shown; letters, modifiers in the right
  order, extended keys, the rollover error, releases, key repeat timing,
  lock keys and LEDs, the number pad with Num Lock on and off, the consumer
  report; PIN; Numeric Comparison;
- boot protocol as the fallback: useless, absurd, oversized or missing
  descriptor, no SDP server; refused cleanly when there is no boot protocol
  either;
- the device sleeps and connects to us: accepted, authenticated with the
  stored key, encrypted, set up without SDP; a device that secures the link
  itself; one that waits for us to open the channels; the user connecting
  to a keyboard that waits; a stranger refused;
- restart: devices come back from the store and connect; the radio stops
  answering and is brought up again;
- wrong PIN, wrong passkey, passkey never typed, refusal on either side,
  the user stopping; a device that vanishes at each of 11 stages of being
  added, by a dropped link and by silence, as mouse and as keyboard: each
  ends with nothing open, and the second attempt works;
- a stored key the device no longer accepts: key removed, user told, the
  device refused until it is added again, which works;
- two devices at once, four, a fifth refused, a sixth after one is removed;
- removal, by the user and by the device (virtual cable unplug): key gone,
  link closed, no way back;
- broken and hostile input: ACL packets and L2CAP frames with wrong lengths,
  cut short, too long, in one-byte pieces; unknown channels; every
  signalling command cut short, unknown codes, hostile configuration
  options; every HID message type; reports cut at every length; HCI events
  cut short or naming things that are not there; 60,000 random packets; and
  for the descriptor parser deep nesting, huge counts and 200,000 random
  descriptors.

That the tests can fail was checked by breaking the code on purpose (the
stored key not given back; every ACL packet taken as a frame start; HID
channels opened without encryption; a released key that keeps repeating;
ACL buffers of a closed link not taken back): each was caught.

**Not tested:** anything on real hardware. `engine.c`, `store.c`,
`inject.c` and `bttray.c` are only compiled. The simulated devices behave as
the specifications say devices should; real ones differ, and where a guess
was made about them it is in the list below.

## Testing on the VAIO, step by step

Which devices can work: **classic Bluetooth (BR/EDR) mice and keyboards
only.** This radio is Bluetooth 2.1 and cannot see Bluetooth Low Energy
devices at all. Most mice sold since about 2015 are Low Energy only (recent
Logitech models such as the MX and Pebble series, Microsoft's "Bluetooth
Mouse", anything labelled "Bluetooth 4.0/5.0 LE" or "Bluetooth Smart"). Look
for an older device: Bluetooth 2.x or 3.0 on the label, for example a
Logitech V470 or M555b, a Microsoft Bluetooth Notebook Mouse 5000, an Apple
A1255 keyboard or first Magic Mouse, a ThinkPad Bluetooth keyboard.

1. Install `W98BT.SYS` and check that `BTTEST.EXE` still passes (driver
   README).
2. Start `BTTRAY.EXE /log /debug` from a folder you can read afterwards. It
   writes `BTTRAY.LOG` next to itself. `/debug` adds every packet; leave it
   off once things work, a mouse sends a hundred reports a second.
3. Click the tray icon. The status line must reach "Ready." If it says the
   radio is not answering, send the log: bring-up now sends more commands
   than the version that ran before.
4. Put the mouse in pairing mode (usually: hold its connect button until a
   light blinks). Choose Search. It should appear with type "Mouse".
5. Select it and choose Add. Watch the status line: "Connecting", "Pairing",
   "Reading what it can do", "Connecting", "is added and connected". A mouse
   asks nothing. Move it.
6. A keyboard: a window shows six digits; type them on the Bluetooth
   keyboard and press Enter on it. An older keyboard asks for a PIN instead:
   type any digits in the window, choose OK, type the same on the keyboard
   and press Enter.
7. Check: typing, Shift, arrows, a held key repeating, Caps Lock and its
   light, the wheel, all buttons.
8. Leave the device alone until it sleeps (minutes), then use it. It should
   come back within a second or two without the window opening.
9. Restart Windows. After BtTray is in the tray, use the device: the same.
   (Put BtTray in StartUp with "Start with Windows" in the tray menu.)
10. Select the device under "My mice and keyboards" and choose Remove. It
    must stop working and not come back.

If a step fails, the log from the start of BtTray to the failure is what is
needed.

## A first test without a mouse or keyboard

Any classic Bluetooth device can be added, not only mice and keyboards:
headphones, a phone. BtTray pairs with it, encrypts the link, asks it which
services it has and keeps it connected; the list of paired devices then says
"Connected, not used". Nothing more can be done with it, but the link, the
pairing, the stored key, the encryption, L2CAP and the service lookup are
the same for every kind of device, and this run shows whether they work on
the real radio. Headphones that are switched off and on again come back by
themselves, which tests the way in as well. With `/log`, the log has a line
`service 110b Audio Sink (music)` for each service the device named.

## Reading the log

One line per thing that happened, with the time:

```
cmd 0405 Create Connection: 20 22 33 44 55 00 18 cc 01 00 34 92 01
     0405 Create Connection: status 0c (command disallowed)
evt 03 Connection Complete: 00 0b 00 20 22 33 44 55 00 01 00
l2cap -> Connection Request id 4: 11 00 41 00
l2cap <- Connection Response id 4: 70 00 41 00 00 00 00 00
sdp -> search 1124        sdp <- 40 bytes, more to come
hid -> SET_PROTOCOL boot  hid <- handshake 0 (successful)
00:55:44:33:22:20: link up (it connected to us)
status 3: Ready.
```

- `cmd`: an HCI command, opcode, name, parameters in hex. An indented line
  with the same opcode follows only when the radio refused it. Link keys
  and PINs are not written: those two commands show the address only.
- `evt`: an HCI event, code, name, parameters. The first parameter of most
  is a status: `00` is success, anything else is in `hci_status_text` in
  `hci.c` (`04` no answer to the page, `05` authentication failed, `06` key
  or PIN missing, `08` connection lost, `13`/`16` closed by the other side
  or by us, `22` no answer in time).
- `l2cap ->` and `<-`: signalling commands sent and received, with the
  identifier that pairs a response to its request. In a Connection Response
  the third 16-bit number is the result: `00 00` accepted, `01 00` pending,
  `02 00` no such service, `03 00` security.
- `sdp`, `hid`: the SDP exchange and the HID control messages.
- Lines starting with an address are the device manager's: how far a device
  got, and why an attempt ended.
- `status N:` is what the window shows.
- With `/debug`: `acl ->` and `acl <-` are every data packet, `hid <-` every
  input report.

The order for a device being added is: Create Connection, Connection
Complete, Authentication Requested, Link Key Request (answered negatively),
then PIN Code Request or the IO Capability exchange, Link Key Notification,
Authentication Complete, Set Connection Encryption, Encryption Change, then
L2CAP for PSM `01 00` (SDP), `11 00` (HID control) and `13 00` (HID
interrupt), then "ready". The last line before things stop says which step
the device or the radio did not like.

## Guesses

Things decided without a device to try them on, the likeliest to be wrong
first:

1. **Reading the lock keys from the engine thread.** `GetKeyState` in a
   thread without a window may not follow the keyboard on Windows 98. The
   stack counts the lock presses it injects itself, and only believes
   Windows when what Windows reports changes. If the built-in keyboard's
   Caps Lock does not move the Bluetooth keyboard's LED, this is why.
2. **Accepting an incoming link as master** (role 0 in Accept Connection
   Request). A device that refuses the role switch may make the BCM2046
   fail the connection. The log would show Connection Complete with a
   status right after Accept Connection Request. The other choice is one
   byte in `ev_conn_request` in `host.c`.
3. **Authenticating every incoming link ourselves, at once.** Some devices
   start authentication themselves at the same moment. The simulated
   controller handles both at once; whether the BCM2046 does is not known.
4. **LEDs as an output report on the interrupt channel.** Some keyboards
   only take SET_REPORT on the control channel.
5. **The event mask and bring-up order.** The mask is the one the search
   already used on the VAIO. Write Simple Pairing Mode, Write Default Link
   Policy and Write Scan Enable 2 are new to this radio.
6. **A 20 ms read timeout as the clock.** If the driver's timed wait is
   coarse on Windows 98, key repeat will be uneven.
7. **Our L2CAP configuration**: an MTU option of 672, then an empty request
   if that is refused. Devices that insist on something else are closed.
8. **PIN 0000 tried silently for a mouse**, and a device that fails it gets
   the question only on the second Add.
9. **Sniff mode** is allowed and otherwise ignored. A device that expects
   the host to start it will use more battery.
10. **No SDP server.** A device that asks this computer for its services
    (some do, for the Device ID) is refused. Most carry on.
11. **Standby** is not handled: the radio loses power, the driver fails,
    BtTray starts over when it is back. Not tried.

## What is missing

- Everything but HID mice and keyboards: audio (headsets, A2DP), serial
  ports (RFCOMM), networking (PAN, dial-up), file transfer (OBEX).
- Bluetooth Low Energy. The radio cannot do it.
- Input below USER (see the design), and input while BtTray is not running.
- Mouse buttons four and five, and a sideways wheel: Windows 98 has no place
  for them. Consumer keys (volume, play) are injected with the codes later
  Windows versions use; Windows 98 itself ignores them.
- Tablets, touch pads with absolute coordinates, joysticks and gamepads.
- GET_REPORT, SET_REPORT, feature reports and reports longer than one L2CAP
  frame: nothing needed them. A device that must be configured with a
  feature report (some multi-touch mice, to send more than plain movement)
  works as a plain mouse or not at all.
- Sniff subrating, role switch on request, link supervision tuning.
- More than 4 paired devices.
- An SDP server, and being found by other devices.
- Enhanced L2CAP modes, connectionless data.
- A second user of the radio: BtTray owns it.
