/* ============================================================================
 * head_unit.hpp -- USART2 and the head-unit "5A A5" link.  namespace svc::hu
 *
 * Reconstructed from the stock LNF30A image, 0x0800B528..0x0800C21F plus the
 * USART2 board glue at 0x08002872/0x08002924. Every function carries the flash
 * address of the stock routine it reproduces. Protocol: ANALYSIS.md section 5.
 *
 *      5A A5 | LEN | CMD | payload[LEN] | CKS          wire length = LEN + 5
 *      CKS = (LEN + CMD + sum(payload) - 1) & 0xFF
 *
 * There is no escaping. RX accepts LEN < 0x92.
 * ==========================================================================*/

#ifndef HEAD_UNIT_HPP
#define HEAD_UNIT_HPP

#include <cstdint>

namespace svc {
namespace hu {

/* --- 0x0800B564 --- Reset the link state, start USART2 at 38400 8N1 and copy
 * the version string into the 0xF0 payload (S+0x74). */
void init() noexcept;

/* --- 0x0800BCA2 --- The 8 ms task: parse at most one RX frame, then run one
 * pass of the TX scheduler. */
void rxTxService() noexcept;

/* --- 0x0800AC98 --- Put code/state into bytes 2/3 of the 0x11 payload (and of
 * its shadow) and start the frame at once. Does NOT check TX busy, so it can
 * overwrite a frame in flight; that is stock behaviour.
 *
 * The stock routine takes four arguments and ignores the first two (r0 is never
 * set by callers, r1 carries an ASCII tag such as 0x43). Only r2/r3 matter. */
void sendKeyFrame11(std::uint32_t unused0, std::uint32_t unused1,
                    std::uint8_t code, std::uint8_t state) noexcept;

/* Same routine for callers that do not carry the two dead arguments. */
inline void sendKeyFrame(std::uint8_t code, std::uint8_t state) noexcept
{
    sendKeyFrame11(0U, 0U, code, state);
}

/* --- 0x0800BFD6 --- Build the frame 0x1A payload (block T) and send it on
 * change. Stock calls it last in ProcessCanDecodedState (0x0800A402), so the
 * owner of that function must call it. */
void updateVehicleDataFrame1A() noexcept;

}  // namespace hu
}  // namespace svc

/* --- 0x08003024 --- defined in interrupts_uart.cpp */
extern "C" void USART2_IRQHandler(void);

/* --- 0x08002872 --- the ISR body, defined in head_unit.cpp */
namespace svc {
namespace hu {
void onUsartInterrupt() noexcept;
}  // namespace hu
}  // namespace svc

#endif /* HEAD_UNIT_HPP */
