/* ============================================================================
 * misc_helpers.hpp -- the busy-wait delays, plus the leaf helpers that are in
 * the stock image with no caller (ANALYSIS.md appendix A.4).
 * ==========================================================================*/

#ifndef MISC_HELPERS_HPP
#define MISC_HELPERS_HPP

#include <cstdint>

namespace svc {
namespace delay {

/* CPU spins, not timer waits: they work before TIM2 runs and with IRQs masked.
 * Counts wrap at 8 bits after the first pass, so pass 0..255. */
void busyShort(int count) noexcept;   /* 0x08003366, 13 inner spins  */
void busyLong(int count) noexcept;    /* 0x0800337E, 130 inner spins */
void ms(int count) noexcept;          /* 0x08003396, count * busyLong(100) */

}  // namespace delay

namespace misc {

/* Byte fill. NOT named memset on purpose: the counter is 8 bits wide, so
 * len > 255 never terminates, and the compiler may emit calls to a symbol
 * called memset for its own, larger, clears. */
void fill(volatile std::uint8_t* dst, std::uint8_t value, int len) noexcept; /* 0x0800B150 */

/* Bits [top:shift] of a byte, right-aligned. */
[[nodiscard]] int bitfieldExtract(int value, int shift, int top) noexcept;  /* 0x0800B192 */

/* ASCII digits -> integer, no terminator needed; any non-digit counts as '0'. */
[[nodiscard]] std::uint16_t parseDigits3p1(const std::uint8_t* s) noexcept;  /* 0x0800B1B4 */
[[nodiscard]] std::uint16_t parseDigits4(const std::uint8_t* s) noexcept;    /* 0x0800B26A */
[[nodiscard]] std::uint16_t parseDigits3(const std::uint8_t* s) noexcept;    /* 0x0800B36C */
[[nodiscard]] std::uint16_t parseDigits2(const std::uint8_t* s) noexcept;    /* 0x0800B3F4 */
[[nodiscard]] std::uint16_t parseDigits1(const std::uint8_t* s) noexcept;    /* 0x0800B44E */

}  // namespace misc
}  // namespace svc

/* svc::delay::ms under the name the CAN and UART units link against. */
extern "C" void util_delay_ms(std::uint32_t count);

#endif /* MISC_HELPERS_HPP */
