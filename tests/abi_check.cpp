// Compile-time comparison of src/core/xl_abi.h with Vector's official header.
// Only built when the XL Driver Library is present (see CMakeLists.txt); it has no runtime part.
#include <windows.h>
#include <cstddef>
#include <type_traits>
#include "vxlapi.h"
#include "../src/core/xl_abi.h"
namespace o = bb::xl;

#define SAME(a, b) static_assert((unsigned long long)(a) == (unsigned long long)(b), #a " differs from " #b)
#define SIZE(a, b) static_assert(sizeof(a) == sizeof(b), #a " and " #b " differ in size")
#define OFF(a, m, b, n) static_assert(offsetof(a, m) == offsetof(b, n), #a "." #m " is at a different offset than " #b "." #n)

// Same number of parameters, each with the same size and the same pointer/value kind.
template <class A, class B> constexpr bool like = sizeof(A) == sizeof(B) && std::is_pointer_v<A> == std::is_pointer_v<B>;
template <class A, class B> struct Fn : std::false_type {};
template <class R, class... A, class S, class... B> struct Fn<R (*)(A...), S (*)(B...)> {
    static constexpr bool ok() {
        if constexpr (sizeof...(A) != sizeof...(B)) return false;
        else return like<R, S> && (like<A, B> && ...);
    }
    static constexpr bool value = ok();
};
#define FUNC(n) static_assert(Fn<decltype(o::Api::n), decltype(&::xl##n)>::value, "signature of xl" #n)

FUNC(OpenDriver); FUNC(CloseDriver); FUNC(GetDriverConfig); FUNC(OpenPort); FUNC(ClosePort); FUNC(ActivateChannel);
FUNC(DeactivateChannel); FUNC(SetNotification); FUNC(GetSyncTime); FUNC(Receive); FUNC(CanTransmit); FUNC(CanSetChannelBitrate);
FUNC(CanSetChannelMode); FUNC(CanSetChannelOutput); FUNC(CanFdSetConfiguration); FUNC(CanReceive); FUNC(CanTransmitEx); FUNC(GetErrorString);

SIZE(o::Event, XLevent);
OFF(o::Event, tag, XLevent, tag); OFF(o::Event, flags, XLevent, flags); OFF(o::Event, time, XLevent, timeStamp);
OFF(o::Event, msg.id, XLevent, tagData.msg.id); OFF(o::Event, msg.flags, XLevent, tagData.msg.flags);
OFF(o::Event, msg.dlc, XLevent, tagData.msg.dlc); OFF(o::Event, msg.data, XLevent, tagData.msg.data);
OFF(o::Event, chip.busStatus, XLevent, tagData.chipState.busStatus);

SIZE(o::FdRxEvent, XLcanRxEvent);
OFF(o::FdRxEvent, tag, XLcanRxEvent, tag); OFF(o::FdRxEvent, flagsChip, XLcanRxEvent, flagsChip); OFF(o::FdRxEvent, time, XLcanRxEvent, timeStampSync);
OFF(o::FdRxEvent, msg.id, XLcanRxEvent, tagData.canRxOkMsg.canId); OFF(o::FdRxEvent, msg.flags, XLcanRxEvent, tagData.canRxOkMsg.msgFlags);
OFF(o::FdRxEvent, msg.dlc, XLcanRxEvent, tagData.canRxOkMsg.dlc); OFF(o::FdRxEvent, msg.data, XLcanRxEvent, tagData.canRxOkMsg.data);
OFF(o::FdRxEvent, chip.busStatus, XLcanRxEvent, tagData.canChipState.busStatus);

SIZE(o::FdTxEvent, XLcanTxEvent);
OFF(o::FdTxEvent, id, XLcanTxEvent, tagData.canMsg.canId); OFF(o::FdTxEvent, flags, XLcanTxEvent, tagData.canMsg.msgFlags);
OFF(o::FdTxEvent, dlc, XLcanTxEvent, tagData.canMsg.dlc); OFF(o::FdTxEvent, data, XLcanTxEvent, tagData.canMsg.data);

