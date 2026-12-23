/* ============================================================================
 * settings.cpp -- see settings.hpp.
 *
 * "Send" means: store kSendOnce in the frame's send-state word. The periodic
 * scheduler (periodic_tx.cpp) then emits the shadow once and restores its
 * default. Other state values start multi-frame sequences.
 * ==========================================================================*/

#include "settings.hpp"

#include <cstdint>

#include "bytes.hpp"
#include "can_bus.hpp"
#include "param_store.hpp"
#include "periodic_tx.hpp"
#include "ram_map.hpp"

namespace logic {
namespace settings {
namespace {

using ram::u8;
using ram::u32;

/* ---- Received payloads: the RX table (head_unit.cpp) writes them here ----- */
constexpr std::uintptr_t kRx = 0x200018EAU;
constexpr unsigned k1BP1   = 0x04U;
constexpr unsigned k1BP2   = 0x05U;
constexpr unsigned k1BFlag = 0x07U;
constexpr unsigned kF2P0   = 0x08U;
constexpr unsigned kF2P1   = 0x09U;
constexpr unsigned kF2Flag = 0x0AU;
constexpr unsigned k6FId   = 0x0FU;
constexpr unsigned k6FVal  = 0x10U;
constexpr unsigned k6FFlag = 0x13U;
constexpr unsigned k9AP1   = 0x15U;
constexpr unsigned k9AFlag = 0x16U;

/* A 0x6F waits while any frame of the set is in a one-shot or a sequence. */
constexpr u32 kIdleLimit = 0x32U;

constexpr unsigned kLanguageCount = 42U;

/* --- 0x0800E764 --- language: 0x9A p1 -> 0x5BD byte 5. Only the low byte of
 * each halfword is read. */
const std::uint16_t kLanguageMap[kLanguageCount] = {
    12U, 12U,  5U, 20U, 26U, 18U, 43U, 42U, 10U, 34U, 27U, 31U, 17U,  9U,
    21U,  2U, 45U, 12U, 37U, 12U, 36U, 12U, 46U, 33U, 12U,  8U, 24U, 12U,
    38U, 35U, 47U,  7U,  3U, 16U, 12U, 22U, 23U, 32U, 29U, 30U, 40U, 41U,
};

/* --- 0x0800E7B8 --- ids 0x01 and 0x81: value -> 0x5BD byte 2 */
const u8 kColourMap[8] = { 3U, 4U, 2U, 5U, 1U, 6U, 7U, 8U };

inline u8* rx() { return ram::bytes(kRx); }
inline u8* s() { return ram::bytes(ram::kStateS); }
inline u8* f5BD() { return ram::bytes(ram::kShadow5BD); }
inline u8* f5C0() { return ram::bytes(ram::kShadow5C0); }
inline u8* f5CA() { return ram::bytes(tx_ram::kShadow5CA); }
inline u8* f5E1() { return ram::bytes(tx_ram::kShadow5E1); }
inline u8* f5FB() { return ram::bytes(ram::kShadow5FB); }

inline void setState(std::uintptr_t word, u32 value) { ram::at<u32>(word) = value; }
inline void send(std::uintptr_t word) { setState(word, kSendOnce); }

/* Replace the bits under `mask` with `value`. */
inline void field(u8& target, u8 mask, u8 value)
{
    target = static_cast<u8>((target & static_cast<u8>(~mask)) | value);
}

/* Id 0x1A, box-local on every platform: S[0x134].7 and its saved copy. */
void setFlag1A(u8 value)
{
    const u8 on = (value != 0U) ? 1U : 0U;

    field(s()[ram::s_off::kFlag134], 0x80U, static_cast<u8>(on << 7));
    ram::bytes(ram::kParamLive)[7] = on;
}

/* Id 0x1F, every platform: drop the valid marker and reload the defaults. */
void factoryReset()
{
    ram::bytes(ram::kParamLive)[6] = 0U;
    param_defaults_and_state_init();   /* 0x08009C08, param_store.cpp */
}

/* Command 0x9A; returns true when 0x5BD was armed. */
bool handleLanguage()
{
    u8* const r = rx();

    if (r[k9AFlag] == 0U) {
        return false;
    }
    r[k9AFlag] = 0U;
    if ((r[k9AP1] == 0U) || (r[k9AP1] >= kLanguageCount)) {
        return false;
    }
    f5BD()[5] = static_cast<u8>(kLanguageMap[r[k9AP1]]);
    send(ram::kSendState5BD);
    return true;
}

bool anyFrameBusy()
{
    return (ram::at<u32>(ram::kSendState3C7) >= kIdleLimit) ||
           (ram::at<u32>(tx_ram::kSendState526) >= kIdleLimit) ||
           (ram::at<u32>(ram::kSendState5BD) >= kIdleLimit) ||
           (ram::at<u32>(ram::kSendState5C0) >= kIdleLimit) ||
           (ram::at<u32>(tx_ram::kSendState5CA) >= kIdleLimit) ||
           (ram::at<u32>(tx_ram::kSendState5E1) >= kIdleLimit) ||
           (ram::at<u32>(ram::kSendState5FB) >= kIdleLimit);
}

/* The 0x6F id dispatch of 0x0800C82C: tbb @0x0800C8AC (ids 00..1A), tbb
 * @0x0800C8DA (1C..27), tbh @0x0800C8F8 (29..2E), the rest by compares. */
void applyPlatform5(u8 id, u8 v)
{
    const bool on = (v != 0U);

    switch (id) {
    case 0x00U:
        break;
    case 0x01U:
        if (v <= 7U) {
            f5BD()[2] = kColourMap[v];
            send(ram::kSendState5BD);
        }
        break;
    case 0x02U:
        if (v <= 0x14U) {
            field(f5BD()[1], 0xF8U, static_cast<u8>(v << 3));
            send(ram::kSendState5BD);
        }
        break;
    case 0x03U:
    case 0x04U:
    case 0x05U:
    case 0x06U:
        field(f5BD()[0], 0x03U, on ? 0x01U : 0x02U);
        send(ram::kSendState5BD);
        break;
    case 0x07U:
        field(s()[ram::s_off::kProfileSel], 0xE0U, static_cast<u8>(v << 5));
        setState(ram::kSendState5BD, kSeqProfile);
        setState(ram::kSendState5C0, kSeqProfile);
        break;
    case 0x08U:
        if (v <= 3U) {
            u8& b = f5BD()[2];
            field(b, 0xE0U, 0U);
            switch (v) {
            case 0U: b |= 0x20U; break;
            case 1U: b |= 0xA0U; break;
            case 2U: b |= 0x60U; break;
            default: b |= 0x40U; break;
            }
            send(ram::kSendState5BD);
        }
        break;
    case 0x09U:
        if (v <= 2U) {
            field(s()[ram::s_off::kProfileSel], 0x07U, v);
            f5C0()[0] = 0x00U;
            f5C0()[1] = (v == 0U) ? 0x20U : ((v == 1U) ? 0x10U : 0x00U);
            setState(ram::kSendState5C0, kSeq5C0Pair);
        }
        break;
    /* Separate no-op branches in stock: */
    case 0x0AU: break;
    case 0x0BU: break;
    case 0x0CU: break;
    case 0x0DU: break;
    case 0x0EU: break;
    case 0x0FU: break;
    case 0x10U: break;
    case 0x11U: break;
    case 0x12U:
        field(f5FB()[4], 0x0CU, on ? 0x04U : 0x0CU);
        send(ram::kSendState5FB);
        break;
    case 0x13U: break;
    case 0x14U: break;
    case 0x15U:
        f5FB()[2] &= 0xFEU;
        f5FB()[3] &= 0x7FU;
        if (on) {
            f5FB()[3] |= 0x80U;
        } else {
            f5FB()[2] |= 0x01U;
        }
        send(ram::kSendState5FB);
        break;
    case 0x16U:
        field(f5BD()[7], 0xC0U, on ? 0x40U : 0x80U);
        send(ram::kSendState5BD);
        break;
    case 0x17U: break;
    case 0x18U: break;
    case 0x19U:
        if (on) {
            field(ram::bytes(ram::kShadow3C7)[5], 0xC0U, 0x80U);
            setState(ram::kSendState3C7, kSeq3C7Pulse);
        }
        break;
    case 0x1AU:
        setFlag1A(v);
        break;
    case 0x1BU:
        field(s()[ram::s_off::kFlag134], 0x60U, static_cast<u8>((v & 3U) << 5));
        break;
    case 0x1CU:
        field(s()[ram::s_off::kFlag134], 0x1FU, v & 0x1FU);
        break;
    case 0x1DU:
        field(f5FB()[2], 0x18U, on ? 0x08U : 0x10U);
        send(ram::kSendState5FB);
        break;
    case 0x1EU:
        field(s()[0x135], 0x40U, on ? 0x40U : 0x00U);
        break;
    case 0x1FU:
        factoryReset();
        break;
    case 0x20U:   /* 0x20/0x21/0x24: v > 2 still clears the field and sends */
        field(f5CA()[2], 0x0CU, (v <= 2U) ? static_cast<u8>((v + 1U) << 2) : 0U);
        send(tx_ram::kSendState5CA);
        break;
    case 0x21U:
        field(f5CA()[3], 0x60U, (v <= 2U) ? static_cast<u8>((3U - v) << 5) : 0U);
        send(tx_ram::kSendState5CA);
        break;
    case 0x22U:
        field(f5CA()[3], 0x14U, on ? 0x10U : 0x04U);
        send(tx_ram::kSendState5CA);
        break;
    case 0x23U:
        field(f5CA()[4], 0xC0U, on ? 0x40U : 0x80U);
        send(tx_ram::kSendState5CA);
        break;
    case 0x24U:
        field(f5BD()[1], 0x03U, (v <= 2U) ? static_cast<u8>(v + 1U) : 0U);
        send(ram::kSendState5BD);
        break;
    case 0x25U:
        field(f5FB()[1], 0x03U, on ? 0x01U : 0x02U);
        send(ram::kSendState5FB);
        break;
    case 0x26U:
        field(f5FB()[5], 0x03U, on ? 0x01U : 0x02U);
        send(ram::kSendState5FB);
        break;
    case 0x27U:
        field(f5FB()[4], 0x03U, on ? 0x01U : 0x02U);
        send(ram::kSendState5FB);
        break;
    case 0x28U:
        field(f5FB()[3], 0x03U, on ? 0x01U : 0x02U);
        send(ram::kSendState5FB);
        break;
    case 0x29U:
        field(f5FB()[1], 0xC0U, on ? 0x40U : 0x80U);
        send(ram::kSendState5FB);
        break;
    case 0x2AU:
        field(f5FB()[0], 0x03U, on ? 0x01U : 0x02U);
        send(ram::kSendState5FB);
        break;
    case 0x2BU:
        field(f5FB()[1], 0x0CU, on ? 0x04U : 0x08U);
        send(ram::kSendState5FB);
        break;
    case 0x2CU:
        field(f5FB()[5], 0x60U, on ? 0x60U : 0x20U);
        send(ram::kSendState5FB);
        break;
    case 0x2DU:
        field(f5E1()[0], 0x80U, on ? 0x80U : 0x00U);
        setState(tx_ram::kSendState5E1, kSend5E1Hold);
        break;
    case 0x2EU:
        field(f5E1()[3], 0xC0U, on ? 0x40U : 0x80U);
        setState(tx_ram::kSendState5E1, kSend5E1Once);
        break;
    case 0x30U:
        f5BD()[1] = 0xF7U;
        send(ram::kSendState5BD);
        f5FB()[3] = 0x1CU;
        send(ram::kSendState5FB);
        break;
    case 0x31U:
        setState(ram::kSendState5FB, kSeq5FBFirst);
        break;
    case 0x32U:
        setState(ram::kSendState5FB, kSeq5FBSecond);
        f5BD()[7] = 0x30U;
        send(ram::kSendState5BD);
        break;
    case 0x33U:
        setState(ram::kSendState5FB, kSeq5FBThird);
        f5BD()[7] = 0xC0U;
        send(ram::kSendState5BD);
        break;
    case 0x40U:
        field(f5FB()[1], 0x30U, on ? 0x10U : 0x20U);
        send(ram::kSendState5FB);
        break;
    case 0x81U:
        s()[0x12D] |= 0x80U;
        if (v <= 7U) {
            f5BD()[2] = kColourMap[v];
            send(ram::kSendState5BD);
        }
        s()[0x12D] &= 0x7FU;
        break;
    default:
        break;
    }
}

}  // namespace

/* --- 0x0800C220 UartHandleHuSettingsPlatform3 --- 0x433, 0x5BD, 0x665 */
void handlePlatform3()
{
    u8* const r = rx();

    if (r[k1BFlag] == 1U) {
        r[k1BFlag] = 0U;
        if ((r[k1BP2] != 0U) && (r[k1BP1] == 2U)) {
            ram::bytes(tx_ram::kShadow433)[2] = 0x80U;
            ram::at<u8>(tx_ram::kPulse433) = kPulseStart;
        }
    }

    if (handleLanguage()) {
        s()[0x38] |= 0x04U;   /* enable the 0x5BD slot */
    }

    if (r[k6FFlag] != 0U) {
        u8* const f665 = ram::bytes(tx_ram::kShadow665);
        const bool on = (r[k6FVal] != 0U);

        r[k6FFlag] = 0U;
        switch (r[k6FId]) {
        case 0x12U:
            f665[0] = on ? 0x40U : 0x80U;
            setState(tx_ram::kSendState665, kSend665);
            break;
        case 0x13U:
            f665[7] = on ? 0x04U : 0x08U;
            setState(tx_ram::kSendState665, kSend665);
            break;
        case 0x1AU:
            setFlag1A(r[k6FVal]);
            break;
        case 0x1FU:
            factoryReset();
            break;
        case 0x26U:
            f665[7] = on ? 0x40U : 0x80U;
            setState(tx_ram::kSendState665, kSend665);
            break;
        case 0x28U:
            f665[7] = on ? 0x10U : 0x20U;
            setState(tx_ram::kSendState665, kSend665);
            break;
        default:
            break;
        }
    }
}

/* --- 0x0800C680 UartHandleHuSettingsPlatform6 --- 0x408, 0x318 */
void handlePlatform6()
{
    u8* const r = rx();

    if (r[k6FFlag] != 0U) {
        r[k6FFlag] = 0U;
        if (r[k6FId] == 0x1AU) {
            setFlag1A(r[k6FVal]);
        } else if (r[k6FId] == 0x1FU) {
            factoryReset();
        } else {
            /* nothing */
        }
    }

    if (r[kF2Flag] != 0U) {
        r[kF2Flag] = 0U;
        if (r[kF2P0] == 0x10U) {
            u8* const f408 = ram::bytes(tx_ram::kShadow408);
            u8& pending = ram::at<u8>(tx_ram::kPending408);

            switch (r[kF2P1]) {
            case 5U: f408[1] = 0x60U; pending = 1U; break;
            case 6U: f408[1] = 0x80U; pending = 1U; break;
            case 7U: f408[1] = 0x20U; pending = 1U; break;
            case 8U: f408[1] = 0x40U; pending = 1U; break;
            default: break;
            }
            if (pending == 1U) {
                pending = 0U;
                svc::can::txEnqueue(0x408U, 0U, 8U, f408);
                f408[1] = 0U;
            }
        }
    }

    if (r[k1BFlag] != 0U) {
        r[k1BFlag] = 0U;
        if ((r[k1BP2] != 0U) && (r[k1BP1] == 2U)) {
            ram::bytes(tx_ram::kShadow318)[2] = 0x80U;
            ram::at<u8>(tx_ram::kPulse318) = kPulseStart;
        }
    }
}

/* --- 0x0800C82C UartHandleHuSettingsPlatform5 --- */
void handlePlatform5()
{
    u8* const r = rx();

    (void)handleLanguage();

    if ((r[k6FFlag] != 0U) && !anyFrameBusy()) {
        r[k6FFlag] = 0U;
        applyPlatform5(r[k6FId], r[k6FVal]);

        /* 0x0800D0F0: every id, no-ops included, ends here. */
        svc::bytes::copy(ram::bytes(ram::kSettingsScratch), &s()[0x12C], 8U);
    }

    if (r[k1BFlag] != 0U) {
        r[k1BFlag] = 0U;
        if (r[k1BP1] == 2U) {   /* unlike 3 and 6, p2 is not checked */
            ram::bytes(tx_ram::kShadow526)[1] = 2U;
            setState(tx_ram::kSendState526, kSend526);
        }
    }
}

}  // namespace settings
}  // namespace logic
