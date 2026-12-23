/* ============================================================================
 * ram_map.hpp -- the SRAM layout of the Renault LNF30A box, at stock addresses.
 *
 * The reconstructed code must reference the SAME absolute SRAM addresses as the
 * stock image, so its literal pools match byte-for-byte. We therefore pin each
 * logical block at its stock address (evidence: ANALYSIS.md section 3 + the
 * Ghidra decompile) and access it as `blockBase[offset]`, mirroring the stock
 * `*(S + off)` form. Exact field packing is refined during the build/diff loop.
 *
 * Zero-filled at startup (scatter @0x0800E8A0): 0x20000000(0x600),
 * 0x20001000(0x28C), 0x2000128C(0x1D9C). The single .data init is
 * *0x200010DC = 64,000,000 (CMSIS SystemCoreClock).
 * ==========================================================================*/

#ifndef RAM_BLOCKS_HPP
#define RAM_BLOCKS_HPP

#include <cstdint>

namespace ram {

using u8  = std::uint8_t;
using u16 = std::uint16_t;
using u32 = std::uint32_t;

/* Fixed-address block accessor. `at<T>(addr)` is a constant-folded lvalue at a
 * literal SRAM address, so GCC emits that address in the literal pool exactly
 * as the stock code does. */
template <class T>
inline T& at(std::uintptr_t a) { return *reinterpret_cast<T*>(a); }
inline u8* bytes(std::uintptr_t a) { return reinterpret_cast<u8*>(a); }

/* ---- CMSIS ---------------------------------------------------------------- */
inline constexpr std::uintptr_t kSystemCoreClock = 0x200010DCU;  /* = 64,000,000 */

/* ---- Scheduler / power (ANALYSIS.md 4.2/4.3) ------------------------------ */
inline constexpr std::uintptr_t kTickCounter = 0x20001114U;   /* ms counter        */
inline constexpr std::uintptr_t kDivFlags    = 0x20001118U;   /* /4../2048 one-shots*/
inline constexpr std::uintptr_t kBusState    = 0x20001149U;   /* 0 sleep/1 wait/2 run */
inline constexpr std::uintptr_t kSleepTimer  = 0x2000114AU;   /* 100 ms units      */
inline constexpr std::uintptr_t kNearestZone = 0x20001150U;   /* radar nearest zone */
inline constexpr std::uintptr_t kIdleCounter = 0x20001178U;   /* 1024 ms passes -> ACC drop */

/* ---- Parameter store (0x60 B, ANALYSIS.md 4.5) ---------------------------- */
inline constexpr std::uintptr_t kParamLive   = 0x200012A8U;   /* live copy  */
inline constexpr std::uintptr_t kParamShadow = 0x20001320U;   /* shadow     */

/* ---- CAN 0x5xx shadow frames + one-shot send-state words (Appendix A) ------
 * "send" = set the send-state word to 0xFFFF; the TX scheduler emits the shadow
 * then resets it to the block default. */
inline constexpr std::uintptr_t kShadow3C7      = 0x200011D8U;
inline constexpr std::uintptr_t kSendState3C7   = 0x200011E0U;
inline constexpr std::uintptr_t kShadow5BD      = 0x20001208U;
inline constexpr std::uintptr_t kSendState5BD   = 0x20001210U;
inline constexpr std::uintptr_t kShadow5C0      = 0x20001214U;
inline constexpr std::uintptr_t kSendState5C0   = 0x2000121CU;
inline constexpr std::uintptr_t kShadow5FB      = 0x20001250U;
inline constexpr std::uintptr_t kSendState5FB   = 0x20001258U;
inline constexpr std::uintptr_t kSettingsScratch = 0x200012E0U; /* 8 B, <- S+0x12C */

/* ---- UART link ring + frame buffers (around 0x200013AC) ------------------- */
inline constexpr std::uintptr_t kUartRing = 0x200013ACU;

/* ---- Vehicle-state block S and frame-0x1A source T ------------------------ */
inline constexpr std::uintptr_t kStateS = 0x2000167AU;   /* decode -> UART TX  */
inline constexpr std::uintptr_t kFrameT = 0x200025CCU;   /* speed/gear/rpm/steer */

/* Named offsets inside S used across modules (byte offsets from kStateS). */
namespace s_off {
inline constexpr unsigned kFlags0   = 0x00;  /* .0 ACC .1 illum .2 reverse .3 brake .4 camera */
inline constexpr unsigned kPanelCode = 0x88;
inline constexpr unsigned kPanelState = 0x89;
inline constexpr unsigned kProfileSel = 0x12E; /* bits7:5 profile, 2:0 sub */
inline constexpr unsigned kFlag134    = 0x134; /* .7 <- param[7] */
}  // namespace s_off

/* Panel-key emit scratch (CAN 0x63D -> UART 0x21). */
inline constexpr std::uintptr_t kPanelTimeout = 0x20001270U;
inline constexpr std::uintptr_t kPanelPending = 0x20001271U;

/* ---- CAN RX / TX rings (100 x 16 B each, ANALYSIS.md 3) ------------------- */
inline constexpr std::uintptr_t kCanRxRing = 0x20001902U;
inline constexpr std::uintptr_t kCanTxRing = 0x20001F42U;
inline constexpr unsigned        kRingSlots = 100U;
inline constexpr unsigned        kRingSlotBytes = 16U;

/* ---- Version string buffer (copied from flash 0x0800B920 at init) --------- */
inline constexpr std::uintptr_t kVersionBuf = 0x200016E0U;  /* refine in diff loop */

}  // namespace ram

#endif /* RAM_BLOCKS_HPP */
