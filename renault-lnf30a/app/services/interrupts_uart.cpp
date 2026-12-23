/* ============================================================================
 * interrupts_uart.cpp -- the USART2 vector. crt0.S branches here by name, so
 * the extern "C" spelling is an ABI.
 * ==========================================================================*/

#include "head_unit.hpp"

/* --- 0x08003024 usart2_isr --- */
extern "C" void USART2_IRQHandler(void)
{
    svc::hu::onUsartInterrupt();   /* 0x08002872 */
}
