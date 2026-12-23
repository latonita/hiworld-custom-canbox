/* ============================================================================
 * can_bus.hpp -- the CAN service: fixed 500 kbit/s bring-up, the RX ring, the
 * TX ring and the vestigial one-entry "TX2" ring. Namespace `svc::can`.
 *
 * Renault LNF30A. Same H1N4 BSP as the Jeep rebuild (../app/services/can_bus),
 * with these differences: rings are 100 entries (Jeep 50), there is no autobaud
 * or profile, the transceiver standby pin is PA6 (Jeep PB12), and the TX pump
 * also maintains the "TX is getting through" bit S[0x3A].2.
 *
 * Data flow:
 *     bus -> FIFO0 -> CAN_RX0_IRQHandler (IRQ 54) -> onRxInterrupt()
 *                  -> kCanRxRing -> rxPending/rxByte/rxAdvance -> logic::can
 *     txEnqueue() -> kCanTxRing -> txDrain() -> TX mailboxes
 *
 * Ring entry, 16 bytes: +0 u16 id[31:16], +2 u16 id[15:0], +4 ide, +5 dlc,
 * +6..+13 data. The RX head is written only by the ISR, everything else only by
 * the main loop, so there are no critical sections (stock has none).
 *
 * Addresses in comments are the stock flash addresses. Keep them.
 * ==========================================================================*/

#ifndef CAN_BUS_HPP
#define CAN_BUS_HPP

#include <cstddef>
#include <cstdint>

#include "ram_map.hpp"

namespace svc {
namespace can {

/* ---- SRAM not (yet) named in ram_map.hpp --------------------------------- */
inline constexpr std::uintptr_t kRxHead      = 0x20001128U;  /* u32, ISR only  */
inline constexpr std::uintptr_t kRxTail      = 0x2000112CU;  /* u32            */
inline constexpr std::uintptr_t kTxHead      = 0x20001130U;  /* u32            */
inline constexpr std::uintptr_t kTxTail      = 0x20001134U;  /* u32            */
inline constexpr std::uintptr_t kTx2Head     = 0x20001140U;  /* u32            */
inline constexpr std::uintptr_t kTx2Tail     = 0x20001144U;  /* u32            */
inline constexpr std::uintptr_t kErrFlags    = 0x20001148U;  /* u8, kErr*      */
inline constexpr std::uintptr_t kTx2Ring     = 0x20002592U;  /* 1 x 16 B       */
inline constexpr std::uintptr_t kTxBusyCtr   = 0x200025A4U;  /* u16            */
inline constexpr std::uintptr_t kTx2BusyCtr  = 0x200025A6U;  /* u16            */

/* kErrFlags bits. Write-only diagnostics: nothing in the CAN code reads them. */
inline constexpr std::uint8_t kErrRxRingFull  = 0x01U;
inline constexpr std::uint8_t kErrTxNoMailbox = 0x02U;
inline constexpr std::uint8_t kErrTxRingFull  = 0x04U;

/* Ring-entry layout. */
inline constexpr unsigned kEntryIdHi = 0U;
inline constexpr unsigned kEntryIdLo = 2U;
inline constexpr unsigned kEntryIde  = 4U;
inline constexpr unsigned kEntryDlc  = 5U;
inline constexpr unsigned kEntryData = 6U;

/* ---- bring-up ------------------------------------------------------------ */

/* can_bus_init_500k: controller at 500 kbit/s, PA6 low (transceiver awake), bus
 * state = waiting, 10 s boot sleep timer, then the parameter defaults. */
void init() noexcept;                                       /* 0x08007474 */

/* Controller bring-up; `mode` is a CAN_MODE_* value. */
void initController(int baudKbps, std::uint8_t mode) noexcept; /* 0x08002A96 */
void initNormal(int baudKbps) noexcept;                     /* 0x08002B7C */
void initSilent(int baudKbps) noexcept;                     /* 0x08002B8A, dead */

void transceiverNormal() noexcept;                          /* 0x08007458 */
void transceiverStandby() noexcept;                         /* 0x08007466 */

/* Asks the controller to sleep; true when it acknowledged. Gate of the STOP
 * sequence in svc::power. */
[[nodiscard]] bool enterSleep() noexcept;                   /* 0x08002D20 */

/* ---- state --------------------------------------------------------------- */

/* S[0].0, the resolved ACC output: 0 or 1. */
[[nodiscard]] std::uint8_t busActiveFlag() noexcept;        /* 0x080074B2 */

/* 100 ms hook (TIM2 ISR): count the sleep timer down to 0. */
void timersTick() noexcept;                                 /* 0x08007752 */

/* ---- TX ------------------------------------------------------------------ */

/* Queue a frame; dropped (kErrTxRingFull) when the ring is full. */
void txEnqueue(std::uint32_t canId, std::uint8_t ide, std::uint8_t dlc,
               const volatile std::uint8_t* data) noexcept; /* 0x08007628 */

/* 8 ms slot: move at most 10 frames to the mailboxes. */
void txDrain() noexcept;                                    /* 0x080074BC */

/* TRUE means NO mailbox was free (nothing sent). */
[[nodiscard]] bool transmitEntry(const volatile std::uint8_t* entry) noexcept;
                                                            /* 0x08002B9E */

/* The TX2 pair: in the image, never called. See can_bus.cpp. */
void tx2Drain() noexcept;                                   /* 0x08007546, dead */
void tx2Enqueue(std::uint32_t canId, std::uint8_t ide, std::uint8_t dlc,
                const volatile std::uint8_t* data) noexcept; /* 0x080076C4, dead */

/* ---- RX ------------------------------------------------------------------ */

/* The CAN_RX0 interrupt body. */
void onRxInterrupt() noexcept;                              /* 0x08002C10 */

/* The reader used by the decoders. The tail is re-read on every access, as the
 * stock code does. */
[[nodiscard]] inline volatile std::uint8_t* rxEntry() noexcept
{
    return ram::bytes(ram::kCanRxRing)
         + static_cast<std::size_t>(ram::at<volatile std::uint32_t>(kRxTail))
               * ram::kRingSlotBytes;
}

[[nodiscard]] inline bool rxPending() noexcept
{
    return ram::at<volatile std::uint32_t>(kRxTail)
        != ram::at<volatile std::uint32_t>(kRxHead);
}

[[nodiscard]] inline std::uint16_t rxIdHigh() noexcept
{
    return *reinterpret_cast<volatile std::uint16_t*>(rxEntry() + kEntryIdHi);
}

[[nodiscard]] inline std::uint16_t rxIdLow() noexcept
{
    return *reinterpret_cast<volatile std::uint16_t*>(rxEntry() + kEntryIdLo);
}

[[nodiscard]] inline std::uint8_t rxDlc() noexcept { return rxEntry()[kEntryDlc]; }

/* Payload byte d[i] of the frame at the tail; writable, because the factory
 * test answers in place. */
[[nodiscard]] inline volatile std::uint8_t& rxByte(unsigned i) noexcept
{
    return rxEntry()[kEntryData + i];
}

inline void rxAdvance() noexcept
{
    volatile std::uint32_t& tail = ram::at<volatile std::uint32_t>(kRxTail);
    tail = (tail + 1U) % ram::kRingSlots;
}

}  // namespace can
}  // namespace svc

#endif /* CAN_BUS_HPP */
