#pragma once
// Minimal binary interface to Vector's XL driver DLL (vxlapi64.dll), limited to what this tool calls.
// Independent declarations: the SDK header is not needed to build. x64 only.
#include <cstdint>

namespace bb::xl {

using Status = int16_t;
using Port = int32_t;
using Mask = uint64_t;

constexpr uint32_t kBusCan = 1;
constexpr uint32_t kActiveCan = 1u << 16;     // channelBusCapabilities: usable now, not just possible with another piggyback
constexpr uint32_t kCapFdIso = 0x80000000;  // channelCapabilities
constexpr uint32_t kIfV3 = 3, kIfV4 = 4;
constexpr uint32_t kResetClock = 8;
constexpr Status kOk = 0, kQueueEmpty = 10;
constexpr int kOutSilent = 0, kOutNormal = 1;
constexpr uint32_t kExtId = 0x80000000;
constexpr uint8_t kEventOverrun = 1;         // Event::flags
constexpr uint16_t kFdOverflow = 0x100;      // FdRxEvent::flagsChip
constexpr uint32_t kQueueMax = 32768;        // events, classic CAN
constexpr uint32_t kFdQueueMax = 524288;     // bytes, CAN FD

enum : uint8_t { kTagRx = 1, kTagChipState = 4, kTagTx = 10 };
enum : uint16_t { kMsgErr = 1, kMsgOverrun = 2, kMsgRemote = 16, kMsgTxDone = 64, kMsgTxReq = 128 };
enum : uint16_t { kFdRxOk = 0x400, kFdRxErr = 0x401, kFdTxErr = 0x402, kFdTxOk = 0x404, kFdChipState = 0x409, kFdTxMsg = 0x440 };
enum : uint32_t { kFdEdl = 1, kFdBrs = 2, kFdEsi = 4, kFdRtr = 16 };

struct Event {  // classic CAN
    uint8_t tag, chan;
    uint16_t transId, port;
    uint8_t flags, r0;
    uint64_t time;
    union {
        struct { uint32_t id; uint16_t flags, dlc; uint64_t r1; uint8_t data[8]; uint64_t r2; } msg;
        struct { uint8_t busStatus, txErr, rxErr; } chip;
    };
};
static_assert(sizeof(Event) == 48);

struct FdRxEvent {
    int32_t size;
    uint16_t tag;
    uint16_t chan;
    int32_t user;
    uint16_t flagsChip, r1;
    uint64_t r2, time;
    union {
        struct { uint32_t id, flags, crc; uint8_t r1[12]; uint16_t bits; uint8_t dlc, r2[5], data[64]; } msg;
        struct { uint8_t code, r[95]; } error;
        struct { uint8_t busStatus, txErr, rxErr, r; uint32_t r0; } chip;
    };
};
static_assert(sizeof(FdRxEvent) == 128);

struct FdTxEvent {
    uint16_t tag, transId;
    uint8_t chan, r0[3];
    uint32_t id, flags;
    uint8_t dlc, r1[7], data[64];
};
static_assert(sizeof(FdTxEvent) == 88);

struct FdConf {
    uint32_t abr, sjwA, tseg1A, tseg2A, dbr, sjwD, tseg1D, tseg2D;
    uint8_t r0, options, r1[2];
    uint32_t r2;
};
static_assert(sizeof(FdConf) == 40);

#pragma pack(push, 1)
struct ChannelConfig {
    char name[32];
    uint8_t hwType, hwIndex, hwChannel;
    uint16_t xcvrType, xcvrState, configError;
    uint8_t index;
    Mask mask;
    uint32_t caps, busCaps;
    uint8_t isOnBus;
    uint32_t connectedBus;
    uint8_t busParams[32];
    uint32_t r0, driverVersion, ifVersion, raw[10], serial, article;
    char xcvrName[32];
    uint8_t tail[40];
};
#pragma pack(pop)
static_assert(sizeof(ChannelConfig) == 227);

struct DriverConfig {
    uint32_t dllVersion, count, r[10];
    ChannelConfig ch[64];
};

struct Api {
    Status (*OpenDriver)();
    Status (*CloseDriver)();
    Status (*GetDriverConfig)(DriverConfig*);
    Status (*OpenPort)(Port*, const char*, Mask, Mask*, uint32_t, uint32_t, uint32_t);
    Status (*ClosePort)(Port);
    Status (*ActivateChannel)(Port, Mask, uint32_t, uint32_t);
    Status (*DeactivateChannel)(Port, Mask);
    Status (*SetNotification)(Port, void**, int);
    Status (*GetSyncTime)(Port, uint64_t*);
    Status (*Receive)(Port, uint32_t*, Event*);
    Status (*CanTransmit)(Port, Mask, uint32_t*, Event*);
    Status (*CanSetChannelBitrate)(Port, Mask, uint32_t);
    Status (*CanSetChannelMode)(Port, Mask, int, int);
    Status (*CanSetChannelOutput)(Port, Mask, int);
    Status (*CanFdSetConfiguration)(Port, Mask, FdConf*);
    Status (*CanReceive)(Port, FdRxEvent*);
    Status (*CanTransmitEx)(Port, Mask, uint32_t, uint32_t*, FdTxEvent*);
    const char* (*GetErrorString)(Status);
};

}  // namespace bb::xl
