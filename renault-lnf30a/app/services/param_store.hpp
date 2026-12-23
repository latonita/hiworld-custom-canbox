/* ============================================================================
 * param_store.hpp -- the parameter page (ANALYSIS.md "Param store").
 *
 * 0x60 config bytes at 0x0801F800, ONE BYTE PER 32-BIT WORD (byte i in the low
 * byte of the word at 0x0801F800 + 4*i), so the block spans
 * 0x0801F800..0x0801F97F. That layout is what boxes in the field already hold.
 *
 * SAFETY: 0x0801F800 is the ONLY page this firmware may erase or program.
 * 0x08000000..0x08001FFF is the bootloader, the only way to reflash the box.
 * hal_flash's bounds guard refuses anything else.
 *
 *   live copy  ram::kParamLive    0x200012A8
 *   shadow     ram::kParamShadow  0x20001320   what is believed to be in flash
 * ==========================================================================*/

#ifndef PARAM_STORE_HPP
#define PARAM_STORE_HPP

#include <cstddef>
#include <cstdint>

#include "app_config.hpp"

namespace svc {
namespace params {

inline constexpr std::size_t kCount = cfg::kParamSize;   /* 0x60 */

inline constexpr std::size_t kCarModel   = 0x04U;  /* 0x11..0x1C, default 0x1A  */
inline constexpr std::size_t kMagic      = 0x06U;  /* 0xAA = valid              */
inline constexpr std::size_t kFlag134    = 0x07U;  /* -> S[0x134].7, default 1  */
inline constexpr std::size_t kFrame5C0   = 0x10U;  /* 8 B, live at 0x20001214   */
inline constexpr std::size_t kBlock30    = 0x30U;  /* 8 B, live at 0x2000122C   */
inline constexpr std::size_t kSettings38 = 0x38U;  /* 8 B, live at 0x200017A6   */

inline constexpr std::uint8_t kCarModelMin = 0x11U;
inline constexpr std::uint8_t kCarModelMax = 0x1CU;

/* --- 0x08002DC2 --- flash -> live copy + shadow. */
void load() noexcept;

/* --- 0x08002D4C --- live copy -> flash, only if it differs from the shadow.
 * The only live flash writer; runs every 1024 ms. Interrupts stay masked across
 * the erase and all 96 programs, so ticks and UART/CAN traffic are lost then.
 * Stock behaviour. */
void save() noexcept;

/* --- 0x08009C08 param_defaults_and_state_init ---
 * Defaults for a virgin page, clamp the car model, publish the saved blocks to
 * their live addresses, then prime the CAN TX shadow frames and the decoded
 * state. Writes no flash: the next save() does. Called from svc::can::init();
 * clearing [kMagic] first and calling it again is the HU's factory reset. */
void defaultsAndStateInit() noexcept;

/* --- 0x08009990 car_model_apply_feature_flags ---
 * Rebuild the feature-enable bits S[0x37..0x3A] from the car model in S[9]. */
void applyFeatureFlags() noexcept;

}  // namespace params
}  // namespace svc

/* The same function under the name the settings unit links against. */
extern "C" void param_defaults_and_state_init(void);

#endif /* PARAM_STORE_HPP */
