/*
 * MPU rules of the am261-ospi-examples, in one place (header only; the SysConfig MPU table of each example.syscfg stays the base configuration).
 *
 * Carried rules (see ospi_flash_bench/README.md):
 *   * a window that is read through INDAC must be non-cacheable while the INDAC read runs (E1/E2 handle that themselves);
 *   * a XIP / code region is Normal non-cacheable (TEX 1, C 0, B 0), never Strongly-ordered, when uncached; the only region with execute permission;
 *   * data windows keep TEX 0, C 0, B 0 when uncached.
 * Added for the overlay examples (E3/E4), where code is *copied* out of the PSRAM window by the CPU (no INDAC involved, the DAC window is read only through the CPU):
 *   * the PSRAM window is mapped Normal write-back cacheable and execute-never (attributes copied from the SysConfig OCRAM region, index 3, like the earlier harness);
 *   * code is never executed from the window in E3/E4: it is copied into OCRAM, so execute permission is NOT granted on the window;
 *   * after the CPU wrote bytes that will be fetched as instructions: clean the D-cache over them, then ICIALLU + BPIALL, then dsb + isb (ex_sync_code()).
 */
#ifndef EX_MPU_H
#define EX_MPU_H
#include <stdint.h>
#include <kernel/dpl/CacheP.h>
#include <kernel/dpl/MpuP_armv7.h>

#define EX_PSRAM_BASE      0xA0000000u
#define EX_MPU_REG_PSRAM   8u              /* above the 7 SysConfig regions (0..6); region 7 is free */

extern const MpuP_RegionConfig gMpuRegionConfig[];   /* generated into ti_dpl_config.c */

/* Maps the 16 MB PSRAM window Normal write-back cacheable (cacheable != 0) or Normal non-cacheable (TEX 1), never executable. The caller must have written back / not rely on stale lines:
 * the whole window is written back and invalidated first. */
static inline void ex_mpu_psram_window(uint32_t cacheable)
{
    MpuP_RegionAttrs at;
    CacheP_wbInv((void *)EX_PSRAM_BASE, 16u << 20, CacheP_TYPE_L1D);
    if (cacheable) {
        at = gMpuRegionConfig[3].attrs;            /* the SDK's OCRAM region: Normal, write-back, cacheable */
    } else {
        MpuP_RegionAttrs_init(&at);
        at.isEnable = 1; at.isCacheable = 0; at.isBufferable = 0; at.isSharable = 0; at.tex = 1;
        at.accessPerm = MpuP_AP_ALL_RW; at.subregionDisableMask = 0;
    }
    at.isExecuteNever = 1;
    MpuP_disable();
    MpuP_setRegion(EX_MPU_REG_PSRAM, (void *)EX_PSRAM_BASE, MpuP_RegionSize_16M, &at);
    MpuP_enable();
    CacheP_inv((void *)EX_PSRAM_BASE, 16u << 20, CacheP_TYPE_L1D);
    __asm volatile("dsb\n isb" ::: "memory");
}

/* Code was just written by the CPU into [a, a + n): clean the D-cache over it, then invalidate the WHOLE instruction cache and the branch predictor, then barriers.
 * Leaving out the ICIALLU/BPIALL is the red arm of dll_overlay_demo (it must fail there). */
static inline void ex_sync_code(uint32_t a, uint32_t n, uint32_t with_iciallu)
{
    CacheP_wb((void *)a, n, CacheP_TYPE_L1D);
    if (with_iciallu) __asm volatile("mov r0, #0\n mcr p15, 0, r0, c7, c5, 0\n mcr p15, 0, r0, c7, c5, 6" ::: "r0", "memory");   /* ICIALLU, BPIALL */
    __asm volatile("dsb\n isb" ::: "memory");
}
#endif
