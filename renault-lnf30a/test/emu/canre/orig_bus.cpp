/* ============================================================================
 * can_bus.cpp -- see can_bus.hpp.
 *
 * Reconstructed from the Ghidra decompile of 2782-H1N4LNF30A-230427 and checked
 * against its disassembly. Where stock does something odd (an assignment where
 * an OR was meant, a ring with one entry) it is reproduced and explained.
 *
 * IRQ NUMBER: CAN_RX0_IRQn on the N32L406 really IS 54, not the STM32F1's 20.
 * ==========================================================================*/

#include "can_bus.hpp"

#include "app_config.hpp"

extern "C" {
#include "hal_can.h"
#include "hal_gpio.h"
#include "hal_nvic.h"
#include "hal_rcc.h"
}

/* CROSS-MODULE SEAM: owned by the parameter store. */
namespace svc {
namespace params {
void defaultsAndStateInit() noexcept;                       /* 0x08009C08 */
}
}  // namespace svc

namespace svc {
namespace can {
namespace {

using std::uint16_t;
using std::uint32_t;
using std::uint8_t;

/* ---- board wiring ---- */
constexpr uint32_t kPinCanRx = GPIO_PIN(8);   /* PB8, also the EXTI8 wake line */
constexpr uint32_t kPinCanTx = GPIO_PIN(9);   /* PB9                           */
constexpr uint32_t kPinXcvr  = GPIO_PIN(6);   /* PA6, 0 = normal, 1 = standby  */

constexpr uint32_t kNvicPriorityGroup = 0x300U;
constexpr uint8_t  kCanRx0Irqn        = 54U;
constexpr uint8_t  kCanRx0Preempt     = 3U;
constexpr uint8_t  kCanRx0Sub         = 0U;

/* BRP = 2000 / kbps at 8 tq per bit (derivation in hal_can.h); 500 -> 4. */
constexpr int     kBrpNumerator = 2000;
constexpr uint8_t kBitTimingSjw = 0U;
constexpr uint8_t kBitTimingBs1 = 3U;
constexpr uint8_t kBitTimingBs2 = 2U;

constexpr uint8_t  kDrainMaxPerPass = 10U;
constexpr uint16_t kTxBusyLimit     = 100U;

/* S[0x3A].2: a frame reached a mailbox recently. */
constexpr unsigned kStateLinkByte = 0x3AU;
constexpr uint8_t  kLinkTxOk      = 0x04U;

[[nodiscard]] volatile uint32_t& word(std::uintptr_t a) noexcept
{
    return ram::at<volatile uint32_t>(a);
}

[[nodiscard]] volatile uint16_t& half(std::uintptr_t a) noexcept
{
    return ram::at<volatile uint16_t>(a);
}

[[nodiscard]] volatile uint8_t& byteAt(std::uintptr_t a) noexcept
{
    return ram::at<volatile uint8_t>(a);
}

/* ring + index * 16, with the index word re-read each time as in stock. */
[[nodiscard]] volatile uint8_t* slot(std::uintptr_t ring, std::uintptr_t index) noexcept
{
    return ram::bytes(ring) + static_cast<std::size_t>(word(index)) * ram::kRingSlotBytes;
}

void storeHalf(volatile uint8_t* p, uint32_t value) noexcept
{
    *reinterpret_cast<volatile uint16_t*>(p) = static_cast<uint16_t>(value);
}

[[nodiscard]] uint32_t loadId(const volatile uint8_t* e) noexcept
{
    const uint32_t hi = *reinterpret_cast<const volatile uint16_t*>(e + kEntryIdHi);
    const uint32_t lo = *reinterpret_cast<const volatile uint16_t*>(e + kEntryIdLo);
    return (hi << 16) | lo;
}

}  // namespace

/* ===========================================================================
 * Bring-up
 * ======================================================================== */

/* --- 0x08002A96 --- NVIC, clocks + pins, reset pulse, bit timing, one
 * accept-all filter into FIFO0, then the FIFO0 message-pending interrupt. */
void initController(int baudKbps, uint8_t mode) noexcept
{
    can_init_t        cfgInit;
    can_filter_init_t filt;

    nvic_set_priority_grouping(kNvicPriorityGroup);
    nvic_init(kCanRx0Irqn, kCanRx0Preempt, kCanRx0Sub, 1);

    rcc_apb2_periph_clock(RCC_APB2_AFIO | RCC_APB2_IOPB, 1);
    gpio_init_pin(GPIOB, kPinCanRx, GPIO_MODE_AF_PP);
    gpio_init_pin(GPIOB, kPinCanTx, GPIO_MODE_AF_PP);

    rcc_apb1_periph_clock(RCC_APB1_CAN, 1);
    can_deinit(CAN);

    can_struct_init_defaults(&cfgInit);
    cfgInit.ttcm = 0U;
    cfgInit.abom = 0U;
    cfgInit.awum = 0U;
    cfgInit.nart = 0U;
    cfgInit.rflm = 0U;
    cfgInit.txfp = 1U;
    cfgInit.mode = mode;
    cfgInit.sjw  = kBitTimingSjw;
    cfgInit.bs1  = kBitTimingBs1;
    cfgInit.bs2  = kBitTimingBs2;
    cfgInit.prescaler = static_cast<uint16_t>(kBrpNumerator / baudKbps);
    (void)can_init_regs(CAN, &cfgInit);   /* stock ignores the result */

    filt.number          = 0U;
    filt.mode            = 0U;
    filt.scale           = 1U;
    filt.id_high         = 0U;
    filt.id_low          = 0U;
    filt.mask_id_high    = 0U;
    filt.mask_id_low     = 0U;
    filt.fifo_assignment = 0U;
    filt.activation      = 1U;
    can_filter_init(&filt);

    can_it_config(CAN, CAN_IT_FMP0, 1);
}

/* --- 0x08002B7C --- */
void initNormal(int baudKbps) noexcept
{
    initController(baudKbps, CAN_MODE_NORMAL);
}

/* --- 0x08002B8A --- never called. */
void initSilent(int baudKbps) noexcept
{
    initController(baudKbps, CAN_MODE_SILENT);
}

/* --- 0x08007458 --- PA6 low. */
void transceiverNormal() noexcept
{
    gpio_write_pin(GPIOA, kPinXcvr, 0);
}

/* --- 0x08007466 --- PA6 high. */
void transceiverStandby() noexcept
{
    gpio_write_pin(GPIOA, kPinXcvr, 1);
}

/* --- 0x08007474 --- stock configures PA6 three times in a row; kept. */
void init() noexcept
{
    initNormal(cfg::kCanBaudKbps);
    gpio_init_pin(GPIOA, kPinXcvr, GPIO_MODE_OUTPUT_PP);
    gpio_init_pin(GPIOA, kPinXcvr, GPIO_MODE_OUTPUT_PP);
    gpio_init_pin(GPIOA, kPinXcvr, GPIO_MODE_OUTPUT_PP);
    transceiverNormal();
    byteAt(ram::kBusState)   = cfg::kBusWaiting;
    byteAt(ram::kSleepTimer) = static_cast<uint8_t>(cfg::kSleepBootTenths);
    svc::params::defaultsAndStateInit();
}

/* --- 0x08002D20 --- */
bool enterSleep() noexcept
{
    return can_sleep(CAN) == 1;
}

/* ===========================================================================
 * State
 * ======================================================================== */

/* --- 0x080074B2 --- */
uint8_t busActiveFlag() noexcept
{
    return static_cast<uint8_t>(byteAt(ram::kStateS) & 1U);
}

/* --- 0x08007752 --- */
void timersTick() noexcept
{
    volatile uint8_t& timer = byteAt(ram::kSleepTimer);
    if (timer != 0U) {
        timer = static_cast<uint8_t>(timer - 1U);
    }
}

/* ===========================================================================
 * TX
 * ======================================================================== */

/* --- 0x08002B9E --- true = no mailbox free. Bytes past DLC are left
 * uninitialised on the stack, as in stock; they never reach the wire. */
bool transmitEntry(const volatile uint8_t* entry) noexcept
{
    can_tx_msg_t msg;

    msg.dlc = entry[kEntryDlc];
    msg.rtr = 0U;
    if (entry[kEntryIde] == 0U) {
        msg.std_id = loadId(entry);
        msg.ide    = CAN_ID_STANDARD;
    } else {
        msg.ide    = CAN_ID_EXTENDED;
        msg.ext_id = loadId(entry);
    }
    for (uint8_t i = 0U; (i < msg.dlc) && (i < 8U); ++i) {
        msg.data[i] = entry[kEntryData + i];
    }
    return can_transmit(CAN, &msg) == CAN_TX_NO_MAILBOX;
}

/* --- 0x080074BC --- Renault adds S[0x3A].2 to the Jeep pump: set on every
 * frame handed to a mailbox, cleared once the pump has been blocked 100 times.
 * The error flag is ASSIGNED, not ORed, so it wipes the ring-full bits (stock).
 * A blocked frame stays queued and is retried on the next pass. */
void txDrain() noexcept
{
    volatile uint8_t& link = ram::bytes(ram::kStateS)[kStateLinkByte];

    for (uint8_t n = 0U; n < kDrainMaxPerPass; ++n) {
        if (word(kTxTail) == word(kTxHead)) {
            return;
        }
        if (transmitEntry(slot(ram::kCanTxRing, kTxTail))) {
            byteAt(kErrFlags) = kErrTxNoMailbox;
            if (half(kTxBusyCtr) < kTxBusyLimit) {
                half(kTxBusyCtr) = static_cast<uint16_t>(half(kTxBusyCtr) + 1U);
            } else {
                link = static_cast<uint8_t>(link & static_cast<uint8_t>(~kLinkTxOk));
                half(kTxBusyCtr) = 0U;
            }
            return;
        }
        link = static_cast<uint8_t>(link | kLinkTxOk);
        word(kTxTail) = (word(kTxTail) + 1U) % ram::kRingSlots;
    }
}

/* --- 0x08007628 --- one slot always stays free, so head == tail means empty.
 * Bytes past DLC keep the slot's previous contents. */
void txEnqueue(uint32_t canId, uint8_t ide, uint8_t dlc,
               const volatile uint8_t* data) noexcept
{
    const uint32_t next = (word(kTxHead) + 1U) % ram::kRingSlots;

    if (next == word(kTxTail)) {
        byteAt(kErrFlags) = static_cast<uint8_t>(byteAt(kErrFlags) | kErrTxRingFull);
        return;
    }

    storeHalf(slot(ram::kCanTxRing, kTxHead) + kEntryIdHi, canId >> 16);
    storeHalf(slot(ram::kCanTxRing, kTxHead) + kEntryIdLo, canId);
    slot(ram::kCanTxRing, kTxHead)[kEntryDlc] = dlc;
    slot(ram::kCanTxRing, kTxHead)[kEntryIde] = ide;
    for (uint8_t i = 0U; (i < slot(ram::kCanTxRing, kTxHead)[kEntryDlc]) && (i < 8U); ++i) {
        slot(ram::kCanTxRing, kTxHead)[kEntryData + i] = *data;
        ++data;
    }
    word(kTxHead) = next;
}

/* ---- the TX2 ring: dead code --------------------------------------------
 * The BSP's second-channel ring, sized for ONE entry on this single-CAN part.
 * "(index + 1) % 1" folds to 0, so the full test below is `0 == tail`: with the
 * tail always 0 the enqueue can never succeed. Nothing calls either function,
 * and the transmit hook is a stub that ignores its argument and returns 0
 * ("sent"). They are kept only because the image contains them. */

/* --- 0x08002C0A --- */
[[gnu::noipa]] static bool transmitEntry2(const volatile uint8_t* entry) noexcept
{
    (void)entry;
    return false;
}

/* --- 0x08007546 --- */
void tx2Drain() noexcept
{
    for (uint8_t n = 0U; n < kDrainMaxPerPass; ++n) {
        if (word(kTx2Tail) == word(kTx2Head)) {
            return;
        }
        if (transmitEntry2(slot(kTx2Ring, kTx2Tail))) {
            byteAt(kErrFlags) = kErrTxNoMailbox;
            if (half(kTx2BusyCtr) < kTxBusyLimit) {
                half(kTx2BusyCtr) = static_cast<uint16_t>(half(kTx2BusyCtr) + 1U);
            } else {
                half(kTx2BusyCtr) = 0U;
            }
            return;
        }
        word(kTx2Tail) = 0U;
    }
}

/* --- 0x080076C4 --- */
void tx2Enqueue(uint32_t canId, uint8_t ide, uint8_t dlc,
                const volatile uint8_t* data) noexcept
{
    const uint32_t next = 0U;

    if (next == word(kTx2Tail)) {
        byteAt(kErrFlags) = static_cast<uint8_t>(byteAt(kErrFlags) | kErrTxRingFull);
        return;
    }

    storeHalf(slot(kTx2Ring, kTx2Head) + kEntryIdHi, canId >> 16);
    storeHalf(slot(kTx2Ring, kTx2Head) + kEntryIdLo, canId);
    slot(kTx2Ring, kTx2Head)[kEntryDlc] = dlc;
    slot(kTx2Ring, kTx2Head)[kEntryIde] = ide;
    for (uint8_t i = 0U; (i < slot(kTx2Ring, kTx2Head)[kEntryDlc]) && (i < 8U); ++i) {
        slot(kTx2Ring, kTx2Head)[kEntryData + i] = *data;
        ++data;
    }
    word(kTx2Head) = next;
}

/* ===========================================================================
 * RX
 * ======================================================================== */

/* --- 0x08002C10 --- Needs two free slots. When there are not, the message is
 * still popped, because releasing the FIFO is what clears the interrupt. The
 * entry's IDE byte is never written on this side (stock). */
void onRxInterrupt() noexcept
{
    can_rx_msg_t msg;
    uint32_t     freeSlots;

    if (word(kRxHead) < word(kRxTail)) {
        freeSlots = word(kRxTail) - word(kRxHead);
    } else {
        freeSlots = (word(kRxTail) + ram::kRingSlots) - word(kRxHead);
    }

    if (freeSlots < 2U) {
        can_receive_fifo(CAN, 0, &msg);
        byteAt(kErrFlags) = static_cast<uint8_t>(byteAt(kErrFlags) | kErrRxRingFull);
        return;
    }

    can_receive_fifo(CAN, 0, &msg);
    const uint32_t id = (msg.ide == CAN_ID_STANDARD) ? msg.std_id : msg.ext_id;
    storeHalf(slot(ram::kCanRxRing, kRxHead) + kEntryIdLo, id);
    storeHalf(slot(ram::kCanRxRing, kRxHead) + kEntryIdHi, id >> 16);
    slot(ram::kCanRxRing, kRxHead)[kEntryDlc] = msg.dlc;
    for (uint8_t i = 0U; (i < msg.dlc) && (i < 8U); ++i) {
        slot(ram::kCanRxRing, kRxHead)[kEntryData + i] = msg.data[i];
    }
    word(kRxHead) = (word(kRxHead) + 1U) % ram::kRingSlots;
}

}  // namespace can
}  // namespace svc
