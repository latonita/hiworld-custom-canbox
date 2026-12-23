/* ============================================================================
 * board_io.cpp -- see board_io.hpp.
 *
 * State is read and written through volatile lvalues at the stock addresses:
 * the stock compiler reloads every one of these bytes at each use, and several
 * of them are shared with the TIM2 interrupt.
 * ==========================================================================*/

#include "board_io.hpp"

#include <cstdint>

#include "ram_map.hpp"

extern "C" {
#include "hal_exti.h"
#include "hal_gpio.h"
#include "hal_nvic.h"
}

namespace svc {
namespace io {
namespace {

using std::uint32_t;
using std::uint8_t;
using VByte = volatile uint8_t;

/* ---- RAM that ram_map.hpp does not name yet ------------------------------ */
constexpr std::uintptr_t kAccFromCan    = 0x20001172U;  /* CAN decode says ACC on   */
constexpr std::uintptr_t kAccLatch      = 0x20001174U;  /* latched CAN ACC          */
constexpr std::uintptr_t kAccHardwired  = 0x2000117CU;  /* last PA11 level          */
constexpr std::uintptr_t kRotaryBlank   = 0x20001278U;  /* u32, 8 ms ticks          */
constexpr std::uintptr_t kBuzzerPhase   = 0x20001152U;  /* 10 ms ticks              */
constexpr std::uintptr_t kBuzzerPeriod  = 0x20001153U;  /* 0xFF = silent            */
constexpr std::uintptr_t kFrontRadarFit = 0x20000F01U;  /* 0xEA once front seen;
                                                          * NOT zeroed at start-up  */

constexpr uint32_t kRotaryBlankTicks = 300U;            /* 300 * 8 ms = 2.4 s       */
constexpr uint8_t  kRadarFitted      = 0xEAU;
constexpr uint8_t  kZoneEmpty        = 0xFFU;
constexpr uint8_t  kBuzzerSilent     = 0xFFU;
constexpr uint8_t  kBuzzerOnTicks    = 0x1FU;           /* high while phase < 31    */

/* PA lines */
constexpr uint32_t kPinIllum   = GPIO_PIN(9);
constexpr uint32_t kPinBrake   = GPIO_PIN(10);
constexpr uint32_t kPinAccIn   = GPIO_PIN(11);
constexpr uint32_t kPinRevA    = GPIO_PIN(12);
/* PB lines */
constexpr uint32_t kPinRevB    = GPIO_PIN(4);
constexpr uint32_t kPinAccOut  = GPIO_PIN(6);
constexpr uint32_t kPinBuzzerA = GPIO_PIN(7);
constexpr uint32_t kPinCanRx   = GPIO_PIN(8);
constexpr uint32_t kPinBuzzerB = GPIO_PIN(14);

/* 0x10110000: input + EXTI interrupt on the rising edge. */
constexpr uint32_t kModeExtiRising =
    GPIO_MODE_INPUT | GPIO_MODE_EXTI | GPIO_MODE_EXTI_IT | GPIO_MODE_EXTI_RISING;

constexpr uint32_t kPriorityGroup = 0x500U;

inline VByte& byteAt(std::uintptr_t a) noexcept { return ram::at<VByte>(a); }
inline VByte& s(unsigned off) noexcept { return ram::at<VByte>(ram::kStateS + off); }

inline bool bit(uint8_t v, unsigned n) noexcept { return ((v >> n) & 1U) != 0U; }

inline void setBuzzer(int level) noexcept
{
    gpio_write_pin(GPIOB, kPinBuzzerA, level);
    gpio_write_pin(GPIOB, kPinBuzzerB, level);
}

inline void takeNearer(unsigned zone) noexcept
{
    VByte& nearest = byteAt(ram::kNearestZone);
    if (s(zone) < nearest) {
        nearest = s(zone);
    }
}

/* Mirror ACC inputs into S[4], resolve the latched ACC output into S[0].0. */
void resolveAcc() noexcept
{
    s(4U) = static_cast<uint8_t>((s(4U) & 0xFBU) | ((byteAt(kAccFromCan) & 1U) << 2));
    s(4U) = static_cast<uint8_t>((s(4U) & 0xF7U) | ((byteAt(kAccHardwired) & 1U) << 3));

    byteAt(kAccHardwired) = (gpio_read_pin(GPIOA, kPinAccIn) != 0) ? 1U : 0U;

    /* CAN ACC sets the latch; it only drops once CAN ACC is off AND a front door
     * (S[F].7/.6), the idle timeout (S[0].7) or S[0].6 says so. */
    if (byteAt(kAccFromCan) != 0U) {
        byteAt(kAccLatch) = 1U;
        ram::at<volatile uint32_t>(ram::kIdleCounter) = 0U;
        s(0U) = static_cast<uint8_t>(s(0U) & 0x7FU);
    } else if (bit(s(0x0FU), 7U) || bit(s(0x0FU), 6U)
               || bit(s(0U), 7U) || bit(s(0U), 6U)) {
        byteAt(kAccLatch) = 0U;
    } else {
        /* latch holds */
    }

    /* Rotary events are blanked for 2.4 s after ACC comes on. */
    volatile uint32_t& blank = ram::at<volatile uint32_t>(kRotaryBlank);
    if ((byteAt(kAccFromCan) == 0U) && (byteAt(kAccHardwired) == 0U)) {
        blank = kRotaryBlankTicks;
    } else if (blank != 0U) {
        blank = blank - 1U;
    } else {
        /* already expired */
    }

    if ((byteAt(kAccLatch) == 0U) && (byteAt(kAccHardwired) == 0U)) {
        s(0U) = static_cast<uint8_t>(s(0U) & 0xFEU);
    } else {
        s(0U) = static_cast<uint8_t>(s(0U) | 0x01U);
    }

    /* Both raw inputs off also cancels the forced camera. */
    if ((byteAt(kAccFromCan) == 0U) && (byteAt(kAccHardwired) == 0U)) {
        s(0U) = static_cast<uint8_t>(s(0U) & 0xEFU);
    }
}

/* Buzzer repeat period, 10 ms ticks, from the nearest radar zone. With 30 the
 * phase never passes the on-time, i.e. a continuous tone. */
uint8_t periodForZone(uint8_t zone) noexcept
{
    if (zone >= 5U) { return kBuzzerSilent; }     /* includes 0xFF = no zone */
    if (zone == 4U) { return 30U; }
    if (zone == 3U) { return 50U; }
    if (zone == 2U) { return 80U; }
    return 120U;
}

/* 0x0800A748..0x0800A964: the parking buzzer half of the task. */
void updateBuzzer() noexcept
{
    VByte& fitted = byteAt(kFrontRadarFit);

    /* Any front zone ever reported marks the front radar as fitted. */
    if ((fitted != kRadarFitted)
        && ((s(0x54U) != kZoneEmpty) || (s(0x57U) != kZoneEmpty)
            || (s(0x55U) != kZoneEmpty) || (s(0x56U) != kZoneEmpty))) {
        fitted = kRadarFitted;
    }
    s(0x59U) = fitted;

    /* S[5B].2 mirrors the "parking sound" setting S[134].7. */
    s(0x5BU) = static_cast<uint8_t>((s(0x5BU) & 0xFBU) | ((s(0x134U) >> 7) << 2));

    /* ACC on, and either in reverse or (sound enabled and front radar fitted). */
    const bool active = bit(s(0U), 0U)
        && (bit(s(0U), 2U) || (bit(s(0x5BU), 2U) && (s(0x59U) == kRadarFitted)));

    if (!active) {
        s(0x5BU) = static_cast<uint8_t>(s(0x5BU) | 0xF0U);
        setBuzzer(0);
        return;
    }

    VByte& nearest = byteAt(ram::kNearestZone);
    nearest = s(0x50U);
    takeNearer(0x51U);
    takeNearer(0x52U);
    takeNearer(0x53U);
    takeNearer(0x55U);      /* 0x54 is skipped in the stock image */
    takeNearer(0x56U);
    takeNearer(0x57U);

    s(0x5BU) = static_cast<uint8_t>((s(0x5BU) & 0x0FU) | (nearest << 4));

    VByte& period = byteAt(kBuzzerPeriod);
    period = periodForZone(nearest);

    if (period == kBuzzerSilent) {
        setBuzzer(0);
    } else {
        /* The phase is re-read per pin: the 10 ms tick can move it between. */
        gpio_write_pin(GPIOB, kPinBuzzerA, (byteAt(kBuzzerPhase) < kBuzzerOnTicks) ? 1 : 0);
        gpio_write_pin(GPIOB, kPinBuzzerB, (byteAt(kBuzzerPhase) < kBuzzerOnTicks) ? 1 : 0);
    }
}

/* The common tail of the two wake set-ups. */
void armWake(uint8_t irqn, GPIO_Module* port, uint32_t pin, uint32_t mode,
             uint32_t portSel, uint32_t line, uint32_t trigger) noexcept
{
    nvic_set_priority_grouping(kPriorityGroup);
    nvic_init(irqn, 0U, 0U, 1);
    gpio_init_pin(port, pin, mode);
    exti_set_line_source(portSel, line);
    exti_line_init(EXTI_LINE(line), EXTI_MODE_INTERRUPT, trigger, 1);
}

}  // namespace

/* --- 0x0800A434 gpio_static_init_a --- */
void statusLinesInit() noexcept
{
    gpio_init_pin(GPIOA, kPinAccIn, GPIO_MODE_INPUT);

    /* Unlike the Jeep, each line becomes an output BEFORE it is driven low. */
    gpio_init_pin(GPIOA, kPinRevA, GPIO_MODE_OUTPUT_PP);
    gpio_write_pin(GPIOA, kPinRevA, 0);
    gpio_init_pin(GPIOA, kPinBrake, GPIO_MODE_OUTPUT_PP);
    gpio_write_pin(GPIOA, kPinBrake, 0);
    gpio_init_pin(GPIOA, kPinIllum, GPIO_MODE_OUTPUT_PP);
    gpio_write_pin(GPIOA, kPinIllum, 0);

    gpio_init_pin(GPIOB, kPinAccOut, GPIO_MODE_OUTPUT_PP);
    gpio_write_pin(GPIOB, kPinAccOut, 0);
    gpio_init_pin(GPIOB, kPinBuzzerA, GPIO_MODE_OUTPUT_PP);
    gpio_write_pin(GPIOB, kPinBuzzerA, 0);
    gpio_init_pin(GPIOB, kPinBuzzerB, GPIO_MODE_OUTPUT_PP);
    gpio_write_pin(GPIOB, kPinBuzzerB, 0);
    gpio_init_pin(GPIOB, kPinRevB, GPIO_MODE_OUTPUT_PP);
    gpio_write_pin(GPIOB, kPinRevB, 0);
}

/* --- 0x0800A4D8 gpio_sleep_config --- outputs low, every other used pin to
 * plain input. PB6 (ACC output) is not touched. */
void statusLinesShutdown() noexcept
{
    gpio_write_pin(GPIOA, kPinRevA, 0);
    gpio_write_pin(GPIOA, kPinIllum, 0);
    gpio_write_pin(GPIOA, kPinBrake, 0);
    gpio_write_pin(GPIOB, kPinRevB, 0);
    gpio_write_pin(GPIOB, kPinBuzzerA, 0);
    gpio_write_pin(GPIOB, kPinBuzzerB, 0);

    /* key matrix */
    gpio_init_pin(GPIOB, GPIO_PIN(0), GPIO_MODE_INPUT);
    gpio_init_pin(GPIOB, GPIO_PIN(1), GPIO_MODE_INPUT);
    gpio_init_pin(GPIOA, GPIO_PIN(4), GPIO_MODE_INPUT);
    gpio_init_pin(GPIOA, GPIO_PIN(5), GPIO_MODE_INPUT);
    gpio_init_pin(GPIOB, GPIO_PIN(11), GPIO_MODE_INPUT);
    gpio_init_pin(GPIOA, GPIO_PIN(7), GPIO_MODE_INPUT);
    gpio_init_pin(GPIOA, GPIO_PIN(1), GPIO_MODE_INPUT);
    /* USART2 */
    gpio_init_pin(GPIOA, GPIO_PIN(3), GPIO_MODE_INPUT);
    gpio_init_pin(GPIOA, GPIO_PIN(2), GPIO_MODE_INPUT);
    /* CAN, and two pins this firmware never uses */
    gpio_init_pin(GPIOB, GPIO_PIN(8), GPIO_MODE_INPUT);
    gpio_init_pin(GPIOB, GPIO_PIN(9), GPIO_MODE_INPUT);
    gpio_init_pin(GPIOB, GPIO_PIN(12), GPIO_MODE_INPUT);
    gpio_init_pin(GPIOB, GPIO_PIN(13), GPIO_MODE_INPUT);
}

/* --- 0x0800A5AC gpio_write_status_lines --- the 8 ms output task. */
void writeStatusLines() noexcept
{
    resolveAcc();

    gpio_write_pin(GPIOB, kPinAccOut, s(0U) & 1U);

    const bool reverse = bit(s(0U), 2U) || (s(0x6DU) != 0U) || bit(s(0U), 4U);
    gpio_write_pin(GPIOA, kPinRevA, reverse ? 1 : 0);
    gpio_write_pin(GPIOB, kPinRevB, reverse ? 1 : 0);

    gpio_write_pin(GPIOA, kPinIllum, (s(0U) >> 1) & 1U);

    /* S[10].0 and S[10].5 both set forces the parking-brake line low. */
    if (bit(s(0x10U), 0U) && bit(s(0x10U), 5U)) {
        gpio_write_pin(GPIOA, kPinBrake, 0);
    } else {
        gpio_write_pin(GPIOA, kPinBrake, (s(0U) >> 3) & 1U);
    }

    updateBuzzer();
}

/* --- 0x0800A966 park_buzzer_phase_tick_10ms --- counts 0..period inclusive. */
void buzzerPhaseTick10ms() noexcept
{
    VByte& phase = byteAt(kBuzzerPhase);

    if (phase < byteAt(kBuzzerPeriod)) {
        phase = static_cast<uint8_t>(phase + 1U);
    } else {
        phase = 0U;
    }
}

/* --- 0x08003242 exti8_can_rx_wake_setup --- */
void configureCanRxWake() noexcept
{
    armWake(static_cast<uint8_t>(EXTI9_5_IRQn), GPIOB, kPinCanRx,
            GPIO_MODE_INPUT_EXTI_IT_FALLING, AFIO_EXTI_PORT_B, 8U, EXTI_TRIG_FALLING);
}

/* --- 0x0800329C exti11_acc_wake_setup --- */
void configureAccWake() noexcept
{
    armWake(static_cast<uint8_t>(EXTI15_10_IRQn), GPIOA, kPinAccIn,
            kModeExtiRising, AFIO_EXTI_PORT_A, 11U, EXTI_TRIG_RISING);
}

}  // namespace io
}  // namespace svc
