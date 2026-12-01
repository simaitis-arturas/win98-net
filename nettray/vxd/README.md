# W98WIFI.VXD - the native kernel helper

Windows 98 has no way for an application to talk to a network driver (XP has
NDISUIO). `W98WIFI.VXD` is a small dynamically loaded **NDIS 3.1 protocol VxD** that
gives `NETTRAY.EXE` exactly what a WPA2 supplicant needs:

| IOCTL | Purpose |
|---|---|
| `INFO` | version, adapter state, counters |
| `OPEN` | open an adapter by its `Class\Net` key name (e.g. `0002`) |
| `OID` / `OID_RESULT` | NDIS query/set (asynchronous; the app polls) |
| `SEND` | send one Ethernet frame (EAPOL replies) |
| `RECV` | fetch the next queued EAPOL (`0x888E`) frame |

No installation: the app loads it with `CreateFile("\\.\<dir>\W98WIFI.VXD")` and opens
the adapter with `NdisOpenAdapter`, which Win98's NDIS allows for a dynamically
registered protocol without any binding in the Network control panel. That is the
same approach WinPcap 3.1 uses on Win9x.

The VxD never blocks or waits and calls no kernel services other than NDIS.

## Building an LE VxD without the DDK

* Source: `vxd/src/w98wifi.c` (C, plus inline assembly for the control procedure,
  the DDB and the NDIS service stubs).
* Compiled by clang as an i386 COFF object, then `tools/mkvxd.py` links it into
  LE format, copying the structure of a known-good dynamic VxD (WinPcap's
  `npf.vxd`): one 32-bit object (flags `0x2045`), 512-byte pages, internal 32-bit
  offset fixups, module flags `0x38000`, DDK version `0x0400`, entry ordinal 1 =
  `W98WIFI_DDB`.

## NDIS VxD service numbers (device 0x0028)

VxD protocols call NDIS through `int 20h` + a service dword (`0x0028 << 16 | n`,
bit 15 set for `VxDJmp`). The numbers are defined only in the Win9x DDK, so they were
recovered from WinPcap 3.1's compiled `npf.vxd` (which links Microsoft's NDIS
wrapper library) and its open source:

1. A dump of its calls lists the stub table (`VxDJmp NDIS` services 00, 05-30, 42-53).
2. The source tells which NDIS functions each routine calls, and the link order
   (`openclos, packet, request, ..., read, write`) maps code ranges to files.
3. Each call site was matched by position, argument count and argument values
   (for example `NdisAllocateMemory(ptr, 0x1c, 0, -1)` in `DriverEntry`). 39 of 43
   sites match the documented parameter count exactly; the other 4 are off by one
   only because the counting heuristic picked up a neighbouring `push`.

| # | Service | # | Service |
|---|---|---|---|
| 00 | NdisGetVersion | 1e | NdisAllocateBuffer |
| 0a | NdisAllocateMemory (4 dwords) | 20 | NdisFreeBuffer |
| 0b | NdisFreeMemory | 23 | NdisChainBufferAtFront |
| 16 | NdisAllocatePacketPool | 25 | NdisUnchainBufferAtFront |
| 17 | NdisFreePacketPool | 29 | NdisRegisterProtocol |
| 18 | NdisAllocatePacket | 2a | NdisDeregisterProtocol |
| 19 | NdisAcquireSpinLock | 2b | NdisOpenAdapter |
| 1a | NdisReleaseSpinLock | 2c | NdisCloseAdapter |
| 1c | NdisAllocateBufferPool | 2d | NdisSend |
| 1d | NdisFreeBufferPool | 2e | NdisTransferData |
| 2f | NdisReset | 30 | NdisRequest |
| 52 | NdisCompleteBindAdapter | | |

`NdisFreePacket` and `NdisReinitializePacket` are macros on Win9x (they manipulate
the pool under its spinlock), so W98WIFI.VXD never frees packets: it allocates a few
at open time and reuses them, unchaining and freeing only the buffers.

## Win9x structure layouts (verified in npf.vxd's machine code)

* `NDIS_PROTOCOL_CHARACTERISTICS` (NDIS 3.10, byte-packed, 0x42 bytes): major (+0),
  minor (+1), reserved dword (+2), handlers at +06 OpenAdapterComplete,
  +0A CloseAdapterComplete, +0E SendComplete, +12 TransferDataComplete,
  +16 ResetComplete, +1A RequestComplete, +1E Receive, +22 ReceiveComplete,
  +26 Status, +2A StatusComplete, +2E BindAdapter, +32 UnbindAdapter,
  +36 UnloadProtocol, name (ANSI `NDIS_STRING`) at +3A.
* `NDIS_REQUEST`: 16 reserved bytes, `RequestType` +16 (query 0, set 1), `Oid` +20,
  buffer +24, length +28, bytes written/read +32, bytes needed +36.
* Control procedure: `W32_DEVICEIOCONTROL` (0x23) calls the C handler with
  `ecx, ebx, edx, esi` (code, DDB, handle, `DIOCPARAMETERS*`), then `cmp eax,1`;
  `Sys_Dynamic_Device_Init` is 0x1B.

Credit: WinPcap (BSD licence, Politecnico di Torino / CACE Technologies) for the
open-source Win9x protocol driver that made this analysis possible. No WinPcap code
is included in this repository.
