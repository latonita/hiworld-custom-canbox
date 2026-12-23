/* ============================================================================
 * can_decode.hpp -- CAN frames -> vehicle state S (0x2000167A) and the frame
 * 0x1A source T (0x200025CC). Namespace `logic::can`.
 *
 * Three run-time platforms share one ring and one state block:
 *     S[5].4 set (CAN 0x46C seen) -> platform 5
 *     S[5].6 set (CAN 0x558 seen) -> platform 6
 *     otherwise                   -> platform 3
 * Platforms 5 and 6 never clear those bits, so the choice is latched; only the
 * platform-3 decoder looks for the two marker IDs on the way in.
 *
 * Signal names come from ANALYSIS.md section 6 and are inferred, not verified
 * on a car. Addresses are the stock flash addresses.
 * ==========================================================================*/

#ifndef CAN_DECODE_HPP
#define CAN_DECODE_HPP

#include <cstdint>

namespace logic {
namespace can {

/* The 8 ms step: decode, process (state 2 only), then the sleep state machine. */
void busStateMachine() noexcept;                            /* 0x080075A0 */

void dispatchByPlatform() noexcept;                         /* 0x0800A148 */
void decodePlatform3() noexcept;                            /* 0x08007A6C */
void decodePlatform6() noexcept;                            /* 0x08008C94 */
void decodePlatform5() noexcept;                            /* 0x0800D718 */
void processDecodedState() noexcept;                        /* 0x0800A216 */

void decodeInjection7FF() noexcept;                         /* 0x08009E2C */
void decodeTrip646() noexcept;                              /* 0x08009F08 */

/* 60..181 centred on 120 -> sign bit 7 + magnitude (diff + 1) / 2; else 0xFF. */
[[nodiscard]] std::uint8_t convertCenter120(int raw) noexcept; /* 0x0800A068 */

/* Radar zone -> display zone (0xFF = none), tracking the nearest zone for the
 * buzzer. `first` = 1 restarts the tracking. */
std::uint8_t radarZoneWide(int raw, int first) noexcept;    /* 0x0800A0A2, dead */
std::uint8_t radarZone(int raw, int first) noexcept;        /* 0x0800A0FA */

void updateSteeringOutput() noexcept;                       /* 0x0800A170 */

}  // namespace can
}  // namespace logic

#endif /* CAN_DECODE_HPP */
