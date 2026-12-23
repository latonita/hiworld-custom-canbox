/* ============================================================================
 * head_unit.cpp -- see head_unit.hpp.
 * ==========================================================================*/

#include "head_unit.hpp"

#include <cstddef>
#include <cstdint>

#include "app_config.hpp"
#include "bytes.hpp"
#include "misc_helpers.hpp"
#include "ram_map.hpp"

extern "C" {
#include "hal_gpio.h"
#include "hal_nvic.h"
#include "hal_rcc.h"
#include "hal_usart.h"
#include "hal_wwdg.h"
}

namespace svc {
namespace hu {
namespace {

using ram::u8;
using ram::u16;
using ram::u32;

/* ===========================================================================
 * Board policy (0x08002924)
 * ========================================================================= */
constexpr u32 kPinPa2        = 0x0004U;  /* USART2_TX -> head unit */
constexpr u32 kPinPa3        = 0x0008U;  /* USART2_RX <- head unit */
constexpr u8  kUsart2Irqn    = 38U;
constexpr u8  kUsart2Preempt = 2U;
constexpr u8  kUsart2Sub     = 0U;
constexpr u32 kPriorityGroup = 0x300U;

/* ===========================================================================
 * Link RAM, 0x200013AC..0x20001678: one contiguous run up to the state block S,
 * which is what pins the array sizes.
 * ========================================================================= */
constexpr unsigned kFrameBufSize = 0x96U;
constexpr unsigned kRxRingSize   = 400U;
constexpr unsigned kAckQueueSize = 10U;

struct UartLink {
    u8 tx[kFrameBufSize];      /* +0x000 frame being sent                    */
    u8 txLen;                  /* +0x096                                     */
    u8 txPos;                  /* +0x097                                     */
    u8 txBusy;                 /* +0x098                                     */
    u8 rxRing[kRxRingSize];    /* +0x099                                     */
    u8 rxHead;                 /* +0x229 written by the ISR                  */
    u8 rxTail;                 /* +0x22A                                     */
    u8 rx[kFrameBufSize];      /* +0x22B (0x200015D7) frame being parsed     */
    u8 ackQueue[kAckQueueSize];/* +0x2C1 (0x2000166D) commands to acknowledge*/
    u8 ackHead;                /* +0x2CB                                     */
    u8 ackTail;                /* +0x2CC                                     */
};
static_assert(offsetof(UartLink, txLen) == 0x096U, "stock layout");
static_assert(offsetof(UartLink, rxRing) == 0x099U, "stock layout");
static_assert(offsetof(UartLink, rxHead) == 0x229U, "stock layout");
static_assert(offsetof(UartLink, rx) == 0x22BU, "stock layout");
static_assert(offsetof(UartLink, ackQueue) == 0x2C1U, "stock layout");
static_assert(ram::kUartRing + sizeof(UartLink) + 1U == ram::kStateS,
              "one unused byte (0x20001679), then S");

inline volatile UartLink& link()
{
    return *reinterpret_cast<volatile UartLink*>(ram::kUartRing);
}

/* Scheduler words not named in ram_map.hpp. */
constexpr std::uintptr_t kRxOverflow     = 0x20001122U;  /* set by the ISR   */
constexpr std::uintptr_t kTxDivider      = 0x20001123U;  /* counts 8 ms calls*/
constexpr std::uintptr_t kReq1A          = 0x2000127DU;  /* +2 cmd, +3 flag  */
constexpr std::uintptr_t kTxIndex        = 0x20001281U;  /* 12 = none        */
constexpr std::uintptr_t kRefreshIndex   = 0x20001282U;
constexpr std::uintptr_t kRefreshDelay   = 0x20001283U;
constexpr std::uintptr_t kTx1AIndex      = 0x20001284U;  /* 1 = unchanged    */
constexpr std::uintptr_t kRefresh1ADelay = 0x20001286U;  /* u16              */
constexpr std::uintptr_t kRefresh1AIndex = 0x20001288U;
constexpr std::uintptr_t kSlotState      = 0x2000262CU;  /* 12 bytes         */
constexpr std::uintptr_t kRxPayloads     = 0x200018EAU;  /* RX table targets */
constexpr std::uintptr_t kBootFlag       = 0x20000FF0U;  /* 0xAA = stay in IAP*/

/* Request 0x6A lands at kRxPayloads + 0x0B: p0, p1, p2, received flag. */
constexpr unsigned kReq6AEnable = 0x0CU;
constexpr unsigned kReq6ACmd    = 0x0DU;
constexpr unsigned kReq6AFlag   = 0x0EU;

constexpr u8 kTxTableCount  = 12U;
constexpr u8 kTxNone        = 12U;
constexpr u8 kRxTableCount  = 6U;
constexpr u8 kTxEveryCalls  = 13U;   /* 13 * 8 ms = 104 ms per table slot */
constexpr u8 kRefreshPasses = 10U;
constexpr u8 kRxLenLimit    = 0x92U;

/* Slot states. Nothing in this image ever writes kSlotForce. */
constexpr u8 kSlotIdle  = 0U;
constexpr u8 kSlotForce = 1U;
constexpr u8 kSlotAcked = 2U;
constexpr u8 kSlotSent  = 3U;

constexpr u8 kCmdVehicleData = 0x1AU;
constexpr u8 kCmdNop         = 0x81U;
constexpr u8 kCmdIapReset    = 0xE0U;
constexpr u8 kCmdFactoryTest = 0xFCU;
constexpr u8 kCmdFactoryAck  = 0xFDU;
constexpr u8 kCmdReservedFE  = 0xFEU;
constexpr u8 kCmdAck         = 0xFFU;

/* ===========================================================================
 * Frame tables, byte-for-byte from flash. The two addresses are plain words so
 * the tables stay constant-initialised.
 * ========================================================================= */
struct FrameDesc {
    u8  cmd;
    u8  len;
    u16 pad;
    u32 data;
    u32 shadow;
};
static_assert(sizeof(FrameDesc) == 12U, "stock stride is 12");

/* --- 0x0800E608 --- box -> head unit, round-robin order */
const FrameDesc kTxTable[kTxTableCount] = {
    { 0x11U, 0x0AU, 0U, 0x2000167AU, 0x200017B2U },
    { 0x12U, 0x0AU, 0U, 0x20001687U, 0x200017BFU },
    { 0x31U, 0x0CU, 0U, 0x200016BDU, 0x200017F5U },
    { 0x41U, 0x0CU, 0U, 0x200016CAU, 0x20001802U },
    { 0x21U, 0x02U, 0U, 0x20001702U, 0x2000183AU },
    { 0xE8U, 0x07U, 0U, 0x200016E6U, 0x2000181EU },
    { 0x13U, 0x0AU, 0U, 0x20001693U, 0x200017CBU },
    { 0x14U, 0x0EU, 0U, 0x2000169DU, 0x200017D5U },
    { 0x18U, 0x0AU, 0U, 0x200016ABU, 0x200017E3U },
    { 0xF0U, 0x11U, 0U, 0x200016EEU, 0x20001826U },
    { 0x61U, 0x0CU, 0U, 0x200017A6U, 0x200018DEU },
    { 0x26U, 0x02U, 0U, 0x200016FFU, 0x20001837U },
};

/* --- 0x0800E698 --- head unit -> box; "received" flag goes to data[len] */
const FrameDesc kRxTable[kRxTableCount] = {
    { 0x24U, 0x02U, 0U, 0x200018EAU, 0x200018EAU },
    { 0x9AU, 0x02U, 0U, 0x200018FEU, 0x200018FEU },
    { 0xF2U, 0x02U, 0U, 0x200018F2U, 0x200018F2U },
    { 0x1BU, 0x04U, 0U, 0x200018EDU, 0x200018EDU },
    { 0x6AU, 0x03U, 0U, 0x200018F5U, 0x200018F5U },
    { 0x6FU, 0x04U, 0U, 0x200018F9U, 0x200018F9U },
};

/* --- 0x0800E6E0 --- the separately scheduled vehicle-data frame */
const FrameDesc kTxTable1A[1] = {
    { kCmdVehicleData, 0x0CU, 0U, 0x200025CCU, 0x200025FCU },
};

/* The ring is 400 bytes but its indices are bytes, so it really wraps at 256.
 * Vendor bug, reproduced on purpose. */
inline u8 ringNext(u8 index)
{
    return static_cast<u8>((index + 1) % static_cast<int>(kRxRingSize));
}

inline void startTx(u8 length)
{
    volatile UartLink& l = link();
    l.txPos = 0U;
    l.txLen = length;
    l.txBusy = 1U;
    usart_tx_start(USART2);   /* 0x08003098 */
}

/* --- 0x08002924 usart2_init --- */
void usart2Init(u32 baud)
{
    rcc_apb1_periph_clock(RCC_APB1_USART2, 1);
    nvic_set_priority_grouping(kPriorityGroup);
    nvic_init(kUsart2Irqn, kUsart2Preempt, kUsart2Sub, 1);

    gpio_init_pin(GPIOA, kPinPa3, GPIO_MODE_AF_PP);
    gpio_init_pin(GPIOA, kPinPa2, GPIO_MODE_AF_PP);

    usart_configure(USART2, cfg::kPclk1Hz, baud);
    usart_it_config(USART2, USART_INT_RXDNE, 1);
    usart_it_config(USART2, USART_INT_TXDE, 0);
    usart_cmd_enable(USART2, 1);
}

/* --- 0x0800B528 UartResetState --- */
void resetState()
{
    volatile UartLink& l = link();

    l.txLen = 0U;
    l.txPos = 0U;
    l.txBusy = 0U;
    l.rxHead = l.rxTail;
    l.ackHead = l.ackTail;
    ram::at<u8>(kTxIndex) = kTxNone;
    for (u8 i = 0U; i < kTxTableCount; ++i) {
        ram::bytes(kSlotState)[i] = kSlotIdle;
    }
}

/* --- 0x0800B57E UartMarkTxSlotAcked --- */
void markSlotAcked(u8 cmd, u8 state)
{
    for (u8 i = 0U; i < kTxTableCount; ++i) {
        if (kTxTable[i].cmd == cmd) {
            ram::bytes(kSlotState)[i] = state;
            break;
        }
    }
}

/* One GPIO loopback step of the factory test: drive, wait 1 ms, read back.
 * Open-coded four times in stock. Returns 1 when the pins disagree. */
u8 loopbackTest(GPIO_Module* outPort, u32 outPin, GPIO_Module* inPort, u32 inPin)
{
    const u8 level = link().rx[8];

    gpio_write_pin(outPort, outPin, level);
    util_delay_ms(1U);
    return (gpio_read_pin(inPort, inPin) != level) ? 1U : 0U;
}

/* The 0xFC branch of 0x0800B5A6. The reply is the request with CMD 0xFD and
 * the result in p5; the checksum is adjusted, not recomputed. */
void factoryTest()
{
    volatile UartLink& l = link();

    if ((l.rx[4] != 0x3FU) || (l.rx[5] != 0xF3U) || (l.rx[10] != 0x3AU) ||
        (l.rx[11] != 0xA3U) || (l.txBusy != 0U)) {
        return;
    }

    bytes::copy(&l.tx[2], &l.rx[2], 11U);
    l.tx[3] = kCmdFactoryAck;

    if ((l.rx[6] == 0xF1U) && (l.rx[7] == 0x01U)) {
        l.tx[0] = cfg::kUartPreamble0;
        l.tx[1] = cfg::kUartPreamble1;
        l.tx[13] = static_cast<u8>(l.rx[13] + 1U);
    } else if (l.rx[6] == 0xFAU) {
        /* Quirk: this path leaves tx[0..1] as the previous frame left them. */
        switch (l.rx[7]) {
        case 0U:   /* PB0 -> PB11 */
            l.tx[9] = loopbackTest(GPIOB, 0x0001U, GPIOB, 0x0800U);
            break;
        case 1U:   /* PB1 -> PA7 */
            l.tx[9] = loopbackTest(GPIOB, 0x0002U, GPIOA, 0x0080U);
            break;
        case 2U:   /* PA4 -> PA1 */
            l.tx[9] = loopbackTest(GPIOA, 0x0010U, GPIOA, 0x0002U);
            break;
        case 3U:   /* PA5 -> PA1 */
            l.tx[9] = loopbackTest(GPIOA, 0x0020U, GPIOA, 0x0002U);
            break;
        default:
            break;
        }
        l.tx[13] = static_cast<u8>(l.rx[13] + l.tx[9] - l.rx[9] + 1U);
    } else {
        /* Quirk: any other p2 still sends; tx[0..1] and tx[13] stay stale. */
    }

    startTx(14U);
}

/* --- 0x0800B5A6 UartRxDispatchCommand --- */
void rxDispatch()
{
    volatile UartLink& l = link();

    for (u8 i = 0U; i < kRxTableCount; ++i) {
        const FrameDesc& d = kRxTable[i];
        if ((l.rx[3] == d.cmd) && (l.rx[2] == d.len)) {
            u8* const dst = ram::bytes(d.data);
            bytes::copy(dst, &l.rx[4], d.len);
            dst[d.len] = 1U;
        }
    }

    switch (l.rx[3]) {
    case kCmdNop:
        break;
    case kCmdFactoryTest:
        factoryTest();
        break;
    case kCmdReservedFE:
        break;
    case kCmdAck:
        markSlotAcked(l.rx[4], kSlotAcked);
        break;
    default:
        break;
    }

    /* Enter the bootloader. Stock tests CMD only: any valid E0 frame does it,
     * whatever its length or payload, so cfg::kIapResetFrame is just the usual
     * instance and is deliberately not compared here. */
    if (l.rx[3] == kCmdIapReset) {
        ram::at<volatile u32>(kBootFlag) = 0xAAU;
        util_delay_ms(200U);
        wwdg_force_reset();   /* 0x08002E2C */
    }

    /* Every command is queued, FE/FF too; the scheduler drops those two. */
    const u8 next = static_cast<u8>((l.ackHead + 1) % static_cast<int>(kAckQueueSize));
    if (l.ackTail != next) {
        l.ackQueue[l.ackHead] = l.rx[3];
        l.ackHead = next;
    }
}

/* --- 0x0800B7EC UartRxParseFrames5AA5 ---
 * Handles at most one complete frame per call. The tail is committed only when
 * the state returns to 0, so an incomplete frame is parsed again from its 5A
 * on the next call. */
void rxParse()
{
    volatile UartLink& l = link();
    const u8 head = l.rxHead;
    u8 tail = l.rxTail;
    u8 state = 0U;   /* 0/1 preamble, 2 length, 3.. index into rx[] */
    u8 last = 0U;    /* index of the checksum byte                  */
    u8 sum = 0U;

    while (head != tail) {
        if (state == 0U) {
            state = (l.rxRing[tail] == cfg::kUartPreamble0) ? 1U : 0U;
        } else if (state == 1U) {
            state = (l.rxRing[tail] == cfg::kUartPreamble1) ? 2U : 0U;
        } else if (state == 2U) {
            const u8 len = l.rxRing[tail];
            if (len < kRxLenLimit) {
                const u8 avail = static_cast<u8>(
                    ((head - tail) + static_cast<int>(kRxRingSize)) %
                    static_cast<int>(kRxRingSize));
                if (avail < (len + 2)) {
                    return;
                }
                l.rx[2] = len;
                sum = len;
                last = static_cast<u8>(len + 4U);
                state = 3U;
            } else {
                state = 0U;
            }
        } else {
            l.rx[state] = l.rxRing[tail];
            if (state < last) {
                sum = static_cast<u8>(sum + l.rx[state]);
                ++state;
            } else {
                sum = static_cast<u8>(sum - 1U);
                if (l.rx[state] == sum) {
                    rxDispatch();
                }
                l.rxTail = ringNext(tail);
                return;
            }
        }

        tail = ringNext(tail);
        if (state == 0U) {
            l.rxTail = tail;
        }
    }
}

/* --- 0x0800B950 UartTxSendAckFrame --- 5A A5 01 FF <cmd> <cks> */
void sendAck(u8 cmd, u8 value)
{
    volatile UartLink& l = link();

    l.tx[0] = cfg::kUartPreamble0;
    l.tx[1] = cfg::kUartPreamble1;
    l.tx[2] = 1U;
    l.tx[3] = cmd;
    l.tx[4] = value;
    l.tx[5] = static_cast<u8>(cmd + value);   /* + LEN(1) - 1 */
    startTx(6U);
}

/* Shared by 0x0800B986 and 0x0800BDC8, which are the same code against two
 * different tables in stock. */
void buildFrame(const FrameDesc& d)
{
    volatile UartLink& l = link();
    const u8 cks = static_cast<u8>(d.len + 4U);

    bytes::copy(&l.tx[4], ram::bytes(d.data), d.len);
    l.tx[0] = cfg::kUartPreamble0;
    l.tx[1] = cfg::kUartPreamble1;
    l.tx[2] = d.len;
    l.tx[3] = d.cmd;
    l.tx[cks] = 0U;
    for (u8 i = 2U; i < cks; ++i) {
        l.tx[cks] = static_cast<u8>(l.tx[cks] + l.tx[i]);
    }
    l.tx[cks] = static_cast<u8>(l.tx[cks] - 1U);
    startTx(static_cast<u8>(d.len + cfg::kUartFrameOverhead));
}

/* --- 0x0800B986 UartTxBuildTableFrame --- */
void buildTableFrame(u8 index)
{
    buildFrame(kTxTable[index]);
}

/* --- 0x0800BDC8 UartTxBuildFrame1A --- */
void buildFrame1A(u8 index)
{
    buildFrame(kTxTable1A[index]);
}

inline void latchShadow(const FrameDesc& d)
{
    bytes::copy(ram::bytes(d.shadow), ram::bytes(d.data), d.len);
}

inline bool payloadChanged(const FrameDesc& d)
{
    return bytes::differ(ram::bytes(d.shadow), ram::bytes(d.data), d.len);
}

/* --- 0x0800BA1E UartTxFindSlotByCmd --- */
u8 findSlot(u8 cmd)
{
    for (u8 i = 0U; i < kTxTableCount; ++i) {
        if (kTxTable[i].cmd == cmd) {
            return i;
        }
    }
    return 0xFFU;
}

/* --- 0x0800BA42 UartTxSelectNextSlot ---
 * A 0x6A request is sent from here directly. Otherwise leave kTxIndex on the
 * next slot whose payload changed, or on kTxNone. */
void selectNextSlot()
{
    u8* const req = ram::bytes(kRxPayloads);
    u8& index = ram::at<u8>(kTxIndex);

    if (req[kReq6AFlag] != 0U) {
        req[kReq6AFlag] = 0U;
        if (req[kReq6AEnable] == 1U) {
            if (req[kReq6ACmd] == kCmdVehicleData) {
                /* Only noted. 0x0800BFD6 clears the flag; nothing reads it. */
                ram::bytes(kReq1A)[2] = kCmdVehicleData;
                ram::bytes(kReq1A)[3] = 1U;
            } else {
                index = findSlot(req[kReq6ACmd]);
                if (index != 0xFFU) {
                    buildTableFrame(index);
                }
                index = kTxNone;
                ram::at<u8>(kRefreshDelay) = kRefreshPasses;
                return;
            }
        }
    }

    const u8 start = index;
    do {
        const FrameDesc& d = kTxTable[index];
        if (payloadChanged(d)) {
            latchShadow(d);
            return;
        }
        index = bytes::wrapIndex(index, 1, kTxTableCount - 1, 0, false);
    } while (index != start);
    index = kTxNone;
}

/* --- 0x0800BB20 UartTxScheduler --- */
void txScheduler()
{
    volatile UartLink& l = link();
    u8& divider = ram::at<u8>(kTxDivider);
    u8& index = ram::at<u8>(kTxIndex);
    u8* const slot = ram::bytes(kSlotState);

    ++divider;
    if (l.txBusy != 0U) {
        return;
    }

    if (l.ackTail != l.ackHead) {
        const u8 cmd = l.ackQueue[l.ackTail];
        if ((cmd != kCmdReservedFE) && (cmd != kCmdAck)) {
            sendAck(kCmdAck, cmd);
            --divider;
        }
        l.ackTail = static_cast<u8>((l.ackTail + 1) % static_cast<int>(kAckQueueSize));
    }

    /* Quirk: no second busy check, so an ACK started just above can be
     * overwritten by a table frame. The --divider makes that rare. */
    if (divider < kTxEveryCalls) {
        return;
    }
    divider = 0U;

    if (index >= kTxTableCount) {
        index = 0U;
        slot[index] = kSlotIdle;
    }
    if ((slot[index] == kSlotSent) || (slot[index] == kSlotAcked)) {
        slot[index] = kSlotIdle;
        ++index;
        if (index >= kTxTableCount) {
            index = 0U;
        }
        slot[index] = kSlotIdle;
    }

    if (slot[index] == kSlotForce) {
        latchShadow(kTxTable[index]);
        buildTableFrame(index);
        slot[index] = kSlotSent;
        return;
    }

    if (slot[index] == kSlotIdle) {
        selectNextSlot();
    }
    if (index < kTxTableCount) {
        buildTableFrame(index);
        slot[index] = kSlotSent;
    } else if (ram::at<u8>(kRefreshDelay) != 0U) {
        --ram::at<u8>(kRefreshDelay);
    } else {
        u8& refresh = ram::at<u8>(kRefreshIndex);
        ram::at<u8>(kRefreshDelay) = kRefreshPasses;
        refresh = bytes::wrapIndex(refresh, 1, kTxTableCount - 1, 0, false);
        buildTableFrame(refresh);
    }
}

/* ===========================================================================
 * Frame 0x1A. T[0..11] is the payload; the rest of the block is its workspace.
 * ========================================================================= */
namespace t_off {
constexpr unsigned kUpdateBits = 0x00;
constexpr unsigned kStatus     = 0x01;   /* .0 ACC .1 reverse               */
constexpr unsigned kTurnBits   = 0x02;   /* .0 T[1C] .1 T[1D] .2 both/hazard */
constexpr unsigned kSpeed      = 0x03;
constexpr unsigned kGear       = 0x05;
constexpr unsigned kSteering   = 0x07;
constexpr unsigned kPulse      = 0x08;
constexpr unsigned kRpm        = 0x09;
constexpr unsigned kCallCount  = 0x0C;   /* u32 */
constexpr unsigned kDueFast    = 0x11;   /* every 12 calls  */
constexpr unsigned kDueMid     = 0x12;   /* every 50 calls  */
constexpr unsigned kDueSlow    = 0x13;   /* every 125 calls */
constexpr unsigned kTurnHold   = 0x14;
constexpr unsigned kSpeedSrc   = 0x15;
constexpr unsigned kRpmSrc     = 0x19;
constexpr unsigned kGearSrc    = 0x1B;
constexpr unsigned kTurnA      = 0x1C;
constexpr unsigned kTurnB      = 0x1D;
constexpr unsigned kHazard     = 0x1E;
constexpr unsigned kPulseIn    = 0x1F;
constexpr unsigned kPulsePrev  = 0x20;
constexpr unsigned kPulseTimer = 0x21;
constexpr unsigned kPulseCount = 0x22;
constexpr unsigned kRadar      = 0x24;   /* [0] = 0, [1..8] zones */
}  // namespace t_off

constexpr unsigned kStateRadar = 0x50U;

/* --- 0x0800BCD8 UartFrame1AEncodeTurnSignals --- */
void encodeTurnSignals(int holdCalls)
{
    u8* const t = ram::bytes(ram::kFrameT);
    u8 bits;

    if (((t[t_off::kTurnB] != 0U) && (t[t_off::kTurnA] != 0U)) ||
        (t[t_off::kHazard] != 0U)) {
        bits = 0x04U;
    } else if (t[t_off::kTurnB] != 0U) {
        bits = 0x02U;
    } else if (t[t_off::kTurnA] != 0U) {
        bits = 0x01U;
    } else {
        ++t[t_off::kTurnHold];
        if (holdCalls < t[t_off::kTurnHold]) {
            t[t_off::kTurnHold] = 0U;
            t[t_off::kTurnBits] &= 0xF8U;
        }
        return;
    }
    t[t_off::kUpdateBits] |= 0x02U;
    t[t_off::kTurnHold] = 0U;
    t[t_off::kTurnBits] = static_cast<u8>((t[t_off::kTurnBits] & 0xF8U) | bits);
}

/* --- 0x0800BE6C UartTxSelectChangedFrame1A --- the one-entry-table twin of
 * selectNextSlot(): index 0 = send, 1 = unchanged. */
void selectChangedFrame1A()
{
    u8& index = ram::at<u8>(kTx1AIndex);
    const u8 start = index;

    do {
        const FrameDesc& d = kTxTable1A[index];
        if (payloadChanged(d)) {
            latchShadow(d);
            return;
        }
        index = bytes::wrapIndex(index, 1, 0, 0, false);
    } while (index != start);
    index = 1U;
}

/* --- 0x0800BEFC UartSendVehicleDataOnChange --- the idle branch only spins a
 * counter; unlike the table scheduler it has no refresh frame. */
void sendVehicleDataOnChange()
{
    u8& index = ram::at<u8>(kTx1AIndex);

    if (link().txBusy != 0U) {
        return;
    }
    if (index >= 1U) {
        index = 0U;
    }
    selectChangedFrame1A();
    if (index < 1U) {
        buildFrame1A(index);
    } else if (ram::at<u16>(kRefresh1ADelay) != 0U) {
        --ram::at<u16>(kRefresh1ADelay);
    } else {
        ram::at<u16>(kRefresh1ADelay) = 100U;
        ram::at<u8>(kRefresh1AIndex) =
            bytes::wrapIndex(ram::at<u8>(kRefresh1AIndex), 1, 0, 0, false);
    }
}

/* --- 0x0800BF62 UartFrame1AByte8PulseFilter --- its input T[0x1F] has no
 * writer in this image. */
void pulseFilter(u8 firstHold, u8 secondHold)
{
    u8* const t = ram::bytes(ram::kFrameT);

    if (t[t_off::kPulseIn] != t[t_off::kPulsePrev]) {
        t[t_off::kPulsePrev] = t[t_off::kPulseIn];
        ++t[t_off::kPulseCount];
        if (t[t_off::kPulseCount] == 1U) {
            t[t_off::kPulseTimer] = firstHold;
        } else if (t[t_off::kPulseCount] == 2U) {
            t[t_off::kPulseTimer] = secondHold;
            t[t_off::kPulse] = 1U;
        } else {
            /* nothing */
        }
    } else if (t[t_off::kPulseTimer] != 0U) {
        --t[t_off::kPulseTimer];
    } else {
        t[t_off::kPulse] = 0U;
        t[t_off::kPulseCount] = 0U;
    }
}

}  // namespace

/* --- 0x0800BFD6 UartUpdateVehicleDataFrame1A --- */
void updateVehicleDataFrame1A() noexcept
{
    u8* const t = ram::bytes(ram::kFrameT);
    const u8* const s = ram::bytes(ram::kStateS);
    u32& calls = ram::at<u32>(ram::kFrameT + t_off::kCallCount);

    ++calls;
    if ((calls % 12U) == 1U) {
        t[t_off::kDueFast] = 1U;
    }
    if ((calls % 50U) == 10U) {
        t[t_off::kDueMid] = 1U;
    }
    if ((calls % 125U) == 25U) {
        t[t_off::kDueSlow] = 1U;
    }

    if (t[t_off::kDueFast] == 1U) {
        t[t_off::kDueFast] = 0U;
        t[t_off::kUpdateBits] |= 0x01U;
        t[t_off::kUpdateBits] |= 0x20U;
        t[t_off::kStatus] = static_cast<u8>((t[t_off::kStatus] & 0xFCU) |
                                            (s[0] & 0x01U) |            /* ACC     */
                                            (((s[0] >> 2) & 1U) << 1)); /* reverse */
        t[t_off::kRadar] = 0U;
        for (unsigned i = 0U; i < 8U; ++i) {   /* unrolled in stock */
            const u8 zone = s[kStateRadar + i];
            t[t_off::kRadar + 1U + i] =
                (zone < 5U) ? static_cast<u8>(4U - zone) : 0xFFU;
        }
        pulseFilter(4U, 5U);
        encodeTurnSignals(5);
        sendVehicleDataOnChange();
        /* Written after the send, so both go out one round later. */
        t[t_off::kUpdateBits] |= 0x08U;
        t[t_off::kGear] = t[t_off::kGearSrc];
    }

    ram::bytes(kReq1A)[3] = 0U;

    if (t[t_off::kDueMid] == 1U) {
        t[t_off::kDueMid] = 0U;
        if (t[t_off::kSteering] != 0U) {
            t[t_off::kUpdateBits] |= 0x10U;
        }
    }
    if (t[t_off::kDueSlow] == 1U) {
        t[t_off::kDueSlow] = 0U;
        t[t_off::kUpdateBits] |= 0x04U;
        t[t_off::kSpeed] = t[t_off::kSpeedSrc];
        t[t_off::kSpeed + 1U] = t[t_off::kSpeedSrc + 1U];
        t[t_off::kRpm] = t[t_off::kRpmSrc];
        t[t_off::kRpm + 1U] = t[t_off::kRpmSrc + 1U];
    }
}

/* --- 0x0800AC98 UartTxSendKeyFrame11 --- */
void sendKeyFrame11(std::uint32_t /*unused0*/, std::uint32_t /*unused1*/,
                    std::uint8_t code, std::uint8_t state) noexcept
{
    u8* const data = ram::bytes(kTxTable[0].data);
    u8* const shadow = ram::bytes(kTxTable[0].shadow);

    data[2] = code;
    data[3] = state;
    shadow[2] = code;
    shadow[3] = state;
    buildTableFrame(0U);
}

/* --- 0x0800B564 UartInitAndLoadVersion --- */
void init() noexcept
{
    u8* const version = ram::bytes(ram::kStateS + 0x74U);   /* 0x200016EE */

    resetState();
    usart2Init(cfg::kUartBaud);
    for (u8 i = 0U; i < cfg::kVersionLength; ++i) {
        version[i] = static_cast<u8>(cfg::kVersionString[i]);
    }
}

/* --- 0x0800BCA2 UartRxTxService --- */
void rxTxService() noexcept
{
    rxParse();
    txScheduler();
}

/* --- 0x08002872 usart2_irq_rxtx_service --- */
void onUsartInterrupt() noexcept
{
    volatile UartLink& l = link();

    if (usart_get_it_status(USART2, USART_INT_RXDNE) != 0) {
        const u8 data = usart_receive_data(USART2);
        const u8 next = ringNext(l.rxHead);
        if (l.rxTail == next) {
            ram::at<volatile u8>(kRxOverflow) = 1U;
        } else {
            l.rxRing[l.rxHead] = data;
            l.rxHead = next;
        }
    }

    if (usart_get_it_status(USART2, USART_INT_TXDE) != 0) {
        if (l.txPos < l.txLen) {
            usart_send_data(USART2, l.tx[l.txPos]);
            l.txPos = static_cast<u8>(l.txPos + 1U);
        } else {
            usart_it_config(USART2, USART_INT_TXDE, 0);
            l.txBusy = 0U;
        }
    }
}

}  // namespace hu
}  // namespace svc
