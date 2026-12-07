/*
 * ospi_flash_bench (E1): standalone OSPI NOR throughput / latency benchmark for the two octal NOR flashes of the LP-AM261
 * (OSPI0 = dev 0, OSPI1 = dev 1), 1S-1S-1S 0x03 reads, PHY off. Self-running: it prints a fixed result block on the UART console.
 *
 *   1. per flash: reset, ID + SFDP signature check
 *   2. throughput of INDAC / DAC cached / DMA / DAC uncached at SCK 10.4 and 20.8 MHz (512 KiB window, DAC uncached 128 KiB)
 *   3. random-word latency (dependent loads over 4 MiB) for DAC cached / DAC uncached / INDAC at SCK 10.4 MHz
 *   4. (only with -DE1_ENABLE_FLASH_WRITE=1, default OFF) scratch-sector erase/program of dev 1 and cached vs uncached code-XIP
 *
 * Self-check (bit exact): every path must return the same bytes. The INDAC read of the window is the reference CRC; the other
 * paths, the second divider and the latency chain (final LFSR state and sum) must reproduce it. A blank flash (all 0xFF) is a weak
 * check and is flagged (KV devN_window_uniform=1).
 *
 * OSPI MPU rules: the DAC window is non-cacheable whenever an INDAC read runs (the INDAC FIFO is popped
 * through that window); the uncached XIP region is Normal non-cacheable (TEX=1, C=0, B=0), never Strongly-ordered.
 *
 * Read-only unless E1_ENABLE_FLASH_WRITE=1. Every erase/program goes through e1_flash_write_ok(), the address checker.
 */
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <kernel/dpl/DebugP.h>
#include <kernel/dpl/ClockP.h>
#include <kernel/dpl/CacheP.h>
#include <kernel/dpl/MpuP_armv7.h>
#include <drivers/ospi.h>
#include <drivers/ospi/v0/lld/dma/edma/ospi_edma_lld.h>
#include "ti_drivers_config.h"
#include "ti_drivers_open_close.h"
#include "ti_board_config.h"
#include "ex_common.h"

#ifndef E1_ENABLE_FLASH_WRITE
#define E1_ENABLE_FLASH_WRITE 0
#endif

#define NDEV        2u
#define WIN_BYTES   0x80000u         /* 512 KiB throughput window */
#define UNC_BYTES   0x20000u         /* 128 KiB for the DAC uncached path (every load is its own flash transaction) */
#define FLASH_BYTES 0x800000u        /* 8 MiB per flash */
#define LAT_RANGE   0x400000u        /* 4 MiB pointer-chase range */
#define LAT_N       2000u            /* dependent loads per latency cell */

enum { P_INDAC = 0, P_DAC_CACHED, P_DAC_UNCACHED, P_DMA, NPATH };
static const char *const kPathName[NPATH] = { "indac", "dac_cached", "dac_uncached", "dma" };

static OSPI_Handle gH[NDEV];
static uint32_t gBase[NDEV];
static uint32_t gDacOn[NDEV];
static uint8_t gBuf[WIN_BYTES] __attribute__((aligned(128)));
static int gOk = 1;

/* SysConfig emits ONE gOspiDmaConfig initialiser for any number of DMA-enabled OSPI instances (ospi_config_am261x.c.xdt loops over one);
 * with two, entry [1] stays zero, OSPI_open(CONFIG_OSPI1) fails and Drivers_open closes everything. Complete the table before Drivers_open. */
extern OspiDma_EdmaArgs gOspiEdmaArgs[];
static void fill_dma_cfg(void)
{
    for (uint32_t i = 0; i < (uint32_t)CONFIG_OSPI_NUM_DMA_INSTANCES; i++) {
        if (gOspiDmaConfig[i].fxns == NULL || gOspiDmaConfig[i].ospiDmaArgs == NULL) {
            gOspiDmaConfig[i].fxns = &gOspiDmaEdmaFxns;
            gOspiDmaConfig[i].ospiDmaArgs = &gOspiEdmaArgs[i];
        }
    }
}

