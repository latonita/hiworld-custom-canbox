/* ============================================================================
 * periodic_tx.hpp -- outgoing CAN: the per-platform transmit schedulers and the
 * 0x5BD / 0x5C0 / 0x5FB profile sequences. Namespace `logic`.
 * Spec: ANALYSIS.md section 6.5 and Appendix A.3.
 * ==========================================================================*/

#ifndef PERIODIC_TX_HPP
#define PERIODIC_TX_HPP

#include <cstdint>


namespace logic {

/* ---- Shadow frames and send-state words missing from ram_map.hpp --------- */
namespace tx_ram {
inline constexpr std::uintptr_t kShadow318    = 0x20001184U;
inline constexpr std::uintptr_t kPulse318     = 0x20001190U;  /* u8  */
inline constexpr std::uintptr_t kShadow408    = 0x20001191U;
inline constexpr std::uintptr_t kTimer408     = 0x2000119CU;  /* u32 */
inline constexpr std::uintptr_t kPending408   = 0x200011A0U;  /* u8  */
inline constexpr std::uintptr_t kShadow433    = 0x200011A1U;
inline constexpr std::uintptr_t kPulse433     = 0x200011B0U;  /* u8  */
inline constexpr std::uintptr_t kRadioStep    = 0x200011B4U;  /* u32 */
inline constexpr std::uintptr_t kShadow558    = 0x200011B8U;
inline constexpr std::uintptr_t kShadow568    = 0x200011C0U;
inline constexpr std::uintptr_t kShadow578    = 0x200011C8U;
inline constexpr std::uintptr_t kShadow58F    = 0x200011D0U;
inline constexpr std::uintptr_t kShadow526    = 0x200011FCU;
inline constexpr std::uintptr_t kSendState526 = 0x20001204U;
inline constexpr std::uintptr_t kShadow5CA    = 0x20001220U;
inline constexpr std::uintptr_t kSendState5CA = 0x20001228U;
inline constexpr std::uintptr_t kShadow5E1    = 0x2000122CU;
inline constexpr std::uintptr_t kSendState5E1 = 0x20001234U;
inline constexpr std::uintptr_t kShadow665    = 0x2000125CU;
inline constexpr std::uintptr_t kSendState665 = 0x20001264U;
inline constexpr std::uintptr_t kTxSlot       = 0x20001268U;  /* u32, 12..0  */
}  // namespace tx_ram

/* ---- Send-state values. Below 0x33 the word is a plain period counter. ---- */
inline constexpr std::uint32_t kSaveShadow    = 0x0032U;  /* copy to param   */
inline constexpr std::uint32_t kSend526       = 0x1020U;
inline constexpr std::uint32_t kSend5E1Once   = 0x3000U;
inline constexpr std::uint32_t kSeq3C7Pulse   = 0x5C00U;
inline constexpr std::uint32_t kSeq5FBFirst   = 0xC100U;
inline constexpr std::uint32_t kSeq5FBSecond  = 0xC200U;
inline constexpr std::uint32_t kSeq5FBThird   = 0xC300U;
inline constexpr std::uint32_t kSeqProfile    = 0xE000U;
inline constexpr std::uint32_t kSend665       = 0xF000U;
inline constexpr std::uint32_t kSend5E1Hold   = 0xF001U;
inline constexpr std::uint32_t kSeq5C0Pair    = 0xF010U;
inline constexpr std::uint32_t kSendOnce      = 0xFFFFU;

/* 0x433 / 0x318 pulse: sent at 20 and 10, then at 1 with the bit cleared. */
inline constexpr std::uint8_t kPulseStart = 0x14U;

/* Settings handler, then the transmit scheduler. Stock calls one of the three
 * from ProcessCanDecodedState @0x0800A216, which also steps tx_ram::kTxSlot. */
namespace can {
void runTxPlatform3() noexcept;   /* 0x08008C76 */
void runTxPlatform5() noexcept;   /* 0x0800E334 */
void runTxPlatform6() noexcept;   /* 0x08009974 */
}  // namespace can

}  // namespace logic

#endif /* PERIODIC_TX_HPP */
