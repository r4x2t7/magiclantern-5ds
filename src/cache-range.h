#ifndef _cache_range_h_
#define _cache_range_h_

/* ARMv7 cache maintenance by MVA.
 *
 * Needed whenever Canon's DMA engine fills or reads a *cacheable* buffer: the
 * CPU keeps hitting lines that hold the data from before the transfer, and
 * without these calls the buffer looks empty (fonts loaded as zeros) or the
 * written data never reaches the card (FIO_WriteFile with a cached source).
 *
 * "mcr p15, 0, <addr>, c7, c14, 1" is clean+invalidate by MVA, "c7, c6, 1" is
 * invalidate only.  Both work on 32-byte lines, so the range is rounded down to
 * a line boundary and walked to the end.
 *
 * These live in a header instead of one .c file because the 5DS has no
 * DMA-capable allocator yet (all three allocators that advertise `malloc_dma`
 * report a zero-sized pool - see CONFIG_MEMINFO_STUBS_UNVERIFIED in mem.c), so
 * every fio_malloc() caller has to fall back to ordinary cached memory and
 * maintain the cache itself.
 */

static inline void dcache_clean_inval_range(void *addr, unsigned int len)
{
    unsigned int a = (unsigned int) addr & ~31u;
    unsigned int end = (unsigned int) addr + len;

    for (; a < end; a += 32)
        asm volatile("mcr p15, 0, %0, c7, c14, 1" :: "r"(a) : "memory");

    asm volatile("dsb" ::: "memory");
    asm volatile("isb" ::: "memory");
}

static inline void dcache_inval_range(void *addr, unsigned int len)
{
    unsigned int a = (unsigned int) addr & ~31u;
    unsigned int end = (unsigned int) addr + len;

    for (; a < end; a += 32)
        asm volatile("mcr p15, 0, %0, c7, c6, 1" :: "r"(a) : "memory");

    asm volatile("dsb" ::: "memory");
    asm volatile("isb" ::: "memory");
}

#endif