static void check(int cond, const char *what, uint32_t dev)
{
    if (!cond) { gOk = 0; DebugP_log("CHECK FAIL dev%u: %s\r\n", (unsigned)dev, what); }
}
static void kvf(const char *fmt, uint32_t a, uint32_t b, const char *suffix, uint32_t v)
{
    char key[64];
    snprintf(key, sizeof key, fmt, (unsigned)a, (unsigned)b);
    snprintf(key + strlen(key), sizeof key - strlen(key), "_%s", suffix);
    ex_kv(key, v);
}
static void kvf_x100(const char *fmt, uint32_t a, uint32_t b, const char *suffix, uint32_t v100)
{
    char key[64];
    snprintf(key, sizeof key, fmt, (unsigned)a, (unsigned)b);
    snprintf(key + strlen(key), sizeof key - strlen(key), "_%s", suffix);
    ex_kv_x100(key, v100);
}

/* ---------------------------------------------------------------- MPU: DAC window of flash dev, regions 8 + dev (above the SysConfig ones) */
static void window_set(uint32_t dev, uint32_t cacheable, uint32_t exec)
{
    MpuP_RegionAttrs a;
    MpuP_RegionAttrs_init(&a);
    a.isEnable = 1;
    a.isCacheable = cacheable ? 1 : 0;
    a.isBufferable = cacheable ? 1 : 0;
    a.isSharable = 0;
    a.isExecuteNever = exec ? 0 : 1;
    /* uncached: the data windows keep the reference configuration (TEX 0, C 0, B 0); the XIP region (exec) is Normal non-cacheable (TEX 1) */
    a.tex = (!cacheable && exec) ? 1 : 0;
    a.accessPerm = exec ? MpuP_AP_ALL_RW : MpuP_AP_ALL_R;
    a.subregionDisableMask = 0;
    CacheP_wbInv((void *)gBase[dev], FLASH_BYTES, CacheP_TYPE_ALLD);
    MpuP_disable();
    MpuP_setRegion(8u + dev, (void *)gBase[dev], MpuP_RegionSize_8M, &a);
    MpuP_enable();
    CacheP_inv((void *)gBase[dev], FLASH_BYTES, CacheP_TYPE_ALLD);
}

static void dac(uint32_t dev, uint32_t on)
{
    if (on && !gDacOn[dev]) { OSPI_enableDacMode(gH[dev]); gDacOn[dev] = 1; }
    if (!on && gDacOn[dev]) { OSPI_disableDacMode(gH[dev]); gDacOn[dev] = 0; }
}

/* ---------------------------------------------------------------- flash access */
static int32_t cmd_read(uint32_t dev, uint8_t op, uint32_t addr, uint8_t nAddr, uint8_t dummy, void *buf, uint16_t len)
{
    OSPI_ReadCmdParams p;
    OSPI_ReadCmdParams_init(&p);
    p.cmd = op; p.cmdAddr = addr; p.numAddrBytes = nAddr; p.dummyBits = dummy; p.rxDataBuf = buf; p.rxDataLen = len; p.readTimeout = 100000u;
    return OSPI_readCmd(gH[dev], &p);
}

/* flash reset (RESET_OUT pulse, driver soft reset 0x66/0x99) and the controller back to 1S-1S-1S 3-byte 0x03 */
static int32_t flash_reset(uint32_t dev)
{
    int32_t st;
    dac(dev, 0);
    OSPI_configResetPin(gH[dev], OSPI_RESETPIN_DEDICATED);
    OSPI_setResetPinStatus(gH[dev], 1u);
    ClockP_usleep(100u);
    OSPI_setResetPinStatus(gH[dev], 0u);
    ClockP_usleep(100u);
    OSPI_setResetPinStatus(gH[dev], 1u);
    ClockP_usleep(2000u);
    OSPI_norFlashSetCmds(0x03, 0x00, 0x00);
    st = OSPI_norFlashInit1s1s1s(gH[dev]);
    OSPI_setXferOpCodes(gH[dev], 0x03, 0x00);
    OSPI_setReadDummyCycles(gH[dev], 0u);
    OSPI_setNumAddrBytes(gH[dev], 3u);
    OSPI_setProtocol(gH[dev], OSPI_NOR_PROTOCOL(1, 1, 1, 0));
    return st;
}

/* 1S 0x03 read mode at baud divider `baud` (SCK = input clock / baud) */
static int32_t mode_1s(uint32_t dev, uint32_t baud)
{
    int32_t st;
    dac(dev, 0);
    st = OSPI_configBaudrate(gH[dev], baud);
    OSPI_setProtocol(gH[dev], OSPI_NOR_PROTOCOL(1, 1, 1, 0));
    OSPI_setXferOpCodes(gH[dev], 0x03, 0x00);
    OSPI_setReadDummyCycles(gH[dev], 0u);
    OSPI_setNumAddrBytes(gH[dev], 3u);
    return st;
}

