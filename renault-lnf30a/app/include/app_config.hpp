/* ============================================================================
 * app_config.hpp -- the numbers that describe THIS box (Renault LNF30A).
 *
 * Hiworld canbox 2782-H1N4LNF30A-230427, Nations N32L406CBL7 (Cortex-M4F).
 * Same H1N4 BSP as the Jeep JPF20 rebuild; the clock/timer/watchdog block is
 * shared verbatim. What differs is the head-unit dialect (5A A5 framing) and
 * the CAN side (fixed 500 kbit/s, three run-time "platforms"). See ANALYSIS.md.
 *
 * Every constant carries its evidence. This is a reverse-engineered rebuild:
 * a number without a source is a guess, and a guess here bricks a boot.
 * ==========================================================================*/

#ifndef APP_CONFIG_HPP
#define APP_CONFIG_HPP

#include <cstdint>

namespace cfg {

/* ===========================================================================
 * Clock tree -- set up by the BOOTLOADER, not by this app. SHARED with the
 * Jeep BSP: the app path runs on the bootloader's clock and only touches the
 * bus prescalers. TIM2 at 2xPCLK1 = 32 MHz, /8 /4000 -> 1 ms tick.
 * ========================================================================= */
inline constexpr std::uint32_t kSysclkHz  = 64000000U;
inline constexpr std::uint32_t kPclk1Hz   = 16000000U;   /* APB1 = SYSCLK / 4 */
inline constexpr std::uint32_t kPclk2Hz   = 16000000U;   /* APB2 = SYSCLK / 4 */
inline constexpr std::uint32_t kTim2ClkHz = 2U * kPclk1Hz;

inline constexpr std::uint16_t kTim2Prescaler = 7U;      /* divide by 8  */
inline constexpr std::uint16_t kTim2Period    = 4000U;   /* AR           */
inline constexpr std::uint32_t kTickHz        = 1000U;

inline constexpr std::uint8_t kDiv10ms  = 10U;   /* 1 ms  -> 10 ms  */
inline constexpr std::uint8_t kDiv100ms = 10U;   /* 10 ms -> 100 ms */
inline constexpr std::uint8_t kDiv1s    = 10U;   /* 100 ms -> 1 s   */

inline constexpr std::uint32_t kWwdgTimeoutMs = 65U;

/* ===========================================================================
 * CAN -- FIXED 500 kbit/s, NO autobaud.
 *
 * Unlike the Jeep (which flip-flops two bitrates until three frames arrive),
 * this box initialises CAN once at 500 kbit/s and never re-inits for baud.
 * PB8 = RX, PB9 = TX; PA6 = transceiver standby. The "which car" selector is
 * the run-time platform (3/5/6), chosen by which IDs are seen, NOT a bitrate.
 * ========================================================================= */
inline constexpr int kCanBaudKbps = 500;

/* The three run-time platforms. Selected by the first distinguishing CAN ID:
 * 0x46C -> platform 5, 0x558 -> platform 6, otherwise platform 3. Stored in
 * the bus-state block; see ANALYSIS.md section 4.5. */
inline constexpr std::uint8_t kPlatform3 = 3U;
inline constexpr std::uint8_t kPlatform5 = 5U;
inline constexpr std::uint8_t kPlatform6 = 6U;

/* CAN bus-presence state machine (bus-state byte at ram S-block). */
inline constexpr std::uint8_t kBusDown    = 0U;   /* sleep requested */
inline constexpr std::uint8_t kBusWaiting = 1U;
inline constexpr std::uint8_t kBusActive  = 2U;

/* Sleep timer reload, 100 ms units (ANALYSIS.md section 4.3). */
inline constexpr std::uint32_t kSleepBootTenths   = 100U;  /* 10 s at boot      */
inline constexpr std::uint32_t kSleepEnterTenths  = 10U;   /* 1 s on enter 1/2  */
inline constexpr std::uint32_t kSleepTrafficTenths = 30U;  /* 3 s, RX reloads it*/

/* ===========================================================================
 * Superloop cadences (ANALYSIS.md section 4.2). Only the 8 ms and 1024 ms
 * scheduler slots are used by this firmware.
 * ========================================================================= */
inline constexpr std::uint32_t kMedTaskMs  = 8U;     /* decode, UART, GPIO    */
inline constexpr std::uint32_t kSlowTaskMs = 1024U;  /* parameter page save   */

/* Idle -> drop latched ACC after ~61 min (3600 passes of the 1024 ms task). */
inline constexpr std::uint32_t kIdleDropPasses = 3600U;

/* ===========================================================================
 * Head-unit link -- USART2, PA2 = TX, PA3 = RX, 38400 8N1.
 *
 * Framing (ANALYSIS.md section 5):
 *     5A A5 | LEN | CMD | payload[LEN] | CKS        wire length = LEN + 5
 * LEN counts the payload; CMD is at offset 3. The checksum is the Hiworld sum
 * rule, and it takes the SAME compact form as the AA 55 boxes because
 * 0x5A + 0xA5 = 0xFF == -1 (mod 256):
 *     CKS = (LEN + CMD + sum(payload) - 1) & 0xFF
 * ========================================================================= */
inline constexpr std::uint32_t kUartBaud      = 38400U;
inline constexpr std::uint8_t  kUartPreamble0 = 0x5AU;
inline constexpr std::uint8_t  kUartPreamble1 = 0xA5U;
inline constexpr std::uint8_t  kUartFrameOverhead = 5U;   /* 5A A5 LEN CMD .. CKS */
inline constexpr std::uint8_t  kUartMaxPayload = 0x37U;   /* LEN >= 0x38 rejected */

/* How many state frames the box transmits (UART TX table @0x0800E608 has 12
 * entries: 11 12 31 41 21 E8 13 14 18 F0 61 26, plus the separate 1A entry).
 * The round-robin and slot-state array are sized from this. */
inline constexpr std::uint8_t kTxSlotCount = 13U;

/* ===========================================================================
 * The IAP escape hatch -- the head unit reflashes the box by asking the app to
 * reboot into the 8 KB loader. The reset frame for a 5A A5 box is:
 *     5A A5 | LEN=02 | CMD=E0 | 00 00 | CKS=E1
 * CKS = (0x02 + 0xE0 + 0x00 + 0x00 - 1) & 0xFF = 0xE1.
 * ========================================================================= */
inline constexpr std::uint8_t kIapResetFrame[] = {
    0x5AU, 0xA5U, 0x02U, 0xE0U, 0x00U, 0x00U, 0xE1U
};
inline constexpr std::uint8_t kIapResetFrameLen =
    static_cast<std::uint8_t>(sizeof(kIapResetFrame));
static_assert(kIapResetFrameLen == 7U,
              "the reset frame is 5A A5 | LEN=02 | CMD=E0 | 00 00 | CKS=E1");
static_assert(kIapResetFrame[6] ==
                  static_cast<std::uint8_t>(kIapResetFrame[2] + kIapResetFrame[3] +
                                            kIapResetFrame[4] + kIapResetFrame[5] - 1U),
              "CKS = (LEN + CMD + sum(payload) - 1) & 0xFF");

inline constexpr std::uint32_t kUartTxDrainSpins = 50000U;

/* ===========================================================================
 * Parameter store -- 0x60 bytes at 0x0801F800 (ANALYSIS.md section 4.5).
 *   [4]   car model code 0x11..0x1C (default 0x1A; out-of-range -> 0x1A)
 *   [6]   valid marker 0xAA
 *   [7]   flag -> S[0x134].7
 *   [0x10..17] saved 0x5C0 frame; [0x30..37], [0x38..3F] saved blocks
 * ========================================================================= */
inline constexpr std::uint32_t kParamBase    = 0x0801F800U;
inline constexpr std::uint8_t  kParamSize    = 0x60U;
inline constexpr std::uint8_t  kParamValid   = 0xAAU;
inline constexpr std::uint8_t  kParamModeDef = 0x1AU;

/* ===========================================================================
 * Box identity -- the 17-byte version string, copied into RAM at init and read
 * back over SWD to prove the flashed image booted. Found at 0x0800B920 in the
 * stock image. Stock vendor image is "...A-230427"; this rebuild uses 'L'
 * only once it diverges from stock -- while we are still proving byte-identity
 * it MUST stay the exact stock string.
 * ========================================================================= */
inline constexpr char kVersionString[] = "H1N4LNF30A-230427";
inline constexpr std::uint8_t kVersionLength = 17U;
static_assert(sizeof(kVersionString) == kVersionLength + 1U,
              "the version string is exactly 17 bytes on the wire");

}  // namespace cfg

#endif /* APP_CONFIG_HPP */
