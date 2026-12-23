/* ============================================================================
 * interrupts.cpp -- the core's hardware entry points.
 *
 * This image has no vector table: the bootloader's vectors land in the fixed
 * veneer array of app/startup/crt0.S, and each veneer does `bl <handler>` by
 * SYMBOL NAME. The names below are therefore an ABI: extern "C", exact
 * spelling. A mangled name links cleanly and leaves crt0.S's weak trap in
 * place, which then records a 2xx code in the fatal-error byte.
 *
 * CAN_RX0_IRQHandler (0x08002F24) and USART2_IRQHandler (0x08003024) live with
 * their own units.
 * ==========================================================================*/

#include <cstdint>

#include "app_config.hpp"
#include "board_io.hpp"
#include "can_bus.hpp"
#include "keypad.hpp"
#include "power.hpp"
#include "ram_map.hpp"
#include "scheduler.hpp"
#include "soft_clock.hpp"

extern "C" {
#include "hal_exti.h"
#include "hal_tim.h"
#include "hal_wwdg.h"
#include "n32l406_hw.h"
}

namespace {

using VByte = volatile std::uint8_t;

/* n32l406_hw.h has no TIM3. */
inline TIM_Module* tim3() noexcept { return reinterpret_cast<TIM_Module*>(0x40000400U); }

/* RAM that ram_map.hpp does not name yet. */
constexpr std::uintptr_t kTickDiv10ms    = 0x20001000U;
constexpr std::uintptr_t kTickDiv100ms   = 0x20001001U;
constexpr std::uintptr_t kTickDiv1s      = 0x20001002U;
constexpr std::uintptr_t kFatalErrorCode = 0x20001003U;

constexpr std::uint8_t kFatalExti15_10 = 0x94U;   /* 148, stock */

constexpr std::uint32_t kLineCanRx = EXTI_LINE(8);
constexpr std::uint32_t kLineAcc   = EXTI_LINE(11);

inline VByte& byteAt(std::uintptr_t a) noexcept { return ram::at<VByte>(a); }

}  // namespace

extern "C" {

/* --- 0x08002E68 fatal_error_reset --- leave the reason at 0x20001003, then
 * reset through the watchdog. */
void fatal_error_reset(std::uint8_t code)
{
    for (;;) {
        byteAt(kFatalErrorCode) = code;
        wwdg_init();
        wwdg_force_reset();
    }
}

/* --- 0x08002F30 --- EXTI5..9; only line 8 (PB8 = CAN_RX) is ever armed, just
 * before STOP. The box does not resume, it resets. */
void EXTI9_5_IRQHandler(void)
{
    if (exti_get_it_status(kLineCanRx) != 0) {
        exti_clear_it_pending(kLineCanRx);
        fatal_error_reset(svc::power::kFatalExti9_5);
    }
}

/* --- 0x08002F64 --- the 1 ms time base and its 10 / 100 ms / 1 s dividers.
 * The stock image also calls two empty hooks: first in the 10 ms branch
 * (0x0800A40A) and last in the 100 ms branch. */
void TIM2_IRQHandler(void)
{
    if (tim_get_it_status(TIM2, TIM_INT_UPDATE) == 0) {
        return;
    }
    tim_clear_it_pending(TIM2, TIM_INT_UPDATE);

    svc::sched::onMillisecond();                    /* 1 ms   */

    byteAt(kTickDiv10ms) = static_cast<std::uint8_t>(byteAt(kTickDiv10ms) + 1U);
    if (byteAt(kTickDiv10ms) >= cfg::kDiv10ms) {
        byteAt(kTickDiv10ms) = 0U;
        svc::io::buzzerPhaseTick10ms();             /* 0x0800A966 */
        logic::keypad::timersTick10ms();            /* 0x0800B0C4 */
        byteAt(kTickDiv100ms) = static_cast<std::uint8_t>(byteAt(kTickDiv100ms) + 1U);
    }
    if (byteAt(kTickDiv100ms) >= cfg::kDiv100ms) {
        byteAt(kTickDiv100ms) = 0U;
        svc::clock::tick();                         /* 0x0800782E */
        svc::can::timersTick();                     /* 0x08007752 */
        byteAt(kTickDiv1s) = static_cast<std::uint8_t>(byteAt(kTickDiv1s) + 1U);
    }
    if (byteAt(kTickDiv1s) >= cfg::kDiv1s) {
        byteAt(kTickDiv1s) = 0U;                    /* nothing runs at 1 s */
    }
}

/* --- 0x08002FDE --- acknowledge only; nothing in this image starts TIM3. */
void TIM3_IRQHandler(void)
{
    if (tim_get_it_status(tim3(), TIM_INT_UPDATE) != 0) {
        tim_clear_it_pending(tim3(), TIM_INT_UPDATE);
    }
}

/* --- 0x08003032 --- EXTI10..15; only line 11 (PA11 = ACC) is ever armed. */
void EXTI15_10_IRQHandler(void)
{
    if (exti_get_it_status(kLineAcc) != 0) {
        exti_clear_it_pending(kLineAcc);
        fatal_error_reset(kFatalExti15_10);
    }
}

}  // extern "C"
