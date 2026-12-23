/* ============================================================================
 * main_loop.cpp -- main @0x0800B478 (ANALYSIS.md 4.1, 4.2).
 *
 * Reached from app/startup/startup.c. Runs on the bootloader's vector table
 * and stack and never returns.
 *
 * Unlike the Jeep there is no bus search: CAN comes up once at 500 kbit/s and
 * the box goes straight into the superloop. Of the scheduler's ten cadence
 * flags only two are consumed, /8 and /1024.
 *
 * The bus state machine, including the decision to sleep, runs inside
 * logic::can::busStateMachine(); it ends in svc::power::shutdownDeepSleep().
 * ==========================================================================*/

#include <cstdint>

#include "app_config.hpp"
#include "board_io.hpp"
#include "can_bus.hpp"
#include "can_decode.hpp"
#include "head_unit.hpp"
#include "keypad.hpp"
#include "misc_helpers.hpp"
#include "param_store.hpp"
#include "ram_map.hpp"
#include "scheduler.hpp"
#include "soft_clock.hpp"

extern "C" {
#include "hal_cpu.h"
#include "hal_rcc.h"
#include "hal_wwdg.h"
}

namespace {

using std::uint32_t;
using std::uint8_t;

/* RAM that ram_map.hpp does not name yet; see board_io.cpp. */
constexpr std::uintptr_t kRotaryBlank      = 0x20001278U;
constexpr uint32_t       kRotaryBlankTicks = 300U;

constexpr int     kBootDelayMs  = 100;
constexpr uint8_t kIdleTimeout  = 0x80U;    /* S[0].7: lets the ACC latch drop */

/* --- 0x080032F6 tim2_sched_nvic_init --- the bus prescalers come first, since
 * TIM2's reload value assumes PCLK1 is already divided. */
void startTimeBase() noexcept
{
    rcc_set_bus_prescalers_div4();
    svc::sched::start();                        /* 0x080027FC */
    rcc_apb1_periph_clock(RCC_APB1_PWR, 1);
}

void task8ms() noexcept
{
    svc::clock::blinkEdgeDetect();              /* 0x08007798 */
    logic::keypad::service();                   /* 0x0800B08E */
    svc::can::txDrain();                        /* 0x080074BC */
    logic::can::busStateMachine();              /* 0x080075A0 */
    svc::io::writeStatusLines();                /* 0x0800A5AC */
    svc::hu::rxTxService();                     /* 0x0800BCA2 */
}

void task1024ms() noexcept
{
    svc::params::save();                        /* 0x08002D4C */

    /* About 61 minutes after CAN ACC was last seen on (writeStatusLines()
     * clears the counter while it is), allow the latched ACC output to drop. */
    volatile uint32_t& idle = ram::at<volatile uint32_t>(ram::kIdleCounter);
    if (idle < cfg::kIdleDropPasses) {
        idle = idle + 1U;
    } else {
        volatile uint8_t& flags =
            ram::at<volatile uint8_t>(ram::kStateS + ram::s_off::kFlags0);
        flags = static_cast<uint8_t>(flags | kIdleTimeout);
    }
}

}  // namespace

/* --- 0x0800B478 --- */
int main()
{
    cpu_irq_disable();

    svc::params::load();                        /* 0x08002DC2 */
    svc::delay::ms(kBootDelayMs);
    startTimeBase();                            /* 0x080032F6 */
    svc::delay::ms(kBootDelayMs);
    wwdg_init();                                /* 0x08002DF2 */
    svc::clock::init();                         /* 0x0800781A */
    svc::io::statusLinesInit();                 /* 0x0800A434 */
    svc::can::init();                           /* 0x08007474 */
    logic::keypad::init();                      /* 0x0800A99C */
    svc::hu::init();                            /* 0x0800B564 */
    ram::at<volatile uint32_t>(kRotaryBlank) = kRotaryBlankTicks;

    cpu_irq_enable();

    for (;;) {
        wwdg_kick();

        if (svc::sched::takeMed()) {            /* stock flag 0x20001119 */
            task8ms();
        }
        if (svc::sched::takeSlow()) {           /* stock flag 0x20001120 */
            task1024ms();
        }
    }
}
