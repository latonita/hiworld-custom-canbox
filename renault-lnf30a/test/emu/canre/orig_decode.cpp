/* ============================================================================
 * can_decode.cpp -- see can_decode.hpp.
 *
 * Reconstructed from the Ghidra decompile of 2782-H1N4LNF30A-230427 and checked
 * against its disassembly. Every identifier, bit, mask, scale and clamp is what
 * the image has; oddities are reproduced and commented, not tidied.
 *
 * NOTATION: dN is payload byte N of the frame at the ring tail; S(x) is byte x
 * of the vehicle-state block, T(x) of the frame-0x1A source. Both the tail and
 * the state are volatile, so every access is a real load or store, in stock
 * order. "Seen" bits (S[0x0D], S[0x0E], S[0x10..0x15]) record which IDs are on
 * the bus; a better source suppresses the same signal from a weaker one.
 * ==========================================================================*/

#include "can_decode.hpp"

#include "app_config.hpp"
#include "bytes.hpp"
#include "can_bus.hpp"
#include "power.hpp"
#include "ram_map.hpp"

extern "C" {
#include "hal_cpu.h"
#include "hal_gpio.h"
#include "hal_wwdg.h"
}

/* ===========================================================================
 * CROSS-MODULE SEAMS -- defined by other translation units. If an owner picks a
 * different name, this block is the only place to change.
 * ========================================================================= */
extern "C" void util_delay_ms(std::uint32_t ms);            /* 0x08003396 */

namespace svc {
namespace params {
void applyFeatureFlags() noexcept;                          /* 0x08009990 */
}
namespace hu {
/* Sends UART frame 0x11 at once. a0/a1 are ignored by the stock callee. */
void sendKeyFrame11(std::uint32_t a0, std::uint32_t a1, std::uint8_t code,
                    std::uint8_t state) noexcept;           /* 0x0800AC98 */
void updateVehicleDataFrame1A() noexcept;                   /* 0x0800BFD6 */
}
}  // namespace svc

namespace logic {
namespace can {
/* Settings handler + periodic CAN TX of each platform. */
void runTxPlatform3() noexcept;                             /* 0x08008C76 */
void runTxPlatform6() noexcept;                             /* 0x08009974 */
void runTxPlatform5() noexcept;                             /* 0x0800E334 */
}
}  // namespace logic

