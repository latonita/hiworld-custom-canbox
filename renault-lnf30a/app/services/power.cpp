/* ============================================================================
 * power.cpp -- see power.hpp, whose prose still describes the Jeep in places.
 *
 * What differs on the LNF30A:
 *   - two wake sources instead of one: PA11 (ACC) rising and PB8 (CAN RX)
 *     falling;
 *   - the transceiver standby pin is PA6, not PB12;
 *   - the forced reset after STOP is done by the CALLER, the bus state machine
 *     (0x080075A0: this function, then wwdg_init, then wwdg_force_reset). In
 *     practice the EXTI handler resets the box first;
 *   - no parameter flush: the 1024 ms task saves on every pass.
 * fatal_error_reset() (0x08002E68) lives in logic/interrupts.cpp here.
 * ==========================================================================*/

#include "power.hpp"

#include "board_io.hpp"
#include "can_bus.hpp"

extern "C" {
#include "hal_adc.h"
#include "hal_pwr.h"
#include "hal_rcc.h"
#include "hal_usart.h"
}

namespace svc {
namespace power {

/* --- 0x08002E1E wwdg_clock_disable --- */
void disableWatchdogClock() noexcept
{
    rcc_apb1_periph_clock(RCC_APB1_WWDG, 0);
}

/* --- 0x0800331A power_enter_stop_until_wake --- */
void shutdownDeepSleep() noexcept
{
    /* 0x08002D20 can_request_sleep. If the controller refuses, do nothing: the
     * caller resets the box either way. */
    if (!svc::can::enterSleep()) {
        return;
    }

    svc::can::transceiverStandby();             /* 0x08007466 PA6 high */
    svc::io::statusLinesShutdown();             /* 0x0800A4D8 */

    /* The ADC is never clocked by this firmware; inert, but stock. */
    adc_dma_cmd(ADC_BASE_ADDR, 0);
    adc_enable(ADC_BASE_ADDR, 0);
    adc_sw_start_regular(ADC_BASE_ADDR, 0);

    usart_disable(USART2);                      /* 0x080030A8 */
    disableWatchdogClock();

    /* Without these the box never wakes short of a power cycle. */
    svc::io::configureAccWake();                /* 0x0800329C */
    svc::io::configureCanRxWake();              /* 0x08003242 */

    pwr_enter_stop(1, PWR_CTRL3_WUF_VAL);
}

}  // namespace power
}  // namespace svc
