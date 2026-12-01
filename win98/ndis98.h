/* ndis98.h - the part of NDIS 5.0 the drivers here use (wifi/win98/w98ath.c,
 * ethernet/win98/w98alc.c), as Windows 98 SE has it (32-bit x86). Our own
 * declarations: mingw's ddk/ndis.h does not compile for an NDIS 5.0
 * miniport. The functions are imported from NDIS.SYS and HAL.DLL through
 * mingw's libndis.a and libhal.a. */
#ifndef NDIS98_H
#define NDIS98_H
#include <stdint.h>

typedef unsigned char UCHAR, BOOLEAN;
typedef unsigned short USHORT, WCHAR;
typedef unsigned int UINT;
typedef uint32_t ULONG, NDIS_STATUS, NDIS_OID;
typedef void *NDIS_HANDLE;
#define NTAPI __attribute__((__stdcall__))
#define FALSE 0
#define TRUE 1

#define NDIS_STATUS_SUCCESS             0x00000000u
#define NDIS_STATUS_FAILURE             0xC0000001u
#define NDIS_STATUS_NOT_SUPPORTED       0xC00000BBu
#define NDIS_STATUS_MULTICAST_FULL      0xC0010009u
#define NDIS_STATUS_INVALID_LENGTH      0xC0010014u
#define NDIS_STATUS_BUFFER_TOO_SHORT    0xC0010016u
#define NDIS_STATUS_INVALID_OID         0xC0010017u
#define NDIS_STATUS_UNSUPPORTED_MEDIA   0xC0010019u

#define NdisMedium802_3                 0
#define NdisInterfacePci                5
#define NdisHardwareStatusReady         0
#define NdisMediaStateDisconnected      1
#define NdisParameterString             2

typedef struct { USHORT Length, MaximumLength; WCHAR *Buffer; } NDIS_STRING;
typedef struct {
    ULONG ParameterType;
    union { ULONG IntegerData; NDIS_STRING StringData; } ParameterData;
} NDIS_CONFIGURATION_PARAMETER;

/* what Windows assigned to the card (CM_PARTIAL_RESOURCE_LIST) */
#define CmResourceTypeInterrupt 2
#define CmResourceTypeMemory    3
typedef struct {
    UCHAR Type, ShareDisposition;
    USHORT Flags;
    union {
        struct { ULONG StartLow, StartHigh, Length; } Memory;
        struct { ULONG Level, Vector, Affinity; } Interrupt;
    } u;
} NDIS_RESOURCE;
typedef struct {
    USHORT Version, Revision;
    ULONG Count;
    NDIS_RESOURCE PartialDescriptors[1];
} NDIS_RESOURCE_LIST;

/* NDIS50_MINIPORT_CHARACTERISTICS */
typedef struct {
    UCHAR MajorNdisVersion, MinorNdisVersion;
    USHORT Filler;
    UINT Reserved;
    BOOLEAN (NTAPI *CheckForHangHandler)(NDIS_HANDLE ctx);
    void *DisableInterruptHandler, *EnableInterruptHandler;
    void (NTAPI *HaltHandler)(NDIS_HANDLE ctx);
    void (NTAPI *HandleInterruptHandler)(NDIS_HANDLE ctx);
    NDIS_STATUS (NTAPI *InitializeHandler)(NDIS_STATUS *open_error, UINT *medium_index, UINT *media, UINT n_media,
                                           NDIS_HANDLE handle, NDIS_HANDLE wrapper_cfg);
    void (NTAPI *ISRHandler)(BOOLEAN *recognized, BOOLEAN *queue_dpc, NDIS_HANDLE ctx);
    NDIS_STATUS (NTAPI *QueryInformationHandler)(NDIS_HANDLE ctx, NDIS_OID oid, void *buf, ULONG len,
                                                 ULONG *written, ULONG *needed);
    void *ReconfigureHandler;
    NDIS_STATUS (NTAPI *ResetHandler)(BOOLEAN *addressing_reset, NDIS_HANDLE ctx);
    NDIS_STATUS (NTAPI *SendHandler)(NDIS_HANDLE ctx, void *packet, UINT flags);
    NDIS_STATUS (NTAPI *SetInformationHandler)(NDIS_HANDLE ctx, NDIS_OID oid, void *buf, ULONG len,
                                               ULONG *read, ULONG *needed);
    NDIS_STATUS (NTAPI *TransferDataHandler)(void *packet, UINT *transferred, NDIS_HANDLE ctx, NDIS_HANDLE rx_ctx,
                                             UINT offset, UINT bytes);
    void (NTAPI *ReturnPacketHandler)(NDIS_HANDLE ctx, void *packet);
    void *SendPacketsHandler, *AllocateCompleteHandler;
    void *CoCreateVcHandler, *CoDeleteVcHandler, *CoActivateVcHandler, *CoDeactivateVcHandler;
    void *CoSendPacketsHandler, *CoRequestHandler;
} NDIS_MINIPORT_CHARACTERISTICS;
_Static_assert(sizeof(NDIS_MINIPORT_CHARACTERISTICS) == 0x60, "NDIS 5.0 characteristics");
_Static_assert(sizeof(NDIS_RESOURCE) == 16 && sizeof(NDIS_CONFIGURATION_PARAMETER) == 12, "layout");