/* one read of len bytes at flash offset off by path; the window cacheability for the path is set here */
static int32_t flash_read(uint32_t dev, uint32_t off, uint8_t *dst, uint32_t len, uint32_t path)
{
    OSPI_Transaction t;
    OSPI_Transaction_init(&t);
    t.buf = dst; t.addrOffset = off; t.count = len;
    if (path == P_DAC_CACHED || path == P_DAC_UNCACHED) {
        window_set(dev, path == P_DAC_CACHED, 0);
        dac(dev, 1);
        CacheP_inv((void *)(gBase[dev] + off), len, CacheP_TYPE_ALLD);        /* cold read: no residue of an earlier rep */
        memcpy(dst, (const void *)(gBase[dev] + off), len);
        return SystemP_SUCCESS;
    } else if (path == P_DMA) {
        dac(dev, 1);
        return OSPI_readDirect(gH[dev], &t);
    } else {
        /* INDAC pops its FIFO through the DAC window: the window must be non-cacheable */
        window_set(dev, 0, 0);
        dac(dev, 0);
        return OSPI_readIndirect(gH[dev], &t);
    }
}

/* ---------------------------------------------------------------- 1. identification */
static void identify(uint32_t dev)
{
    uint8_t id[8] = { 0xA5, 0xA5, 0xA5, 0xA5, 0xA5, 0xA5, 0xA5, 0xA5 }, sfdp[16];
    uint32_t manf = 0, devid = 0, sig;
    int32_t st = flash_reset(dev);
    check(st == SystemP_SUCCESS, "flash reset", dev);
    st = cmd_read(dev, 0x9F, OSPI_CMD_INVALID_ADDR, 0, 0, id, 8);
    check(st == SystemP_SUCCESS, "read ID 0x9F", dev);
    OSPI_norFlashReadId(gH[dev], &manf, &devid);
    memset(sfdp, 0, sizeof sfdp);
    st = OSPI_norFlashReadSfdp(gH[dev], 0u, sfdp, sizeof sfdp);
    memcpy(&sig, sfdp, 4);
    check(st == SystemP_SUCCESS && sig == 0x50444653u, "SFDP signature 'SFDP'", dev);
    kvf("dev%u", dev, 0, "id_manf", manf);          /* e.g. dev0_id_manf */
    kvf("dev%u", dev, 0, "id_dev", devid);
    kvf("dev%u", dev, 0, "input_clk_hz", OSPI_getInputClk(gH[dev]));
    kvf("dev%u", dev, 0, "sfdp_sig_ok", sig == 0x50444653u);
}

/* ---------------------------------------------------------------- 2. throughput */
static void throughput(uint32_t dev, uint32_t div)
{
    uint32_t refCrc = 0, refCrcUnc = 0, sck_khz = OSPI_getInputClk(gH[dev]) / div / 1000u;
    int32_t st = mode_1s(dev, div);
    check(st == SystemP_SUCCESS, "mode_1s", dev);
    kvf("dev%u_div%u", dev, div, "sck_khz", sck_khz);
    for (uint32_t path = 0; path < NPATH; path++) {
        uint32_t len = path == P_DAC_UNCACHED ? UNC_BYTES : WIN_BYTES;
        for (uint32_t rep = 0; rep < 2u; rep++) {
            char suffix[40];
            uint32_t t0, t1, crc, pass;
            memset(gBuf, 0x5A, sizeof gBuf);
            CacheP_wbInv(gBuf, sizeof gBuf, CacheP_TYPE_ALLD);
            t0 = ex_cyc();
            st = flash_read(dev, 0u, gBuf, len, path);
            t1 = ex_cyc();
            CacheP_wbInv(gBuf, sizeof gBuf, CacheP_TYPE_ALLD);
            crc = ex_crc32(gBuf, len);
            if (path == P_INDAC && rep == 0u) { refCrc = ex_crc32(gBuf, WIN_BYTES); refCrcUnc = ex_crc32(gBuf, UNC_BYTES); }
            pass = (st == SystemP_SUCCESS) && crc == (len == UNC_BYTES ? refCrcUnc : refCrc);
            check(pass, kPathName[path], dev);
            snprintf(suffix, sizeof suffix, "%s_r%u_mbps", kPathName[path], (unsigned)rep);
            kvf_x100("dev%u_div%u", dev, div, suffix, ex_mbps_x100(len, t1 - t0));
            snprintf(suffix, sizeof suffix, "%s_r%u_cycles", kPathName[path], (unsigned)rep);
            kvf("dev%u_div%u", dev, div, suffix, t1 - t0);
            if (rep == 0u) { snprintf(suffix, sizeof suffix, "%s_crc", kPathName[path]); kvf("dev%u_div%u", dev, div, suffix, crc); }
        }
    }
    {   /* weak-data flag: window is a single repeated byte (e.g. a blank flash) */
        uint32_t uni = 1;
        for (uint32_t i = 1; i < WIN_BYTES; i++) if (gBuf[i] != gBuf[0]) { uni = 0; break; }
        kvf("dev%u_div%u", dev, div, "window_uniform", uni);
    }
}

