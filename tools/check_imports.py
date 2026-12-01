#!/usr/bin/env python3
"""check_imports.py IMAGE

Fails unless every function IMAGE imports is one that a network driver known
to run on this Windows 98 SE imports as well: the Atheros XP drivers
athw.sys 7.7.0.489 and l1c51x86.sys 1.0.0.45 as they are loaded there. Only
the names used here are listed. A driver that imports anything Windows 98
lacks does not load.

NdisWritePciSlotInformation was added for the Ethernet driver (it sets "bus
master" in the card's PCI command register if that is off). athw.sys
imports it: it is in the list of that driver's 48 imports from NDIS.SYS in
the trace build of its shim (w98log.c, ndis_names[]), next to
NdisReadPciSlotInformation, and it is not one of the imports the shim's
patch_athw.py points elsewhere. So athw.sys, which loads on this Windows 98
SE, gets it from Windows' own NDIS. It is a function of NDIS 4.0 and 5.0,
not of a later version. None of our own drivers has called it on Windows 98
yet. Since the drivers handle standby the Wi-Fi driver imports it too: both
put the card's PCI configuration header back with it when they are woken.
"""
import struct
import sys

ALLOWED = {
    "NDIS.SYS": set("""NdisAllocateMemoryWithTag NdisFreeMemory NdisInitializeWrapper NdisTerminateWrapper
        NdisMRegisterMiniport NdisMSetAttributesEx NdisReadPciSlotInformation NdisWritePciSlotInformation
        NdisMQueryAdapterResources
        NdisMMapIoSpace NdisMUnmapIoSpace NdisOpenConfiguration NdisWriteConfiguration
        NdisCloseConfiguration NdisMRegisterInterrupt NdisMDeregisterInterrupt NdisMInitializeTimer
        NdisSetTimer NdisMCancelTimer NdisMAllocateMapRegisters NdisMFreeMapRegisters
        NdisMAllocateSharedMemory NdisMFreeSharedMemory NdisAllocatePacketPool NdisFreePacketPool
        NdisAllocatePacket NdisFreePacket NdisAllocateBufferPool NdisFreeBufferPool NdisAllocateBuffer
        NdisMIndicateStatus NdisMIndicateStatusComplete NdisMRegisterAdapterShutdownHandler
        NdisMDeregisterAdapterShutdownHandler""".split()),
    "HAL.DLL": {"KeStallExecutionProcessor"},
}


def imports(path):
    d = open(path, "rb").read()
    pe = struct.unpack_from("<I", d, 0x3C)[0]
    nsec = struct.unpack_from("<H", d, pe + 6)[0]
    opt = pe + 24
    osz = struct.unpack_from("<H", d, pe + 20)[0]
    secs = [struct.unpack_from("<IIII", d, opt + osz + 40 * i + 8) for i in range(nsec)]

    def off(rva):
        for vs, va, rs, ro in secs:
            if va <= rva < va + max(vs, rs):
                return rva - va + ro
        raise ValueError("RVA %#x is in no section" % rva)

    def text(o):
        return d[o:d.index(b"\0", o)].decode("ascii")

    imp = struct.unpack_from("<I", d, opt + 96 + 8)[0]
    out = []
    o = off(imp) if imp else None
    while o is not None:
        ilt, _, _, name, iat = struct.unpack_from("<IIIII", d, o)
        if not name:
            break
        dll = text(off(name)).upper()
        t = off(ilt or iat)
        while True:
            v = struct.unpack_from("<I", d, t)[0]
            if not v:
                break
            out.append((dll, "#%d" % (v & 0xFFFF) if v >> 31 else text(off(v) + 2)))
            t += 4
        o += 20
    return out


def main():
    found = imports(sys.argv[1])
    bad = [(dll, fn) for dll, fn in found if fn not in ALLOWED.get(dll, ())]
    for dll, fn in bad:
        print("%s: imports %s from %s, which is not known to exist on Windows 98" % (sys.argv[1], fn, dll))
    if not bad:
        print("imports: " + " ".join(sorted(fn for _, fn in found)))
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