void NTAPI NdisInitializeWrapper(NDIS_HANDLE *wrapper, void *driver, void *registry_path, void *unused);
void NTAPI NdisTerminateWrapper(NDIS_HANDLE wrapper, void *unused);
NDIS_STATUS NTAPI NdisMRegisterMiniport(NDIS_HANDLE wrapper, const NDIS_MINIPORT_CHARACTERISTICS *ch, UINT len);
void NTAPI NdisMSetAttributesEx(NDIS_HANDLE handle, NDIS_HANDLE ctx, UINT hang_seconds, ULONG flags, UINT bus);
ULONG NTAPI NdisReadPciSlotInformation(NDIS_HANDLE handle, ULONG slot, ULONG offset, void *buf, ULONG len);
ULONG NTAPI NdisWritePciSlotInformation(NDIS_HANDLE handle, ULONG slot, ULONG offset, void *buf, ULONG len);
void NTAPI NdisMQueryAdapterResources(NDIS_STATUS *st, NDIS_HANDLE wrapper_cfg, NDIS_RESOURCE_LIST *list, UINT *size);
NDIS_STATUS NTAPI NdisMMapIoSpace(void **virt, NDIS_HANDLE handle, ULONG phys_low, ULONG phys_high, UINT len);
void NTAPI NdisMUnmapIoSpace(NDIS_HANDLE handle, void *virt, UINT len);
void NTAPI NdisOpenConfiguration(NDIS_STATUS *st, NDIS_HANDLE *cfg, NDIS_HANDLE wrapper_cfg);
void NTAPI NdisWriteConfiguration(NDIS_STATUS *st, NDIS_HANDLE cfg, NDIS_STRING *key,
                                  NDIS_CONFIGURATION_PARAMETER *value);
void NTAPI NdisCloseConfiguration(NDIS_HANDLE cfg);
NDIS_STATUS NTAPI NdisAllocateMemoryWithTag(void **p, UINT len, ULONG tag);
void NTAPI NdisFreeMemory(void *p, UINT len, UINT flags);
void NTAPI KeStallExecutionProcessor(ULONG usec);

/* interrupts, timers, memory for DMA, packets, status */
NDIS_STATUS NTAPI NdisMRegisterInterrupt(void *interrupt, NDIS_HANDLE handle, UINT vector, UINT level,
                                         BOOLEAN request_isr, BOOLEAN shared, UINT mode);
void NTAPI NdisMDeregisterInterrupt(void *interrupt);
#define NdisInterruptLevelSensitive 0
typedef void (NTAPI *NDIS_TIMER_FN)(void *sys1, void *ctx, void *sys2, void *sys3);
void NTAPI NdisMInitializeTimer(void *timer, NDIS_HANDLE handle, NDIS_TIMER_FN fn, void *ctx);
void NTAPI NdisSetTimer(void *timer, UINT ms);
void NTAPI NdisMCancelTimer(void *timer, BOOLEAN *cancelled);
NDIS_STATUS NTAPI NdisMAllocateMapRegisters(NDIS_HANDLE handle, UINT dma_channel, UINT dma32, ULONG registers,
                                            ULONG max_map);
void NTAPI NdisMFreeMapRegisters(NDIS_HANDLE handle);
typedef struct { ULONG Low, High; } NDIS_PHYSICAL_ADDRESS;
void NTAPI NdisMAllocateSharedMemory(NDIS_HANDLE handle, ULONG len, BOOLEAN cached, void **virt,
                                     NDIS_PHYSICAL_ADDRESS *phys);
void NTAPI NdisMFreeSharedMemory(NDIS_HANDLE handle, ULONG len, BOOLEAN cached, void *virt, ULONG phys_low,
                                 ULONG phys_high);
void NTAPI NdisAllocatePacketPool(NDIS_STATUS *st, NDIS_HANDLE *pool, UINT count, UINT protocol_reserved);
void NTAPI NdisFreePacketPool(NDIS_HANDLE pool);
void NTAPI NdisAllocatePacket(NDIS_STATUS *st, void **packet, NDIS_HANDLE pool);
void NTAPI NdisFreePacket(void *packet);
void NTAPI NdisAllocateBufferPool(NDIS_STATUS *st, NDIS_HANDLE *pool, UINT count);
void NTAPI NdisFreeBufferPool(NDIS_HANDLE pool);
void NTAPI NdisAllocateBuffer(NDIS_STATUS *st, void **buffer, NDIS_HANDLE pool, void *virt, UINT len);
void NTAPI NdisMIndicateStatus(NDIS_HANDLE handle, NDIS_STATUS status, void *buf, UINT len);
void NTAPI NdisMIndicateStatusComplete(NDIS_HANDLE handle);
void NTAPI NdisMRegisterAdapterShutdownHandler(NDIS_HANDLE handle, void *ctx, void (NTAPI *fn)(void *ctx));
void NTAPI NdisMDeregisterAdapterShutdownHandler(NDIS_HANDLE handle);