/* ---------------------------------------------------------------- 3. random-word latency */
static inline uint32_t xs32(uint32_t x) { x ^= x << 13; x ^= x >> 17; x ^= x << 5; return x; }
/* data dependency that is value neutral: x ^= v >> 32 (zero), but the CPU cannot start the next load before this one returns */
static inline void dep(uint32_t *x, uint32_t v) { __asm volatile("eor %0, %0, %1, lsr #32" : "+r"(*x) : "r"(v)); }

typedef struct { uint32_t cycles, state, sum; } lat_t;
static int32_t lat_run(uint32_t dev, uint32_t path, lat_t *o)
{
    uint32_t x = 0x2545F491u, sum = 0, t0, t1;
    volatile const uint32_t *w;
    if (path == P_INDAC) { window_set(dev, 0, 0); dac(dev, 0); }
    else { window_set(dev, path == P_DAC_CACHED, 0); dac(dev, 1); CacheP_inv((void *)gBase[dev], LAT_RANGE, CacheP_TYPE_ALLD); }
    w = (volatile const uint32_t *)gBase[dev];
    t0 = ex_cyc();
    for (uint32_t i = 0; i < LAT_N; i++) {
        uint32_t v, a;
        x = xs32(x);
        a = x & (LAT_RANGE - 1u) & ~3u;
        if (path == P_INDAC) {
            OSPI_Transaction t;
            uint32_t one = 0;
            OSPI_Transaction_init(&t);
            t.buf = &one; t.addrOffset = a; t.count = 4u;
            if (OSPI_readIndirect(gH[dev], &t) != SystemP_SUCCESS) return SystemP_FAILURE;
            v = one;
        } else {
            v = w[a >> 2];
        }
        __asm volatile("dsb");
        dep(&x, v);
        sum += v;
    }
    t1 = ex_cyc();
    o->cycles = t1 - t0; o->state = x; o->sum = sum;
    return SystemP_SUCCESS;
}

static void latency(uint32_t dev, uint32_t div)
{
    lat_t r[NPATH - 1u];                       /* indac, dac_cached, dac_uncached */
    uint32_t loop0, loop1;
    int32_t st = mode_1s(dev, div);
    check(st == SystemP_SUCCESS, "mode_1s (latency)", dev);
    loop0 = ex_cyc();
    { uint32_t x = 0x2545F491u; for (uint32_t i = 0; i < LAT_N; i++) { x = xs32(x); __asm volatile("dsb" ::: "memory"); } __asm volatile("" :: "r"(x)); }
    loop1 = ex_cyc();
    kvf("dev%u_div%u", dev, div, "lat_empty_loop_cycles_per_load", (loop1 - loop0) / LAT_N);
    for (uint32_t path = 0; path < 3u; path++) {
        char suffix[40];
        uint32_t per = 0;
        st = lat_run(dev, path, &r[path]);
        check(st == SystemP_SUCCESS, "latency read", dev);
        per = r[path].cycles / LAT_N;
        snprintf(suffix, sizeof suffix, "lat_%s_ns", kPathName[path]);
        kvf("dev%u_div%u", dev, div, suffix, (uint32_t)((uint64_t)per * 1000000000u / EX_CPU_HZ));   /* mean ns per dependent load, loop overhead included; 64-bit product (32 bits overflow from 5 cycles up) */
        if (path > 0u) check(r[path].state == r[0].state && r[path].sum == r[0].sum, "latency chain equals the INDAC chain", dev);
    }
    kvf("dev%u_div%u", dev, div, "lat_chain_state", r[0].state);
    kvf("dev%u_div%u", dev, div, "lat_chain_sum", r[0].sum);
    window_set(dev, 0, 0);
}

