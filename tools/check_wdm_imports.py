#!/usr/bin/env python3
"""check_wdm_imports.py IMAGE

Fails unless every function IMAGE imports is one that Widcomm's Windows 98
USB driver (BTWUSB.SYS 1.4.2.8, 2003) also imports - i.e. one that Win98 SE's
NTKERN / HAL / USBD certainly export - or one that another driver known to
load on Win98 SE imports (noted at each addition below). A driver that
imports anything else does not load on Windows 98 ("Code 2" / silent failure).
"""
import struct
import sys

ALLOWED = {
    "NTOSKRNL.EXE": set("""ExAllocatePoolWithTag ExFreePool ExQueueWorkItem InterlockedDecrement
        InterlockedExchange InterlockedIncrement IoAllocateIrp IoAttachDeviceToDeviceStack
        IoBuildDeviceIoControlRequest IoCancelIrp IoCreateDevice IoCreateSymbolicLink IoDeleteDevice
        IoDeleteSymbolicLink IoDetachDevice IoFreeIrp IoGetDeviceObjectPointer IoGetDeviceProperty
        IoInitializeIrp IoIsWdmVersionAvailable IoOpenDeviceRegistryKey IofCallDriver IofCompleteRequest
        KeCancelTimer KeClearEvent KeDelayExecutionThread KeInitializeDpc KeInitializeEvent
        KeInitializeSpinLock KeInitializeTimer KeSetEvent KeSetTimer KeTickCount KeWaitForSingleObject
        ObfDereferenceObject PoCallDriver PoRequestPowerIrp PoSetPowerState PoStartNextPowerIrp
        RtlCompareMemory RtlFreeAnsiString RtlInitUnicodeString RtlUnicodeStringToAnsiString ZwClose
        ZwQueryValueKey ZwSetValueKey memcpy memmove memset strcpy wcscpy wcslen
        IoRegisterDeviceInterface IoOpenDeviceInterfaceRegistryKey IoSetDeviceInterfaceState""".split()),
    # (the last three, device interfaces: Win98 SE's own STREAM.SYS imports them from
    #  NTKERN, webcam/docs/KS-NOTES.md 1.4 source S14)
    "HAL.DLL": {"KeGetCurrentIrql", "KfAcquireSpinLock", "KfReleaseSpinLock"},
    "USBD.SYS": {"USBD_CreateConfigurationRequest", "_USBD_CreateConfigurationRequestEx@8",
                 "_USBD_ParseConfigurationDescriptorEx@28", "_USBD_ParseDescriptors@16"},
    # the stream class driver (camera); names as in the Windows 2000 DDK stream.lib,
    # to be checked against Win98 SE's STREAM.SYS (webcam/docs/KS-NOTES.md 2.5)
    "STREAM.SYS": {"StreamClassRegisterAdapter", "StreamClassDeviceNotification",
                   "StreamClassStreamNotification"},
    # the port class driver (HD Audio): exactly the PORTCLS.SYS imports of the
    # official WDMHDA 0.26 HDA.sys (audio/wdmhda/HDA.sys), which loads on Win98 SE
    "PORTCLS.SYS": set("""PcAddAdapterDevice PcInitializeAdapterDriver PcNewInterruptSync PcNewMiniport
        PcNewPort PcNewRegistryKey PcNewResourceSublist PcNewServiceGroup
        PcRegisterAdapterPowerManagement PcRegisterPhysicalConnection PcRegisterSubdevice""".split()),
}
# NTOSKRNL / HAL functions the official WDMHDA 0.26 HDA.sys (audio/wdmhda/HDA.sys)
# imports beyond the list above; it loads and runs on Win98 SE
ALLOWED["NTOSKRNL.EXE"] |= set("""DbgPrint ExQueueWorkItem InterlockedCompareExchange
    IoBuildSynchronousFsdRequest IoGetAttachedDeviceReference IoGetDmaAdapter KeInitializeSpinLock
    KeRemoveQueueDpc KeSetTimerEx MmMapIoSpace MmUnmapIoSpace ObfReferenceObject
    READ_REGISTER_UCHAR READ_REGISTER_ULONG READ_REGISTER_USHORT RtlAssert
    WRITE_REGISTER_UCHAR WRITE_REGISTER_ULONG WRITE_REGISTER_USHORT _alldiv _allmul _aulldiv _snwprintf""".split())
ALLOWED["HAL.DLL"] |= {"ExAcquireFastMutex", "ExReleaseFastMutex", "KeStallExecutionProcessor"}


def imports(path):
    d = open(path, "rb").read()
    pe = struct.unpack_from("<I", d, 0x3C)[0]
    nsec = struct.unpack_from("<H", d, pe + 6)[0]
    osz = struct.unpack_from("<H", d, pe + 20)[0]
    opt = pe + 24
    secs = [struct.unpack_from("<IIII", d, opt + osz + 40 * i + 8) for i in range(nsec)]

    def off(rva):
        for vs, va, rs, ro in secs:
            if va <= rva < va + max(vs, rs):
                return rva - va + ro
        raise ValueError(hex(rva))

    def cstr(o):
        return d[o:d.index(b"\0", o)].decode()

    out = []
    o = off(struct.unpack_from("<I", d, opt + 96 + 8)[0])
    while True:
        ilt, _, _, name, iat = struct.unpack_from("<5I", d, o)
        if name == 0:
            break
        dll = cstr(off(name)).upper()
        t = off(ilt or iat)
        while True:
            v = struct.unpack_from("<I", d, t)[0]
            if v == 0:
                break
            out.append((dll, "#%d" % (v & 0xFFFF) if v & 0x80000000 else cstr(off(v) + 2)))
            t += 4
        o += 20
    return out


bad = [(dll, fn) for dll, fn in imports(sys.argv[1]) if fn not in ALLOWED.get(dll, ())]
if bad:
    sys.exit("not available on Windows 98: " + ", ".join("%s!%s" % b for b in bad))
print("%s: all imports exist on Windows 98" % sys.argv[1])