#define NDIS_ATTRIBUTE_BUS_MASTER       0x00000008
#define NDIS_STATUS_PENDING             0x00000103u
#define NDIS_STATUS_RESOURCES           0xC000009Au
#define NDIS_STATUS_MEDIA_CONNECT       0x4001000Bu
#define NDIS_STATUS_MEDIA_DISCONNECT    0x4001000Cu

/* Windows 98's NDIS_BUFFER and NDIS_PACKET, as the shims in
 * ../../ethernet-ar8132 and ../../wifi-ar9285 found them (an NDIS_BUFFER is
 * not an MDL there, so the DDK's macros do not apply) */
#define NB_NEXT(b)   (*(UCHAR **)((UCHAR *)(b) + 0x00))
#define NB_VA(b)     (*(UCHAR **)((UCHAR *)(b) + 0x04))
#define NB_LEN(b)    (*(ULONG *)((UCHAR *)(b) + 0x0c))
#define PK_PHYS(p)   (*(ULONG *)((UCHAR *)(p) + 0x00))
#define PK_TOTAL(p)  (*(ULONG *)((UCHAR *)(p) + 0x04))
#define PK_HEAD(p)   (*(void **)((UCHAR *)(p) + 0x08))
#define PK_TAIL(p)   (*(void **)((UCHAR *)(p) + 0x0c))
#define PK_COUNT(p)  (*(ULONG *)((UCHAR *)(p) + 0x14))
#define PK_VALID(p)  (*(UCHAR *)((UCHAR *)(p) + 0x1c))
#define PK_OOB(p)    (*(USHORT *)((UCHAR *)(p) + 0x1e))
#define PK_HDRSIZE(p) (*(ULONG *)((UCHAR *)(p) + PK_OOB(p) + 0x10))
#define PK_STATUS(p) (*(ULONG *)((UCHAR *)(p) + PK_OOB(p) + 0x1c))
/* the miniport block (the adapter handle): where NDIS takes received packets */
typedef void (NTAPI *NDIS_INDICATE_FN)(NDIS_HANDLE handle, void **packets, UINT count);
#define MB_PACKET_INDICATE(h) (*(NDIS_INDICATE_FN *)((UCHAR *)(h) + 0xe8))

#define OID_GEN_SUPPORTED_LIST          0x00010101
#define OID_GEN_HARDWARE_STATUS         0x00010102
#define OID_GEN_MEDIA_SUPPORTED         0x00010103
#define OID_GEN_MEDIA_IN_USE            0x00010104
#define OID_GEN_MAXIMUM_LOOKAHEAD       0x00010105
#define OID_GEN_MAXIMUM_FRAME_SIZE      0x00010106
#define OID_GEN_LINK_SPEED              0x00010107
#define OID_GEN_TRANSMIT_BUFFER_SPACE   0x00010108
#define OID_GEN_RECEIVE_BUFFER_SPACE    0x00010109
#define OID_GEN_TRANSMIT_BLOCK_SIZE     0x0001010A
#define OID_GEN_RECEIVE_BLOCK_SIZE      0x0001010B
#define OID_GEN_VENDOR_ID               0x0001010C
#define OID_GEN_VENDOR_DESCRIPTION      0x0001010D
#define OID_GEN_CURRENT_PACKET_FILTER   0x0001010E
#define OID_GEN_CURRENT_LOOKAHEAD       0x0001010F
#define OID_GEN_DRIVER_VERSION          0x00010110
#define OID_GEN_MAXIMUM_TOTAL_SIZE      0x00010111
#define OID_GEN_MAC_OPTIONS             0x00010113
#define OID_GEN_MEDIA_CONNECT_STATUS    0x00010114
#define OID_GEN_MAXIMUM_SEND_PACKETS    0x00010115
#define OID_GEN_VENDOR_DRIVER_VERSION   0x00010116
#define OID_GEN_XMIT_OK                 0x00020101
#define OID_GEN_RCV_OK                  0x00020102
#define OID_GEN_XMIT_ERROR              0x00020103
#define OID_GEN_RCV_ERROR               0x00020104
#define OID_GEN_RCV_NO_BUFFER           0x00020105
#define OID_802_3_PERMANENT_ADDRESS     0x01010101
#define OID_802_3_CURRENT_ADDRESS       0x01010102
#define OID_802_3_MULTICAST_LIST        0x01010103
#define OID_802_3_MAXIMUM_LIST_SIZE     0x01010104
#define OID_802_3_RCV_ERROR_ALIGNMENT   0x01020101
#define OID_802_3_XMIT_ONE_COLLISION    0x01020102
#define OID_802_3_XMIT_MORE_COLLISIONS  0x01020103

#define NDIS_MAC_OPTION_COPY_LOOKAHEAD_DATA 0x00000001
#define NDIS_MAC_OPTION_TRANSFERS_NOT_PEND  0x00000004
#define NDIS_MAC_OPTION_NO_LOOPBACK         0x00000008

#endif