#if E1_ENABLE_FLASH_WRITE
/* ---------------------------------------------------------------- 4. scratch sector erase/program + code XIP (OFF by default) */
#define SCRATCH_DEV 1u               /* dev 1 (Macronix) carries no data of ours */
#define SCRATCH_OFF 0x7FF000u        /* last 4 KiB sector of the 8 MiB flash */
#define SCRATCH_LEN 0x1000u

/* THE address checker: no erase or program command leaves this file unless it targets the scratch sector of the scratch device */
static int e1_flash_write_ok(uint32_t dev, uint32_t off, uint32_t len)
{
    return dev == SCRATCH_DEV && len != 0u && off >= SCRATCH_OFF && len <= SCRATCH_LEN && (off - SCRATCH_OFF) <= (SCRATCH_LEN - len);
}

static int32_t wr_cmd(uint32_t dev, uint8_t op, uint32_t addr, uint8_t nAddr)
{
    OSPI_WriteCmdParams p;
    OSPI_WriteCmdParams_init(&p);
    p.cmd = op; p.cmdAddr = nAddr ? addr : OSPI_CMD_INVALID_ADDR; p.numAddrBytes = nAddr; p.txDataBuf = NULL; p.txDataLen = 0;
    return OSPI_writeCmd(gH[dev], &p);
}
static int32_t wait_wip(uint32_t dev, uint32_t timeout_ms)
{
    for (uint32_t i = 0; i < timeout_ms; i++) {
        uint8_t sr = 0xFF;
        if (cmd_read(dev, 0x05, OSPI_CMD_INVALID_ADDR, 0, 0, &sr, 1) == SystemP_SUCCESS && (sr & 1u) == 0u) return SystemP_SUCCESS;
        ClockP_usleep(1000u);
    }
    return SystemP_FAILURE;
}
static int32_t scratch_erase(uint32_t dev, uint32_t off)
{
    int32_t st;
    if (!e1_flash_write_ok(dev, off, SCRATCH_LEN)) return SystemP_FAILURE;
    dac(dev, 0);
    st = wr_cmd(dev, 0x06, 0, 0);                         /* WREN */
    if (st == SystemP_SUCCESS) st = wr_cmd(dev, 0x20, off, 3);   /* 4 KiB sector erase, 3 address bytes (1S power-on mode) */
    if (st == SystemP_SUCCESS) st = wait_wip(dev, 1000u);
    return st;
}
static int32_t scratch_program(uint32_t dev, uint32_t off, const uint8_t *src, uint32_t len)
{
    for (uint32_t o = 0; o < len; o += 256u) {
        OSPI_Transaction t;
        uint32_t n = (len - o) < 256u ? (len - o) : 256u;
        int32_t st;
        if (!e1_flash_write_ok(dev, off + o, n)) return SystemP_FAILURE;
        dac(dev, 0);
        st = wr_cmd(dev, 0x06, 0, 0);
        if (st != SystemP_SUCCESS) return st;
        OSPI_setXferOpCodes(gH[dev], 0x03, 0x02);          /* read 0x03, page program 0x02 */
        OSPI_Transaction_init(&t);
        t.buf = (void *)(uintptr_t)(src + o); t.addrOffset = off + o; t.count = n;
        st = OSPI_writeIndirect(gH[dev], &t);
        if (st == SystemP_SUCCESS) st = wait_wip(dev, 100u);
        if (st != SystemP_SUCCESS) return st;
    }
    return SystemP_SUCCESS;
}

/* position-independent Thumb kernel (16-bit instructions, no literals, relative branch only): r0 = iterations; 32 x { r1 += r2; r2 ^= r1 } per iteration.
 * It is assembled as DATA and copied into the scratch sector, then called through the flash DAC window (code XIP). */