SIZE(o::FdConf, XLcanFdConf);
OFF(o::FdConf, tseg2A, XLcanFdConf, tseg2Abr); OFF(o::FdConf, dbr, XLcanFdConf, dataBitRate); OFF(o::FdConf, tseg2D, XLcanFdConf, tseg2Dbr); OFF(o::FdConf, options, XLcanFdConf, options);

SIZE(o::ChannelConfig, XLchannelConfig); SIZE(o::DriverConfig, XLdriverConfig);
OFF(o::DriverConfig, count, XLdriverConfig, channelCount); OFF(o::DriverConfig, ch, XLdriverConfig, channel);
OFF(o::ChannelConfig, index, XLchannelConfig, channelIndex); OFF(o::ChannelConfig, mask, XLchannelConfig, channelMask);
OFF(o::ChannelConfig, caps, XLchannelConfig, channelCapabilities); OFF(o::ChannelConfig, busCaps, XLchannelConfig, channelBusCapabilities);
OFF(o::ChannelConfig, isOnBus, XLchannelConfig, isOnBus); OFF(o::ChannelConfig, serial, XLchannelConfig, serialNumber);
OFF(o::ChannelConfig, xcvrName, XLchannelConfig, transceiverName);

SAME(o::kBusCan, XL_BUS_TYPE_CAN); SAME(o::kActiveCan, XL_BUS_ACTIVE_CAP_CAN); SAME(o::kCapFdIso, XL_CHANNEL_FLAG_CANFD_ISO_SUPPORT);
SAME(o::kIfV3, XL_INTERFACE_VERSION_V3); SAME(o::kIfV4, XL_INTERFACE_VERSION_V4); SAME(o::kResetClock, XL_ACTIVATE_RESET_CLOCK);
SAME(o::kOk, XL_SUCCESS); SAME(o::kQueueEmpty, XL_ERR_QUEUE_IS_EMPTY); SAME(o::kOutSilent, XL_OUTPUT_MODE_SILENT); SAME(o::kOutNormal, XL_OUTPUT_MODE_NORMAL);
SAME(o::kExtId, XL_CAN_EXT_MSG_ID); SAME(o::kTagRx, XL_RECEIVE_MSG); SAME(o::kTagChipState, XL_CHIP_STATE); SAME(o::kTagTx, XL_TRANSMIT_MSG);
SAME(o::kMsgErr, XL_CAN_MSG_FLAG_ERROR_FRAME); SAME(o::kMsgOverrun, XL_CAN_MSG_FLAG_OVERRUN); SAME(o::kMsgRemote, XL_CAN_MSG_FLAG_REMOTE_FRAME);
SAME(o::kMsgTxDone, XL_CAN_MSG_FLAG_TX_COMPLETED); SAME(o::kMsgTxReq, XL_CAN_MSG_FLAG_TX_REQUEST); SAME(o::kEventOverrun, XL_EVENT_FLAG_OVERRUN);
SAME(o::kFdRxOk, XL_CAN_EV_TAG_RX_OK); SAME(o::kFdRxErr, XL_CAN_EV_TAG_RX_ERROR); SAME(o::kFdTxErr, XL_CAN_EV_TAG_TX_ERROR);
SAME(o::kFdTxOk, XL_CAN_EV_TAG_TX_OK); SAME(o::kFdChipState, XL_CAN_EV_TAG_CHIP_STATE); SAME(o::kFdTxMsg, XL_CAN_EV_TAG_TX_MSG);
SAME(o::kFdEdl, XL_CAN_RXMSG_FLAG_EDL); SAME(o::kFdBrs, XL_CAN_RXMSG_FLAG_BRS); SAME(o::kFdEsi, XL_CAN_RXMSG_FLAG_ESI); SAME(o::kFdRtr, XL_CAN_RXMSG_FLAG_RTR);
SAME(o::kFdEdl, XL_CAN_TXMSG_FLAG_EDL); SAME(o::kFdBrs, XL_CAN_TXMSG_FLAG_BRS); SAME(o::kFdRtr, XL_CAN_TXMSG_FLAG_RTR);
SAME(o::kFdOverflow, XL_CAN_QUEUE_OVERFLOW); SAME(o::kFdQueueMax, RX_FIFO_CANFD_QUEUE_SIZE_MAX);
