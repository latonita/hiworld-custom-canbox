/* ============================================================================
 * param_store.cpp -- see param_store.hpp.
 * ==========================================================================*/

#include "param_store.hpp"

#include "bytes.hpp"
#include "ram_map.hpp"

extern "C" {
#include "hal_cpu.h"
#include "hal_flash.h"
#include "hal_rcc.h"
#include "hal_wwdg.h"
}

namespace svc {
namespace params {
namespace {

using std::size_t;
using std::uint32_t;
using std::uint8_t;
using VByte = volatile uint8_t;

/* RAM that ram_map.hpp does not name yet. */
constexpr std::uintptr_t kLiveBlock30  = 0x2000122CU;
constexpr std::uintptr_t kLiveSettings = 0x200017A6U;   /* S + 0x12C */
constexpr std::uintptr_t kFrontRadar   = 0x20000F01U;   /* see board_io.cpp */
constexpr std::uintptr_t kShadow11FC   = 0x200011FCU;   /* CAN TX shadow, 7 B  */
constexpr std::uintptr_t kShadow1220   = 0x20001220U;   /* CAN TX shadow, 8 B  */
constexpr std::uintptr_t kCarModelCopy = 0x2000127CU;
constexpr std::uintptr_t kAccFromCan   = 0x20001172U;   /* see board_io.cpp */
constexpr std::uintptr_t kAccHardwired = 0x2000117CU;   /* see board_io.cpp */
constexpr std::uintptr_t kWord11AC     = 0x200011ACU;   /* u32, meaning unknown */
constexpr std::uintptr_t kByte1190     = 0x20001190U;   /* meaning unknown      */
constexpr std::uintptr_t kBlock1191    = 0x20001191U;   /* 8 B, meaning unknown */

static_assert(PARAM_PAGE_BASE == cfg::kParamBase, "one parameter page, one address");

inline VByte* live() noexcept { return &ram::at<VByte>(ram::kParamLive); }
inline VByte* shadow() noexcept { return &ram::at<VByte>(ram::kParamShadow); }

inline VByte& s(unsigned off) noexcept { return ram::at<VByte>(ram::kStateS + off); }

inline void setBits(unsigned off, uint8_t mask) noexcept
{
    s(off) = static_cast<uint8_t>(s(off) | mask);
}

inline void clearBits(unsigned off, uint8_t mask) noexcept
{
    s(off) = static_cast<uint8_t>(s(off) & static_cast<uint8_t>(~mask));
}

inline void put(std::uintptr_t dst, const uint8_t* src, uint8_t len) noexcept
{
    bytes::copy(&ram::at<VByte>(dst), src, len);
}

inline void fill(std::uintptr_t dst, uint8_t value, unsigned len) noexcept
{
    for (unsigned i = 0U; i < len; ++i) {
        ram::at<VByte>(dst + i) = value;
    }
}

inline uint32_t wordAddr(size_t i) noexcept
{
    return PARAM_PAGE_BASE + (static_cast<uint32_t>(i) * 4U);
}

}  // namespace

/* === 0x08002DC2 param_page_load_0801F800 === */
void load() noexcept
{
    VByte* const l = live();
    VByte* const sh = shadow();

    for (size_t i = 0U; i < kCount; ++i) {
        l[i] = 0U;
    }
    for (size_t i = 0U; i < kCount; ++i) {
        l[i] = static_cast<uint8_t>(flash_read_word(wordAddr(i)) & 0xFFU);
        sh[i] = l[i];
    }
}

/* === 0x08002D4C param_page_save_0801F800 ===
 * HSI must be up before flash_unlock(): the flash controller runs from it. The
 * watchdog is kicked at each step because nothing else can while IRQs are
 * masked. Flash status is ignored throughout, as in the stock image: a failed
 * save is not retried until the live block changes again. */
void save() noexcept
{
    VByte* const l = live();
    VByte* const sh = shadow();

    /* The stock image compares inline; same result as util_bytes_differ. */
    if (!bytes::differ(l, sh, static_cast<uint8_t>(kCount))) {
        return;
    }

    cpu_irq_disable();
    wwdg_kick();
    (void)rcc_enable_hsi_for_flash();
    flash_unlock();
    wwdg_kick();
    (void)flash_erase_page(PARAM_PAGE_BASE);
    wwdg_kick();

    for (size_t i = 0U; i < kCount; ++i) {
        sh[i] = l[i];
        (void)flash_program_word(wordAddr(i), static_cast<uint32_t>(l[i]));
        wwdg_kick();
    }

    flash_lock();
    cpu_irq_enable();
}

/* === 0x08009990 car_model_apply_feature_flags ===
 * The stock code clears and sets these one bit at a time; the end state is the
 * same and nothing reads the bytes from an interrupt. */
void applyFeatureFlags() noexcept
{
    s(0x38U) = 0U;
    s(0x39U) = 0U;
    clearBits(0x3AU, 0x80U);
    clearBits(0x37U, 0x30U);

    switch (s(9U)) {
    case 0x12U:
    case 0x13U:
    case 0x18U:
    case 0x19U:
        setBits(0x38U, 0x80U);
        setBits(0x39U, 0xFFU);
        setBits(0x3AU, 0x80U);
        setBits(0x37U, 0x10U);
        break;
    case 0x15U:
    case 0x1BU:
        setBits(0x38U, 0x03U);
        break;
    case 0x16U:
    case 0x1CU:
        setBits(0x38U, 0x7FU);
        break;
    default:                    /* 0x11, 0x14, 0x17, 0x1A: no extras */
        break;
    }
}

/* === 0x08009C08 param_defaults_and_state_init === */
void defaultsAndStateInit() noexcept
{
    static constexpr uint8_t kDefault5C0[8] = {
        0x40U, 0x20U, 0xE0U, 0xFCU, 0x00U, 0x14U, 0xE0U, 0x00U
    };
    static constexpr uint8_t kShadow5BD[8] = {
        0x00U, 0xF0U, 0x00U, 0xF0U, 0x00U, 0x00U, 0x00U, 0x00U
    };
    static constexpr uint8_t kShadow3C7[8] = {
        0xB1U, 0x06U, 0x00U, 0x00U, 0x00U, 0x40U, 0x00U, 0x00U
    };
    static constexpr uint8_t kShadow1220Init[8] = {
        0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x03U, 0x00U, 0x00U
    };
    VByte* const l = live();

    /* 1. Virgin or reset page. */
    if (l[kMagic] != cfg::kParamValid) {
        l[kMagic]    = cfg::kParamValid;
        l[kFlag134]  = 1U;
        l[kCarModel] = cfg::kParamModeDef;
        ram::at<VByte>(kFrontRadar) = 0U;       /* forget "front radar fitted" */
        bytes::copy(&l[kFrame5C0], kDefault5C0, 8U);
        fill(ram::kParamLive + kBlock30, 0U, 7U);   /* [0x37] is not defaulted */
        fill(ram::kParamLive + kSettings38, 0U, 8U);
    }

    if ((l[kCarModel] > kCarModelMax) || (l[kCarModel] < kCarModelMin)) {
        l[kCarModel] = cfg::kParamModeDef;
    }

    /* 2. Saved blocks to their live addresses. */
    bytes::copy(&ram::at<VByte>(ram::kShadow5C0), &l[kFrame5C0], 8U);
    bytes::copy(&ram::at<VByte>(kLiveBlock30), &l[kBlock30], 7U);
    bytes::copy(&ram::at<VByte>(kLiveSettings), &l[kSettings38], 8U);

    /* 3. CAN TX shadow frames. */
    put(ram::kShadow5BD, kShadow5BD, 8U);
    put(ram::kShadow3C7, kShadow3C7, 8U);
    fill(kShadow11FC, 0U, 7U);
    put(kShadow1220, kShadow1220Init, 8U);
    fill(ram::kShadow5FB, 0U, 8U);

    /* 4. Car model, feature bits and the box-local setting. */
    s(9U) = l[kCarModel];
    ram::at<VByte>(kCarModelCopy) = s(9U);
    applyFeatureFlags();
    s(ram::s_off::kFlag134) = static_cast<uint8_t>(
        (s(ram::s_off::kFlag134) & 0x7FU) | ((l[kFlag134] & 1U) << 7));

    /* 5. Decoded state: nothing received yet. */
    ram::at<VByte>(kAccFromCan)   = 0U;
    ram::at<VByte>(kAccHardwired) = 0U;
    clearBits(5U, 0x40U);                       /* platform 6 marker */
    s(0x22U) = 0xFFU;
    s(0x21U) = 0xFFU;
    fill(ram::kStateS + 0x23U, 0xFFU, 14U);     /* trip computer */
    fill(ram::kStateS + 0x50U, 0xFFU, 8U);      /* radar zones, and their copy */
    bytes::copy(&s(0x5EU), &s(0x50U), 8U);
    ram::at<volatile uint32_t>(kWord11AC) = 0U;
    ram::at<VByte>(kByte1190) = 0U;
    fill(kBlock1191, 0U, 8U);
}

}  // namespace params
}  // namespace svc

extern "C" void param_defaults_and_state_init(void)
{
    svc::params::defaultsAndStateInit();
}
