/* ============================================================================
 * app/startup/startup.c -- C equivalent of the ARM C-library start-up that the
 * stock LNF30A image runs (__main / __scatterload / __rt_entry).
 *
 * Stock path:
 *     0x08002202 veneer -> __main @0x08002400
 *                            __scatterload over Region$$Table @0x0800E8A0
 *                          -> __rt_entry @0x0800200C
 *                            -> call_main @0x0800220A -> main @0x0800B478
 * Our path:
 *     0x08002202 veneer -> _start_c -> (the same table) -> main
 *
 * The stock routines at 0x08002400..0x08002493 are not compiled application
 * code: they are hand-written assembly out of the ARM Compiler runtime library
 * (register use such as r10/r11 as table cursors is not a C calling
 * convention). This file reproduces their EFFECT, not their encoding.
 *
 * ---- THE TABLE @0x0800E8A0, three {src, dst, size, fn} entries -------------
 *   0x0800E8D0 -> 0x20001000  0x028C  RLE decompress  RW data
 *   0x0800101C -> 0x20000000  0x0600  zero            the stack region
 *   0x0800E8DC -> 0x2000128C  0x1D9C  zero            ends at 0x20003028
 * The src of a zero-fill entry is never read; 0x0800101C (inside the
 * bootloader) is simply what the stock linker left there.
 *
 * DELIBERATE DEVIATION: the stack-region entry stays in the table but is
 * skipped. The stock code can zero 0x20000000..0x20000600 because it keeps
 * everything in registers; compiled C is running ON that stack (the bootloader
 * left MSP = 0x20000600), so zeroing it would destroy our own frame.
 * ==========================================================================*/

#include <stdint.h>

/* Provided by app/linker/app.ld: statics the linker itself allocates. The stock
 * RAM map below 0x20003028 is handled by the region table, not by these. */
extern uint32_t _sidata, _sdata, _edata, _sbss, _ebss;

extern int  main(void);                      /* 0x0800B478 logic/main_loop.cpp  */
extern void fatal_error_reset(uint8_t code); /* 0x08002E68 logic/interrupts.cpp */

#define STACK_REGION_BASE   0x20000000U

typedef void (*region_fn_t)(const volatile uint8_t *src, volatile uint8_t *dst,
                            uint32_t size);

typedef struct {
    const volatile uint8_t *src;
    uint32_t                dst;
    uint32_t                size;
    region_fn_t             fn;
} region_t;

/* 0x0800E8D0. Decodes to 0x28C zeros except the word at 0x200010DC, which is
 * CMSIS SystemCoreClock = 0x03D09000 = 64,000,000. Padded to a word boundary,
 * so the end of the array is the 0x0800E8DC the third table entry names. */
static const uint8_t k_rw_data_rle[12] = {
    0x01U, 0xDEU, 0x04U, 0xFFU, 0x90U, 0xD0U, 0x03U, 0x01U, 0xAFU, 0U, 0U, 0U
};

/* --- 0x0800243C __scatterload_decompress ---
 * Control byte: low nibble = literal count + 1, high nibble = zero-run count
 * + 1; a zero nibble means "the count is in the next byte" (literal first).
 * The counts are pre-decremented, so a field of 1 means "none". */
static void region_decompress(const volatile uint8_t *src, volatile uint8_t *dst,
                              uint32_t size)
{
    volatile uint8_t *const end = dst + size;

    do {
        const uint32_t ctrl  = *src++;
        uint32_t       lits  = ctrl & 0x0FU;
        uint32_t       zeros = ctrl >> 4;

        if (lits == 0U)
            lits = *src++;
        if (zeros == 0U)
            zeros = *src++;

        while (--lits != 0U)
            *dst++ = *src++;
        while (--zeros != 0U)
            *dst++ = 0U;
    } while (dst < end);
}

/* --- 0x08002478 __scatterload_zeroinit --- */
static void region_zero(const volatile uint8_t *src, volatile uint8_t *dst,
                        uint32_t size)
{
    volatile uint32_t *p = (volatile uint32_t *)dst;

    (void)src;
    for (; size != 0U; size -= 4U)
        *p++ = 0U;
}

/* 0x0800E8A0 */
static const region_t k_region_table[3] = {
    { k_rw_data_rle,                       0x20001000U, 0x028CU, region_decompress },
    { (const volatile uint8_t *)0x0800101CU, STACK_REGION_BASE, 0x0600U, region_zero },
    { k_rw_data_rle + 12,                  0x2000128CU, 0x1D9CU, region_zero },
};

/* --- 0x08002400 --- */
__attribute__((used))
void _start_c(void)
{
    const uint32_t    *src;
    volatile uint32_t *dst;
    uint32_t           i;

    /* Linker-allocated statics (none in the stock image). */
    for (src = &_sidata, dst = &_sdata; dst < &_edata; )
        *dst++ = *src++;
    for (dst = &_sbss; dst < &_ebss; )
        *dst++ = 0U;

    /* The stock RAM map. */
    for (i = 0U; i < 3U; ++i) {
        const region_t *const r = &k_region_table[i];

        if (r->dst != STACK_REGION_BASE)      /* see DELIBERATE DEVIATION */
            r->fn(r->src, (volatile uint8_t *)r->dst, r->size);
    }

    (void)main();

    /* main never returns. If it somehow does, reset into the loader. */
    fatal_error_reset(100);
    for (;;)
        ;
}
