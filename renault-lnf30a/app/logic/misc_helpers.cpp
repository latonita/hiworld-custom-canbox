/* ============================================================================
 * misc_helpers.cpp -- see misc_helpers.hpp.
 *
 * 0x0800B150 and 0x0800B192..0x0800B477 are byte-identical in the Jeep IMAGE
 * (0x080085B0, 0x080085F2..0x080088D7), but the Jeep SOURCE tree never had
 * them -- they are dead code there too -- so they are written here from the
 * disassembly. Nothing calls them; link this unit without --gc-sections if
 * they are to appear in the image.
 * ==========================================================================*/

#include "misc_helpers.hpp"

namespace {

using std::uint16_t;
using std::uint8_t;

/* Keep an otherwise empty countdown loop. */
inline void keep(int& v) noexcept { __asm volatile("" : "+r"(v)); }

inline void spin(int count, int inner) noexcept
{
    while (count > 0) {
        for (int i = inner; i > 0; i = (i - 1) & 0xFF) {
            keep(i);
        }
        count = (count - 1) & 0xFF;
    }
}

/* Replace every non-digit with '0', in place. */
inline void sanitise(volatile uint8_t* d, unsigned n) noexcept
{
    for (unsigned i = 0U; i < n; ++i) {
        if ((d[i] < '0') || (d[i] > '9')) {
            d[i] = '0';
        }
    }
}

inline uint16_t value4(const volatile uint8_t* d) noexcept
{
    return static_cast<uint16_t>(((d[0] - '0') * 1000) + ((d[1] - '0') * 100)
                                 + ((d[2] - '0') * 10) + (d[3] - '0'));
}

}  // namespace

namespace svc {
namespace delay {

/* --- 0x08003366 util_busy_delay --- */
void busyShort(int count) noexcept { spin(count, 13); }

/* --- 0x0800337E util_busy_delay_long --- */
void busyLong(int count) noexcept { spin(count, 130); }

/* --- 0x08003396 util_delay_ms --- roughly 1 ms per count at 64 MHz. */
void ms(int count) noexcept
{
    while (count > 0) {
        busyLong(100);
        count = (count - 1) & 0xFF;
    }
}

}  // namespace delay

namespace misc {

/* --- 0x0800B150 --- */
void fill(volatile uint8_t* dst, uint8_t value, int len) noexcept
{
    for (uint8_t i = 0U; i < len; ++i) {
        *dst++ = value;
    }
}

/* --- 0x0800B192 --- */
int bitfieldExtract(int value, int shift, int top) noexcept
{
    const int drop = 7 - top;
    const int mask = static_cast<uint8_t>(0xFF << drop) >> drop;
    return (value & mask) >> shift;
}

/* --- 0x0800B1B4 --- "ddd.d": characters 0,1,2 and 4; [3] is the separator. */
uint16_t parseDigits3p1(const uint8_t* s) noexcept
{
    volatile uint8_t d[4];
    d[0] = s[0];
    d[1] = s[1];
    d[2] = s[2];
    d[3] = s[4];
    sanitise(d, 4U);
    return value4(d);
}

/* --- 0x0800B26A --- Four characters. If either the first or the last is not a
 * digit the field is taken as three digits, padded with a leading blank: the
 * remaining characters (1..3) in the first case, 0..2 in the second. */
uint16_t parseDigits4(const uint8_t* s) noexcept
{
    volatile uint8_t d[4];

    if ((s[0] < '0') || (s[0] > '9')) {
        d[0] = ' ';
        d[1] = s[1];
        d[2] = s[2];
        d[3] = s[3];
    } else if ((s[3] < '0') || (s[3] > '9')) {
        d[0] = ' ';
        d[1] = s[0];
        d[2] = s[1];
        d[3] = s[2];
    } else {
        d[0] = s[0];
        d[1] = s[1];
        d[2] = s[2];
        d[3] = s[3];
    }
    sanitise(d, 4U);
    return value4(d);
}

/* --- 0x0800B36C --- */
uint16_t parseDigits3(const uint8_t* s) noexcept
{
    volatile uint8_t d[3];
    d[0] = s[0];
    d[1] = s[1];
    d[2] = s[2];
    sanitise(d, 3U);
    return static_cast<uint16_t>(((d[0] - '0') * 100) + ((d[1] - '0') * 10)
                                 + (d[2] - '0'));
}

/* --- 0x0800B3F4 --- */
uint16_t parseDigits2(const uint8_t* s) noexcept
{
    volatile uint8_t d[2];
    d[0] = s[0];
    d[1] = s[1];
    sanitise(d, 2U);
    return static_cast<uint16_t>(((d[0] - '0') * 10) + (d[1] - '0'));
}

/* --- 0x0800B44E --- */
uint16_t parseDigits1(const uint8_t* s) noexcept
{
    volatile uint8_t d[1];
    d[0] = s[0];
    sanitise(d, 1U);
    return static_cast<uint16_t>(d[0] - '0');
}

}  // namespace misc
}  // namespace svc

extern "C" void util_delay_ms(std::uint32_t count)
{
    svc::delay::ms(static_cast<int>(count));
}
