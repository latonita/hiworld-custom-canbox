/* ============================================================================
 * keypad.hpp -- 3x3 key matrix plus a 3-contact rotary (ANALYSIS.md 4.4).
 *
 *   drive  PB0, PB1, PA4 (keys 1..3, 4..6, 7..9) and PA5 (rotary contacts)
 *   read   PB11, PA7, PA1
 * ==========================================================================*/

#ifndef KEYPAD_HPP
#define KEYPAD_HPP

namespace logic {
namespace keypad {

void init() noexcept;          /* 0x0800A99C keypad_matrix_init                */
void service() noexcept;       /* 0x0800B08E keypad_service, 8 ms task         */
void timersTick10ms() noexcept;/* 0x0800B0C4, from the TIM2 interrupt          */

/* 0x0800AFD8: auto-repeat for held keys 2, 3, 7, 9. No caller in the stock
 * image; kept because its code is in there. */
void repeatHeldKey() noexcept;

}  // namespace keypad
}  // namespace logic

#endif /* KEYPAD_HPP */