namespace logic {
namespace can {
namespace {

using std::uint16_t;
using std::uint32_t;
using std::uint8_t;

/* ---- SRAM not (yet) named in ram_map.hpp --------------------------------- */
constexpr std::uintptr_t kRxAliveTimer   = 0x2000114CU;  /* u32, reloaded 30    */
constexpr std::uintptr_t kIgnitionOn     = 0x20001172U;  /* u8, raw CAN ACC     */
constexpr std::uintptr_t kKeyHoldTimer   = 0x20001180U;  /* u32, 8 ms passes    */
constexpr std::uintptr_t kKnobPending    = 0x20001272U;  /* u8, 0x63E only      */
constexpr std::uintptr_t kTxHoldCounter  = 0x20001274U;  /* u32, reloaded 500   */
constexpr std::uintptr_t kTxPaceCounter  = 0x20001268U;  /* u32, 12..0          */
constexpr std::uintptr_t kAppliedCarType = 0x2000127CU;  /* u8                  */
constexpr std::uintptr_t kRxCarType      = 0x200018EAU;  /* HU frame 0x24: p0, p1, flag */

constexpr uint8_t  kDrainPasses   = 20U;
constexpr uint32_t kRxAliveReload = 30U;
constexpr uint16_t kSteeringMax   = 0x1518U;   /* 540.0 deg at 0.1 deg */
constexpr uint8_t  kZoneNone      = 0xFFU;
constexpr uint8_t  kPanelHold     = 0x14U;
constexpr uint32_t kKeyHold       = 30U;

/* 0x0800E5F8 -- airflow mode from the three flap bits (feet/face/screen). */
constexpr uint8_t kAirflowMode[8] = {0x00U, 0x03U, 0x06U, 0x05U, 0x0BU, 0x0CU, 0x0DU, 0x0EU};
/* 0x0800E600 -- "all radar zones empty". */
constexpr uint8_t kRadarEmpty[8] = {0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU};

/* ---- accessors ----------------------------------------------------------- */
[[nodiscard]] inline volatile uint8_t& S(unsigned off) noexcept
{
    return static_cast<volatile uint8_t*>(ram::bytes(ram::kStateS))[off];
}

[[nodiscard]] inline volatile uint8_t& T(unsigned off) noexcept
{
    return static_cast<volatile uint8_t*>(ram::bytes(ram::kFrameT))[off];
}

[[nodiscard]] inline volatile uint8_t& u8At(std::uintptr_t a) noexcept
{
    return ram::at<volatile uint8_t>(a);
}

[[nodiscard]] inline volatile uint32_t& u32At(std::uintptr_t a) noexcept
{
    return ram::at<volatile uint32_t>(a);
}

[[nodiscard]] inline uint32_t d(unsigned i) noexcept { return svc::can::rxByte(i); }

/* Bit `n` of a value, 0 or 1. */
[[nodiscard]] constexpr uint32_t bit(uint32_t v, unsigned n) noexcept
{
    return (v >> n) & 1U;
}

/* One read-modify-write of a state byte: field [lsb + width - 1 : lsb]. */
inline void setField(unsigned off, unsigned lsb, unsigned width, uint32_t value) noexcept
{
    const uint32_t mask = ((1U << width) - 1U) << lsb;
    S(off) = static_cast<uint8_t>((S(off) & ~mask) | ((value << lsb) & mask));
}

inline void setBit(unsigned off, unsigned n, uint32_t value) noexcept
{
    setField(off, n, 1U, value);
}

[[nodiscard]] inline bool seen(unsigned off, unsigned n) noexcept
{
    return bit(S(off), n) != 0U;
}

/* ---- steering ------------------------------------------------------------
 * S[0x0B].7 = direction, S[0x0B][6:0]:S[0x0C] = magnitude, clamped. */
void storeSteering(uint32_t magnitude) noexcept
{
    if (magnitude >= kSteeringMax) {
        magnitude = kSteeringMax;
    }
    S(0x0BU) = static_cast<uint8_t>((S(0x0BU) & 0x80U) | ((magnitude >> 8) & 0x7FU));
    S(0x0CU) = static_cast<uint8_t>(magnitude);
}

/* Offset-0x8000 angle in dI:dI+1, big-endian. `invalidIsZero`: raw 0xFFFF is
 * taken as centre (0x0C6 and 0x5A8 do this, 0x0E1 does not). */
void steeringOffset8000(unsigned i, bool invalidIsZero) noexcept
{
    uint32_t raw = (d(i) << 8) | d(i + 1U);

    if (invalidIsZero && (raw == 0xFFFFU)) {
        raw = 0x8000U;
    }
    if ((d(i) & 0x80U) == 0U) {
        setBit(0x0BU, 7U, 1U);
        raw = 0x8000U - raw;
    } else {
        setBit(0x0BU, 7U, 0U);
        raw = raw - 0x8000U;
    }
    storeSteering(raw & 0xFFFFU);
}

/* Platform 5: d2:d3 big-endian, centre 0x2A00. */
void steeringCentre2A00() noexcept
{
    uint32_t raw = (d(2U) << 8) | d(3U);

    if (raw <= 0x2A00U) {
        raw = 0x2A00U - raw;
        setBit(0x0BU, 7U, 1U);
    } else {
        raw = raw - 0x2A00U;
        setBit(0x0BU, 7U, 0U);
    }
    storeSteering(raw);
}

/* ---- parking radar ------------------------------------------------------- */

/* Corner sensors: field value 5/6/7 -> zone 2/3/4. `unit` is the field's LSB. */
[[nodiscard]] uint8_t cornerZone(uint32_t field, uint32_t unit) noexcept
{
    if (field == (5U * unit)) { return 2U; }
    if (field == (6U * unit)) { return 3U; }
    if (field == (7U * unit)) { return 4U; }
    return kZoneNone;
}

/* Centre sensors: field value 1..4 -> zone 1..4. */
[[nodiscard]] uint8_t centreZone(uint32_t field, uint32_t unit) noexcept
{
    if (field == (1U * unit)) { return 1U; }
    if (field == (2U * unit)) { return 2U; }
    if (field == (3U * unit)) { return 3U; }
    if (field == (4U * unit)) { return 4U; }
    return kZoneNone;
}

void markRadarPresent() noexcept
{
    if (!seen(0x5BU, 3U)) {
        setBit(0x5BU, 3U, 1U);
    }
}

/* Rear zones of 0x5E9 (platform 3) and 0x5E7 (platform 6). */
void decodeRearRadar() noexcept
{
    S(0x50U) = cornerZone(d(3U) & 0x07U, 1U);
    S(0x53U) = cornerZone(d(4U) & 0x07U, 1U);
    S(0x51U) = centreZone(d(4U) & 0x70U, 0x10U);
}

/* ---- climate ------------------------------------------------------------- */

/* Set temperature: 8 = LO (0xFE), 10 = HI (0xFF), else the raw value. */
void storeTemperature(unsigned i) noexcept
{
    if (d(i) == 8U) {
        S(0x49U) = 0xFEU;
    } else if (d(i) == 10U) {
        S(0x49U) = 0xFFU;
    } else {
        S(0x49U) = static_cast<uint8_t>(d(i));
    }
}

/* d2 bits 7, 5, 4 -> S[0x47]. */
void storeAirflow() noexcept
{
    uint32_t idx = 0U;
    if ((d(2U) & 0x80U) != 0U) { idx = 4U; }
    if ((d(2U) & 0x20U) != 0U) { idx |= 2U; }
    if ((d(2U) & 0x10U) != 0U) { idx |= 1U; }
    S(0x47U) = kAirflowMode[idx];
}

/* d3 high nibble = fan speed; 0xF means the climate unit is off. */
void storeFanOrOff() noexcept
{
    S(0x48U) = static_cast<uint8_t>(d(3U) >> 4);
    if (S(0x48U) == 0x0FU) {
        S(0x48U) = 0U;
        setBit(0x43U, 6U, 0U);
    }
}

/* ---- keys ---------------------------------------------------------------- */

void sendKey(uint8_t code) noexcept
{
    svc::hu::sendKeyFrame11(1U, 1U, code, 1U);
}

/* Key 0x18 on the first frame of a press; the hold timer debounces the rest. */
void sendHeldKey18() noexcept
{
    if (u32At(kKeyHoldTimer) == 0U) {
        svc::hu::sendKeyFrame11(0U, 0U, 0x18U, 1U);
    }
    u32At(kKeyHoldTimer) = kKeyHold;
}

/* Panel key, reported through UART frame 0x21. */
void panelKey(uint8_t code, std::uintptr_t pendingFlag) noexcept
{
    S(ram::s_off::kPanelCode)  = code;
    S(ram::s_off::kPanelState) = 1U;
    u8At(pendingFlag)          = 1U;
    u8At(ram::kPanelTimeout)   = kPanelHold;
}

/* ---- the drain loop's per-frame prologue --------------------------------- */
void noteFrame() noexcept
{
    u32At(kRxAliveTimer)   = kRxAliveReload;
    u8At(ram::kSleepTimer) = static_cast<uint8_t>(cfg::kSleepTrafficTenths);
    setBit(0x3AU, 0U, 1U);
}

/* ---- 0x7FC: factory GPIO loopback test (platform 3 only) ----------------- */
void loopback(GPIO_Module* outPort, uint32_t outPin,
              GPIO_Module* inPort, uint32_t inPin) noexcept
{
    gpio_write_pin(outPort, outPin, static_cast<int>(d(4U)));
    util_delay_ms(1U);
    const uint32_t level = static_cast<uint32_t>(gpio_read_pin(inPort, inPin));
    svc::can::rxByte(5U) = (level != d(4U)) ? 1U : 0U;   /* 0 = pass */
}

void factoryTest7FC() noexcept
{
    if ((d(0U) != 0x3FU) || (d(1U) != 0xF3U) || (d(6U) != 0x3AU) || (d(7U) != 0xA3U)) {
        return;
    }
    if ((d(2U) == 0xF2U) && (d(3U) == 1U)) {
        svc::can::txEnqueue(0x7FDU, 0U, 8U, &svc::can::rxByte(0U));   /* handshake */
    } else if (d(2U) == 0xFAU) {
        switch (d(3U)) {
        case 0U: loopback(GPIOB, GPIO_PIN(0), GPIOB, GPIO_PIN(11)); break;
        case 1U: loopback(GPIOB, GPIO_PIN(1), GPIOA, GPIO_PIN(7));  break;
        case 2U: loopback(GPIOA, GPIO_PIN(4), GPIOA, GPIO_PIN(1));  break;
        case 3U: loopback(GPIOA, GPIO_PIN(5), GPIOA, GPIO_PIN(1));  break;
        default: break;
        }
        svc::can::txEnqueue(0x7FDU, 0U, 8U, &svc::can::rxByte(0U));
    } else {
        /* other commands: no reply */
    }
}

/* ===========================================================================
 * Platform 3
 * ======================================================================== */

void p3Doors5DE() noexcept
{
    setBit(0x11U, 3U, 1U);
    if (!seen(0x15U, 4U)) {
        setBit(0x00U, 1U, bit(d(0U), 2U));
    }
    if (!seen(0x15U, 1U)) {
        setBit(0x0FU, 7U, bit(d(1U), 3U));
        setBit(0x0FU, 6U, bit(d(1U), 1U));
        setBit(0x0FU, 5U, bit(d(2U), 6U));
        setBit(0x0FU, 4U, bit(d(2U), 4U));
    }
    if (!seen(0x15U, 2U)) {
        setBit(0x0FU, 3U, bit(d(7U), 4U));
    }
    T(0x1DU) = static_cast<uint8_t>(bit(d(0U), 5U));
    T(0x1CU) = static_cast<uint8_t>(bit(d(0U), 6U));
    setBit(0x132U, 5U, bit(d(3U), 7U));
}

void p3Body60D() noexcept
{
    setBit(0x10U, 0U, 1U);
    if (!seen(0x15U, 1U) && !seen(0x11U, 3U)) {
        setBit(0x0FU, 7U, bit(d(0U), 3U));
        setBit(0x0FU, 6U, bit(d(0U), 4U));
        setBit(0x0FU, 5U, bit(d(0U), 5U));
        setBit(0x0FU, 4U, bit(d(0U), 6U));
    }
    if (!seen(0x15U, 2U) && !seen(0x11U, 3U)) {
        setBit(0x0FU, 3U, bit(d(0U), 7U));
    }
    if (!seen(0x15U, 0U) && !seen(0x11U, 6U) && !seen(0x12U, 1U) && !seen(0x11U, 1U)) {
        setBit(0x00U, 2U, bit(d(6U), 4U));
    }
    if (!seen(0x11U, 3U)) {
        T(0x1DU) = static_cast<uint8_t>(bit(d(1U), 5U));
        T(0x1CU) = static_cast<uint8_t>(bit(d(1U), 6U));
    }
    if (!seen(0x15U, 4U) && !seen(0x11U, 3U)) {
        setBit(0x00U, 1U, bit(d(0U), 2U));
    }
    if (!seen(0x11U, 0U) && !seen(0x12U, 0U) && !seen(0x15U, 1U)) {
        S(0x3BU) = 0x0DU;
        S(0x01U) = static_cast<uint8_t>(d(1U) & 0x06U);
        u8At(kIgnitionOn) = static_cast<uint8_t>(bit(d(1U), 2U));
    }
}

void p3Climate699() noexcept
{
    setBit(0x12U, 2U, 1U);
    setBit(0x44U, 4U, ~(d(2U) >> 3));
    setBit(0x45U, 5U, ~(d(0U) >> 5));
    setBit(0x45U, 4U, bit(d(0U), 1U));
    setField(0x43U, 0U, 2U, bit(d(6U), 1U));
    setBit(0x43U, 3U, bit(d(6U), 2U));
    storeAirflow();
    storeTemperature(1U);
    S(0x4AU) = S(0x49U);
    setBit(0x43U, 6U, 1U);
    storeFanOrOff();
}

void p3Frame(uint32_t id) noexcept
{
    switch (id) {
    case 0x002U: {   /* steering, little-endian, one's-complement negatives */
        setBit(0x10U, 1U, 1U);
        if (!seen(0x15U, 3U) && !seen(0x11U, 5U) && !seen(0x10U, 2U)) {
            uint32_t raw = (d(1U) << 8) | d(0U);
            if ((d(1U) & 0x80U) == 0U) {
                setBit(0x0BU, 7U, 1U);
            } else {
                setBit(0x0BU, 7U, 0U);
                raw = 0xFFFFU - raw;
            }
            storeSteering(raw);
        }
        break;
    }
    case 0x0C2U: {   /* steering, high byte only: the low byte is always 0 */
        setBit(0x10U, 2U, 1U);
        if (!seen(0x15U, 3U) && !seen(0x11U, 5U)) {
            uint32_t raw = d(0U);
            if ((raw & 0x80U) == 0U) {
                setBit(0x0BU, 7U, 1U);
                raw = 0x8000U - (raw << 8);
            } else {
                setBit(0x0BU, 7U, 0U);
                raw = (raw << 8) - 0x8000U;
            }
            storeSteering(raw & 0xFFFFU);
        }
        break;
    }
    case 0x0C6U:
        setBit(0x11U, 5U, 1U);
        steeringOffset8000(0U, true);
        break;
    case 0x0E1U:
        setBit(0x15U, 3U, 1U);
        steeringOffset8000(0U, false);
        break;

    case 0x17EU:     /* gear: T[0x1B] = 1 P, 2 N, 3 R, 4 D, 0 unknown */
        setBit(0x11U, 6U, 1U);
        setBit(0x00U, 2U, ((d(6U) & 0xF0U) == 0x10U) ? 1U : 0U);
        switch (d(6U) & 0xF0U) {
        case 0x00U: T(0x1BU) = 1U; break;
        case 0x10U: T(0x1BU) = 3U; break;
        case 0x20U: T(0x1BU) = 2U; break;
        case 0x30U:
        case 0xB0U: T(0x1BU) = 4U; break;
        default:    T(0x1BU) = 0U; break;
        }
        break;
    case 0x186U: {   /* rpm */
        const uint32_t v = (d(0U) << 8) | d(1U);
        T(0x19U) = static_cast<uint8_t>(v >> 11);
        T(0x1AU) = static_cast<uint8_t>(v >> 3);
        break;
    }
    case 0x18DU:
        setBit(0x15U, 0U, 1U);
        setBit(0x00U, 2U, ((d(5U) & 0x0FU) == 1U) ? 1U : 0U);
        break;
    case 0x212U:
        setBit(0x11U, 1U, 1U);
        if (!seen(0x15U, 0U) && !seen(0x11U, 6U) && !seen(0x12U, 1U)) {
            setBit(0x00U, 2U, ((d(1U) & 0x30U) == 0x20U) ? 1U : 0U);
        }
        break;
    case 0x217U:     /* speed */
        setBit(0x0EU, 7U, 1U);
        if (svc::can::rxDlc() > 3U) {
            const uint32_t v = (d(2U) << 8) | d(3U);
            T(0x15U) = static_cast<uint8_t>(v >> 12);
            T(0x16U) = static_cast<uint8_t>(v >> 4);
        }
        break;

    case 0x350U:     /* ignition */
        setBit(0x12U, 0U, 1U);
        if (!seen(0x11U, 0U)) {
            S(0x3BU) = 0x50U;
            S(0x01U) = static_cast<uint8_t>(d(0U));
            u8At(kIgnitionOn) =
                (((d(0U) & 0x0FU) < 4U) || ((d(0U) & 0x0FU) > 14U)) ? 0U : 1U;
            setBit(0x00U, 6U, ((d(0U) & 0x0FU) == 0U) ? 1U : 0U);
        }
        break;
    case 0x35CU:     /* ignition, parking brake */
        S(0x3BU) = 0x5CU;
        S(0x01U) = static_cast<uint8_t>(d(0U));
        u8At(kIgnitionOn) = ((d(0U) & 0x07U) > 1U) ? 1U : 0U;
        setBit(0x00U, 6U, ((d(0U) & 0x07U) == 0U) ? 1U : 0U);
        setBit(0x00U, 3U, bit(d(7U), 3U));
        setBit(0x11U, 0U, 1U);
        break;
    case 0x3B7U:
        setBit(0x0EU, 3U, 1U);
        if ((d(5U) & 0x41U) == 0x41U) {
            sendHeldKey18();
        }
        break;
    case 0x3FAU:
        setBit(0x0EU, 0U, 1U);
        setBit(0x136U, 2U, bit(d(0U), 2U));
        setBit(0x136U, 4U, bit(d(1U), 0U));
        setBit(0x132U, 4U, bit(d(1U), 5U));
        break;
    case 0x404U:
        setBit(0x14U, 7U, 1U);
        break;
    case 0x44EU:
        setBit(0x15U, 4U, 1U);
        setBit(0x00U, 1U, bit(d(5U), 1U));
        break;
    case 0x450U:     /* matched, ignored */
        break;
    case 0x454U:     /* doors, ignition */
        setBit(0x15U, 1U, 1U);
        setBit(0x0FU, 7U, bit(d(5U), 7U));
        setBit(0x0FU, 6U, bit(d(5U), 5U));
        setBit(0x0FU, 5U, bit(d(5U), 3U));
        setBit(0x0FU, 4U, bit(d(5U), 1U));
        if (!seen(0x12U, 0U) && !seen(0x11U, 0U)) {
            S(0x3BU) = 0x54U;
            S(0x01U) = static_cast<uint8_t>(d(6U));
            u8At(kIgnitionOn) = ((d(6U) & 0x07U) > 1U) ? 1U : 0U;
            setBit(0x00U, 6U, bit(d(7U), 0U));
        }
        break;
    case 0x458U:     /* boot */
        setBit(0x15U, 2U, 1U);
        setBit(0x0FU, 3U, bit(d(1U), 4U));
        break;
    case 0x46CU:     /* -> platform 5 from the next call on */
        setBit(0x05U, 4U, 1U);
        break;
    case 0x4F8U:     /* parking brake */
        setBit(0x11U, 4U, 1U);
        if (!seen(0x11U, 0U)) {
            setBit(0x00U, 3U, bit(d(0U), 3U));
        }
        break;
    case 0x534U:     /* outside temperature */
        setBit(0x11U, 2U, 1U);
        S(0x4EU) = static_cast<uint8_t>(d(4U) << 1);
        break;
    case 0x558U:     /* -> platform 6 from the next call on */
        setBit(0x05U, 6U, 1U);
        break;
    case 0x55DU:
        setBit(0x12U, 1U, 1U);
        if (!seen(0x15U, 0U) && !seen(0x11U, 6U)) {
            setBit(0x00U, 2U, ((d(1U) & 0x30U) == 0x20U) ? 1U : 0U);
        }
        break;
    case 0x5B8U:
        setBit(0x10U, 5U, 1U);
        break;
    case 0x5C5U:
        setBit(0x10U, 4U, 1U);
        if (!seen(0x11U, 0U) && !seen(0x11U, 4U)) {
            setBit(0x00U, 3U, bit(d(0U), 2U));
        }
        break;
    case 0x5C9U:
        setBit(0x10U, 3U, 1U);
        if (!seen(0x11U, 2U)) {
            S(0x4EU) = static_cast<uint8_t>(d(5U) + 0x14U);
        }
        break;
    case 0x5CEU:
        setBit(0x0EU, 1U, 1U);
        break;
    case 0x5D7U: {   /* speed */
        setBit(0x0EU, 6U, 1U);
        const uint32_t v = (((d(0U) << 8) | d(1U)) / 0x60U) * 10U;
        T(0x15U) = static_cast<uint8_t>(v >> 8);
        T(0x16U) = static_cast<uint8_t>(v);
        break;
    }
    case 0x5DEU:
        p3Doors5DE();
        break;
    case 0x5E9U:     /* rear radar */
        setBit(0x11U, 7U, 1U);
        setBit(0x5BU, 0U, 1U);
        markRadarPresent();
        if (svc::can::rxDlc() > 2U) {
            decodeRearRadar();
            S(0x52U) = S(0x51U);
        }
        break;
    case 0x60DU:
        p3Body60D();
        break;
    case 0x646U:
        setBit(0x0EU, 5U, 1U);
        decodeTrip646();
        break;
    case 0x685U:
        setBit(0x0EU, 4U, 1U);
        S(0x21U) = convertCenter120(static_cast<int>(d(1U)));
        S(0x22U) = convertCenter120(static_cast<int>(d(0U)));
        break;
    case 0x699U:
        p3Climate699();
        break;
    case 0x7FCU:
        factoryTest7FC();
        break;
    case 0x7FFU:
        decodeInjection7FF();
        break;
    default:
        break;
    }
}

/* ===========================================================================
 * Platform 6
 * ======================================================================== */

void p6Climate31B() noexcept
{
    setBit(0x12U, 5U, 1U);
    S(0x20U) = static_cast<uint8_t>(d(0U));
    setBit(0x45U, 5U, ((d(0U) & 0x30U) == 0x10U) ? 1U : 0U);
    setBit(0x45U, 4U, ((d(0U) & 0x0CU) == 0x04U) ? 1U : 0U);
    setBit(0x44U, 4U, ((d(2U) & 0x0CU) == 0x04U) ? 1U : 0U);
    setBit(0x46U, 3U, ((d(2U) & 0x03U) != 0x02U) ? 1U : 0U);
    setField(0x43U, 0U, 2U, ((d(6U) & 0x03U) == 0x02U) ? 1U : 0U);
    setBit(0x43U, 3U, ((d(6U) & 0x0CU) == 0x04U) ? 1U : 0U);
    storeTemperature(1U);
    S(0x4AU) = S(0x49U);
    storeAirflow();
    setBit(0x43U, 6U, 1U);
    storeFanOrOff();
}

/* 0x58F -- steering-wheel remote. d0 = 0x89 carries a 9-bit key code. */
void p6Remote58F() noexcept
{
    setBit(0x13U, 0U, 1U);
    if (d(0U) == 0x80U) {
        S(0x3BU) = static_cast<uint8_t>(d(2U));
    } else if (d(0U) == 0x89U) {
        S(0x41U) = static_cast<uint8_t>(d(1U));
        S(0x42U) = static_cast<uint8_t>(d(2U));
        switch (d(2U) | ((d(1U) & 1U) << 8)) {
        case 0x000U: sendKey(0x0FU); break;
        case 0x001U: sendKey(0x04U); break;
        case 0x002U: sendKey(0x11U); break;
        case 0x003U: sendKey(0x01U); break;
        case 0x004U: sendKey(0x02U); break;
        case 0x005U: sendKey(0x03U); break;
        case 0x006U: sendKey(0x07U); break;
        case 0x043U: sendKey(0x01U); break;
        case 0x044U: sendKey(0x02U); break;
        case 0x101U: sendKey(0x0EU); break;   /* roller */
        case 0x141U: sendKey(0x0DU); break;
        default: break;
        }
    } else {
        /* other pages: seen flag only */
    }
}

/* 0x63D -- panel buttons. Codes 0..8 and 0x80..0x88 (ANALYSIS.md A.2). The
 * pairs 5/0x85 and 6/0x86 are NOT symmetric in the image; the rest are. Only
 * the default branch clears the pending flag. */
void p6Panel63D() noexcept
{
    setBit(0x12U, 6U, 1U);
    switch (d(0U)) {
    case 0x00U:
    case 0x80U: panelKey(0x2BU, ram::kPanelPending); break;
    case 0x01U:
    case 0x81U: panelKey(0x06U, ram::kPanelPending); break;
    case 0x02U:
    case 0x82U: panelKey(0x62U, ram::kPanelPending); break;
    case 0x03U:
    case 0x83U: setBit(0x00U, 4U, ~(static_cast<uint32_t>(S(0x00U)) >> 4)); break;
    case 0x04U:
    case 0x84U: panelKey(0x63U, ram::kPanelPending); break;
    case 0x05U: panelKey(0x39U, ram::kPanelPending); break;
    case 0x85U: panelKey(0x31U, ram::kPanelPending); break;
    case 0x06U: sendKey(0x07U); break;
    case 0x86U: sendKey(0x03U); break;
    case 0x07U:
    case 0x87U: sendKey(0x11U); break;
    case 0x08U:
    case 0x88U: sendKey(0x04U); break;
    default:    u8At(ram::kPanelPending) = 0U; break;
    }
}

/* 0x63E -- knob: d0 = push direction, else d1 = rotation (even 0x0E, odd 0x0D).
 * Uses its own pending flag, 0x20001272, not the 0x63D one. */
void p6Knob63E() noexcept
{
    setBit(0x12U, 7U, 1U);
    switch (d(0U)) {
    case 0x01U:
    case 0x02U: panelKey(0x16U, kKnobPending); break;
    case 0x10U:
    case 0x14U: panelKey(0x17U, kKnobPending); break;
    case 0x20U:
    case 0x24U: panelKey(0x18U, kKnobPending); break;
    case 0x30U:
    case 0x34U: panelKey(0x19U, kKnobPending); break;
    case 0x40U:
    case 0x44U: panelKey(0x1AU, kKnobPending); break;
    default:
        if (d(1U) != 0U) {
            if ((d(1U) % 2U) == 0U) {
                sendKey(0x0EU);
            } else {
                sendKey(0x0DU);
            }
        }
        break;
    }
}

void p6Frame(uint32_t id) noexcept
{
    switch (id) {
    case 0x314U:     /* no seen flag for this one */
        decodeTrip646();
        break;
    case 0x31BU:
        p6Climate31B();
        break;
    case 0x407U:     /* nor for this one */
        S(0x21U) = convertCenter120(static_cast<int>(d(1U)));
        S(0x22U) = convertCenter120(static_cast<int>(d(0U)));
        break;
    case 0x410U:     /* camera view */
        setBit(0x13U, 6U, 1U);
        switch (d(0U) & 0xE0U) {
        case 0x20U: S(0x6DU) = 7U; break;
        case 0x40U: S(0x6DU) = 8U; break;
        case 0x60U: S(0x6DU) = 5U; break;
        case 0x80U: S(0x6DU) = 6U; break;
        default:    S(0x6DU) = 0U; break;
        }
        if (S(0x6DU) == 0U) {
            S(0x6FU) = 0U;
        } else {
            S(0x6FU) = 1U;
        }
        break;
    case 0x534U:
        setBit(0x11U, 2U, 1U);
        break;
    case 0x548U:
        setBit(0x13U, 2U, 1U);
        break;
    case 0x558U:     /* outside temperature, illumination, doors */
        setBit(0x13U, 4U, 1U);
        S(0x4EU) = static_cast<uint8_t>(d(2U) << 1);
        setBit(0x00U, 1U, bit(d(0U), 2U));
        setBit(0x0FU, 7U, bit(d(3U), 3U));
        setBit(0x0FU, 6U, bit(d(3U), 5U));
        setBit(0x0FU, 5U, bit(d(6U), 4U));
        setBit(0x0FU, 4U, bit(d(6U), 6U));
        break;
    case 0x559U:
        setBit(0x13U, 7U, 1U);
        if ((d(7U) & 0x02U) == 0x02U) {
            sendHeldKey18();
        }
        break;
    case 0x578U:     /* ignition */
        setBit(0x13U, 1U, 1U);
        S(0x01U) = static_cast<uint8_t>(d(4U));
        u8At(kIgnitionOn) = ((d(4U) & 0x05U) != 0U) ? 1U : 0U;
        setBit(0x00U, 6U, 1U);
        break;
    case 0x58FU:
        p6Remote58F();
        break;
    case 0x5A8U:     /* reverse, boot, steering */
        setBit(0x13U, 3U, 1U);
        setBit(0x00U, 2U, ((d(0U) & 0x03U) == 0x02U) ? 1U : 0U);
        setBit(0x0FU, 3U, ((d(0U) & 0xC0U) == 0x80U) ? 1U : 0U);
        steeringOffset8000(1U, true);
        break;
    case 0x5E7U:     /* radar, rear and front */
        setBit(0x13U, 5U, 1U);
        setBit(0x5BU, 1U, 1U);
        markRadarPresent();
        if (svc::can::rxDlc() > 2U) {
            decodeRearRadar();
            S(0x54U) = cornerZone(d(2U) & 0x70U, 0x10U);
            S(0x57U) = cornerZone(d(3U) & 0x70U, 0x10U);
            S(0x55U) = centreZone(d(2U) & 0x07U, 1U);
            S(0x52U) = S(0x51U);
            S(0x56U) = S(0x55U);
        }
        break;
    case 0x63DU:
        p6Panel63D();
        break;
    case 0x63EU:
        p6Knob63E();
        break;
    case 0x7FFU:
        decodeInjection7FF();
        break;
    default:
        break;
    }
}

/* ===========================================================================
 * Platform 5
 * ======================================================================== */

/* 0x404 -- keys 0x10 / 0x07 and outside temperature. While a key is held the
 * frame is re-sent for every 0x404; the release (0, 0) is sent once. */
void p5Keys404() noexcept
{
    setBit(0x14U, 7U, 1U);
    if ((d(6U) & 0xF0U) == 0x80U) {
        svc::hu::sendKeyFrame11(0U, 0U, 0x10U, 1U);
        u32At(kKeyHoldTimer) = 1U;
    } else if ((d(6U) & 0xF0U) == 0x40U) {
        svc::hu::sendKeyFrame11(0U, 0U, 0x07U, 1U);
        u32At(kKeyHoldTimer) = 1U;
    } else if (u32At(kKeyHoldTimer) != 0U) {
        u32At(kKeyHoldTimer) = 0U;
        svc::hu::sendKeyFrame11(0U, 0U, 0U, 0U);
    } else {
        /* no key, none pending */
    }
    S(0x4EU) = static_cast<uint8_t>(d(2U) << 1);
}

void p5Settings482() noexcept
{
    setBit(0x132U, 5U, bit(d(0U), 0U));
    setBit(0x136U, 3U, bit(d(2U), 4U));
    setBit(0x136U, 2U, bit(d(2U), 5U));
    setBit(0x136U, 1U, bit(d(1U), 0U));
    setBit(0x136U, 0U, bit(d(0U), 4U));
    setBit(0x137U, 7U, bit(d(2U), 6U));
    setBit(0x132U, 1U, ~(d(3U) >> 7));
    setBit(0x132U, 0U, bit(d(4U), 0U));
}

/* 0x53D -- 8 zones of 3 bits; d1[7:5] comes first and restarts the nearest-zone
 * tracking. */
void p5Radar53D() noexcept
{
    markRadarPresent();
    setBit(0x14U, 4U, 1U);
    S(0x5AU) = 1U;
    S(0x54U) = radarZone(static_cast<int>(d(1U) >> 5), 1);
    S(0x57U) = radarZone(static_cast<int>((d(1U) & 0x1FU) >> 2), 0);
    S(0x55U) = radarZone(static_cast<int>(d(3U) >> 5), 0);
    S(0x56U) = S(0x55U);
    S(0x50U) = radarZone(static_cast<int>(d(2U) >> 5), 0);
    S(0x53U) = radarZone(static_cast<int>((d(2U) & 0x1FU) >> 2), 0);
    S(0x51U) = radarZone(static_cast<int>((d(3U) & 0x1FU) >> 2), 0);
    S(0x52U) = S(0x51U);
}

/* 0x5B9 -- trip computer: 10-bit field, 22-bit distance (x2), 12-bit field. */
void p5Trip5B9() noexcept
{
    const uint32_t consumption = ((d(2U) << 8) | d(3U)) >> 6;
    if (consumption < 0x3FFU) {
        S(0x23U) = static_cast<uint8_t>(consumption >> 8);
        S(0x24U) = static_cast<uint8_t>(consumption);
    }
    if (((d(4U) << 8) | d(5U)) != 0xFFFFU) {
        cpu_irq_disable();
        const uint32_t distance = ((d(3U) & 0x3FU) << 16) | (d(4U) << 8) | d(5U);
        cpu_irq_enable();
        S(0x27U) = static_cast<uint8_t>(distance >> 15);
        S(0x28U) = static_cast<uint8_t>(distance >> 7);
        S(0x29U) = static_cast<uint8_t>(distance << 1);
    }
    if ((((d(6U) & 0x0FU) << 8) | d(7U)) < 0xFFFU) {
        S(0x25U) = static_cast<uint8_t>(d(6U) & 0x0FU);
        S(0x26U) = static_cast<uint8_t>(d(7U));
    }
}

/* 0x5C2 -- climate. VENDOR BUG, kept: the second (passenger) temperature goes to
 * S[0x49] again, so d0 is lost and S[0x4A] is never written. */
void p5Climate5C2() noexcept
{
    setBit(0x14U, 5U, 1U);
    if (seen(0x04U, 6U)) {
        return;
    }
    storeTemperature(0U);
    storeTemperature(1U);
    storeAirflow();
    S(0x48U) = static_cast<uint8_t>(d(3U) >> 4);
    setBit(0x43U, 6U, (S(0x48U) != 0U) ? 1U : 0U);
    setBit(0x43U, 3U, bit(d(4U), 4U));
    setField(0x43U, 0U, 2U, bit(d(4U), 6U));
    setBit(0x45U, 4U, bit(d(4U), 0U));
    setBit(0x45U, 5U, bit(d(5U), 4U));
}

void p5Frame(uint32_t id) noexcept
{
    switch (id) {
    case 0x0A6U:
        setBit(0x0DU, 4U, 1U);
        break;
    case 0x0A7U:
        setBit(0x0DU, 5U, 1U);
        break;
    case 0x0A8U:
        setBit(0x14U, 3U, 1U);
        steeringCentre2A00();
        break;
    case 0x0AAU:     /* matched, ignored */
        break;
    case 0x17CU:
        setBit(0x0EU, 2U, 1U);
        if (!seen(0x14U, 3U)) {
            steeringCentre2A00();
        }
        break;
    case 0x25BU:     /* reverse */
        setBit(0x14U, 1U, 1U);
        setBit(0x00U, 2U, ((d(0U) & 0x0CU) == 0x08U) ? 1U : 0U);
        S(0x3EU) = static_cast<uint8_t>(d(0U) & 0x0CU);
        break;
    case 0x25EU:
        setField(0x135U, 4U, 2U, (d(1U) >> 4) - 1U);
        break;
    case 0x337U:
        setBit(0x14U, 6U, 1U);
        setBit(0x44U, 4U, bit(d(2U), 0U));
        setBit(0x137U, 5U, bit(d(3U), 7U));
        setBit(0x137U, 4U, bit(d(1U), 0U));
        break;
    case 0x404U:
        p5Keys404();
        break;
    case 0x418U:
        setBit(0x137U, 6U, bit(d(3U), 1U));
        break;
    case 0x43CU:
        setBit(0x0DU, 2U, 1U);
        break;
    case 0x43EU:
        setBit(0x0DU, 3U, 1U);
        break;
    case 0x46AU:     /* illumination, doors, boot */
        setBit(0x14U, 2U, 1U);
        setBit(0x00U, 1U, bit(d(3U), 1U));
        setBit(0x0FU, 7U, bit(d(1U), 2U));
        setBit(0x0FU, 6U, bit(d(1U), 0U));
        setBit(0x0FU, 5U, bit(d(2U), 4U));
        setBit(0x0FU, 4U, bit(d(2U), 0U));
        setBit(0x0FU, 3U, bit(d(1U), 6U));
        break;
    case 0x46CU:     /* ignition */
        setBit(0x05U, 4U, 1U);
        u8At(kIgnitionOn) = static_cast<uint8_t>(d(6U) >> 7);
        S(0x3DU) = static_cast<uint8_t>(d(6U));
        setBit(0x00U, 6U, 1U);
        break;
    case 0x46EU:
        setBit(0x14U, 0U, 1U);
        S(0x3FU) = static_cast<uint8_t>(d(1U));
        break;
    case 0x46FU:
        setBit(0x136U, 5U, bit(d(7U), 4U));
        setBit(0x136U, 4U, bit(d(7U), 5U));
        break;
    case 0x47FU:     /* parking brake, settings */
        setBit(0x00U, 3U, bit(d(4U), 1U));
        setField(0x136U, 6U, 2U, d(1U) >> 2);
        switch (d(6U) & 0x70U) {
        case 0x00U: setField(0x12EU, 3U, 2U, 0U); break;
        case 0x10U: setField(0x12EU, 3U, 2U, 3U); break;
        case 0x20U: setField(0x12EU, 3U, 2U, 2U); break;
        case 0x40U: setField(0x12EU, 3U, 2U, 1U); break;
        default: break;
        }
        break;
    case 0x482U:
        p5Settings482();
        break;
    case 0x502U:
        setBit(0x135U, 7U, bit(d(4U), 5U));
        setBit(0x137U, 3U, bit(d(4U), 4U));
        break;
    case 0x517U:
        setBit(0x0DU, 0U, 1U);
        switch (d(6U) & 0x0CU) {
        case 0x04U: setField(0x135U, 2U, 2U, 2U); break;
        case 0x08U: setField(0x135U, 2U, 2U, 1U); break;
        case 0x0CU: setField(0x135U, 2U, 2U, 0U); break;
        default: break;
        }
        break;
    case 0x53DU:
        p5Radar53D();
        break;
    case 0x5B1U:
        setBit(0x12DU, 4U, bit(d(1U), 1U));
        setField(0x12CU, 5U, 3U, d(3U) - 1U);
        setField(0x12CU, 0U, 5U, d(2U) >> 3);
        break;
    case 0x5B9U:
        p5Trip5B9();
        break;
    case 0x5C2U:
        p5Climate5C2();
        break;
    case 0x5F3U:
        setBit(0x0DU, 1U, 1U);
        setBit(0x135U, 0U, bit(d(0U), 7U));
        setBit(0x135U, 1U, bit(d(2U), 7U));
        break;
    default:
        break;
    }
}

/* The three stock dispatchers share this loop, each with its own compare tree:
 * at most 20 frames per call, extended IDs (high half != 0) skipped. */
template <void (*Frame)(uint32_t)>
inline void drain() noexcept
{
    for (uint8_t n = 0U; n < kDrainPasses; ++n) {
        if (!svc::can::rxPending()) {
            return;
        }
        noteFrame();
        if (svc::can::rxIdHigh() == 0U) {
            Frame(svc::can::rxIdLow());
        }
        svc::can::rxAdvance();
    }
}

void trackNearest(int first, uint8_t level) noexcept
{
    volatile uint8_t& nearest = u8At(ram::kNearestZone);
    if (first == 1) {
        nearest = 0xFFU;
    }
    if (nearest > level) {
        nearest = level;
    }
}

}  // namespace

/* --- 0x08007A6C --- */
void decodePlatform3() noexcept { drain<p3Frame>(); }

/* --- 0x08008C94 --- */
void decodePlatform6() noexcept { drain<p6Frame>(); }

/* --- 0x0800D718 --- */
void decodePlatform5() noexcept { drain<p5Frame>(); }

/* ===========================================================================
 * Shared decoders and converters
 * ======================================================================== */

/* --- 0x08009E2C --- 0x7FF, guarded by 7F F7 .. 3A A3 and d2 == d3, d4 == d5:
 * d2 overrides illumination / reverse / parking brake; reverse also fakes a
 * rear-left radar zone. */
void decodeInjection7FF() noexcept
{
    if ((d(0U) == 0x7FU) && (d(1U) == 0xF7U) && (d(6U) == 0x3AU) && (d(7U) == 0xA3U)
        && (d(2U) == d(3U)) && (d(4U) == d(5U))) {
        setBit(0x00U, 1U, bit(d(2U), 1U));
        setBit(0x00U, 2U, bit(d(2U), 2U));
        setBit(0x00U, 3U, bit(d(2U), 3U));
        S(0x50U) = seen(0x00U, 2U) ? 2U : kZoneNone;
    }
}

/* --- 0x08009F08 --- trip computer, CAN 0x646 (platform 3) / 0x314 (6). */
void decodeTrip646() noexcept
{
    if ((d(0U) == 0x03U) && (d(1U) == 0xFFU)) {
        S(0x23U) = 0xFFU;
        S(0x24U) = 0xFFU;
    } else {
        S(0x23U) = static_cast<uint8_t>(d(0U) & 0x03U);
        S(0x24U) = static_cast<uint8_t>(d(1U));
    }

    const uint32_t distance = d(3U) + (d(2U) << 8);   /* reported x2 */
    S(0x27U) = static_cast<uint8_t>(distance >> 15);
    S(0x28U) = static_cast<uint8_t>(distance >> 7);
    S(0x29U) = static_cast<uint8_t>(distance << 1);

    if ((d(4U) == 0x7FU) && (d(5U) == 0xFFU)) {
        S(0x2DU) = 0xFFU;
        S(0x2EU) = 0xFFU;
    } else {
        S(0x2DU) = static_cast<uint8_t>(d(4U));
        S(0x2EU) = static_cast<uint8_t>(d(5U));
    }

    if ((d(6U) == 0xFFU) && ((d(7U) & 0xF0U) == 0xF0U)) {
        S(0x25U) = 0xFFU;
        S(0x26U) = 0xFFU;
    } else {
        S(0x25U) = static_cast<uint8_t>(d(6U) >> 4);
        S(0x26U) = static_cast<uint8_t>((d(6U) << 4) | (d(7U) >> 4));
    }

    S(0x2FU) = 0xFFU;
    S(0x30U) = 0xFFU;
    S(0x2BU) = 0xFFU;
    S(0x2CU) = 0xFFU;
    S(0x2AU) = 0xFFU;
}

/* --- 0x0800A068 --- */
uint8_t convertCenter120(int raw) noexcept
{
    if ((raw < 0x3C) || (raw > 0xB5)) {
        return 0xFFU;
    }
    if (raw < 0x78) {
        return static_cast<uint8_t>((((0x79 - raw) / 2) & 0xFF) | 0x80);
    }
    if (raw > 0x79) {
        return static_cast<uint8_t>((raw - 0x78) / 2);
    }
    return 0U;
}

/* --- 0x0800A0A2 --- never called. Codes 2..9 in pairs through the image's own
 * `tbb` at 0x0800A0AE (11 10 0d 0c 09 08 05 04): high code = far. */
uint8_t radarZoneWide(int raw, int first) noexcept
{
    uint8_t zone;
    uint8_t level;

    switch (raw) {
    case 8:
    case 9:  zone = 4U; level = 1U; break;
    case 6:
    case 7:  zone = 3U; level = 2U; break;
    case 4:
    case 5:  zone = 2U; level = 3U; break;
    case 2:
    case 3:  zone = 1U; level = 4U; break;
    default: zone = kZoneNone; level = 5U; break;
    }
    trackNearest(first, level);
    return zone;
}

/* --- 0x0800A0FA --- */
uint8_t radarZone(int raw, int first) noexcept
{
    uint8_t zone;
    uint8_t level;

    if (raw == 1) {
        zone = 1U; level = 4U;
    } else if (raw == 2) {
        zone = 2U; level = 3U;
    } else if (raw == 3) {
        zone = 3U; level = 2U;
    } else if (raw == 4) {
        zone = 4U; level = 1U;
    } else {
        zone = kZoneNone; level = 5U;
    }
    trackNearest(first, level);
    return zone;
}

/* --- 0x0800A170 --- every 31st call in reverse, 51st otherwise: copy the
 * steering angle into frame 0x11 (S[6:7]) and, in whole degrees with
 * one's-complement negatives, into frame 0x1A (T[6:7]). */
void updateSteeringOutput() noexcept
{
    const uint8_t limit = seen(0x00U, 2U) ? 30U : 50U;

    if (S(0x0AU) > limit) {
        S(0x0AU) = 0U;
        S(0x06U) = static_cast<uint8_t>((S(0x06U) & 0x80U) | (S(0x0BU) & 0x7FU));
        S(0x07U) = S(0x0CU);
        S(0x06U) = static_cast<uint8_t>((S(0x06U) & 0x7FU) | (S(0x0BU) & 0x80U));

        uint32_t angle = S(0x0CU);
        angle |= (S(0x0BU) & 0x7FU) << 8;
        if ((S(0x0BU) & 0x80U) != 0U) {
            angle = angle / 10U;
        } else {
            angle = 0xFFFFU - (angle / 10U);
        }
        T(0x06U) = static_cast<uint8_t>(angle >> 8);
        T(0x07U) = static_cast<uint8_t>(angle);
    } else {
        S(0x0AU) = static_cast<uint8_t>(S(0x0AU) + 1U);
    }
}

/* ===========================================================================
 * Dispatch and the 8 ms step
 * ======================================================================== */

/* --- 0x0800A148 --- */
void dispatchByPlatform() noexcept
{
    if (seen(0x05U, 4U)) {
        decodePlatform5();
    } else if (seen(0x05U, 6U)) {
        decodePlatform6();
    } else {
        decodePlatform3();
    }
}

/* --- 0x0800A216 --- runs only while the bus state is 2. */
void processDecodedState() noexcept
{
    volatile uint16_t& showTimer = ram::at<volatile uint16_t>(ram::kStateS + 0x5CU);

    /* Radar picture: a changed, non-empty set of zones shows it for 300 passes
     * (~2.4 s); reverse gear drops the timer at once. */
    if (seen(0x5BU, 3U) && (S(0x59U) == 0xEAU)) {
        if (svc::bytes::differ(&S(0x5EU), &S(0x50U), 8U)) {
            svc::bytes::copy(&S(0x5EU), &S(0x50U), 8U);
            if (svc::bytes::differ(kRadarEmpty, &S(0x50U), 8U)) {
                showTimer = 300U;
            }
        }
        if (seen(0x00U, 2U)) {
            showTimer = 0U;
        }
        if (showTimer != 0U) {
            showTimer = static_cast<uint16_t>(showTimer - 1U);
        }
        S(0x58U) = (showTimer != 0U) ? 1U : 0U;
    }

    /* Panel key auto-release. */
    if (u8At(ram::kPanelTimeout) > 1U) {
        u8At(ram::kPanelTimeout) = static_cast<uint8_t>(u8At(ram::kPanelTimeout) - 1U);
    } else if (u8At(ram::kPanelTimeout) == 1U) {
        u8At(ram::kPanelTimeout)   = 0U;
        S(ram::s_off::kPanelCode)  = 0U;
        S(ram::s_off::kPanelState) = 0U;
    } else {
        /* idle */
    }

    /* CAN TX and everything below keep running for 500 passes after ACC off. */
    if ((S(0x00U) & 1U) != 0U) {
        u32At(kTxHoldCounter) = 500U;
    } else if (u32At(kTxHoldCounter) != 0U) {
        u32At(kTxHoldCounter) = u32At(kTxHoldCounter) - 1U;
    } else {
        /* expired */
    }
    if (u32At(kTxHoldCounter) == 0U) {
        return;
    }

    if (u32At(kTxPaceCounter) != 0U) {
        u32At(kTxPaceCounter) = u32At(kTxPaceCounter) - 1U;
    } else {
        u32At(kTxPaceCounter) = 12U;
    }

    if (seen(0x05U, 4U)) {
        runTxPlatform5();
        setField(0x08U, 4U, 4U, cfg::kPlatform5);
    } else if (seen(0x05U, 6U)) {
        runTxPlatform6();
        setField(0x08U, 4U, 4U, cfg::kPlatform6);
    } else {
        runTxPlatform3();
        setField(0x08U, 4U, 4U, cfg::kPlatform3);
    }

    /* HU frame 0x24, car type: echo it (frame 0x26) and apply a change. */
    if (u8At(kRxCarType + 2U) != 0U) {
        u8At(kRxCarType + 2U) = 0U;
        S(0x85U) = u8At(kRxCarType + 1U);
        S(0x86U) = u8At(kRxCarType);
        if (u8At(kRxCarType) != u8At(kAppliedCarType)) {
            S(0x09U) = u8At(kRxCarType);
            u8At(kAppliedCarType)   = S(0x09U);
            u8At(ram::kParamLive + 4U) = S(0x09U);
            svc::params::applyFeatureFlags();
        }
    }
    S(0x09U) = u8At(ram::kParamLive + 4U);
    setBit(0x00U, 5U, bit(S(ram::s_off::kFlag134), 7U));

    /* Key 0x18 release. */
    if (u32At(kKeyHoldTimer) > 1U) {
        u32At(kKeyHoldTimer) = u32At(kKeyHoldTimer) - 1U;
    } else if (u32At(kKeyHoldTimer) == 1U) {
        S(0x02U) = 0U;
        S(0x03U) = 0U;
        u32At(kKeyHoldTimer) = 0U;
    } else {
        /* idle */
    }

    updateSteeringOutput();
    svc::hu::updateVehicleDataFrame1A();
}

/* --- 0x080075A0 --- bus state: 0 sleep requested, 1 waiting, 2 active. "Active"
 * is S[0].0, the resolved ACC output. The timer counts 100 ms units; received
 * traffic reloads it too, so a live bus holds off sleep. */
void busStateMachine() noexcept
{
    volatile uint8_t& state = u8At(ram::kBusState);
    volatile uint8_t& timer = u8At(ram::kSleepTimer);

    dispatchByPlatform();
    if (state == cfg::kBusActive) {
        processDecodedState();
    }

    switch (state) {
    case cfg::kBusDown:
        if (svc::can::busActiveFlag() == 0U) {
            svc::power::shutdownDeepSleep();                /* 0x0800331A */
            /* Reached only if the controller refused to sleep. */
            wwdg_init();
            wwdg_force_reset();                             /* 0x08002E2C */
        } else {
            state = cfg::kBusWaiting;
            timer = static_cast<uint8_t>(cfg::kSleepEnterTenths);
        }
        break;
    case cfg::kBusWaiting:
        if (svc::can::busActiveFlag() == 1U) {
            state = cfg::kBusActive;
            timer = static_cast<uint8_t>(cfg::kSleepEnterTenths);
        } else if (timer == 0U) {
            state = cfg::kBusDown;
        } else {
            /* keep waiting */
        }
        break;
    case cfg::kBusActive:
        if (svc::can::busActiveFlag() == 0U) {
            state = cfg::kBusWaiting;
            timer = static_cast<uint8_t>(cfg::kSleepTrafficTenths);
        }
        break;
    default:
        state = cfg::kBusWaiting;
        break;
    }
}

}  // namespace can
}  // namespace logic
