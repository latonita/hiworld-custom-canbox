/* ============================================================================
 * keypad.cpp -- see keypad.hpp.
 *
 * One pass, every 8 ms: scan -> rotary decode -> debounce + press type -> emit.
 *
 * kEvent carries the key number in its low nibble and the kind in the high one:
 *     0x4n  short press, on release     0x8n  long press, at 1 s
 *     0xCn  release after a long press  0x0n  plain "just pressed", ignored
 * ==========================================================================*/

#include "keypad.hpp"

#include <cstdint>

#include "head_unit.hpp"
#include "misc_helpers.hpp"
#include "ram_map.hpp"

extern "C" {
#include "hal_gpio.h"
}

namespace logic {
namespace keypad {
namespace {

using std::uint16_t;
using std::uint32_t;
using std::uint8_t;
using VByte = volatile uint8_t;

/* ---- RAM that ram_map.hpp does not name yet ------------------------------ */
constexpr std::uintptr_t kDrivePorts  = 0x2000128CU;  /* GPIO_Module*[4]        */
constexpr std::uintptr_t kReadPorts   = 0x2000129CU;  /* GPIO_Module*[3]        */
constexpr std::uintptr_t kDrivePins   = 0x200010E0U;  /* u16[4]                 */
constexpr std::uintptr_t kReadPins    = 0x200010E8U;  /* u16[3]                 */
constexpr std::uintptr_t kKeyRaw      = 0x2000115FU;  /* this scan, 0 = none    */
constexpr std::uintptr_t kKeyPrevRaw  = 0x20001160U;
constexpr std::uintptr_t kEvent       = 0x20001161U;
constexpr std::uintptr_t kRotRaw      = 0x20001162U;  /* contact 1..3, 0 = none */
constexpr std::uintptr_t kRotPrevRaw  = 0x20001163U;
constexpr std::uintptr_t kRotStable   = 0x20001164U;
constexpr std::uintptr_t kRotLast     = 0x20001165U;
constexpr std::uintptr_t kRotEvent    = 0x20001166U;  /* 0 / 10 / 11            */
constexpr std::uintptr_t kKeyHeld     = 0x20001167U;
constexpr std::uintptr_t kLastShort   = 0x20001168U;  /* written, never read here */
constexpr std::uintptr_t kPressTimer  = 0x20001169U;  /* 10 ms, 0xFF = long done */
constexpr std::uintptr_t kScanTimer   = 0x2000116AU;
constexpr std::uintptr_t kKeyLast     = 0x2000116BU;
constexpr std::uintptr_t kKeyStable   = 0x2000116CU;
constexpr std::uintptr_t kRepeatKey   = 0x2000116DU;
constexpr std::uintptr_t kRepeatFast  = 0x2000116EU;
constexpr std::uintptr_t kRepeatSlow  = 0x2000116FU;
constexpr std::uintptr_t kRotaryBlank = 0x20001278U;  /* u32, see board_io.cpp  */

constexpr uint8_t kLongPressTicks = 100U;             /* 100 * 10 ms = 1 s      */
constexpr uint8_t kLongDone       = 0xFFU;
constexpr uint8_t kScanReload     = 2U;
constexpr int     kSettleSpins    = 5;

constexpr uint8_t kKindShort   = 0x40U;
constexpr uint8_t kKindLong    = 0x80U;
constexpr uint8_t kKindRelease = 0xC0U;

constexpr uint8_t kRotaryDown = 10U;                  /* -> key code 0x0D       */
constexpr uint8_t kRotaryUp   = 11U;                  /* -> key code 0x0E       */

constexpr unsigned kKeyRows      = 3U;
constexpr unsigned kRotaryRow    = 3U;
constexpr unsigned kColumns      = 3U;

inline VByte& byteAt(std::uintptr_t a) noexcept { return ram::at<VByte>(a); }

inline GPIO_Module* portAt(std::uintptr_t table, unsigned i) noexcept
{
    return ram::at<GPIO_Module*>(table + (i * 4U));
}

inline uint16_t pinAt(std::uintptr_t table, unsigned i) noexcept
{
    return ram::at<uint16_t>(table + (i * 2U));
}

inline void drive(unsigned row, int level) noexcept
{
    gpio_write_pin(portAt(kDrivePorts, row), pinAt(kDrivePins, row), level);
}

inline bool columnHigh(unsigned col) noexcept
{
    return gpio_read_pin(portAt(kReadPorts, col), pinAt(kReadPins, col)) != 0;
}

/* --- 0x0800AA4A keypad_matrix_scan --- the last contact found wins. */
void scan() noexcept
{
    for (unsigned row = 0U; row < kKeyRows; ++row) {
        drive(row, 1);
        svc::delay::busyLong(kSettleSpins);
        for (unsigned col = 0U; col < kColumns; ++col) {
            if (columnHigh(col)) {
                /* Keys 2 and 3 together read as key 5. */
                if ((byteAt(kKeyRaw) == 2U) && (row == 0U) && (col == 2U)) {
                    byteAt(kKeyRaw) = 5U;
                } else {
                    byteAt(kKeyRaw) = static_cast<uint8_t>((row * 3U) + col + 1U);
                }
            }
        }
        drive(row, 0);
    }

    drive(kRotaryRow, 1);
    svc::delay::busyLong(kSettleSpins);
    for (unsigned col = 0U; col < kColumns; ++col) {
        if (columnHigh(col)) {
            byteAt(kRotRaw) = static_cast<uint8_t>(col + 1U);
        }
    }
    drive(kRotaryRow, 0);
}

/* --- 0x0800AB0A keypad_rotary_decode --- two equal scans, then direction from
 * the contact order 1 -> 2 -> 3 -> 1. kRotEvent is left alone while the scans
 * differ or no contact is closed. */
void decodeRotary() noexcept
{
    if (byteAt(kRotRaw) != byteAt(kRotPrevRaw)) {
        byteAt(kRotPrevRaw) = byteAt(kRotRaw);
        return;
    }

    byteAt(kRotStable) = byteAt(kRotRaw);
    if (byteAt(kRotStable) == 0U) {
        return;
    }

    if (byteAt(kRotStable) == byteAt(kRotLast)) {
        byteAt(kRotEvent) = 0U;
    } else {
        /* "Up" means the previous contact was the one before this. */
        switch (byteAt(kRotStable)) {
        case 1U:
            byteAt(kRotEvent) = (byteAt(kRotLast) == 3U) ? kRotaryUp : kRotaryDown;
            break;
        case 2U:
            byteAt(kRotEvent) = (byteAt(kRotLast) == 1U) ? kRotaryUp : kRotaryDown;
            break;
        case 3U:
            byteAt(kRotEvent) = (byteAt(kRotLast) == 2U) ? kRotaryUp : kRotaryDown;
            break;
        default:
            break;
        }
    }
    byteAt(kRotLast) = byteAt(kRotStable);
}

/* --- 0x0800ABAE keypad_debounce_press_type --- */
void debounce() noexcept
{
    if (byteAt(kKeyRaw) != byteAt(kKeyPrevRaw)) {
        byteAt(kKeyPrevRaw) = byteAt(kKeyRaw);
        return;
    }

    byteAt(kEvent)     = byteAt(kKeyRaw);
    byteAt(kKeyStable) = byteAt(kKeyRaw);

    if ((byteAt(kKeyStable) != byteAt(kKeyLast)) && (byteAt(kKeyStable) != 0U)) {
        byteAt(kKeyHeld) = byteAt(kKeyStable);
    }

    /* Fresh press: start the long-press countdown. */
    if ((byteAt(kPressTimer) == 0U) && (byteAt(kKeyLast) == 0U)
        && (byteAt(kKeyStable) != 0U)) {
        byteAt(kPressTimer) = kLongPressTicks;
    }

    /* Still held: one long-press event when the countdown ends. */
    if ((byteAt(kKeyStable) == byteAt(kKeyLast)) && (byteAt(kKeyStable) != 0U)) {
        if (byteAt(kPressTimer) == 0U) {
            byteAt(kEvent)      = static_cast<uint8_t>(byteAt(kKeyLast) | kKindLong);
            byteAt(kPressTimer) = kLongDone;
        } else {
            byteAt(kEvent) = 0U;
        }
    }

    /* Released. */
    if ((byteAt(kKeyLast) != 0U) && (byteAt(kKeyStable) == 0U)) {
        if ((byteAt(kPressTimer) == kLongDone) || (byteAt(kPressTimer) == 0U)) {
            byteAt(kEvent) = static_cast<uint8_t>(byteAt(kKeyLast) | kKindRelease);
        } else {
            byteAt(kEvent)     = static_cast<uint8_t>(byteAt(kKeyLast) | kKindShort);
            byteAt(kLastShort) = static_cast<uint8_t>(byteAt(kKeyLast) | kKindShort);
        }
        byteAt(kPressTimer) = 0U;
        byteAt(kKeyHeld)    = 0U;
    }

    byteAt(kKeyLast) = byteAt(kKeyStable);
}

/* 0x0800AC98, sent at once. Every stock call site also loads a kind (r0) and a
 * raw code (r1) that the callee ignores; `raw` is kept here as the record. */
inline void send(uint8_t raw, uint8_t code) noexcept
{
    (void)raw;
    svc::hu::sendKeyFrame(code, 1U);
}

inline uint8_t eventKind() noexcept
{
    return static_cast<uint8_t>(byteAt(kEvent) & 0xF0U);
}

/* Keys with a short and a long form and nothing on release. */
inline void emitPlain(uint8_t rawShort, uint8_t rawLong, uint8_t code) noexcept
{
    if (eventKind() == kKindShort) {
        send(rawShort, code);
    } else if (eventKind() == kKindLong) {
        send(rawLong, code);
    } else {
        /* nothing on press or release */
    }
}

/* Keys that also arm the (dead) auto-repeat while held. */
inline void emitRepeating(uint8_t key, uint8_t rawShort, uint8_t rawLong,
                          uint8_t code) noexcept
{
    if (eventKind() == kKindShort) {
        send(rawShort, code);
    } else if (eventKind() == kKindLong) {
        send(rawLong, code);
        byteAt(kRepeatKey) = key;
    } else if (eventKind() == kKindRelease) {
        byteAt(kRepeatKey) = 0U;
    } else {
        /* nothing on press */
    }
}

/* --- 0x0800ACBA keypad_emit_key_events --- */
void emit() noexcept
{
    if ((byteAt(kRotEvent) == 0U) && (byteAt(kEvent) == 0U)
        && (byteAt(kKeyHeld) == 0U)) {
        ram::at<VByte>(ram::kStateS + 2U) = 0U;     /* key code  */
        ram::at<VByte>(ram::kStateS + 3U) = 0U;     /* key state */
        return;
    }

    if ((byteAt(kRotEvent) != 0U)
        && (ram::at<volatile uint32_t>(kRotaryBlank) == 0U)) {
        switch (byteAt(kRotEvent)) {
        case kRotaryDown:
            send(0x41U, 0x0DU);
            break;
        case kRotaryUp:
            send(0x01U, 0x0EU);
            break;
        default:
            break;
        }
    }

    if (byteAt(kEvent) == 0U) {
        return;
    }
    switch (byteAt(kEvent) & 0x0FU) {
    case 1U: emitPlain(0x00U, 0x00U, 0x0FU);         break;
    case 2U: emitRepeating(2U, 0x03U, 0x43U, 0x01U); break;
    case 3U: emitRepeating(3U, 0x04U, 0x44U, 0x02U); break;
    case 4U: emitPlain(0x01U, 0x81U, 0x04U);         break;
    case 5U: emitPlain(0x05U, 0x85U, 0x03U);         break;
    case 6U: emitPlain(0x02U, 0x82U, 0x11U);         break;
    case 7U: emitRepeating(7U, 0x08U, 0x48U, 0x08U); break;
    case 8U: emitPlain(0x06U, 0x86U, 0x07U);         break;
    case 9U: emitRepeating(9U, 0x07U, 0x47U, 0x09U); break;
    default:                                         break;
    }
}

/* One repeat channel: send when `counter` has reached `limit`, else count. */
inline void repeatStep(std::uintptr_t counter, uint8_t limit, uint8_t raw,
                       uint8_t code) noexcept
{
    if (byteAt(counter) == limit) {
        byteAt(counter) = 0U;
        send(raw, code);
    } else {
        byteAt(counter) = static_cast<uint8_t>(byteAt(counter) + 1U);
    }
}

}  // namespace

/* --- 0x0800A99C keypad_matrix_init --- */
void init() noexcept
{
    gpio_init_pin(GPIOB, GPIO_PIN(0), GPIO_MODE_OUTPUT_PP);
    gpio_init_pin(GPIOB, GPIO_PIN(1), GPIO_MODE_OUTPUT_PP);
    gpio_init_pin(GPIOA, GPIO_PIN(4), GPIO_MODE_OUTPUT_PP);
    gpio_init_pin(GPIOA, GPIO_PIN(5), GPIO_MODE_OUTPUT_PP);

    gpio_write_pin(GPIOB, GPIO_PIN(0), 0);
    gpio_write_pin(GPIOB, GPIO_PIN(1), 0);
    gpio_write_pin(GPIOA, GPIO_PIN(4), 0);
    gpio_write_pin(GPIOA, GPIO_PIN(5), 0);

    gpio_init_pin(GPIOB, GPIO_PIN(11), GPIO_MODE_INPUT);
    gpio_init_pin(GPIOA, GPIO_PIN(7), GPIO_MODE_INPUT);
    gpio_init_pin(GPIOA, GPIO_PIN(1), GPIO_MODE_INPUT);

    /* The stock image keeps the wiring in RAM and fills it here. */
    GPIO_Module** const drivePorts = &ram::at<GPIO_Module*>(kDrivePorts);
    drivePorts[0] = GPIOB;
    drivePorts[1] = GPIOB;
    drivePorts[2] = GPIOA;
    drivePorts[3] = GPIOA;

    uint16_t* const drivePins = &ram::at<uint16_t>(kDrivePins);
    drivePins[0] = 0x0001U;
    drivePins[1] = 0x0002U;
    drivePins[2] = 0x0010U;
    drivePins[3] = 0x0020U;

    GPIO_Module** const readPorts = &ram::at<GPIO_Module*>(kReadPorts);
    readPorts[0] = GPIOB;
    readPorts[1] = GPIOA;
    readPorts[2] = GPIOA;

    uint16_t* const readPins = &ram::at<uint16_t>(kReadPins);
    readPins[0] = 0x0800U;
    readPins[1] = 0x0080U;
    readPins[2] = 0x0002U;
}

/* --- 0x0800B08E keypad_service --- */
void service() noexcept
{
    byteAt(kKeyRaw) = 0U;
    byteAt(kRotRaw) = 0U;

    /* The stock test is `(scanTimer == 0) | 1`: the timer is read, but the scan
     * runs on every pass whatever it holds. */
    const uint8_t remaining = byteAt(kScanTimer);
    (void)remaining;
    byteAt(kScanTimer) = kScanReload;

    scan();
    decodeRotary();
    debounce();
    emit();
}

/* --- 0x0800B0C4 keypad_timers_tick_10ms --- */
void timersTick10ms() noexcept
{
    if ((byteAt(kPressTimer) != kLongDone) && (byteAt(kPressTimer) > 0U)) {
        byteAt(kPressTimer) = static_cast<uint8_t>(byteAt(kPressTimer) - 1U);
    }
    if (byteAt(kScanTimer) > 0U) {
        byteAt(kScanTimer) = static_cast<uint8_t>(byteAt(kScanTimer) - 1U);
    }
}

/* --- 0x0800AFD8 --- */
void repeatHeldKey() noexcept
{
    switch (byteAt(kRepeatKey)) {
    case 2U: repeatStep(kRepeatFast, 2U, 0x43U, 0x01U); break;
    case 3U: repeatStep(kRepeatFast, 2U, 0x44U, 0x02U); break;
    case 7U: repeatStep(kRepeatSlow, 5U, 0x48U, 0x08U); break;
    case 9U: repeatStep(kRepeatSlow, 5U, 0x47U, 0x09U); break;
    default:                                            break;
    }
}

}  // namespace keypad
}  // namespace logic
