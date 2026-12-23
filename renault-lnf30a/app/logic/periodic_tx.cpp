/* ============================================================================
 * periodic_tx.cpp -- see periodic_tx.hpp.
 * ==========================================================================*/

#include "periodic_tx.hpp"

#include <cstdint>

#include "bytes.hpp"
#include "can_bus.hpp"
#include "ram_map.hpp"
#include "settings.hpp"

namespace logic {
namespace {

using ram::u8;
using ram::u32;

using Frame = u8[8];

/* ===========================================================================
 * Frame sequences, byte-for-byte from flash.
 * ========================================================================= */

/* --- 0x0800E6EC --- state 0xC1xx (setting 0x31) */
const Frame k5FBFirst[5] = {
    { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 },
    { 0x00, 0x00, 0x06, 0x00, 0x00, 0x00, 0x00, 0x00 },
    { 0x00, 0x03, 0x06, 0x03, 0x1F, 0x03, 0x00, 0x00 },
    { 0x00, 0x03, 0x00, 0x03, 0x1F, 0x03, 0x00, 0x00 },
    { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 },
};
/* --- 0x0800E714 --- state 0xC2xx (setting 0x32) */
const Frame k5FBSecond[5] = {
    { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 },
    { 0x00, 0x00, 0x00, 0x60, 0x00, 0x00, 0x00, 0x00 },
    { 0x03, 0xCC, 0x00, 0x60, 0x00, 0x00, 0x00, 0x0F },
    { 0x03, 0xCC, 0x00, 0x00, 0x00, 0x00, 0x00, 0x0F },
    { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 },
};
/* --- 0x0800E73C --- state 0xC3xx (setting 0x33) */
const Frame k5FBThird[5] = {
    { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 },
    { 0x00, 0x00, 0x00, 0x00, 0x00, 0xE0, 0x00, 0x00 },
    { 0x00, 0x00, 0x01, 0x80, 0x00, 0xE0, 0x00, 0x00 },
    { 0x00, 0x00, 0x01, 0x80, 0x00, 0x00, 0x00, 0x00 },
    { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 },
};

/* --- 0x0800E7C0 --- profile 4 */
const Frame k5BDProfile4[8] = {
    { 0x41, 0x10, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 },
    { 0x55, 0x10, 0x00, 0xF0, 0x00, 0x00, 0x00, 0x00 },
    { 0x55, 0x10, 0x61, 0x00, 0x00, 0x00, 0x00, 0x00 },
    { 0x55, 0x10, 0x60, 0x00, 0x00, 0x00, 0x00, 0x00 },
    { 0x55, 0x10, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 },
    { 0x45, 0x10, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 },
    { 0x41, 0x10, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 },
    { 0x01, 0x10, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 },
};
/* --- 0x0800E800 --- profile 0 */
const Frame k5BDProfile0[7] = {
    { 0x55, 0x10, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 },
    { 0x55, 0x10, 0x24, 0x00, 0x00, 0x00, 0x00, 0x00 },
    { 0x55, 0x10, 0x20, 0x00, 0x00, 0x00, 0x00, 0x00 },
    { 0x55, 0x10, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 },
    { 0x45, 0x10, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 },
    { 0x41, 0x10, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 },
    { 0x01, 0x10, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 },
};
/* --- 0x0800E838 --- profile 3 */
const Frame k5BDProfile3[7] = {
    { 0x10, 0xF0, 0x00, 0xF0, 0x00, 0x00, 0x00, 0x00 },
    { 0x55, 0x10, 0x03, 0x00, 0x00, 0x00, 0x00, 0x00 },
    { 0x55, 0x10, 0x40, 0x00, 0x00, 0x00, 0x00, 0x00 },
    { 0x55, 0x10, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 },
    { 0x45, 0x10, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 },
    { 0x41, 0x10, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 },
    { 0x01, 0x10, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 },
};

/* --- 0x0800E870 / E880 / E890 --- profiles 4 / 0 / 3. The second frame of
 * each pair becomes the live shadow. */
const Frame k5C0Profile4[2] = {
    { 0x40, 0x24, 0xE8, 0xFC, 0x00, 0x14, 0xE0, 0x00 },
    { 0x00, 0x00, 0xE0, 0xFC, 0x00, 0x14, 0xE0, 0x00 },
};
const Frame k5C0Profile0[2] = {
    { 0x00, 0x00, 0xE0, 0xFC, 0x00, 0x10, 0xE0, 0x00 },
    { 0x40, 0x24, 0xE8, 0xFC, 0x00, 0x10, 0xE0, 0x00 },
};
const Frame k5C0Profile3[2] = {
    { 0x40, 0x24, 0xE8, 0xFC, 0x00, 0x04, 0xE0, 0x00 },
    { 0x20, 0x18, 0xF0, 0xFC, 0x00, 0x04, 0xE0, 0x00 },
};

/* ===========================================================================
 * Helpers
 * ========================================================================= */
constexpr u32 kPeriodLimit = 0x33U;   /* below: free-running period counter */
constexpr u32 kPeriodFast  = 10U;
constexpr u32 kPeriodSlow  = 0x1EU;

constexpr std::uintptr_t kParam5C0 = ram::kParamLive + 0x10U;  /* 0x200012B8 */
constexpr std::uintptr_t kParam5E1 = ram::kParamLive + 0x30U;  /* 0x200012D8 */

inline u8* s() { return ram::bytes(ram::kStateS); }

inline void send(u32 id, u8 dlc, const u8* data)
{
    svc::can::txEnqueue(id, 0U, dlc, data);
}

inline void load(u8* dst, u8 b0, u8 b1, u8 b2, u8 b3, u8 b4, u8 b5, u8 b6, u8 b7)
{
    dst[0] = b0;
    dst[1] = b1;
    dst[2] = b2;
    dst[3] = b3;
    dst[4] = b4;
    dst[5] = b5;
    dst[6] = b6;
    dst[7] = b7;
}

/* Transmit at 0, then count to `period` and start over. */
void stepPeriod(u32& state, u32 period, u32 id, u8 dlc, const u8* shadow)
{
    if (state == 0U) {
        send(id, dlc, shadow);
        ++state;
    } else if (state == period) {
        state = 0U;
    } else {
        ++state;
    }
}

/* Reset values of the 0x5BD shadow; its state word goes back to 0. */
void restore5BD()
{
    load(ram::bytes(ram::kShadow5BD), 0x00U, 0xF0U, 0x00U, 0xF0U, 0U, 0U, 0U, 0U);
    ram::at<u32>(ram::kSendState5BD) = 0U;
}

/* 0x433 and 0x318: a bit held for 20 calls. */
void stepPulse(u8& counter, u32 id, u8* shadow)
{
    if (counter == 0U) {
        return;
    }
    if (counter == 1U) {
        shadow[2] = 0U;
        send(id, 8U, shadow);
    } else if ((counter == 10U) || (counter == kPulseStart)) {
        send(id, 8U, shadow);
    } else {
        /* just count */
    }
    --counter;
}

void step5BDTable(const Frame* table, u32 count)
{
    u32& state = ram::at<u32>(ram::kSendState5BD);

    if (state < (kSeqProfile + count)) {
        send(0x5BDU, 8U, table[state - kSeqProfile]);
        ++state;
    } else {
        restore5BD();
    }
}

/* --- 0x0800E340 SendCan0x5BDProfileSequence --- */
void step5BDProfile()
{
    switch (s()[ram::s_off::kProfileSel] >> 5) {
    case 0U: step5BDTable(k5BDProfile0, 7U); break;
    case 3U: step5BDTable(k5BDProfile3, 7U); break;
    case 4U: step5BDTable(k5BDProfile4, 8U); break;
    default: restore5BD(); break;
    }
}

void step5C0Table(const Frame* table)
{
    u32& state = ram::at<u32>(ram::kSendState5C0);

    if (state < (kSeqProfile + 2U)) {
        send(0x5C0U, 8U, table[state - kSeqProfile]);
        ++state;
    } else {
        svc::bytes::copy(ram::bytes(ram::kShadow5C0), table[1], 8U);
        state = kSaveShadow;
    }
}

/* --- 0x0800E47C SendCan0x5C0ProfileSequence --- */
void step5C0Profile()
{
    switch (s()[ram::s_off::kProfileSel] >> 5) {
    case 0U: step5C0Table(k5C0Profile0); break;
    case 3U: step5C0Table(k5C0Profile3); break;
    case 4U: step5C0Table(k5C0Profile4); break;
    default: ram::at<u32>(ram::kSendState5C0) = 0U; break;
    }
}

void step5FBTable(u32& state, u32 base, const Frame* table)
{
    if ((state & 0xFF00U) != base) {
        return;
    }
    if (state < (base + 5U)) {
        send(0x5FBU, 8U, table[state - base]);
        ++state;
    } else {
        state = 0U;
    }
}

/* ===========================================================================
 * The platform-5 slots
 * ========================================================================= */
void slot3C7()
{
    u32& state = ram::at<u32>(ram::kSendState3C7);
    u8* const shadow = ram::bytes(ram::kShadow3C7);

    if ((s()[0x38] & 0x01U) == 0U) {
        state = 0U;
        return;
    }
    if (state != 0U) {
        if (state == (kSeq3C7Pulse + 4U)) {
            shadow[5] = static_cast<u8>((shadow[5] & 0x3FU) | 0x40U);
            state = 0U;
        } else {
            ++state;
        }
    }
    send(0x3C7U, 8U, shadow);
}

void slot526()
{
    u32& state = ram::at<u32>(tx_ram::kSendState526);
    u8* const shadow = ram::bytes(tx_ram::kShadow526);

    if ((s()[0x38] & 0x02U) == 0U) {
        state = 0U;
    } else if (state < kPeriodLimit) {
        stepPeriod(state, kPeriodFast, 0x526U, 7U, shadow);
    } else if (state == kSend526) {
        send(0x526U, 7U, shadow);
        shadow[1] = 0U;
        state = 0U;
    } else {
        /* nothing */
    }
}

void slot5BD()
{
    u32& state = ram::at<u32>(ram::kSendState5BD);
    u8* const shadow = ram::bytes(ram::kShadow5BD);

    if ((s()[0x38] & 0x04U) == 0U) {
        state = 0U;
    } else if (state < kPeriodLimit) {
        stepPeriod(state, kPeriodSlow, 0x5BDU, 8U, shadow);
    } else {
        if (state == kSendOnce) {
            send(0x5BDU, 8U, shadow);
            restore5BD();
        }
        if ((state & 0xF000U) == kSeqProfile) {
            step5BDProfile();
        }
    }
}

void slot5C0()
{
    u32& state = ram::at<u32>(ram::kSendState5C0);
    u8* const shadow = ram::bytes(ram::kShadow5C0);

    if ((s()[0x38] & 0x08U) == 0U) {
        state = 0U;
    } else if (state < kPeriodLimit) {
        if (state == kSaveShadow) {
            svc::bytes::copy(ram::bytes(kParam5C0), shadow, 8U);
            state = 0U;
        } else {
            stepPeriod(state, kPeriodFast, 0x5C0U, 8U, shadow);
        }
    } else {
        if (state == kSeq5C0Pair) {
            send(0x5C0U, 8U, shadow);
            ++state;
        } else if (state == (kSeq5C0Pair + 1U)) {
            switch (s()[ram::s_off::kProfileSel] & 7U) {
            case 0U: shadow[0] = 0x40U; shadow[1] = 0x20U; break;
            case 1U: shadow[0] = 0x20U; shadow[1] = 0x10U; break;
            case 2U: shadow[0] = 0x00U; shadow[1] = 0x20U; break;
            default: break;
            }
            send(0x5C0U, 8U, shadow);
            state = kSaveShadow;
        } else {
            /* nothing */
        }
        if ((state & 0xF000U) == kSeqProfile) {
            step5C0Profile();
        }
    }
}

void slot5CA()
{
    u32& state = ram::at<u32>(tx_ram::kSendState5CA);
    u8* const shadow = ram::bytes(tx_ram::kShadow5CA);

    if ((s()[0x38] & 0x10U) == 0U) {
        state = 0U;
    } else if (state < kPeriodLimit) {
        stepPeriod(state, kPeriodSlow, 0x5CAU, 8U, shadow);
    } else if (state == kSendOnce) {
        send(0x5CAU, 8U, shadow);
        load(shadow, 0U, 0U, 0U, 0U, 0U, 0x03U, 0U, 0U);
        state = 0U;
    } else {
        /* nothing */
    }
}

void slot5E1()
{
    u32& state = ram::at<u32>(tx_ram::kSendState5E1);
    u8* const shadow = ram::bytes(tx_ram::kShadow5E1);

    if ((s()[0x38] & 0x20U) == 0U) {
        state = 0U;
    } else if (state < kPeriodLimit) {
        if (state == kSaveShadow) {
            svc::bytes::copy(ram::bytes(kParam5E1), shadow, 8U);
            state = 0U;
        } else {
            stepPeriod(state, kPeriodFast, 0x5E1U, 7U, shadow);
        }
    } else if (state == kSend5E1Once) {
        send(0x5E1U, 7U, shadow);
        shadow[3] = 0U;
        state = 0U;
    } else if (state == kSend5E1Hold) {
        send(0x5E1U, 7U, shadow);
        state = kSaveShadow;
    } else {
        /* nothing */
    }
}

void slot5FB()
{
    u32& state = ram::at<u32>(ram::kSendState5FB);
    u8* const shadow = ram::bytes(ram::kShadow5FB);

    if ((s()[0x38] & 0x40U) == 0U) {
        state = 0U;
    } else if (state < kPeriodLimit) {
        stepPeriod(state, kPeriodSlow, 0x5FBU, 8U, shadow);
    } else {
        if (state == kSendOnce) {
            send(0x5FBU, 8U, shadow);
            load(shadow, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U);
            state = 0U;
        }
        step5FBTable(state, kSeq5FBFirst, k5FBFirst);
        step5FBTable(state, kSeq5FBSecond, k5FBSecond);
        step5FBTable(state, kSeq5FBThird, k5FBThird);
    }
}

/* --- 0x0800D11C SchedulePeriodicCanTxPlatform5 --- one slot per call */
void schedulePlatform5()
{
    switch (ram::at<u32>(tx_ram::kTxSlot)) {
    case 2U: slot3C7(); break;
    case 3U: slot526(); break;
    case 4U: slot5BD(); break;
    case 5U: slot5C0(); break;
    case 6U: slot5CA(); break;
    case 7U: slot5E1(); break;
    case 8U: slot5FB(); break;
    default: break;
    }
}

/* --- 0x0800C782 SchedulePeriodicCanTxPlatform6 --- */
void schedulePlatform6()
{
    u32& timer = ram::at<u32>(tx_ram::kTimer408);

    if (timer > 0x3EU) {
        send(0x408U, 8U, ram::bytes(tx_ram::kShadow408));
        timer = 0U;
    } else {
        ++timer;
    }
    stepPulse(ram::at<u8>(tx_ram::kPulse318), 0x318U,
              ram::bytes(tx_ram::kShadow318));
}

/* The radio stand-in of 0x0800C35E: one frame every 20 calls, 81-call cycle. */
void stepRadioEmulation()
{
    u32& step = ram::at<u32>(tx_ram::kRadioStep);

    switch (step) {
    case 0U: {
        u8* const f = ram::bytes(tx_ram::kShadow558);
        load(f, 0xC1U, 0xF9U, 0x46U, 0x00U, 0xCFU, 0x07U, 0xA3U, 0xA3U);
        svc::bytes::bitAssign(f[0], 0x04U, (s()[0] & 0x02U) != 0U); /* illum */
        send(0x558U, 8U, f);
        ++step;
        break;
    }
    case 0x14U: {
        u8* const f = ram::bytes(tx_ram::kShadow568);
        load(f, 0x00U, 0x00U, 0x09U, 0x08U, 0x85U, 0x12U, 0xA3U, 0xA3U);
        send(0x568U, 8U, f);
        ++step;
        break;
    }
    case 0x28U: {
        u8* const f = ram::bytes(tx_ram::kShadow578);
        load(f, 0x0AU, 0x9BU, 0x6EU, 0x00U, 0x05U, 0xA3U, 0xA3U, 0xA3U);
        send(0x578U, 8U, f);
        ++step;
        break;
    }
    case 0x3CU: {
        u8* const f = ram::bytes(tx_ram::kShadow58F);
        load(f, 0x80U, 0x01U, 0xA3U, 0xA3U, 0xA3U, 0xA3U, 0xA3U, 0xA3U);
        send(0x58FU, 8U, f);
        ++step;
        break;
    }
    case 0x50U:
        step = 0U;
        break;
    default:
        ++step;
        break;
    }
}

void step665()
{
    u32& state = ram::at<u32>(tx_ram::kSendState665);
    u8* const shadow = ram::bytes(tx_ram::kShadow665);

    if (state == 0U) {
        return;
    }
    if (state == kSend665) {
        send(0x665U, 8U, shadow);
        load(shadow, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U);
        ++state;
    } else if (state == (kSend665 + 1U)) {   /* the all-zero release frame */
        send(0x665U, 8U, shadow);
        state = 0U;
    } else {
        ++state;
    }
}

/* --- 0x0800C35E SchedulePeriodicCanTxPlatform3 --- */
void schedulePlatform3()
{
    const u32 slot = ram::at<u32>(tx_ram::kTxSlot);

    stepPulse(ram::at<u8>(tx_ram::kPulse433), 0x433U,
              ram::bytes(tx_ram::kShadow433));

    if (slot == 0U) {
        step665();
    } else if ((slot == 1U) && ((s()[0x38] & 0x04U) != 0U) &&
               ((s()[0x0E] & 0x02U) != 0U)) {
        u32& state = ram::at<u32>(ram::kSendState5BD);
        u8* const shadow = ram::bytes(ram::kShadow5BD);

        if (state < kPeriodLimit) {
            if (state == 0U) {   /* unlike platform 5, disarms the slot */
                send(0x5BDU, 8U, shadow);
                ++state;
                s()[0x38] &= 0xFBU;
            } else if (state == kPeriodSlow) {
                state = 0U;
            } else {
                ++state;
            }
        } else if (state == kSendOnce) {
            send(0x5BDU, 8U, shadow);
            restore5BD();
        } else {
            /* nothing */
        }
    } else {
        /* nothing */
    }

    /* 0x60D and 0x5B8 both seen */
    if (((s()[0x10] & 0x01U) != 0U) && ((s()[0x10] & 0x20U) != 0U)) {
        stepRadioEmulation();
    }
}

}  // namespace

namespace can {

/* --- 0x08008C76 RunCanTxPlatform3 --- */
void runTxPlatform3() noexcept
{
    settings::handlePlatform3();
    schedulePlatform3();
}

/* --- 0x0800E334 RunCanTxPlatform5 --- */
void runTxPlatform5() noexcept
{
    settings::handlePlatform5();
    schedulePlatform5();
}

/* --- 0x08009974 RunCanTxPlatform6 --- */
void runTxPlatform6() noexcept
{
    settings::handlePlatform6();
    schedulePlatform6();
}

}  // namespace can
}  // namespace logic
