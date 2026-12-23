/* ============================================================================
 * interrupts_can.cpp -- the CAN RX0 hardware entry point.
 *
 * The name is an ABI: crt0.S branches to it from veneer slot 29 (0x08002112,
 * IRQ 54) and carries a weak trap default. A mangled or misspelled name links
 * cleanly and leaves the trap in place.
 * ==========================================================================*/

#include "can_bus.hpp"

extern "C" void CAN_RX0_IRQHandler(void);

/* --- 0x08002F24 can_rx_isr --- popping FIFO0 is what clears the interrupt. */
extern "C" void CAN_RX0_IRQHandler(void)
{
    svc::can::onRxInterrupt();
}
