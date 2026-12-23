/* ============================================================================
 * board_io.hpp -- the discrete, hardwired lines of the LNF30A box
 * (ANALYSIS.md section 4.4). Board policy only; registers belong to app/hal.
 *
 *   PA6        CAN transceiver standby: owned by svc::can
 *   PA11       hardwired ACC input, EXTI11 wake source
 *   PB8        CAN_RX, EXTI8 wake source
 *   PB6        ACC output                 = S[0].0
 *   PA12, PB4  reverse / camera           = S[0].2, S[0].4 or S[0x6D]
 *   PA9        illumination               = S[0].1
 *   PA10       parking brake (inferred)   = S[0].3
 *   PB7, PB14  parking buzzer (inferred)
 * ==========================================================================*/

#ifndef BOARD_IO_HPP
#define BOARD_IO_HPP

namespace svc {
namespace io {

void statusLinesInit() noexcept;       /* 0x0800A434 gpio_static_init_a        */
void statusLinesShutdown() noexcept;   /* 0x0800A4D8 gpio_sleep_config         */
void writeStatusLines() noexcept;      /* 0x0800A5AC gpio_write_status_lines   */
void buzzerPhaseTick10ms() noexcept;   /* 0x0800A966, from the TIM2 interrupt  */

/* The two wake sources armed just before STOP. */
void configureCanRxWake() noexcept;    /* 0x08003242 EXTI8,  PB8 falling       */
void configureAccWake() noexcept;      /* 0x0800329C EXTI11, PA11 rising       */

}  // namespace io
}  // namespace svc

#endif /* BOARD_IO_HPP */