__asm__(
    ".section .rodata.e1xip,\"a\"\n"
    ".balign 4\n"
    ".thumb\n"
    ".syntax unified\n"
    ".global e1_xip_start\n"
    ".global e1_xip_end\n"
    "e1_xip_start:\n"
    "    movs r1, #0\n"
    "    movs r2, #7\n"
    "1:\n"
    "    .rept 32\n"
    "    adds r1, r1, r2\n"
    "    eors r2, r2, r1\n"
    "    .endr\n"
    "    subs r0, r0, #1\n"
    "    bne 1b\n"
    "    mov r0, r1\n"
    "    bx lr\n"
    ".balign 4\n"
    "e1_xip_end:\n"
    ".text\n"
);
extern const uint8_t e1_xip_start[], e1_xip_end[];
#define XIP_ITERS 500u
static uint32_t xip_ref(uint32_t n)
{
    uint32_t r1 = 0, r2 = 7;
    while (n--) for (uint32_t k = 0; k < 32u; k++) { r1 += r2; r2 ^= r1; }
    return r1;
}

static void xip_leg(void)
{
    const uint32_t dev = SCRATCH_DEV, blob = (uint32_t)(e1_xip_end - e1_xip_start);
    uint32_t want = xip_ref(XIP_ITERS), crcSrc = ex_crc32(e1_xip_start, blob);
    int32_t st;
    uint8_t back[256] __attribute__((aligned(32)));
    check(blob <= 256u, "xip blob fits one page", dev);
    st = mode_1s(dev, 16u);
    st = scratch_erase(dev, SCRATCH_OFF);
    check(st == SystemP_SUCCESS, "scratch erase", dev);
    st = scratch_program(dev, SCRATCH_OFF, e1_xip_start, blob);
    check(st == SystemP_SUCCESS, "scratch program", dev);
    memset(back, 0, sizeof back);
    st = flash_read(dev, SCRATCH_OFF, back, 256u, P_INDAC);
    check(st == SystemP_SUCCESS && ex_crc32(back, blob) == crcSrc, "scratch read-back CRC", dev);
    ex_kv_hex("xip_blob_crc", crcSrc);
    for (uint32_t cached = 0; cached < 2u; cached++) {
        uint32_t (*fn)(uint32_t) = (uint32_t (*)(uint32_t))(uintptr_t)(gBase[dev] + SCRATCH_OFF + 1u);   /* +1: Thumb */
        uint32_t t0, t1, got;
        char key[48];
        window_set(dev, cached, 1);
        dac(dev, 1);
        __asm volatile("dsb\n isb" ::: "memory");
        t0 = ex_cyc();
        got = fn(XIP_ITERS);
        t1 = ex_cyc();
        check(got == want, "xip result", dev);
        snprintf(key, sizeof key, "xip_%s_cycles", cached ? "cached" : "uncached");
        ex_kv(key, t1 - t0);
    }
    window_set(dev, 0, 0);
}
#endif

/* ---------------------------------------------------------------- main */
void ospi_flash_bench_main(void)
{
    uint32_t t0, probe;
    static const uint32_t kDiv[NDEV][2] = { { 8u, 4u }, { 16u, 8u } };     /* dev 0: 10.4 / 20.8 MHz, dev 1: 10.4 / 20.8 MHz */
    fill_dma_cfg();
    Drivers_open();
    ex_pmu_init();
    for (uint32_t d = 0; d < NDEV; d++) {
        gH[d] = OSPI_getHandle(d == 0u ? CONFIG_OSPI0 : CONFIG_OSPI1);
        check(gH[d] != NULL, "OSPI handle", d);
        if (gH[d] == NULL) { ex_result("ospi_flash_bench", 0); return; }
        gBase[d] = OSPI_getFlashDataBaseAddr(gH[d]);
        gDacOn[d] = 0;
        window_set(d, 0, 0);
    }
    DebugP_log("ospi_flash_bench: LP-AM261, 2 x octal NOR, 1S 0x03 reads, flash write %s\r\n", E1_ENABLE_FLASH_WRITE ? "ENABLED (scratch sector of dev 1)" : "off");
    t0 = ex_cyc(); ClockP_usleep(1000u); probe = ex_cyc() - t0;
    ex_kv("cpu_cycles_per_ms_probe", probe);
    ex_kv("flash_write_enabled", E1_ENABLE_FLASH_WRITE);
    for (uint32_t d = 0; d < NDEV; d++) {
        identify(d);
        for (uint32_t k = 0; k < 2u; k++) throughput(d, kDiv[d][k]);
        latency(d, kDiv[d][0]);
    }
#if E1_ENABLE_FLASH_WRITE
    xip_leg();
#endif
    ex_result("ospi_flash_bench", gOk);
}

int main(void)
{
    System_init();
    Board_init();

    ospi_flash_bench_main();

    Board_deinit();
    System_deinit();
    return 0;
}
