/*
 * ospi_psram_bench (E2): standalone OSPI PSRAM benchmark for the APS12808L 16 MB octal DDR PSRAM of the LP-AM261 (OSPI1, window 0xA0000000) on MCU+ SDK 26.01.00.08 LTS.
 * Synthetic workload only: a fixed pseudo-random pattern (seed EX_PAT_SEED) is written once, every transfer is checked word by word and by CRC32.
 *
 * DEFAULT BUILD (PSRAM_DIAG 0) = shipped_flow(): Ram_open() tunes the OSPI1 PHY at 125 MHz (OSPI_getPhyEnableSuccess() == 1 required; silent fallback to non-PHY fails immediately),
 * then applies the INDAC read rules ("option (e)"): +4 B INDAC over-read, 32 B-aligned PSRAM start, 1 KB chunks, no write under PIPELINE_PHY.
 *   startup  PMIC TPS65036xx watchdog disabled (Board_driversOpen: PMIC_open + PMIC_configure), PSRAM brought up and PHY-tuned by SDK 26.01 Ram_open() at 125 MHz
 *   indac    PHY on, PIPELINE_PHY off: INDAC queued (indac_q) and INDAC sequential (indac_seq) at 1 KB and 64 KB with +4 B over-read, plus 3-pattern 128 KB write+readback
 *   writes   every PSRAM write runs with the PHY and PIPELINE_PHY off at the SysConfig divider (KV write_phy=0, write_sck_hz); the 125 MHz PHY covers reads only
 *   soak     (PSRAM_SOAK_SECONDS > 0, PMU time) writes 128 KB (PHY off) and reads back via PHY INDAC queued +4 B only (not INDAC sequential, not EDMA DAC), every word checked
 *   dac      (phy125_pipe) PHY + PIPELINE_PHY chained DAC frames via EDMA at 1 KB and 64 KB. LAST on purpose: an earlier harness measured that an INDAC read straight after a pipelined DAC read
 *            never delivers FIFO data (3 of 3 runs), so nothing INDAC runs after this leg.
 *
 * The earlier diagnostic legs (bench1-10) are built only with PSRAM_DIAG=1.
 * Output: "RESULT ospi_psram_bench PASS|FAIL" last, "KV key=value" for every number. MB/s values are hundredths (KV x_mbps=166.00).
 * The INDAC launch / queue / EDMA drain sequences are the register sequences of the earlier SDK 26.01 harness (OSPI_lld_readIndirect order).
 */
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <kernel/dpl/DebugP.h>
#include <kernel/dpl/ClockP.h>
#include <kernel/dpl/CacheP.h>
#include <drivers/ospi.h>
#include <drivers/edma.h>
#include <drivers/ospi/v0/cslr_ospi.h>
#include <drivers/soc.h>
#include <drivers/hw_include/cslr.h>
#include "ti_drivers_config.h"
#include "ti_drivers_open_close.h"
#include "ti_board_config.h"
#include "ti_board_open_close.h"
#include "ex_common.h"

#ifndef PSRAM_SOAK_SECONDS
#define PSRAM_SOAK_SECONDS 0           /* N > 0: soak of N seconds of PMU time in the shipped flow: 128 KB written with the PHY off, read back through the PHY by INDAC queued only; 0 = off. */
#endif
#ifndef PSRAM_DIAG
#define PSRAM_DIAG 0                   /* 1 = the diagnostic legs (bench1-10: PHY tuning sweeps, watermark / shmoo, per-divider legs, stall diagnostic). Default 0 = the shipped example. */
#endif
#ifndef PSRAM_PHY_LEG
#define PSRAM_PHY_LEG 0                /* no effect on the shipped flow (the SDK 11.00 build used it for an extra PHY-on leg) */
#endif

#ifndef BENCH5_EXTRA
#define BENCH5_EXTRA 0                 /* 1 = also run the bench5 watermark sweep and fine shmoo (replaced by bench6 in this image) */
#endif

#ifndef BENCH7
#define BENCH7 1                       /* 1 = run bench7 (PHY OFF d2 robustness) instead of the bench1-6 flow */
#endif
#ifndef BENCH9
#define BENCH9 1                       /* 1 (with BENCH7 1) = bench9: stall diagnostic (status block, no-OSPI control loop, throttled PHY-off soak) instead of bench8 */
#endif
#ifndef B9_CTL_SECONDS
#define B9_CTL_SECONDS 120u            /* bench9 control loop (no OSPI traffic), seconds of PMU time */
#endif
#ifndef B9_SOAK_SECONDS
#define B9_SOAK_SECONDS 300u           /* bench9 PHY-off soak, seconds of PMU time */
#endif
#ifndef B9_PRINT_EVERY
#define B9_PRINT_EVERY 64u             /* bench9 soak: one console line per this many iterations (power of two) */
#endif
#ifndef B7_SOAK_SECONDS
#if PSRAM_DIAG
#define B7_SOAK_SECONDS 300u           /* bench7 soak wall time (diagnostic image) */
#else
#define B7_SOAK_SECONDS PSRAM_SOAK_SECONDS
#endif
#endif

#define PS_BASE     0xA0000000u
#define PS_OFF      0x200000u          /* test region start: 32 B aligned, clear of the driver's attack vector at offset 0 */
#define PS_FILL     0x20000u           /* 128 KiB written with the pattern */
#define XFER_MAX    65536u
#define REPS        7u
#define CHUNK       1024u              /* PSRAM page = 1 KB: a linear INDAC read wraps inside its row beyond it  */
#define TMO         60000000u          /* cycles (120 ms) */
#define SPIN_MAX    80000000u          /* bench8: poll-count bound per transfer, independent of the PMU cycle counter (bench7 stalled in an EDMA status poll the cycle-count timeout never ended) */
#define TMO_HIT(t0_) (ex_cyc() - (t0_) > TMO || ++gSpin > SPIN_MAX)

extern OSPI_Config gOspiConfig[];

static uint8_t gDst[XFER_MAX + 256u] __attribute__((aligned(128)));
static OSPI_Handle gH;
static volatile CSL_ospi_flash_cfgRegs *gR;
static uint32_t gEdmaBase, gEdmaRegion, gCh, gTcc, gParam, gAbort;
static const char *gWhy = "none";                           /* which wait timed out first (KV abort_why) */
static int gOk = 1;
static uint32_t gSpin;                                       /* polls in the current transfer (reset at each xfer_* entry) */
static uint32_t gCpuW0, gCpuW1;                              /* first two words xfer_indac_cpu popped from the FIFO (bench6) */
static uint32_t gWm = 16u;                                   /* INDIRECT_READ_XFER_WATERMARK_REG written by indac_begin (bench5 sweeps it: 4, 8, 16, 32) */
static uint32_t gCidx[2] = { 0xFFFFFFFFu, 0xFFFFFFFFu };     /* destCIdx of the queued path per extra (0, 4): chosen by the probe */

typedef struct { uint32_t total, ok; } tm_t;

static inline void irq_off(void) { __asm volatile("cpsid i" ::: "memory"); }
static inline void irq_on(void)  { __asm volatile("cpsie i" ::: "memory"); }

static void check(int cond, const char *what)
{
    if (!cond) { gOk = 0; DebugP_log("CHECK FAIL: %s\r\n", what); }
}
static void kvs(const char *cfg, const char *path, uint32_t n, const char *suffix, uint32_t v, int x100)
{
    char key[72];
    snprintf(key, sizeof key, "%s_%s_%u_%s", cfg, path, (unsigned)n, suffix);
    if (x100) ex_kv_x100(key, v); else ex_kv(key, v);
}

/* ---------------------------------------------------------------- EDMA helpers */
static void param_set(uint32_t acnt, uint32_t bcnt, uint32_t ccnt, int32_t dbidx, int32_t sbidx, int32_t scidx, int32_t dcidx, uint32_t dst, uint32_t src, uint32_t chain)
{
    EDMACCPaRAMEntry p;
    EDMA_ccPaRAMEntry_init(&p);
    p.srcAddr = (uint32_t)SOC_virtToPhy((void *)(uintptr_t)src);
    p.destAddr = (uint32_t)SOC_virtToPhy((void *)(uintptr_t)dst);
    p.aCnt = (uint16_t)acnt; p.bCnt = (uint16_t)bcnt; p.cCnt = (uint16_t)ccnt; p.bCntReload = (uint16_t)bcnt;
    p.srcBIdx = (int16_t)sbidx; p.destBIdx = (int16_t)dbidx; p.srcCIdx = (int16_t)scidx; p.destCIdx = (int16_t)dcidx;
    p.srcBIdxExt = (int8_t)EDMA_PARAM_BIDX_EXT(sbidx); p.destBIdxExt = (int8_t)EDMA_PARAM_BIDX_EXT(dbidx);
    p.linkAddr = 0xFFFFu;
    p.opt |= EDMA_OPT_SYNCDIM_MASK | EDMA_OPT_TCINTEN_MASK | ((gCh << EDMA_OPT_TCC_SHIFT) & EDMA_OPT_TCC_MASK);
    if (chain) p.opt |= EDMA_OPT_ITCCHEN_MASK;       /* every frame completion re-triggers the channel: frame k+1 starts without the CPU */
    EDMA_setPaRAM(gEdmaBase, gParam, &p);
}
static void edma_abort(void)
{
    EDMA_clrCCErr(gEdmaBase, 0xFFFFFFFFu);
    EDMA_disableTransferRegion(gEdmaBase, gEdmaRegion, gCh, EDMA_TRIG_MODE_MANUAL);
    EDMA_clrMissEvtRegion(gEdmaBase, gEdmaRegion, gCh);
    EDMA_clrEvtRegion(gEdmaBase, gEdmaRegion, gCh);
}

/* ---------------------------------------------------------------- INDAC: one read of n bytes from device offset doff, EDMA drains the FIFO (SDK order: START, wait for first data, trigger EDMA) */
#define RDX(f) CSL_OSPI_FLASH_CFG_INDIRECT_READ_XFER_CTRL_REG_##f##_FLD_MASK
#define RD_START(off, nb) do { gR->INDIRECT_READ_XFER_START_REG = (off); gR->INDIRECT_READ_XFER_NUM_BYTES_REG = (nb); gR->INDIRECT_READ_XFER_CTRL_REG = RDX(START); } while (0)

static void indac_begin(void)
{
    gR->CONFIG_REG &= ~CSL_OSPI_FLASH_CFG_CONFIG_REG_ENB_DIR_ACC_CTLR_FLD_MASK;
    gR->IND_AHB_ADDR_TRIGGER_REG = 0u;
    gR->INDIRECT_READ_XFER_WATERMARK_REG = gWm;
}
static void indac_end(void)
{
    for (uint32_t i = 0; i < 6u && (gR->INDIRECT_READ_XFER_CTRL_REG & (RDX(IND_OPS_DONE_STATUS) | RDX(NUM_IND_OPS_DONE))); i++)
        gR->INDIRECT_READ_XFER_CTRL_REG = RDX(IND_OPS_DONE_STATUS);          /* write 1 to clear */
    gR->CONFIG_REG |= CSL_OSPI_FLASH_CFG_CONFIG_REG_ENB_DIR_ACC_CTLR_FLD_MASK;
    gR->IND_AHB_ADDR_TRIGGER_REG = 0x04000000u;
    __asm volatile("dsb" ::: "memory");
}

/* sequential chunks: every chunk is a complete INDAC read of chunk+extra bytes into its own EDMA drain (the extra word is overwritten by the next chunk) */
static void xfer_indac_seq(tm_t *m, uint32_t dst, uint32_t doff, uint32_t n, uint32_t chunk, uint32_t extra)
{
    gSpin = 0;
    uint32_t t0 = ex_cyc(), ok = 1;
    CacheP_wb((void *)dst, n + extra, CacheP_TYPE_L1D);
    for (uint32_t o = 0; o < n && ok && !gAbort; o += chunk) {
        uint32_t rl = chunk + extra, t = ex_cyc(), t4;
        param_set(4u, rl / 4u, 1u, 4, 0, 0, 0, dst + o, PS_BASE, 0);
        EDMA_clrIntrRegion(gEdmaBase, gEdmaRegion, gCh);     /* param_set() programs TCC = gCh: the completion bit is gCh, not the separately allocated gTcc */
        __asm volatile("dsb" ::: "memory");
        indac_begin();
        RD_START(doff + o, rl);
        while ((gR->SRAM_FILL_REG & CSL_OSPI_FLASH_CFG_SRAM_FILL_REG_SRAM_FILL_INDAC_READ_FLD_MASK) == 0u) if (TMO_HIT(t)) { ok = 0; gWhy = "indac_seq_first_data"; break; }
        if (ok) {
            EDMA_enableTransferRegion(gEdmaBase, gEdmaRegion, gCh, EDMA_TRIG_MODE_MANUAL);
            t4 = ex_cyc();
            while (EDMA_readIntrStatusRegion(gEdmaBase, gEdmaRegion, gCh) != 1u) if (TMO_HIT(t4)) { ok = 0; gWhy = "indac_seq_edma_done"; edma_abort(); break; }
            t4 = ex_cyc();
            while (!(gR->INDIRECT_READ_XFER_CTRL_REG & RDX(IND_OPS_DONE_STATUS))) if (TMO_HIT(t4)) { ok = 0; gWhy = "indac_seq_ops_done"; break; }
        }
        if (!ok) { gR->INDIRECT_READ_XFER_CTRL_REG = RDX(CANCEL); gAbort = 1; }
        indac_end();
        EDMA_clrIntrRegion(gEdmaBase, gEdmaRegion, gCh);
    }
    CacheP_inv((void *)dst, n + extra, CacheP_TYPE_L1D);
    m->total = ex_cyc() - t0; m->ok = ok;
}

/* CPU-drained single INDAC read (bench5): the CPU pops the FIFO word by word through the INDAC window (0xA0000000 is a Device region: one bus access per load),
 * every word waits for SRAM_FILL != 0 with a cycle timeout, so an empty FIFO ends the leg instead of hanging the bus. Same launch / end sequence as the EDMA path. */
static void xfer_indac_cpu(tm_t *m, uint32_t dst, uint32_t doff, uint32_t n, uint32_t extra)
{
    gSpin = 0;
    uint32_t t0 = ex_cyc(), ok = 1, rl = n + extra, t = ex_cyc();
    volatile uint32_t *win = (volatile uint32_t *)PS_BASE;
    uint32_t *d = (uint32_t *)(uintptr_t)dst;
    CacheP_wb((void *)dst, rl, CacheP_TYPE_L1D);
    indac_begin();
    RD_START(doff, rl);
    for (uint32_t i = 0; i < rl / 4u && ok; i++) {
        while ((gR->SRAM_FILL_REG & CSL_OSPI_FLASH_CFG_SRAM_FILL_REG_SRAM_FILL_INDAC_READ_FLD_MASK) == 0u) if (TMO_HIT(t)) { ok = 0; gWhy = "indac_cpu_fifo_empty"; break; }
        if (!ok) break;
        d[i] = *win;
        if (i == 0u) gCpuW0 = d[0]; else if (i == 1u) gCpuW1 = d[1];       /* raw FIFO words as the CPU got them: independent of the cache write-back below */
        t = ex_cyc();
    }
    if (ok) {
        t = ex_cyc();
        while (!(gR->INDIRECT_READ_XFER_CTRL_REG & RDX(IND_OPS_DONE_STATUS))) if (TMO_HIT(t)) { ok = 0; gWhy = "indac_cpu_ops_done"; break; }
    }
    if (!ok) { gR->INDIRECT_READ_XFER_CTRL_REG = RDX(CANCEL); gAbort = 1; }
    indac_end();
    CacheP_wbInv((void *)dst, rl, CacheP_TYPE_L1D);          /* the CPU wrote the words into the cache: CacheP_inv alone (bench5) discarded them and the caller read the poison back */
    m->total = ex_cyc() - t0; m->ok = ok;
}

/* queued chunks: the controller holds one running and one queued indirect read; ONE PaRAM set (AB-synchronised frames of (chunk+extra)/4 words, chained)
 * drains the FIFO for the whole transfer while the CPU feeds the queue whenever RD_QUEUED clears. destCIdx = cidx (frame start to frame start). */
static void xfer_indac_q(tm_t *m, uint32_t dst, uint32_t doff, uint32_t n, uint32_t chunk, uint32_t extra, uint32_t cidx)
{
    gSpin = 0;
    uint32_t nch = n / chunk, rl = chunk + extra, k = 0, ok = 1, t0 = ex_cyc(), t3, t4;
    CacheP_wb((void *)dst, n + extra, CacheP_TYPE_L1D);
    param_set(4u, rl / 4u, nch, 4, 0, 0, (int32_t)cidx, dst, PS_BASE, nch > 1u);
    EDMA_clrIntrRegion(gEdmaBase, gEdmaRegion, gCh);
    __asm volatile("dsb" ::: "memory");
    indac_begin();
    RD_START(doff + k * chunk, rl); k++;
    if (k < nch) { RD_START(doff + k * chunk, rl); k++; }
    t3 = ex_cyc();
    while ((gR->SRAM_FILL_REG & CSL_OSPI_FLASH_CFG_SRAM_FILL_REG_SRAM_FILL_INDAC_READ_FLD_MASK) == 0u) if (TMO_HIT(t3)) { ok = 0; gWhy = "indac_q_first_data"; break; }
    if (ok) {
        t3 = ex_cyc();
        EDMA_enableTransferRegion(gEdmaBase, gEdmaRegion, gCh, EDMA_TRIG_MODE_MANUAL);
        for (;;) {
            t4 = ex_cyc();
            if (EDMA_readIntrStatusRegion(gEdmaBase, gEdmaRegion, gCh) == 1u) break;
            if (k < nch && !(gR->INDIRECT_READ_XFER_CTRL_REG & RDX(RD_QUEUED))) { RD_START(doff + k * chunk, rl); k++; }
            if (t4 - t3 > TMO || ++gSpin > SPIN_MAX) { ok = 0; gWhy = "indac_q_edma_done"; edma_abort(); break; }
        }
    }
    t4 = ex_cyc();
    while (gR->INDIRECT_READ_XFER_CTRL_REG & (RDX(RD_QUEUED) | RDX(RD_STATUS))) if (TMO_HIT(t4)) { ok = 0; gWhy = "indac_q_idle"; break; }
    if (!ok) { gR->INDIRECT_READ_XFER_CTRL_REG = RDX(CANCEL); gAbort = 1; }
    indac_end();
    EDMA_clrIntrRegion(gEdmaBase, gEdmaRegion, gCh);
    CacheP_inv((void *)dst, n + extra, CacheP_TYPE_L1D);
    m->total = ex_cyc() - t0; m->ok = ok && k == nch;
}

/* DAC window -> destination, chained frames: one trigger, one TC request per frame (srcCIdx = destCIdx = frame) */
static void xfer_dac_chain(tm_t *m, uint32_t dst, uint32_t src, uint32_t n, uint32_t frame)
{
    gSpin = 0;
    uint32_t t0 = ex_cyc(), t2, ok = 1;
    CacheP_wb((void *)dst, n, CacheP_TYPE_L1D);
    CacheP_inv((void *)src, n, CacheP_TYPE_L1D);
    param_set(frame, 1u, n / frame, 0, 0, (int32_t)frame, (int32_t)frame, dst, src, n / frame > 1u);
    EDMA_clrIntrRegion(gEdmaBase, gEdmaRegion, gCh);
    __asm volatile("dsb" ::: "memory");
    t2 = ex_cyc();
    EDMA_enableTransferRegion(gEdmaBase, gEdmaRegion, gCh, EDMA_TRIG_MODE_MANUAL);
    while (EDMA_readIntrStatusRegion(gEdmaBase, gEdmaRegion, gCh) != 1u) if (TMO_HIT(t2)) { ok = 0; gWhy = "dac_chain_edma_done"; edma_abort(); break; }
    EDMA_clrIntrRegion(gEdmaBase, gEdmaRegion, gCh);
    __asm volatile("dsb" ::: "memory");
    CacheP_inv((void *)dst, n, CacheP_TYPE_L1D);
    m->total = ex_cyc() - t0; m->ok = ok;
}

/* DAC window -> destination, NON-chained frames (bench5): the CPU re-triggers the channel for frame k+1 only after frame k reported done (no ITCCHEN) */
static void xfer_dac_manual(tm_t *m, uint32_t dst, uint32_t src, uint32_t n, uint32_t frame)
{
    gSpin = 0;
    uint32_t t0 = ex_cyc(), t2, ok = 1;
    CacheP_wb((void *)dst, n, CacheP_TYPE_L1D);
    CacheP_inv((void *)src, n, CacheP_TYPE_L1D);
    for (uint32_t o = 0; o < n && ok; o += frame) {
        param_set(frame, 1u, 1u, 0, 0, 0, 0, dst + o, src + o, 0);
        EDMA_clrIntrRegion(gEdmaBase, gEdmaRegion, gCh);
        __asm volatile("dsb" ::: "memory");
        t2 = ex_cyc();
        EDMA_enableTransferRegion(gEdmaBase, gEdmaRegion, gCh, EDMA_TRIG_MODE_MANUAL);
        while (EDMA_readIntrStatusRegion(gEdmaBase, gEdmaRegion, gCh) != 1u) if (TMO_HIT(t2)) { ok = 0; gWhy = "dac_manual_edma_done"; edma_abort(); break; }
        EDMA_clrIntrRegion(gEdmaBase, gEdmaRegion, gCh);
    }
    __asm volatile("dsb" ::: "memory");
    CacheP_inv((void *)dst, n, CacheP_TYPE_L1D);
    m->total = ex_cyc() - t0; m->ok = ok;
}

/* ---------------------------------------------------------------- PHY tuning diagnostics 
 * OSPI_phyTuneDDR returns -1 from ~14 places (rx/tx boundary searches finding no passing point, or the final read-back of the attack vector failing) and
 * the return code says nothing about which. These helpers read the attack vector with the PHY on at fixed settings (a coarse shmoo), read back the PSRAM mode
 * registers and the controller registers, and drive the tuner over the parameters its source shows to matter (read latency MR0, read dummy cycles, search window, DLL lock mode). */
typedef struct { int32_t txDLL, rxDLL, rdDelay; } PhyPt;                     /* same layout as OSPI_PhyConfig of ospi_phy_am26x_lld.c (private there) */
extern void OSPI_lld_phyBasicConfig(void *hOspi);
extern void OSPI_lld_phySetRdDelayTxRxDLL(void *hOspi, PhyPt *pt);

#define AV_WORDS 32u                                                          /* 128 B driver attack vector (OSPI_FLASH_ATTACK_VECTOR_SIZE) */
static void *lld(void) { return &((OSPI_Object *)((OSPI_Config *)gH)->object)->ospilldObject; }
static OSPI_PhyConfiguration *phycfg(void) { return &((OSPI_Object *)((OSPI_Config *)gH)->object)->ospilldInitObject.phyConfiguration; }

/* number of the 32 attack-vector words read correctly through the DAC window; gotFirst/wantFirst = first mismatching word */
static uint32_t av_match(uint32_t *gotFirst, uint32_t *wantFirst)
{
    uint32_t vec = 0, vsz = 0, good = 0;
    const uint8_t *v;
    volatile const uint32_t *src = (volatile const uint32_t *)PS_BASE;
    int seen = 0;
    OSPI_phyGetTuningData(&vec, &vsz);
    v = (const uint8_t *)(uintptr_t)vec;
    OSPI_enableDacMode(gH);
    for (uint32_t i = 0; i < AV_WORDS; i++) {
        uint32_t want = (uint32_t)v[4u * i] | ((uint32_t)v[4u * i + 1u] << 8) | ((uint32_t)v[4u * i + 2u] << 16) | ((uint32_t)v[4u * i + 3u] << 24), got = src[i];
        if (got == want) good++;
        else if (!seen) { seen = 1; if (gotFirst) *gotFirst = got; if (wantFirst) *wantFirst = want; }
    }
    return good;
}

static uint32_t mr_read(uint32_t ma)
{
    OSPI_ReadCmdParams r;
    uint8_t b[2] = { 0xEEu, 0xEEu };
    OSPI_ReadCmdParams_init(&r);
    r.cmd = 0x40u; r.cmdAddr = ma; r.rxDataBuf = b; r.rxDataLen = 2; r.dummyBits = 5u; r.numAddrBytes = 4;   /* gRamDevCfg_APS12808LOBMx: cmdRegRd 0x40, dummyClksCmd 5 */
    if (OSPI_readCmd(gH, &r) != SystemP_SUCCESS) return 0xFFFFFFFFu;
    return b[0];
}
static int mr_write(uint32_t ma, uint8_t v)
{
    OSPI_WriteCmdParams w;
    OSPI_WriteCmdParams_init(&w);
    w.cmd = 0xC0u; w.cmdAddr = ma; w.txDataBuf = &v; w.txDataLen = 1; w.numAddrBytes = 4;                    /* cmdRegWr 0xC0 */
    return OSPI_writeCmd(gH, &w);
}

static void kv_regs(const char *tag)
{
    char key[64];
    snprintf(key, sizeof key, "regs_%s_config", tag);          ex_kv_hex(key, gR->CONFIG_REG);
    snprintf(key, sizeof key, "regs_%s_dev_instr_rd", tag);    ex_kv_hex(key, gR->DEV_INSTR_RD_CONFIG_REG);
    snprintf(key, sizeof key, "regs_%s_rd_data_capture", tag); ex_kv_hex(key, gR->RD_DATA_CAPTURE_REG);
    snprintf(key, sizeof key, "regs_%s_phy_config", tag);      ex_kv_hex(key, gR->PHY_CONFIGURATION_REG);
    snprintf(key, sizeof key, "regs_%s_phy_master", tag);      ex_kv_hex(key, gR->PHY_MASTER_CONTROL_REG);
    snprintf(key, sizeof key, "regs_%s_dll_obs_lower", tag);   ex_kv_hex(key, gR->DLL_OBSERVABLE_LOWER_REG);
}
#if PSRAM_DIAG
static void kv_mrs(const char *tag)
{
    char key[64];
    snprintf(key, sizeof key, "mr0_%s", tag); ex_kv_hex(key, mr_read(0u));
    snprintf(key, sizeof key, "mr4_%s", tag); ex_kv_hex(key, mr_read(4u));
    snprintf(key, sizeof key, "mr8_%s", tag); ex_kv_hex(key, mr_read(8u));
}

/* coarse shmoo with the PHY on (tx/rx DLL step 8, rdDelay 0..3), pipeline off: one KV per (rdDelay, txDLL) with 16 hex digits = rxDLL 0,8..120;
 * digit = correct attack-vector words scaled 0..14 (F = all 32 words right). Returns the number of fully passing points. */
static uint32_t phy_scan(const char *tag)
{
    uint32_t pass = 0, best = 0;
    PhyPt best_pt = { 0, 0, 0 };
    char key[72], row[20];
    uint32_t gf = 0, wf = 0, bgf = 0, bwf = 0;
    OSPI_disablePhy(gH);
    OSPI_enablePhy(gH);
    OSPI_disablePhyPipeline(gH);
    OSPI_lld_phyBasicConfig(lld());
    for (int32_t rd = 0; rd < 4; rd++) {
        for (int32_t tx = 0; tx < 128; tx += 8) {
            for (int32_t rx = 0; rx < 128; rx += 8) {
                PhyPt pt = { tx, rx, rd };
                uint32_t n;
                OSPI_lld_phySetRdDelayTxRxDLL(lld(), &pt);
                n = av_match(&gf, &wf);
                row[rx / 8] = (n == AV_WORDS) ? 'F' : "0123456789abcde"[n * 15u / AV_WORDS];
                if (n == AV_WORDS) pass++;
                if (n > best) { best = n; best_pt = pt; bgf = gf; bwf = wf; }
            }
            row[16] = 0;
            snprintf(key, sizeof key, "scan_%s_rd%d_tx%03d", tag, (int)rd, (int)tx);
            ex_kv_s(key, row);
        }
    }
    OSPI_disablePhy(gH);
    snprintf(key, sizeof key, "scan_%s_pass_points", tag);   ex_kv(key, pass);
    snprintf(key, sizeof key, "scan_%s_best_words", tag);    ex_kv(key, best);
    snprintf(key, sizeof key, "scan_%s_best_tx", tag);       ex_kv(key, (uint32_t)best_pt.txDLL);
    snprintf(key, sizeof key, "scan_%s_best_rx", tag);       ex_kv(key, (uint32_t)best_pt.rxDLL);
    snprintf(key, sizeof key, "scan_%s_best_rd", tag);       ex_kv(key, (uint32_t)best_pt.rdDelay);
    if (best < AV_WORDS) {
        snprintf(key, sizeof key, "scan_%s_best_first_bad_got", tag);  ex_kv_hex(key, bgf);
        snprintf(key, sizeof key, "scan_%s_best_first_bad_want", tag); ex_kv_hex(key, bwf);
    }
    return pass;
}

#endif

/* tuner parameters the sweep varies; mr0 0 / dummy 0 = leave as the SDK RAM driver programmed them */
typedef struct { uint8_t mr0, dummy, wide, lock_full; } Variant;
static const Variant kVar[] = {
    { 0x00, 0, 0, 0 },     /* 0: as the SDK 11.00 Ram_open + SysConfig left it (the bench2 configuration: MR0 0x25, read dummy 7) */
    { 0x29, 9, 1, 0 },     /* 1: diagnostic run 3 showed only MR0 0x29 + dummy 9 reads PHY-off besides the as-found pair; wide window on it = the earlier SDK 26.01 configuration (tries first, so the PHY legs run with it if it tunes) */
    { 0x00, 0, 1, 0 },     /* 2: wide search window on the as-found config (the only variant that tuned in bench3, as variant 1) */
    { 0x29, 0, 0, 0 },     /* 3: MR0 0x29 = the value read back in the earlier SDK 26.01 harness (SDK 26.01 driver) */
    { 0x29, 0, 1, 0 },
    { 0x2D, 0, 0, 0 },     /* 5: MR0 0x2D = next read-latency code up */
    { 0x2D, 0, 1, 0 },
    { 0x00, 9, 0, 0 },     /* 7: read dummy cycles: the earlier SDK 26.01 harness read back DEV_INSTR_RD dummy = 9 (8 with PHY on) with MR0 0x29; 11.00 programs 7 */
    { 0x29, 9, 0, 0 },     /* 8 */
    { 0x2D, 9, 0, 0 },
    { 0x00, 8, 0, 0 },     /* 10: dummy 8 / 10 / 6 */
    { 0x29, 8, 0, 0 },
    { 0x2D, 8, 0, 0 },
    { 0x00, 10, 0, 0 },
    { 0x29, 10, 0, 0 },
    { 0x2D, 10, 0, 0 },
    { 0x00, 6, 0, 0 },
    { 0x29, 6, 0, 0 },
    { 0x2D, 6, 0, 0 },
    /* DLL full-cycle lock ({ .., 1 }) is NOT swept: OSPI_lld_phyResyncDLL waits for the DLL lock without a timeout, an unlockable setting would hang the run */
};
#define NVAR ((uint32_t)(sizeof kVar / sizeof kVar[0]))
static OSPI_PhyWindowParams gWinDefault;
static uint32_t gLockDefault, gMr0Found, gDummyFound, gCapFound;

/* programs the variant (PHY off), finds a PHY-off read-capture delay that reads the attack vector (0..8, like Ram_open), returns that delay (99 = none) */
static uint32_t apply_variant(const Variant *v)
{
    OSPI_PhyConfiguration *c = phycfg();
    uint32_t cap = 99u;
    OSPI_disablePhy(gH);
    OSPI_configBaudrate(gH, 4u);
    if (v->mr0) mr_write(0u, v->mr0); else if (gMr0Found != 0xFFFFFFFFu) mr_write(0u, (uint8_t)gMr0Found);
    OSPI_setReadDummyCycles(gH, v->dummy ? v->dummy : gDummyFound);
    for (uint32_t d = 0; d <= 8u && cap == 99u; d++) {
        OSPI_setRdDataCaptureDelay(gH, d);
        if (av_match(NULL, NULL) == AV_WORDS) cap = d;
    }
    if (cap == 99u) OSPI_setRdDataCaptureDelay(gH, gCapFound);
    c->tuningWindowParams = gWinDefault;
    if (v->wide) {
        c->tuningWindowParams.txDllLowWindowEnd = 96;  c->tuningWindowParams.txDllHighWindowStart = 0;  c->tuningWindowParams.txDllHighWindowEnd = 127;
        c->tuningWindowParams.rxLowSearchEnd = 127;    c->tuningWindowParams.rxHighSearchStart = 0;
        c->tuningWindowParams.rdDelayMin = 0;          c->tuningWindowParams.rdDelayMax = 4;
    }
    c->dllLockMode = v->lock_full ? OSPI_PHY_DLL_FULL_CYCLE_LOCK : gLockDefault;
    return cap;
}
static void restore_defaults(void)
{
    Variant v = { (uint8_t)gMr0Found, (uint8_t)gDummyFound, 0, 0 };
    apply_variant(&v);
    OSPI_setRdDataCaptureDelay(gH, gCapFound);
}

/* ---------------------------------------------------------------- legs */
enum { K_INDAC_Q = 0, K_INDAC_SEQ, K_DAC_CHAIN, K_DAC_MANUAL, K_INDAC_CPU, K_INDAC_CPUC };
static const char *const kKindName[] = { "indac_q", "indac_seq", "dac_chain", "dac_manual", "indac_cpu", "indac_cpuc" };

static void do_xfer(tm_t *m, uint32_t kind, uint32_t n, uint32_t extra)
{
    irq_off();
    if (kind == K_INDAC_Q) xfer_indac_q(m, (uint32_t)(uintptr_t)gDst, PS_OFF, n, CHUNK, extra, gCidx[extra ? 1 : 0]);
    else if (kind == K_INDAC_SEQ) xfer_indac_seq(m, (uint32_t)(uintptr_t)gDst, PS_OFF, n, CHUNK, extra);
    else if (kind == K_INDAC_CPU) xfer_indac_cpu(m, (uint32_t)(uintptr_t)gDst, PS_OFF, n, extra);
    else if (kind == K_INDAC_CPUC) {                         /* bench7: n bytes as 1 KB CPU-drained INDAC reads (a longer linear read wraps in the PSRAM row) */
        uint32_t tot = 0, ok = 1;
        for (uint32_t o = 0; o < n && ok && !gAbort; o += CHUNK) {
            tm_t c;
            xfer_indac_cpu(&c, (uint32_t)(uintptr_t)gDst + o, PS_OFF + o, CHUNK, extra);
            tot += c.total; ok = c.ok;
        }
        m->total = tot; m->ok = ok;
    }
    else if (kind == K_DAC_CHAIN) xfer_dac_chain(m, (uint32_t)(uintptr_t)gDst, PS_BASE + PS_OFF, n, CHUNK);
    else xfer_dac_manual(m, (uint32_t)(uintptr_t)gDst, PS_BASE + PS_OFF, n, CHUNK);
    irq_on();
}
static void poison(uint32_t n)
{
    for (uint32_t i = 0; i < n / 4u + 2u; i++) ((volatile uint32_t *)gDst)[i] = 0xDEADBEEFu;
    CacheP_wbInv(gDst, n + 8u, CacheP_TYPE_L1D);
}

/* picks the destCIdx of the queued path that is bit-exact for this extra: frame start + chunk first (the earlier harness value), then 0 */
static void probe_cidx(uint32_t extra)
{
    const uint32_t cand[2] = { CHUNK, 0u };
    uint32_t *chosen = &gCidx[extra ? 1 : 0];
    if (*chosen != 0xFFFFFFFFu) return;
    for (uint32_t ci = 0; ci < 2u && *chosen == 0xFFFFFFFFu && !gAbort; ci++) {
        tm_t m;
        uint32_t bad = 0xFFFFFFFFu;
        poison(4096u);
        irq_off(); xfer_indac_q(&m, (uint32_t)(uintptr_t)gDst, PS_OFF, 4096u, CHUNK, extra, cand[ci]); irq_on();
        if (m.ok) bad = ex_pat_bad((volatile uint32_t *)gDst, EX_PAT_SEED, PS_OFF / 4u, 1024u);
        if (m.ok && bad == 0u) *chosen = cand[ci];
    }
    ex_kv(extra ? "indac_q_cidx_x4" : "indac_q_cidx_x0", *chosen);
    if (*chosen == 0xFFFFFFFFu) {                            /* bench3: no candidate was bit-exact and the sentinel was then used as a stride of -1 (garbage layout, 100 % bad words). Use the earlier harness layout so bad_words shows the data errors themselves */
        ex_kv(extra ? "indac_q_cidx_x4_unresolved" : "indac_q_cidx_x0_unresolved", 1u);
        *chosen = CHUNK;
    }
}

/* where the wrong words are (rep 0 of a failing leg): first 8 mismatching word indices with got/want, the word index mod 256 (1 KB chunk) of all of the first 16, and the count in the first chunk */
static void kv_badpos(const char *cfg, const char *path, uint32_t n)
{
    char key[72], val[200];
    uint32_t cnt = 0, first_chunk = 0, off = 0;
    val[0] = 0;
    for (uint32_t i = 0; i < n / 4u; i++) {
        uint32_t got = ((volatile uint32_t *)gDst)[i], want = ex_pat(EX_PAT_SEED, PS_OFF / 4u + i);
        if (got == want) continue;
        if (i < CHUNK / 4u) first_chunk++;
        if (cnt < 8u && off < sizeof val - 40u) off += (uint32_t)snprintf(val + off, sizeof val - off, "%u:%08x/%08x,", (unsigned)i, (unsigned)got, (unsigned)want);
        cnt++;
    }
    snprintf(key, sizeof key, "%s_%s_%u_badpos_rep0", cfg, path, (unsigned)n);   ex_kv_s(key, val);
    snprintf(key, sizeof key, "%s_%s_%u_bad_in_first_chunk_rep0", cfg, path, (unsigned)n); ex_kv(key, first_chunk);
    snprintf(key, sizeof key, "%s_%s_%u_bad_total_rep0", cfg, path, (unsigned)n); ex_kv(key, cnt);
}

/* bench5, rep 0 of a failing multi-chunk leg: bad words per 1 KB chunk ("chunk:count", first 12 chunks with errors), the number of bad chunks, and the number of bad chunks
 * whose every wrong word equals the word at the same index of the PREVIOUS chunk as received (a chunk that repeats its predecessor) */
static void kv_chunks(const char *cfg, const char *path, uint32_t n)
{
    char key[72], val[160];
    const volatile uint32_t *g = (const volatile uint32_t *)gDst;
    uint32_t nb = 0, rep = 0, off = 0, w = CHUNK / 4u;
    val[0] = 0;
    for (uint32_t c = 0; c < n / CHUNK; c++) {
        uint32_t cnt = 0, same = 0;
        for (uint32_t i = 0; i < w; i++) {
            uint32_t k = c * w + i;
            if (g[k] == ex_pat(EX_PAT_SEED, PS_OFF / 4u + k)) continue;
            cnt++;
            if (c > 0u && g[k] == g[k - w]) same++;
        }
        if (!cnt) continue;
        nb++;
        if (same == cnt) rep++;
        if (nb <= 12u && off < sizeof val - 16u) off += (uint32_t)snprintf(val + off, sizeof val - off, "%u:%u,", (unsigned)c, (unsigned)cnt);
    }
    snprintf(key, sizeof key, "%s_%s_%u_chunks_bad_rep0", cfg, path, (unsigned)n);          ex_kv_s(key, val);
    snprintf(key, sizeof key, "%s_%s_%u_bad_chunks_rep0", cfg, path, (unsigned)n);          ex_kv(key, nb);
    snprintf(key, sizeof key, "%s_%s_%u_chunks_repeat_prev_rep0", cfg, path, (unsigned)n);  ex_kv(key, rep);
}

static int run_leg(const char *cfg, uint32_t kind, uint32_t n, uint32_t extra)
{
    uint32_t sum = 0, bad_total = 0, ok_all = 1, nrep = 0, nfail = 0, crcWant = ex_pat_crc32(EX_PAT_SEED, PS_OFF / 4u, n / 4u), crc = 0;
    if (gAbort) {                                            /* an earlier leg aborted: say so instead of printing zeros that look like numbers */
        kvs(cfg, kKindName[kind], n, "skipped", 1u, 0);
        check(0, "leg skipped after abort");
        return 0;
    }
    if (kind == K_INDAC_Q) probe_cidx(extra);
    for (uint32_t rep = 0; rep < REPS && !gAbort; rep++) {
        tm_t m;
        uint32_t bad = 0xFFFFFFFFu;
        poison(n);
        do_xfer(&m, kind, n, extra);
        if (m.ok) {
            bad = ex_pat_bad((volatile uint32_t *)gDst, EX_PAT_SEED, PS_OFF / 4u, n / 4u);
            if (rep == 0u) crc = ex_crc32(gDst, n);
            if (rep == 0u && bad != 0u) { kv_badpos(cfg, kKindName[kind], n); if (n > CHUNK) kv_chunks(cfg, kKindName[kind], n); }
        }
        sum += m.total; nrep++;
        if (!m.ok) nfail++;                                  /* a failed transfer is not checked: it is not "0 bad words" */
        if (!m.ok || bad != 0u) { ok_all = 0; bad_total += (bad == 0xFFFFFFFFu) ? 0u : bad; }
    }
    if (crc != crcWant) ok_all = 0;
    {
        uint32_t mean = nrep ? sum / nrep : 0u;              /* over the reps that ran (an aborted leg runs fewer than REPS) */
        kvs(cfg, kKindName[kind], n, "reps", nrep, 0);
        kvs(cfg, kKindName[kind], n, "xfer_fail", nfail, 0);
        kvs(cfg, kKindName[kind], n, "mbps", ex_mbps_x100(n, mean), 1);
        kvs(cfg, kKindName[kind], n, "cycles", mean, 0);
        kvs(cfg, kKindName[kind], n, "us", mean / (EX_CPU_HZ / 1000000u), 0);
        kvs(cfg, kKindName[kind], n, "bad_words", bad_total, 0);
        kvs(cfg, kKindName[kind], n, "crc_ok", crc == crcWant, 0);
    }
    check(ok_all, kKindName[kind]);
    return ok_all;
}

#if PSRAM_DIAG
/* ---------------------------------------------------------------- bench5 : three discriminating experiments, every leg bounded, KVs printed as they complete */
/* part 1: 1 KB INDAC read x REPS at watermark wm, drained by the CPU or by EDMA. KVs wm_<cfg>_w<wm>_<cpu|edma>_*: bad_words (all reps), bad_by_rep, badpos (rep 0: word:got/want), xfer_fail, wm_reg (read back) */
static void wm_combo(const char *cfg, uint32_t wm, uint32_t cpu, uint32_t extra)
{
    char key[72], val[200], reps[40];
    uint32_t bad_total = 0, nfail = 0, off = 0, roff = 0, cnt0 = 0;
    const char *dn = cpu ? "cpu" : "edma";
    val[0] = 0; reps[0] = 0;
    if (gAbort) return;
    gWm = wm;
    for (uint32_t rep = 0; rep < REPS && !gAbort; rep++) {
        tm_t m;
        uint32_t bad = 0;
        poison(CHUNK + extra);
        irq_off();
        if (cpu) xfer_indac_cpu(&m, (uint32_t)(uintptr_t)gDst, PS_OFF, CHUNK, extra);
        else xfer_indac_seq(&m, (uint32_t)(uintptr_t)gDst, PS_OFF, CHUNK, CHUNK, extra);
        irq_on();
        if (!m.ok) { nfail++; if (roff < sizeof reps - 6u) roff += (uint32_t)snprintf(reps + roff, sizeof reps - roff, "X,"); continue; }
        for (uint32_t i = 0; i < CHUNK / 4u; i++) {
            uint32_t got = ((volatile uint32_t *)gDst)[i], want = ex_pat(EX_PAT_SEED, PS_OFF / 4u + i);
            if (got == want) continue;
            if (rep == 0u && cnt0 < 8u && off < sizeof val - 40u) off += (uint32_t)snprintf(val + off, sizeof val - off, "%u:%08x/%08x,", (unsigned)i, (unsigned)got, (unsigned)want);
            if (rep == 0u) cnt0++;
            bad++;
        }
        bad_total += bad;
        if (roff < sizeof reps - 6u) roff += (uint32_t)snprintf(reps + roff, sizeof reps - roff, "%u,", (unsigned)bad);
    }
    snprintf(key, sizeof key, "wm_%s_w%u_%s_bad_words", cfg, (unsigned)wm, dn);   ex_kv(key, bad_total);
    snprintf(key, sizeof key, "wm_%s_w%u_%s_bad_by_rep", cfg, (unsigned)wm, dn);  ex_kv_s(key, reps);
    snprintf(key, sizeof key, "wm_%s_w%u_%s_badpos", cfg, (unsigned)wm, dn);      ex_kv_s(key, val);
    snprintf(key, sizeof key, "wm_%s_w%u_%s_xfer_fail", cfg, (unsigned)wm, dn);   ex_kv(key, nfail);
    snprintf(key, sizeof key, "wm_%s_w%u_%s_wm_reg", cfg, (unsigned)wm, dn);      ex_kv(key, gR->INDIRECT_READ_XFER_WATERMARK_REG);
    gWm = 16u;
}
__attribute__((unused)) static void bench5_wm(void)
{
    static const uint32_t wms[4] = { 4u, 8u, 16u, 32u };
    ex_kv_hex("wm_dma_periph_config", gR->DMA_PERIPH_CONFIG_REG);
    for (uint32_t i = 0; i < 4u && !gAbort; i++) {
        wm_combo("phy", wms[i], 0u, 4u);
        wm_combo("phy", wms[i], 1u, 4u);
    }
    ex_kv("wm_done", !gAbort);
}

/* part 2: fine shmoo around the tuned point on 1 KB EDMA-drained INDAC reads (+4 B), SHMOO_REPS reads per point. 9 x 9 x 3 = 243 points x 3 reads = 729 reads of ~10 us + one DLL resync
 * and a 256-word compare per point: ~1 s expected (the shmoo_us KV is the measured time). One KV per (rdDelay, txDLL) row: 9 chars for rxDLL 50..58, '.' = 0 bad words,
 * 1..9 = bad words over the reps (9 = 9 or more), X = transfer failed (the shmoo stops there). The tuned point is restored and re-checked after. */
#define SHMOO_REPS 3u
__attribute__((unused)) static void bench5_shmoo(void)
{
    uint32_t pc = gR->PHY_CONFIGURATION_REG, rdc = gR->RD_DATA_CAPTURE_REG, pass = 0, pts = 0, fail = 0;
    PhyPt tuned, restore;
    uint64_t t0 = ClockP_getTimeUsec();
    char key[48], row[16];
    if (gAbort) return;
    tuned.txDLL = (int32_t)((pc & CSL_OSPI_FLASH_CFG_PHY_CONFIGURATION_REG_PHY_CONFIG_TX_DLL_DELAY_FLD_MASK) >> CSL_OSPI_FLASH_CFG_PHY_CONFIGURATION_REG_PHY_CONFIG_TX_DLL_DELAY_FLD_SHIFT);
    tuned.rxDLL = (int32_t)(pc & CSL_OSPI_FLASH_CFG_PHY_CONFIGURATION_REG_PHY_CONFIG_RX_DLL_DELAY_FLD_MASK);
    tuned.rdDelay = (int32_t)CSL_REG32_FEXT(&gR->RD_DATA_CAPTURE_REG, OSPI_FLASH_CFG_RD_DATA_CAPTURE_REG_DELAY_FLD);
    ex_kv("shmoo_tuned_tx", (uint32_t)tuned.txDLL); ex_kv("shmoo_tuned_rx", (uint32_t)tuned.rxDLL); ex_kv("shmoo_tuned_rd", (uint32_t)tuned.rdDelay);
    for (int32_t rd = 1; rd <= 3 && !fail; rd++) {
        for (int32_t tx = 19; tx <= 27 && !fail; tx++) {
            for (int32_t rx = 50; rx <= 58; rx++) {
                PhyPt pt = { tx, rx, rd };
                uint32_t bad = 0, xf = 0;
                OSPI_lld_phySetRdDelayTxRxDLL(lld(), &pt);
                for (uint32_t rep = 0; rep < SHMOO_REPS && !xf; rep++) {
                    tm_t m;
                    poison(CHUNK + 4u);
                    irq_off(); xfer_indac_seq(&m, (uint32_t)(uintptr_t)gDst, PS_OFF, CHUNK, CHUNK, 4u); irq_on();
                    if (!m.ok) { xf = 1; break; }
                    bad += ex_pat_bad((volatile uint32_t *)gDst, EX_PAT_SEED, PS_OFF / 4u, CHUNK / 4u);
                }
                pts++;
                if (xf) { row[rx - 50] = 'X'; fail = 1; for (int32_t r2 = rx + 1; r2 <= 58; r2++) row[r2 - 50] = '-'; break; }
                if (bad == 0u) pass++;
                row[rx - 50] = bad == 0u ? '.' : (bad > 9u ? '9' : (char)('0' + bad));
            }
            row[9] = 0;
            snprintf(key, sizeof key, "shmoo_rd%d_tx%02d", (int)rd, (int)tx);
            ex_kv_s(key, row);
        }
    }
    restore = tuned;
    OSPI_lld_phySetRdDelayTxRxDLL(lld(), &restore);
    ex_kv("shmoo_points", pts);
    ex_kv("shmoo_pass_points", pass);
    ex_kv("shmoo_failed", fail);
    ex_kv("shmoo_us", (uint32_t)(ClockP_getTimeUsec() - t0));
    ex_kv("shmoo_restored_phy_config_ok", gR->PHY_CONFIGURATION_REG == pc);
    ex_kv("shmoo_restored_rd_data_capture_ok", gR->RD_DATA_CAPTURE_REG == rdc);
    kv_regs("after_shmoo");
    ex_kv("shmoo_restored_attack_vector_words_ok", av_match(NULL, NULL));
    if (!fail) {
        tm_t m;
        poison(CHUNK + 4u);
        irq_off(); xfer_indac_seq(&m, (uint32_t)(uintptr_t)gDst, PS_OFF, CHUNK, CHUNK, 4u); irq_on();
        ex_kv("shmoo_restored_1k_bad_words", m.ok ? ex_pat_bad((volatile uint32_t *)gDst, EX_PAT_SEED, PS_OFF / 4u, CHUNK / 4u) : 0xFFFFFFFFu);
    }
}

#endif

static void kv_clocks(const char *cfg, uint32_t div)
{
    char key[72];
    uint32_t in = OSPI_getInputClk(gH);
    snprintf(key, sizeof key, "%s_input_clk_hz", cfg); ex_kv(key, in);
    snprintf(key, sizeof key, "%s_baud_div", cfg);     ex_kv(key, div);
    snprintf(key, sizeof key, "%s_sck_hz", cfg);       ex_kv(key, div ? in / div : 0u);
}

#if PSRAM_DIAG
/* ---------------------------------------------------------------- bench6 : same legs per (PHY on/off, divider) configuration, every leg bounded, KVs printed as they complete */
static uint32_t gB6Aborted;                                  /* configurations in which a leg aborted */
static uint32_t gB6PhyDiv[2], gB6PhyN;                       /* dividers at which a PHY configuration tuned and ran (for the pipelined DAC legs at the end) */

#endif

/* PHY-off read-capture delay with the most attack-vector words right (first one on a tie); returns the delay, *words = how many of the 32 */
static uint32_t cap_best(uint32_t *words)
{
    uint32_t best = 0, bw = 0;
    for (uint32_t d = 0; d <= 8u && bw < AV_WORDS; d++) {
        uint32_t w;
        OSPI_setRdDataCaptureDelay(gH, d);
        w = av_match(NULL, NULL);
        if (w > bw) { bw = w; best = d; }
    }
    OSPI_setRdDataCaptureDelay(gH, best);
    *words = bw;
    return best;
}

#if PSRAM_DIAG || PSRAM_PHY_LEG
/* variant vi settings (MR0 / dummy / window), divider div, PHY tuned for that divider and enabled; 0 = ok */
static int32_t phy_bringup(uint32_t vi, uint32_t div, const char *cfg)
{
    char key[80];
    int32_t ts;
    apply_variant(&kVar[vi]);
    OSPI_disablePhy(gH);
    if (OSPI_configBaudrate(gH, div) != 0) { snprintf(key, sizeof key, "%s_div_status", cfg); ex_kv(key, 1u); return -2; }
    ts = OSPI_phyTuneDDR(gH, 0u);
    snprintf(key, sizeof key, "%s_tune_status", cfg); ex_kv(key, (uint32_t)ts);
    if (ts != SystemP_SUCCESS) { OSPI_disablePhy(gH); return ts; }
    OSPI_setPhyEnableSuccess(gH, 1u);
    ts = OSPI_enablePhy(gH);
    snprintf(key, sizeof key, "%s_enable_status", cfg); ex_kv(key, (uint32_t)ts);
    OSPI_disablePhyPipeline(gH);
    return ts;
}

#endif
#if PSRAM_DIAG
/* one configuration: PHY on (tuned for div) or off (capture delay searched at div), then the legs. Returns 1 when the legs ran. */
static int b6_cfg(const char *cfg, uint32_t div, uint32_t phy, uint32_t vi)
{
    char key[80], val[40];
    uint32_t rb = 0, words = 0, extra = phy ? 4u : 0u, pc;
    gAbort = 0; gWhy = "none";                               /* a configuration that aborts must not take the following ones with it */
    snprintf(key, sizeof key, "%s_start", cfg); ex_kv(key, div);
    if (phy) {
        int32_t st = phy_bringup(vi, div, cfg);
        if (st != SystemP_SUCCESS) { snprintf(key, sizeof key, "%s_skipped", cfg); ex_kv(key, 1u); return 0; }
        pc = gR->PHY_CONFIGURATION_REG;
        snprintf(key, sizeof key, "%s_tuned_tx", cfg); ex_kv(key, (pc & CSL_OSPI_FLASH_CFG_PHY_CONFIGURATION_REG_PHY_CONFIG_TX_DLL_DELAY_FLD_MASK) >> CSL_OSPI_FLASH_CFG_PHY_CONFIGURATION_REG_PHY_CONFIG_TX_DLL_DELAY_FLD_SHIFT);
        snprintf(key, sizeof key, "%s_tuned_rx", cfg); ex_kv(key, pc & CSL_OSPI_FLASH_CFG_PHY_CONFIGURATION_REG_PHY_CONFIG_RX_DLL_DELAY_FLD_MASK);
        snprintf(key, sizeof key, "%s_tuned_rd", cfg); ex_kv(key, CSL_REG32_FEXT(&gR->RD_DATA_CAPTURE_REG, OSPI_FLASH_CFG_RD_DATA_CAPTURE_REG_DELAY_FLD));
        words = av_match(NULL, NULL);
    } else {
        int32_t st;
        apply_variant(&kVar[vi]);                            /* PHY off, MR0 / dummy of the variant that tuned in leg B */
        st = OSPI_configBaudrate(gH, div);
        if (st != 0) { snprintf(key, sizeof key, "%s_div_status", cfg); ex_kv(key, 1u); snprintf(key, sizeof key, "%s_skipped", cfg); ex_kv(key, 1u); return 0; }
        snprintf(key, sizeof key, "%s_cap_delay", cfg); ex_kv(key, cap_best(&words));
    }
    OSPI_readBaudRateDivFromReg(gH, &rb);
    if (rb != div) { snprintf(key, sizeof key, "%s_div_status", cfg); ex_kv(key, 2u); snprintf(key, sizeof key, "%s_skipped", cfg); ex_kv(key, 1u); return 0; }
    kv_clocks(cfg, rb);
    kv_regs(cfg);
    snprintf(key, sizeof key, "%s_av_words", cfg); ex_kv(key, words);
    run_leg(cfg, K_INDAC_SEQ, CHUNK, extra);                 /* EDMA drain */
    run_leg(cfg, K_INDAC_CPU, CHUNK, extra);                 /* CPU drain (xfer_indac_cpu, cache fix) */
    snprintf(key, sizeof key, "%s_cpu_fifo_first2", cfg);
    snprintf(val, sizeof val, "%08x/%08x,%08x/%08x", (unsigned)gCpuW0, (unsigned)ex_pat(EX_PAT_SEED, PS_OFF / 4u), (unsigned)gCpuW1, (unsigned)ex_pat(EX_PAT_SEED, PS_OFF / 4u + 1u));
    ex_kv_s(key, val);
    run_leg(cfg, K_DAC_CHAIN, XFER_MAX, 0u);                 /* 64 KB DAC reads, 1 KB frames, pipeline off */
    snprintf(key, sizeof key, "%s_aborted", cfg); ex_kv(key, gAbort);
    if (gAbort) { snprintf(key, sizeof key, "%s_abort_why", cfg); ex_kv_s(key, gWhy); gB6Aborted++; }
    if (phy) OSPI_disablePhy(gH);
    return 1;
}

static void bench6(uint32_t bestV)
{
    uint32_t vi = bestV != 0xFFFFFFFFu ? bestV : 8u;
    uint32_t okn;
    ex_kv("b6_variant", vi);
    b6_cfg("b6_off_d4", 4u, 0u, vi);                         /* PHY off at the known-clean 41.67 MHz with this variant's MR0 / dummy */
    b6_cfg("b6_off_d2", 2u, 0u, vi);                         /* the decisive control: PHY off at 83.33 MHz */
    b6_cfg("b6_off_d3", 3u, 0u, vi);                         /* 3 is odd: the driver is expected to refuse it (reported) */
    if (bestV != 0xFFFFFFFFu) {
        if (b6_cfg("b6_phy_d4", 4u, 1u, vi)) gB6PhyDiv[gB6PhyN++] = 4u;
        okn = b6_cfg("b6_phy_d3", 3u, 1u, vi);
        if (okn) gB6PhyDiv[gB6PhyN++] = 3u;
        b6_cfg("b6_phy_d2", 2u, 1u, vi);                     /* the leg B point again, with the CPU drain fixed */
    }
    ex_kv("b6_aborted_configs", gB6Aborted);
    check(gB6Aborted == 0u, "bench6 leg aborted");
    gAbort = 0; gWhy = "none";
}

/* pipelined 64 KB DAC chain at the lower PHY dividers; after leg C (nothing INDAC may follow a pipelined DAC read) */
static void bench6_pipe(uint32_t vi)
{
    for (uint32_t i = 0; i < gB6PhyN; i++) {
        char cfg[24];
        snprintf(cfg, sizeof cfg, "b6_phy_d%u_pipe", (unsigned)gB6PhyDiv[i]);
        gAbort = 0; gWhy = "none";
        if (phy_bringup(vi, gB6PhyDiv[i], cfg) != SystemP_SUCCESS) { ex_kv("b6_pipe_bringup_failed", gB6PhyDiv[i]); continue; }
        OSPI_enablePhyPipeline(gH);
        run_leg(cfg, K_DAC_CHAIN, XFER_MAX, 0u);
        OSPI_disablePhyPipeline(gH);
        OSPI_disablePhy(gH);
    }
}

#endif

/* ---------------------------------------------------------------- bench7 : PHY OFF at divider 2 (83.33 MHz) robustness, one run of at most ~10 min.
 * 1 legs: 64 KB INDAC (EDMA drain seq + queued, CPU drain in 1 KB reads), 64 KB DAC chain, write + readback of the 128 KB window with 3 patterns (DAC and INDAC readback)
 * 2 soak: write + readback of the whole window for B7_SOAK_SECONDS wall time, one KV line per iteration
 * 3 divider 6 PHY off (b6_cfg: refused is reported)   4 control: PHY on d2 1 KB INDAC (the known lag must show)   5 pipelined DAC chain, PHY off d2 (last: nothing INDAC after it) */

static uint32_t b7_pat(uint32_t kind, uint32_t seed, uint32_t i)       /* word i of the window */
{
    if (kind == 0u) return 0x03020100u + 0x04040404u * i;                /* incrementing bytes */
    if (kind == 1u) return (i & 1u) ? 0xAAAAAAAAu : 0x55555555u;         /* 0x5555 / 0xAAAA */
    if (kind == 2u) return ex_pat(seed, i);                              /* pseudo-random, seeded */
    return ~(0x03020100u + 0x04040404u * i);                             /* 3: inverted incrementing (soak only) */
}
static const char *const kPatName[] = { "inc", "5555aaaa", "rand", "invinc" };
#define B7_WIN_WORDS (PS_FILL / 4u)

static void b7_write(uint32_t kind, uint32_t seed)
{
    volatile uint32_t *w = (volatile uint32_t *)(PS_BASE + PS_OFF);
    for (uint32_t i = 0; i < B7_WIN_WORDS; i++) w[i] = b7_pat(kind, seed, i);
    __asm volatile("dsb" ::: "memory");
}
/* bad words of gDst (word 0 = window word first); the first 4 positions word:got/want are appended to val (when not NULL) */
static uint32_t b7_cmp(uint32_t kind, uint32_t seed, uint32_t first, uint32_t nw, char *val, uint32_t vsz)
{
    uint32_t bad = 0, off = 0;
    if (val) off = (uint32_t)strlen(val);
    for (uint32_t i = 0; i < nw; i++) {
        uint32_t got = ((volatile uint32_t *)gDst)[i], want = b7_pat(kind, seed, first + i);
        if (got == want) continue;
        if (val && bad < 4u && off + 28u < vsz) off += (uint32_t)snprintf(val + off, vsz - off, "%u:%08x/%08x,", (unsigned)(first + i), (unsigned)got, (unsigned)want);
        bad++;
    }
    return bad;
}
/* reads the whole 128 KB window back as two 64 KB halves by DAC chain (indac = 0) or by INDAC sequential EDMA drain (indac = 1). *cycles = transfer cycles; returns bad words (0xFFFFFFFF = transfer failed) */
static uint32_t b7_readback(uint32_t kind, uint32_t seed, uint32_t indac, uint32_t *cycles, char *val, uint32_t vsz)
{
    uint32_t bad = 0, cyc = 0;
    for (uint32_t h = 0; h < 2u; h++) {
        tm_t m;
        poison(XFER_MAX);
        irq_off();
        if (indac) xfer_indac_seq(&m, (uint32_t)(uintptr_t)gDst, PS_OFF + h * XFER_MAX, XFER_MAX, CHUNK, 0u);
        else xfer_dac_chain(&m, (uint32_t)(uintptr_t)gDst, PS_BASE + PS_OFF + h * XFER_MAX, XFER_MAX, CHUNK);
        irq_on();
        if (!m.ok) { *cycles = cyc; return 0xFFFFFFFFu; }
        cyc += m.total;
        bad += b7_cmp(kind, seed, h * (XFER_MAX / 4u), XFER_MAX / 4u, val, vsz);
    }
    *cycles = cyc;
    return bad;
}

/* PHY off at div: variant settings, capture delay searched. Returns AV words (0xFFFFFFFF = divider refused / not applied) */
static uint32_t b7_off_setup(const char *cfg, uint32_t div, uint32_t vi)
{
    char key[80];
    uint32_t rb = 0, words = 0;
    apply_variant(&kVar[vi]);
    if (OSPI_configBaudrate(gH, div) != 0) { snprintf(key, sizeof key, "%s_div_status", cfg); ex_kv(key, 1u); return 0xFFFFFFFFu; }
    snprintf(key, sizeof key, "%s_cap_delay", cfg); ex_kv(key, cap_best(&words));
    OSPI_readBaudRateDivFromReg(gH, &rb);
    kv_clocks(cfg, rb);
    kv_regs(cfg);
    snprintf(key, sizeof key, "%s_av_words", cfg); ex_kv(key, words);
    if (rb != div) { snprintf(key, sizeof key, "%s_div_status", cfg); ex_kv(key, 2u); return 0xFFFFFFFFu; }
    return words;
}

static void b7_wr_leg(const char *cfg, uint32_t kind, uint32_t seed)
{
    char key[96], val[2][120];
    uint32_t wc, rc[2] = { 0, 0 }, bad[2], t0;
    val[0][0] = 0; val[1][0] = 0;
    if (gAbort) { snprintf(key, sizeof key, "%s_wr_%s_skipped", cfg, kPatName[kind]); ex_kv(key, 1u); check(0, "b7 wr leg skipped after abort"); return; }
    irq_off(); t0 = ex_cyc(); b7_write(kind, seed); wc = ex_cyc() - t0; irq_on();
    bad[0] = b7_readback(kind, seed, 0u, &rc[0], val[0], sizeof val[0]);
    bad[1] = b7_readback(kind, seed, 1u, &rc[1], val[1], sizeof val[1]);
    snprintf(key, sizeof key, "%s_wr_%s_write_mbps", cfg, kPatName[kind]);      ex_kv_x100(key, ex_mbps_x100(PS_FILL, wc));
    snprintf(key, sizeof key, "%s_wr_%s_dac_mbps", cfg, kPatName[kind]);        ex_kv_x100(key, ex_mbps_x100(PS_FILL, rc[0]));
    snprintf(key, sizeof key, "%s_wr_%s_dac_bad_words", cfg, kPatName[kind]);   ex_kv(key, bad[0]);
    snprintf(key, sizeof key, "%s_wr_%s_dac_badpos", cfg, kPatName[kind]);      ex_kv_s(key, val[0]);
    snprintf(key, sizeof key, "%s_wr_%s_indac_mbps", cfg, kPatName[kind]);      ex_kv_x100(key, ex_mbps_x100(PS_FILL, rc[1]));
    snprintf(key, sizeof key, "%s_wr_%s_indac_bad_words", cfg, kPatName[kind]); ex_kv(key, bad[1]);
    snprintf(key, sizeof key, "%s_wr_%s_indac_badpos", cfg, kPatName[kind]);    ex_kv_s(key, val[1]);
    if (bad[0] != 0u || bad[1] != 0u) check(0, "b7 write/readback mismatch");
    if (gAbort) { snprintf(key, sizeof key, "%s_wr_%s_abort_why", cfg, kPatName[kind]); ex_kv_s(key, gWhy); }
}

#if PSRAM_DIAG || PSRAM_SOAK_SECONDS > 0
static void b7_soak(const char *cfg)
{
    char key[96], v0[100], v1[100];
    uint64_t t_start = ClockP_getTimeUsec(), t_end = t_start + (uint64_t)B7_SOAK_SECONDS * 1000000ull;
    uint32_t it = 0, tot_dac = 0, tot_ind = 0, bad_iters = 0, fails = 0, posprint = 0;
    while (ClockP_getTimeUsec() < t_end && !gAbort) {
        uint32_t kind = it & 3u, seed = 0xB7000000u + it, rcd = 0, rci = 0, bd, bi;
        uint64_t t_it = ClockP_getTimeUsec();
        v0[0] = 0; v1[0] = 0;
        irq_off(); b7_write(kind, seed); irq_on();
        bd = b7_readback(kind, seed, 0u, &rcd, v0, sizeof v0);
        bi = b7_readback(kind, seed, 1u, &rci, v1, sizeof v1);
        if (bd == 0xFFFFFFFFu || bi == 0xFFFFFFFFu) { fails++; DebugP_log("KV soak_it_%u=pat:%s,xfer_failed,why:%s\r\n", (unsigned)it, kPatName[kind], gWhy); break; }
        tot_dac += bd; tot_ind += bi;
        if (bd || bi) bad_iters++;
        if (PSRAM_DIAG || (it & 63u) == 0u || bd || bi)         /* shipped image: one line per 64 iterations, and every bad one */
            DebugP_log("KV soak_it_%u=pat:%s,t_s:%u,dac_bad:%u,indac_bad:%u,us:%u\r\n", (unsigned)it, kPatName[kind], (unsigned)((ClockP_getTimeUsec() - t_start) / 1000000ull),
                       (unsigned)bd, (unsigned)bi, (unsigned)(ClockP_getTimeUsec() - t_it));
        if ((bd || bi) && posprint < 20u) { posprint++; DebugP_log("KV soak_it_%u_badpos=dac[%s]indac[%s]\r\n", (unsigned)it, v0, v1); }
        it++;
    }
    snprintf(key, sizeof key, "%s_soak_seconds", cfg);         ex_kv(key, (uint32_t)((ClockP_getTimeUsec() - t_start) / 1000000ull));
    snprintf(key, sizeof key, "%s_soak_target_seconds", cfg);  ex_kv(key, B7_SOAK_SECONDS);
    snprintf(key, sizeof key, "%s_soak_iterations", cfg);      ex_kv(key, it);
    snprintf(key, sizeof key, "%s_soak_bad_words_dac", cfg);   ex_kv(key, tot_dac);
    snprintf(key, sizeof key, "%s_soak_bad_words_indac", cfg); ex_kv(key, tot_ind);
    snprintf(key, sizeof key, "%s_soak_bad_words", cfg);       ex_kv(key, tot_dac + tot_ind);
    snprintf(key, sizeof key, "%s_soak_bad_iterations", cfg);  ex_kv(key, bad_iters);
    snprintf(key, sizeof key, "%s_soak_failed_transfers", cfg); ex_kv(key, fails);
    check(tot_dac + tot_ind == 0u && fails == 0u && it > 0u, "b7 soak");
}
#endif

#if PSRAM_DIAG
static void bench7(void)
{
    uint32_t vi = 1u, words;
    uint64_t t0 = ClockP_getTimeUsec();

    gWinDefault = phycfg()->tuningWindowParams; gLockDefault = phycfg()->dllLockMode;
    gCapFound = CSL_REG32_FEXT(&gR->RD_DATA_CAPTURE_REG, OSPI_FLASH_CFG_RD_DATA_CAPTURE_REG_DELAY_FLD);
    gDummyFound = CSL_REG32_FEXT(&gR->DEV_INSTR_RD_CONFIG_REG, OSPI_FLASH_CFG_DEV_INSTR_RD_CONFIG_REG_DUMMY_RD_CLK_CYCLES_FLD);
    gMr0Found = mr_read(0u);
    ex_kv("b7_variant", vi);
    ex_kv("b7_soak_target_seconds", B7_SOAK_SECONDS);
    ex_kv("found_rd_capture_delay", gCapFound);
    ex_kv("found_rd_dummy_cycles", gDummyFound);
    ex_kv_hex("mr0_found", gMr0Found);

    /* 1: PHY OFF d2 legs */
    gAbort = 0; gWhy = "none";
    words = b7_off_setup("b7_off_d2", 2u, vi);
    check(words == AV_WORDS, "b7 PHY off d2 attack vector");
    if (words == AV_WORDS) {
        char v[40];
        run_leg("b7_off_d2", K_INDAC_SEQ, XFER_MAX, 0u);     /* 64 KB INDAC, EDMA drain, 1 KB reads */
        run_leg("b7_off_d2", K_INDAC_Q, XFER_MAX, 0u);       /* 64 KB INDAC queued (EDMA drain) */
        run_leg("b7_off_d2", K_INDAC_CPUC, XFER_MAX, 0u);    /* 64 KB INDAC, CPU drain, 1 KB reads */
        snprintf(v, sizeof v, "%08x/%08x", (unsigned)gCpuW0, (unsigned)ex_pat(EX_PAT_SEED, PS_OFF / 4u));
        ex_kv_s("b7_off_d2_cpu_fifo_first_word", v);
        run_leg("b7_off_d2", K_DAC_CHAIN, XFER_MAX, 0u);     /* 64 KB DAC, pipeline off */
        for (uint32_t k = 0; k < 3u && !gAbort; k++) b7_wr_leg("b7_off_d2", k, 0xB7B7B7B7u);
        ex_kv("b7_legs_us", (uint32_t)(ClockP_getTimeUsec() - t0));
        /* 2: the soak moved to the END in bench8 (bench7's soak stalled at 58 s and starved d6, control and pipelined legs) */
        /* restore the startup fill for the later legs (the INDAC control compares against EX_PAT_SEED) */
        {
            volatile uint32_t *w = (volatile uint32_t *)(PS_BASE + PS_OFF);
            for (uint32_t i = 0; i < B7_WIN_WORDS; i++) w[i] = ex_pat(EX_PAT_SEED, PS_OFF / 4u + i);
            __asm volatile("dsb" ::: "memory");
        }
    }
    gAbort = 0; gWhy = "none";
    ex_kv("b8_stage_d6_begin", 1u);
    /* 4: PHY off at divider 6 (run before the control so the control and the pipelined leg come last); the driver may refuse it (reported) */
    b6_cfg("b7_off_d6", 6u, 0u, vi);
    gAbort = 0; gWhy = "none";
    /* 3: control: PHY on d2, 1 KB INDAC (+4 B over-read): the 32 B lag must show as bad words (expected signature: offset -16 halfwords) */
    ex_kv("b7_ctl_start", 1u);
    if (phy_bringup(vi, 2u, "b7_ctl") == SystemP_SUCCESS) {
        kv_clocks("b7_ctl", 2u);
        ex_kv("b7_ctl_av_words", av_match(NULL, NULL));
        run_leg("b7_ctl", K_INDAC_SEQ, CHUNK, 4u);
        OSPI_disablePhy(gH);
    } else {
        ex_kv("b7_ctl_skipped", 1u);
        check(0, "b7 control PHY bring-up");
    }
    ex_kv("b8_stage_pipe_begin", 1u);
    /* 5: pipelined DAC chain at PHY OFF d2, then (bench8) the soak of the run. With the PHY off the pipeline enable may be a no-op: UNKNOWN, the register state is printed */
    gAbort = 0; gWhy = "none";
    words = b7_off_setup("b7_off_d2_pipe", 2u, vi);
    if (words == AV_WORDS) {
        OSPI_enablePhyPipeline(gH);
        ex_kv_hex("regs_b7_pipe_phy_config", gR->PHY_CONFIGURATION_REG);
        run_leg("b7_off_d2_pipe", K_DAC_CHAIN, XFER_MAX, 0u);
        OSPI_disablePhyPipeline(gH);
    } else check(0, "b7 pipelined leg setup");
    /* 2 (bench8: last): soak at PHY OFF d2. The window is rewritten by every iteration, so the legs above did not need to keep it */
    ex_kv("b8_stage_soak_begin", 1u);
    gAbort = 0; gWhy = "none";
    words = b7_off_setup("b8_soak_setup", 2u, vi);
    if (words == AV_WORDS) b7_soak("b7_off_d2");
    else { ex_kv("b7_off_d2_soak_skipped", 1u); check(0, "b8 soak setup"); }
    ex_kv("b7_total_seconds", (uint32_t)((ClockP_getTimeUsec() - t0) / 1000000ull));
}
#endif

#if PSRAM_DIAG && BENCH9
/* ---------------------------------------------------------------- bench9 : why does the soak go silent at soak t_s ~58 s?
 * gB9 = status block in OCRAM (symbol address printed as KV b9_status_addr and resolved from the .out by the session); the arm script reads it (and CPSR/PC/VIM/UART/EDMA live) after the halt.
 * Updated every iteration. All stage durations are PMU cycle time (gC64), NOT ClockP, so the stages end even if ClockP stops. Every UART line of the loops is counted in logs. */
typedef struct {
    uint32_t magic;          /*  0 0xB9570001 */
    uint32_t seq;            /*  1 even = stable, odd = being written */
    uint32_t stage;          /*  2 1 startup, 2 control loop, 3 d2 setup, 4 soak, 5 done */
    uint32_t it;             /*  3 iteration in the stage */
    uint32_t ticks;          /*  4 ClockP_getTicks() */
    uint32_t usec_lo;        /*  5 low 32 bit of ClockP_getTimeUsec() */
    uint32_t cyc;            /*  6 PMU cycle counter raw */
    uint32_t stage_s;        /*  7 seconds in the stage by PMU time */
    uint32_t cpsr;           /*  8 CPSR as seen by the loop */
    uint32_t vim_actirq;     /*  9 VIM ACTIRQ */
    uint32_t uart_lsr;       /* 10 UART0 LSR (read clears error bits) */
    uint32_t uart_buf;       /* 11 UART driver writeTrans.buf (non-NULL = a write in progress / stuck INUSE) */
    uint32_t uart_cnt;       /* 12 UART driver writeTrans.count */
    uint32_t gspin;          /* 13 gSpin */
    uint32_t edma_ipr;       /* 14 EDMA IPR of the region */
    uint32_t logs;           /* 15 loop console lines issued */
    uint32_t it_cyc_max;     /* 16 longest iteration, PMU cycles */
    uint32_t tick_rate;      /* 17 ClockP ticks per 1000 PMU seconds... see b9_status: ticks * 1e6 / PMU ms (1000 = ClockP exact at 1 kHz) */
    uint32_t bad;            /* 18 bad words so far (soak) */
    uint32_t cyc_hi_s;       /* 19 seconds since the bench9 start by PMU time */
    uint32_t vim_raw[8];     /* 20..27 */
    uint32_t vim_sts[8];     /* 28..35 */
    uint32_t end_magic;      /* 36 0xB957E0D1 */
} b9_status_t;
#define B9_WORDS 37u
b9_status_t gB9 __attribute__((aligned(64)));
extern UART_Config gUartConfig[];
#define B9_VIM 0x50F00000u
#define B9_UART_LSR (CSL_UART0_U_BASE + 0x14u)

static uint64_t gC64; static uint32_t gCLast, gB9Logs, gB9ItMax; static volatile uint32_t gB9Sink;
static void c64_tick(void) { uint32_t n = ex_cyc(); gC64 += (uint32_t)(n - gCLast); gCLast = n; }
static uint32_t b9_cpsr(void) { uint32_t v; __asm volatile("mrs %0, cpsr" : "=r"(v)); return v; }
static void b9_status(uint32_t stage, uint32_t it, uint64_t stage_c0, uint32_t bad)
{
    UART_Object *uo = (UART_Object *)gUartConfig[0].object;
    uint32_t seq = gB9.seq, ms = (uint32_t)(gC64 / (EX_CPU_HZ / 1000u));
    gB9.seq = seq | 1u;
    __asm volatile("dmb" ::: "memory");
    gB9.magic = 0xB9570001u; gB9.end_magic = 0xB957E0D1u;
    gB9.stage = stage; gB9.it = it;
    gB9.ticks = ClockP_getTicks(); gB9.usec_lo = (uint32_t)ClockP_getTimeUsec();
    gB9.cyc = ex_cyc(); gB9.stage_s = (uint32_t)((gC64 - stage_c0) / EX_CPU_HZ); gB9.cyc_hi_s = (uint32_t)(gC64 / EX_CPU_HZ);
    gB9.cpsr = b9_cpsr();
    gB9.vim_actirq = *(volatile uint32_t *)(B9_VIM + 0x20u);
    gB9.uart_lsr = *(volatile uint32_t *)B9_UART_LSR;
    gB9.uart_buf = (uint32_t)(uintptr_t)uo->uartLld_object.writeTrans.buf;
    gB9.uart_cnt = uo->uartLld_object.writeTrans.count;
    gB9.gspin = gSpin;
    gB9.edma_ipr = EDMA_getIntrStatusRegion(gEdmaBase, gEdmaRegion);
    gB9.logs = gB9Logs; gB9.it_cyc_max = gB9ItMax; gB9.bad = bad;
    gB9.tick_rate = ms ? (uint32_t)(((uint64_t)gB9.ticks * 1000000ull) / ms) : 0u;   /* ClockP ticks since the bench9 start are not subtracted: ticks include the startup, so the rate is only a trend; compare ticks and cyc_s between status reads/KV lines */
    for (uint32_t k = 0; k < 8u; k++) { gB9.vim_raw[k] = *(volatile uint32_t *)(B9_VIM + 0x400u + 0x20u * k); gB9.vim_sts[k] = *(volatile uint32_t *)(B9_VIM + 0x404u + 0x20u * k); }
    __asm volatile("dmb" ::: "memory");
    gB9.seq = (seq | 1u) + 1u;
    CacheP_wb((void *)&gB9, sizeof gB9, CacheP_TYPE_L1D);   /* bench10: bench9's halt-time dump was 10 iterations stale (the debugger reads around the R5 D-cache): write the block back so a live or halted read sees the latest update */
}
static void b9_spin(uint32_t n)
{
    uint32_t t0 = ex_cyc(), g = 0;
    while (ex_cyc() - t0 < n && ++g < n) { }
}

/* control loop: the cadence of a bench8 soak iteration (irq-off windows of the write, two DAC and two INDAC readback halves, the compares, one console line per iteration), NO OSPI access.
 * Window lengths are the bench8 measurements (cycles at 500 MHz): write 5.1 ms, DAC 64 KB 3.31 ms, INDAC 64 KB 0.68 ms. The compares run on gDst (poison, so every word differs: the count is not printed) */
#define B9_W_CYC    2560000u
#define B9_DAC_CYC  1654000u
#define B9_IND_CYC   341000u
static void b9_control(void)
{
    uint64_t c0 = gC64, end = gC64 + (uint64_t)B9_CTL_SECONDS * EX_CPU_HZ;
    uint32_t it = 0;
    ex_kv("b9_stage_ctl_begin", 1u);
    while (gC64 < end) {
        uint32_t kind = it & 3u, seed = 0xB7000000u + it, ic0 = ex_cyc();
        uint64_t t_it = ClockP_getTimeUsec();
        irq_off(); b9_spin(B9_W_CYC); irq_on();
        for (uint32_t pass = 0; pass < 2u; pass++)
            for (uint32_t h = 0; h < 2u; h++) {
                poison(XFER_MAX);
                irq_off(); b9_spin(pass ? B9_IND_CYC : B9_DAC_CYC); irq_on();
                gB9Sink += b7_cmp(kind, seed, h * (XFER_MAX / 4u), XFER_MAX / 4u, NULL, 0u);   /* volatile sink: the compare really runs */
            }
        c64_tick();
        { uint32_t d = ex_cyc() - ic0; if (d > gB9ItMax) gB9ItMax = d; }
        gB9Logs++;
        DebugP_log("KV b9_ctl_it_%u=pat:%s,t_s:%u,cyc_s:%u,ticks:%u,us:%u\r\n", (unsigned)it, kPatName[kind], (unsigned)((ClockP_getTimeUsec() - t_it) / 1000000ull),
                   (unsigned)((gC64 - c0) / EX_CPU_HZ), (unsigned)ClockP_getTicks(), (unsigned)(ClockP_getTimeUsec() - t_it));
        b9_status(2u, it, c0, 0u);
        it++;
    }
    ex_kv("b9_ctl_iterations", it);
    ex_kv("b9_ctl_seconds_pmu", (uint32_t)((gC64 - c0) / EX_CPU_HZ));
    ex_kv("b9_ctl_ticks", ClockP_getTicks());
    ex_kv("b9_stage_ctl_end", 1u);
    b9_status(2u, it, c0, 0u);
}

/* soak = b7_soak of bench8 (same window write + DAC and INDAC readback, same patterns/seeds) with the duration in PMU time, status block every iteration, and one console line per B9_PRINT_EVERY iterations (bad iterations always print) */
static void b9_soak(const char *cfg)
{
    char key[96], v0[100], v1[100];
    uint64_t c0 = gC64, end = gC64 + (uint64_t)B9_SOAK_SECONDS * EX_CPU_HZ, t_start = ClockP_getTimeUsec();
    uint32_t it = 0, tot_dac = 0, tot_ind = 0, bad_iters = 0, fails = 0, posprint = 0;
    ex_kv("b9_stage_soak_loop_begin", 1u);
    while (gC64 < end && !gAbort) {
        uint32_t kind = it & 3u, seed = 0xB7000000u + it, rcd = 0, rci = 0, bd, bi, ic0 = ex_cyc();
        uint64_t t_it = ClockP_getTimeUsec();
        v0[0] = 0; v1[0] = 0;
        irq_off(); b7_write(kind, seed); irq_on();
        bd = b7_readback(kind, seed, 0u, &rcd, v0, sizeof v0);
        bi = b7_readback(kind, seed, 1u, &rci, v1, sizeof v1);
        c64_tick();
        if (bd == 0xFFFFFFFFu || bi == 0xFFFFFFFFu) { fails++; gB9Logs++; DebugP_log("KV soak_it_%u=pat:%s,xfer_failed,why:%s\r\n", (unsigned)it, kPatName[kind], gWhy); b9_status(4u, it, c0, tot_dac + tot_ind); break; }
        tot_dac += bd; tot_ind += bi;
        { uint32_t d = ex_cyc() - ic0; if (d > gB9ItMax) gB9ItMax = d; }
        if (bd || bi) bad_iters++;
        if (((it & (B9_PRINT_EVERY - 1u)) == 0u) || bd || bi) {
            gB9Logs++;
            DebugP_log("KV soak_it_%u=pat:%s,t_s:%u,cyc_s:%u,ticks:%u,dac_bad:%u,indac_bad:%u,us:%u\r\n", (unsigned)it, kPatName[kind], (unsigned)((ClockP_getTimeUsec() - t_start) / 1000000ull),
                       (unsigned)((gC64 - c0) / EX_CPU_HZ), (unsigned)ClockP_getTicks(), (unsigned)bd, (unsigned)bi, (unsigned)(ClockP_getTimeUsec() - t_it));
        }
        if ((bd || bi) && posprint < 20u) { posprint++; gB9Logs++; DebugP_log("KV soak_it_%u_badpos=dac[%s]indac[%s]\r\n", (unsigned)it, v0, v1); }
        b9_status(4u, it, c0, tot_dac + tot_ind);
        it++;
    }
    snprintf(key, sizeof key, "%s_soak_seconds", cfg);         ex_kv(key, (uint32_t)((ClockP_getTimeUsec() - t_start) / 1000000ull));
    snprintf(key, sizeof key, "%s_soak_seconds_pmu", cfg);     ex_kv(key, (uint32_t)((gC64 - c0) / EX_CPU_HZ));
    snprintf(key, sizeof key, "%s_soak_target_seconds", cfg);  ex_kv(key, B9_SOAK_SECONDS);
    snprintf(key, sizeof key, "%s_soak_iterations", cfg);      ex_kv(key, it);
    snprintf(key, sizeof key, "%s_soak_bad_words_dac", cfg);   ex_kv(key, tot_dac);
    snprintf(key, sizeof key, "%s_soak_bad_words_indac", cfg); ex_kv(key, tot_ind);
    snprintf(key, sizeof key, "%s_soak_bad_words", cfg);       ex_kv(key, tot_dac + tot_ind);
    snprintf(key, sizeof key, "%s_soak_bad_iterations", cfg);  ex_kv(key, bad_iters);
    snprintf(key, sizeof key, "%s_soak_failed_transfers", cfg); ex_kv(key, fails);
    check(tot_dac + tot_ind == 0u && fails == 0u && it > 0u, "b9 soak");
}

static void bench9(void)
{
    uint32_t vi = 1u, words;
    uint64_t t0 = ClockP_getTimeUsec();
    gCLast = ex_cyc(); gC64 = 0;
    gWinDefault = phycfg()->tuningWindowParams; gLockDefault = phycfg()->dllLockMode;
    gCapFound = CSL_REG32_FEXT(&gR->RD_DATA_CAPTURE_REG, OSPI_FLASH_CFG_RD_DATA_CAPTURE_REG_DELAY_FLD);
    gDummyFound = CSL_REG32_FEXT(&gR->DEV_INSTR_RD_CONFIG_REG, OSPI_FLASH_CFG_DEV_INSTR_RD_CONFIG_REG_DUMMY_RD_CLK_CYCLES_FLD);
    gMr0Found = mr_read(0u);
    ex_kv_hex("b9_status_addr", (uint32_t)(uintptr_t)&gB9);
    ex_kv("b9_status_words", B9_WORDS);
    ex_kv("b9_ctl_target_seconds", B9_CTL_SECONDS);
    ex_kv("b9_soak_target_seconds", B9_SOAK_SECONDS);
    ex_kv("b9_print_every", B9_PRINT_EVERY);
    ex_kv("b9_variant", vi);
    ex_kv_hex("b9_cpsr_start", b9_cpsr());
    b9_status(1u, 0u, 0u, 0u);
    /* (c) bench10: the PHY OFF d2 soak FIRST (bench9 stalled in the control loop before it ran), printing every 64th iteration */
    ex_kv("b9_stage_d2_setup_begin", 1u);
    b9_status(3u, 0u, gC64, 0u);
    gAbort = 0; gWhy = "none";
    words = b7_off_setup("b9_soak_setup", 2u, vi);
    ex_kv_hex("regs_b9_soak_setup_phy_config", gR->PHY_CONFIGURATION_REG);
    c64_tick();
    ex_kv("b9_stage_soak_begin", 1u);
    if (words == AV_WORDS) {
        /* the window holds the startup fill (nothing wrote it since startup); the soak rewrites it every iteration */
        b9_soak("b9_off_d2");
    } else { ex_kv("b9_off_d2_soak_skipped", 1u); check(0, "b9 soak setup"); }
    /* (b) control after the soak: no OSPI access, one console line per iteration (reproduces the bench9 console stall, now with a readable status block) */
    gAbort = 0; gWhy = "none";
    b9_control();
    c64_tick();
    b9_status(5u, 0u, gC64, 0u);
    ex_kv("b9_stage_done", 1u);
    ex_kv("b9_total_seconds", (uint32_t)((ClockP_getTimeUsec() - t0) / 1000000ull));
    ex_kv("b9_total_seconds_pmu", (uint32_t)(gC64 / EX_CPU_HZ));
    ex_kv("b9_ticks_final", ClockP_getTicks());
}
#endif

#if !PSRAM_DIAG
/* ---------------------------------------------------------------- shipped flow (SDK 26.01): PHY tuned at 125 MHz, INDAC read rules ("option (e)").
 * Option (e): +4 B INDAC over-read, 32 B-aligned PSRAM start, 1 KB chunks, no write under PIPELINE_PHY.
 * All INDAC legs and optional soak run BEFORE phy125_pipe (PIPELINE_PHY DAC): an earlier harness measured that an INDAC read after a pipelined DAC read times out. */
static uint32_t phy_readback_indac(uint32_t kind, uint32_t seed, uint32_t queued, uint32_t *cycles, char *val, uint32_t vsz)
{
    uint32_t bad = 0, cyc = 0;
    for (uint32_t h = 0; h < 2u; h++) {
        tm_t m;
        poison(XFER_MAX);
        irq_off();
        if (queued) xfer_indac_q(&m, (uint32_t)(uintptr_t)gDst, PS_OFF + h * XFER_MAX, XFER_MAX, CHUNK, 4u, gCidx[1]);
        else xfer_indac_seq(&m, (uint32_t)(uintptr_t)gDst, PS_OFF + h * XFER_MAX, XFER_MAX, CHUNK, 4u);
        irq_on();
        if (!m.ok) { *cycles = cyc; return 0xFFFFFFFFu; }
        cyc += m.total;
        bad += b7_cmp(kind, seed, h * (XFER_MAX / 4u), XFER_MAX / 4u, val, vsz);
    }
    *cycles = cyc;
    return bad;
}

static uint32_t gIdleWaits, gIdleTimeouts, gIdleRbBad;

/* Call after the last posted write and before the PHY (or PIPELINE_PHY) is switched on, with the PHY off. Reads the last written word back (the load completes
 * only after the posted writes before it), then polls CONFIG_REG IDLE, bounded by cycles and by poll count. Returns 0 on timeout: gAbort is set and the caller must not enable the PHY. */
static int ospi_wait_idle(const char *where, uint32_t last_word, uint32_t want)
{
    uint32_t got, t0, spin = 0;
    __asm volatile("dsb" ::: "memory");
    got = ((volatile uint32_t *)(PS_BASE + PS_OFF))[last_word];
    __asm volatile("dsb" ::: "memory");
    gIdleWaits++;
    if (got != want) { gIdleRbBad++; DebugP_log("CHECK FAIL: last written word reads 0x%08x, want 0x%08x (%s)\r\n", (unsigned)got, (unsigned)want, where); gOk = 0; }
    t0 = ex_cyc();
    while ((gR->CONFIG_REG & CSL_OSPI_FLASH_CFG_CONFIG_REG_IDLE_FLD_MASK) == 0u) {
        if (ex_cyc() - t0 > TMO || ++spin > SPIN_MAX) {
            gIdleTimeouts++; gAbort = 1; gWhy = "ospi_idle_timeout"; gOk = 0;
            DebugP_log("CHECK FAIL: OSPI CONFIG_REG IDLE timeout before PHY enable (%s)\r\n", where);
            return 0;
        }
    }
    return 1;
}

static void phy_wr_leg(const char *cfg, uint32_t kind, uint32_t seed)
{
    char key[96], val[2][120];
    uint32_t wc, rc[2] = { 0, 0 }, bad[2], t0;
    val[0][0] = 0; val[1][0] = 0;
    if (gAbort) { snprintf(key, sizeof key, "%s_wr_%s_skipped", cfg, kPatName[kind]); ex_kv(key, 1u); check(0, "wr leg skipped after abort"); return; }
    OSPI_disablePhyPipeline(gH);                         /* never write under PIPELINE_PHY */
    OSPI_disablePhy(gH);
    OSPI_enableDacMode(gH);
    irq_off(); t0 = ex_cyc(); b7_write(kind, seed); wc = ex_cyc() - t0; irq_on();
    if (!ospi_wait_idle("wr_leg", B7_WIN_WORDS - 1u, b7_pat(kind, seed, B7_WIN_WORDS - 1u))) { snprintf(key, sizeof key, "%s_wr_%s_skipped", cfg, kPatName[kind]); ex_kv(key, 1u); return; }
    OSPI_enablePhy(gH);
    OSPI_disablePhyPipeline(gH);
    bad[0] = phy_readback_indac(kind, seed, 1u, &rc[0], val[0], sizeof val[0]);
    bad[1] = phy_readback_indac(kind, seed, 0u, &rc[1], val[1], sizeof val[1]);
    snprintf(key, sizeof key, "%s_wr_%s_write_mbps", cfg, kPatName[kind]);          ex_kv_x100(key, ex_mbps_x100(PS_FILL, wc));
    snprintf(key, sizeof key, "%s_wr_%s_indac_q_mbps", cfg, kPatName[kind]);        ex_kv_x100(key, ex_mbps_x100(PS_FILL, rc[0]));
    snprintf(key, sizeof key, "%s_wr_%s_indac_q_bad_words", cfg, kPatName[kind]);   ex_kv(key, bad[0]);
    snprintf(key, sizeof key, "%s_wr_%s_indac_q_badpos", cfg, kPatName[kind]);      ex_kv_s(key, val[0]);
    snprintf(key, sizeof key, "%s_wr_%s_indac_seq_mbps", cfg, kPatName[kind]);      ex_kv_x100(key, ex_mbps_x100(PS_FILL, rc[1]));
    snprintf(key, sizeof key, "%s_wr_%s_indac_seq_bad_words", cfg, kPatName[kind]); ex_kv(key, bad[1]);
    snprintf(key, sizeof key, "%s_wr_%s_indac_seq_badpos", cfg, kPatName[kind]);    ex_kv_s(key, val[1]);
    if (bad[0] != 0u || bad[1] != 0u) check(0, "phy125 write/readback mismatch");
    if (gAbort) { snprintf(key, sizeof key, "%s_wr_%s_abort_why", cfg, kPatName[kind]); ex_kv_s(key, gWhy); }
}

#if PSRAM_SOAK_SECONDS > 0
static void phy_soak(const char *cfg)
{
    /* Timed by the PMU cycle counter, accumulated once per iteration (as bench9's c64_tick). ClockP loses ticks while the writes run with interrupts off,
     * so it only supplies the informational soak_clockp_seconds. One iteration is far shorter than the 32-bit counter wrap (8.59 s at 500 MHz). */
    char key[96], v0[100];
    uint64_t c64 = 0, c_end = (uint64_t)PSRAM_SOAK_SECONDS * EX_CPU_HZ, t_start = ClockP_getTimeUsec();
    uint32_t c_last = ex_cyc(), it = 0, tot_bad = 0, bad_iters = 0, fails = 0, posprint = 0;
    while (c64 < c_end && !gAbort) {
        uint32_t kind = it & 3u, seed = 0xB7000000u + it, rcq = 0, bd, ic0 = ex_cyc(), n;
        v0[0] = 0;
        OSPI_disablePhyPipeline(gH);                     /* never write under PIPELINE_PHY */
        OSPI_disablePhy(gH);
        OSPI_enableDacMode(gH);
        irq_off(); b7_write(kind, seed); irq_on();
        if (!ospi_wait_idle("soak", B7_WIN_WORDS - 1u, b7_pat(kind, seed, B7_WIN_WORDS - 1u))) { fails++; break; }
        OSPI_enablePhy(gH);
        OSPI_disablePhyPipeline(gH);
        bd = phy_readback_indac(kind, seed, 1u, &rcq, v0, sizeof v0);
        if (bd == 0xFFFFFFFFu) { fails++; DebugP_log("KV soak_it_%u=pat:%s,xfer_failed,why:%s\r\n", (unsigned)it, kPatName[kind], gWhy); break; }
        tot_bad += bd;
        if (bd) bad_iters++;
        if ((it & 63u) == 0u || bd)
            DebugP_log("KV soak_it_%u=pat:%s,t_s:%u,indac_q_bad:%u,us:%u\r\n", (unsigned)it, kPatName[kind],
                       (unsigned)(c64 / EX_CPU_HZ), (unsigned)bd, (unsigned)((ex_cyc() - ic0) / (EX_CPU_HZ / 1000000u)));
        if (bd && posprint < 20u) { posprint++; DebugP_log("KV soak_it_%u_badpos=indac_q[%s]\r\n", (unsigned)it, v0); }
        it++;
        n = ex_cyc(); c64 += (uint32_t)(n - c_last); c_last = n;
    }
    c64 += (uint32_t)(ex_cyc() - c_last);
    snprintf(key, sizeof key, "%s_soak_seconds", cfg);          ex_kv(key, (uint32_t)(c64 / EX_CPU_HZ));
    snprintf(key, sizeof key, "%s_soak_clockp_seconds", cfg);   ex_kv(key, (uint32_t)((ClockP_getTimeUsec() - t_start) / 1000000ull));
    snprintf(key, sizeof key, "%s_soak_target_seconds", cfg);   ex_kv(key, PSRAM_SOAK_SECONDS);
    snprintf(key, sizeof key, "%s_soak_iterations", cfg);       ex_kv(key, it);
    snprintf(key, sizeof key, "%s_soak_bad_words", cfg);        ex_kv(key, tot_bad);
    snprintf(key, sizeof key, "%s_soak_bad_iterations", cfg);   ex_kv(key, bad_iters);
    snprintf(key, sizeof key, "%s_soak_failed_transfers", cfg); ex_kv(key, fails);
    check(tot_bad == 0u && fails == 0u && it > 0u, "phy125 soak");
}
#endif

static void shipped_flow(void)
{
    const char *cfg = "phy125";
    char key[80];
    uint32_t t0 = ex_cyc(), av;
    int32_t pst;

    ex_kv("shipped_phy", 1u);
    ex_kv("shipped_opt_e_extra", 4u);
    ex_kv("shipped_opt_e_chunk", CHUNK);
    ex_kv("shipped_opt_e_align_ok", (PS_OFF & 31u) == 0u);

    gAbort = 0; gWhy = "none";
    OSPI_disablePhyPipeline(gH);
    if (!ospi_wait_idle("fill", PS_FILL / 4u - 1u, ex_pat(EX_PAT_SEED, PS_OFF / 4u + PS_FILL / 4u - 1u))) return;
    pst = OSPI_enablePhy(gH);
    ex_kv("phy125_enable_status", (uint32_t)pst);
    check(pst == SystemP_SUCCESS, "OSPI_enablePhy");
    kv_regs(cfg);
    av = av_match(NULL, NULL);
    ex_kv("phy125_av_words", av);
    check(av == AV_WORDS, "PHY 125 MHz attack vector");

    /* A short attack vector is a recorded FAIL (check above), but the INDAC legs and the soak still run; only the PIPELINE_PHY leg stays gated on it */
    if (pst == SystemP_SUCCESS) {
        for (uint32_t s = 0; s < 2u && !gAbort; s++) {
            uint32_t n = s ? XFER_MAX : CHUNK;
            run_leg(cfg, K_INDAC_Q, n, 4u);              /* INDAC queued, 1 KB chunks, +4 B over-read */
            run_leg(cfg, K_INDAC_SEQ, n, 4u);            /* INDAC sequential, 1 KB chunks, +4 B over-read */
        }
        for (uint32_t k = 0; k < 3u && !gAbort; k++) phy_wr_leg(cfg, k, 0xB7B7B7B7u);
    }
    snprintf(key, sizeof key, "%s_legs_cycles", cfg); ex_kv(key, ex_cyc() - t0);

#if PSRAM_SOAK_SECONDS > 0
    if (pst == SystemP_SUCCESS && !gAbort) {
        ex_kv("soak_target_seconds", PSRAM_SOAK_SECONDS);
        ex_kv_s("soak_covers", "indac_q_only");
        phy_soak(cfg);
    } else if (!gOk || gAbort) {
        ex_kv("phy125_soak_skipped", 1u);
        check(0, "soak skipped after earlier failure");
    }
#endif

    /* Leg C LAST: PHY + PIPELINE_PHY chained DAC frames via EDMA. Restore EX_PAT_SEED fill first with PIPELINE_PHY off. */
    if (pst == SystemP_SUCCESS && av == AV_WORDS && !gAbort) {
        volatile uint32_t *w = (volatile uint32_t *)(PS_BASE + PS_OFF);
        OSPI_disablePhyPipeline(gH);
        OSPI_disablePhy(gH);
        OSPI_enableDacMode(gH);
        for (uint32_t i = 0; i < B7_WIN_WORDS; i++) w[i] = ex_pat(EX_PAT_SEED, PS_OFF / 4u + i);
        if (ospi_wait_idle("pipe_refill", B7_WIN_WORDS - 1u, ex_pat(EX_PAT_SEED, PS_OFF / 4u + B7_WIN_WORDS - 1u))) {
            OSPI_enablePhy(gH);
            OSPI_enablePhyPipeline(gH);
            OSPI_enableDacMode(gH);
            kv_regs("phy125_pipe");
            for (uint32_t s = 0; s < 2u && !gAbort; s++) {
                uint32_t n = s ? XFER_MAX : CHUNK;
                run_leg("phy125_pipe", K_DAC_CHAIN, n, 0u);  /* DAC window via EDMA: 1 KB = one frame; 64 KB = 1 KB frames (PIPELINE_PHY on) */
            }
            OSPI_disablePhyPipeline(gH);
            OSPI_disablePhy(gH);
        }
    }
}
#endif

/* ---------------------------------------------------------------- main */
void ospi_psram_bench_main(void)
{
    int32_t st;
    uint32_t bad_fill, baud0, phySuccess;
#if PSRAM_DIAG
    uint32_t sizes[2] = { 1024u, XFER_MAX };
    uint32_t phyDiv = 0, bestV6 = 0xFFFFFFFFu, phyUp = 0;
#endif

    Drivers_open();
    st = Board_driversOpen();             /* PMIC open + configure (watchdog off), PSRAM Ram_open (8D-8D-8D, mode registers, PHY tune at 125 MHz) */
    ex_pmu_init();
    gH = (st == SystemP_SUCCESS && gRamHandle[CONFIG_RAM0] != NULL) ? OSPI_getHandle(CONFIG_OSPI0) : NULL;
    phySuccess = (gH != NULL) ? OSPI_getPhyEnableSuccess(gH) : 0u;
    ex_kv("board_open_status", (uint32_t)st);
    ex_kv("pmic_open", gPmicHandle[CONFIG_PMIC0] != NULL);
    ex_kv("phy_enable_success", phySuccess);
    check(gPmicHandle[CONFIG_PMIC0] != NULL, "PMIC open (watchdog disable)");
    check(st == SystemP_SUCCESS && gRamHandle[CONFIG_RAM0] != NULL && gH != NULL, "Board_driversOpen / Ram_open");
    check(phySuccess == 1u, "Ram_open PHY tuning succeeded (no fallback to non-PHY)");
    if (st != SystemP_SUCCESS || gRamHandle[CONFIG_RAM0] == NULL || gH == NULL || phySuccess != 1u) {
        ex_kv_s("abort_why", !phySuccess ? "phy_tune_failed_or_fallback" : "board_open_failed");
        ex_result("ospi_psram_bench", 0);
        return;
    }

    gR = (volatile CSL_ospi_flash_cfgRegs *)((OSPI_Attrs *)gOspiConfig[CONFIG_OSPI0].attrs)->baseAddr;
    OSPI_readBaudRateDivFromReg(gH, &baud0);
    kv_clocks("ospi1", baud0);
    check(OSPI_getInputClk(gH) == 125000000u, "OSPI1 input clock 125 MHz");
    check((PS_OFF & 31u) == 0u, "option (e): PSRAM start 32 B aligned");
    check(CHUNK == 1024u, "option (e): 1 KB chunk size");
    OSPI_disablePhyPipeline(gH);          /* never write under PIPELINE_PHY */
    OSPI_disablePhy(gH);
    OSPI_enableDacMode(gH);
#if !PSRAM_DIAG
    {   /* every PSRAM write of the shipped flow runs with the PHY off, at the SysConfig divider. ospi1_sck_hz above is this divided clock, NOT the 125 MHz of the PHY reads */
        uint32_t wdiv = 0;
        OSPI_readBaudRateDivFromReg(gH, &wdiv);
        ex_kv("write_phy", 0u);
        ex_kv("write_baud_div", wdiv);
        ex_kv("write_sck_hz", wdiv ? OSPI_getInputClk(gH) / wdiv : 0u);
    }
#endif

    /* pattern fill through the DAC window with the PHY and PIPELINE_PHY off, then a CPU read-back check */
    for (uint32_t i = 0; i < PS_FILL / 4u; i++) ((volatile uint32_t *)(PS_BASE + PS_OFF))[i] = ex_pat(EX_PAT_SEED, PS_OFF / 4u + i);
    __asm volatile("dsb" ::: "memory");
    bad_fill = ex_pat_bad((volatile uint32_t *)(PS_BASE + PS_OFF), EX_PAT_SEED, PS_OFF / 4u, PS_FILL / 4u);
    ex_kv("fill_bad_words", bad_fill);
    check(bad_fill == 0u, "pattern fill read-back (PHY off)");

    gEdmaBase = EDMA_getBaseAddr(gEdmaHandle[0]);
    gEdmaRegion = EDMA_getRegionId(gEdmaHandle[0]);
    gCh = gTcc = gParam = EDMA_RESOURCE_ALLOC_ANY;
    EDMA_allocDmaChannel(gEdmaHandle[0], &gCh);
    EDMA_allocTcc(gEdmaHandle[0], &gTcc);
    EDMA_allocParam(gEdmaHandle[0], &gParam);
    EDMA_configureChannelRegion(gEdmaBase, gEdmaRegion, EDMA_CHANNEL_TYPE_DMA, gCh, gTcc, gParam, 0u);
    OSPI_disablePhyPipeline(gH);

#if !PSRAM_DIAG
    shipped_flow();
    ex_kv("ospi_idle_waits", gIdleWaits);
    ex_kv("ospi_idle_timeouts", gIdleTimeouts);
    ex_kv("ospi_idle_readback_bad", gIdleRbBad);
    ex_kv("edma_abort", gAbort);
    ex_kv_s("abort_why", gWhy);
    ex_result("ospi_psram_bench", gOk && !gAbort);
    return;
#else
#if BENCH7
#if BENCH9
    bench9();
#else
    bench7();
#endif
    ex_kv("edma_abort", gAbort);
    ex_kv_s("abort_why", gWhy);
    ex_result("ospi_psram_bench", gOk && !gAbort);
    return;
#endif
    /* leg A: no PHY */
    for (uint32_t s = 0; s < 2u && !gAbort; s++) {
        run_leg("nophy", K_INDAC_Q, sizes[s], 0u);
        run_leg("nophy", K_INDAC_SEQ, sizes[s], 0u);
        run_leg("nophy", K_DAC_CHAIN, sizes[s], 0u);
    }
    wm_combo("nophy", 16u, 1u, 0u);                          /* bench5 control: is the CPU-drained INDAC path itself bit-exact without the PHY? (and the EDMA one) */
    wm_combo("nophy", 16u, 0u, 0u);

    /* leg B: PHY tune (fastest divider first), INDAC with the +4 B rule. Bench2: OSPI_phyTuneDDR returned -1 at divider 2 and 4 on the as-programmed
     * configuration, so every variant of kVar is tried (variant 0 = that configuration; its two statuses keep the bench2 KV names) and the first that tunes is used. */
    if (!gAbort) {                                           /* a cancelled INDAC can leave the controller busy; tuning on top of it proves nothing */
        uint32_t bestV = 0xFFFFFFFFu, bestD = 0;
        OSPI_disablePhy(gH);
        gWinDefault = phycfg()->tuningWindowParams; gLockDefault = phycfg()->dllLockMode;
        gCapFound = CSL_REG32_FEXT(&gR->RD_DATA_CAPTURE_REG, OSPI_FLASH_CFG_RD_DATA_CAPTURE_REG_DELAY_FLD);
        gDummyFound = CSL_REG32_FEXT(&gR->DEV_INSTR_RD_CONFIG_REG, OSPI_FLASH_CFG_DEV_INSTR_RD_CONFIG_REG_DUMMY_RD_CLK_CYCLES_FLD);
        ex_kv("attack_vector_nophy_status", (uint32_t)OSPI_phyReadAttackVector(gH, 0u));   /* the driver pattern at PSRAM offset 0, read through the DAC window with the PHY off: 0 = present */
        ex_kv("attack_vector_nophy_words_ok", av_match(NULL, NULL));
        ex_kv("found_rd_capture_delay", gCapFound);
        ex_kv("found_rd_dummy_cycles", gDummyFound);
        kv_regs("nophy");
        gMr0Found = mr_read(0u);
        kv_mrs("found");
        ex_kv("tune_win_tx_low_end", (uint32_t)gWinDefault.txDllLowWindowEnd);
        ex_kv("tune_win_rx_low_end", (uint32_t)gWinDefault.rxLowSearchEnd);
        ex_kv("tune_win_rd_min", gWinDefault.rdDelayMin);
        ex_kv("tune_win_rd_max", gWinDefault.rdDelayMax);
        ex_kv("tune_dll_lock_mode", gLockDefault);
        ex_kv("tune_phase_delay_element", phycfg()->phaseDelayElement);
        ex_kv("tune_phy_control_mode", phycfg()->phyControlMode);
        phy_scan("as_found");                                /* shmoo on the as-programmed configuration: is there ANY passing point? */
        for (uint32_t vi = 0; vi < NVAR; vi++) {
            uint32_t cap = apply_variant(&kVar[vi]);
            char key[80];
            snprintf(key, sizeof key, "sweep%u_cap_delay", (unsigned)vi); ex_kv(key, cap);
            for (uint32_t d = 2u; d <= 4u; d += 2u) {
                int32_t ts;
                OSPI_disablePhy(gH);
                OSPI_configBaudrate(gH, d);
                ts = OSPI_phyTuneDDR(gH, 0u);
                if (vi == 0u) ex_kv(d == 2u ? "phy_tune_status_div2" : "phy_tune_status_div4", (uint32_t)ts);
                snprintf(key, sizeof key, "sweep%u_mr0x%02x_dummy%u_wide%u_lock%u_div%u_status", (unsigned)vi, (unsigned)kVar[vi].mr0, (unsigned)kVar[vi].dummy,
                         (unsigned)kVar[vi].wide, (unsigned)kVar[vi].lock_full, (unsigned)d);
                ex_kv(key, (uint32_t)ts);
                if (ts == SystemP_SUCCESS && bestV == 0xFFFFFFFFu) { bestV = vi; bestD = d; }
            }
            OSPI_disablePhy(gH);
            if (vi == 0u) kv_regs("after_variant0_tune");    /* a failed tune still programs rdDelay/txDLL/rxDLL = 0 (ospi_phy_am26x_lld.c:1307) */
        }
        bestV6 = bestV;
        ex_kv("sweep_first_ok_variant", bestV);
        ex_kv("sweep_first_ok_div", bestD);
        if (bestV != 0xFFFFFFFFu) {
            apply_variant(&kVar[bestV]);
            OSPI_disablePhy(gH);
            OSPI_configBaudrate(gH, bestD);
            if (OSPI_phyTuneDDR(gH, 0u) == SystemP_SUCCESS) phyDiv = bestD;
        } else {
            apply_variant(&kVar[8]);                         /* shmoo at the earlier SDK 26.01 settings (MR0 0x29, dummy 9) as well: does a passing region appear at all? */
            phy_scan("mr0_0x29_dummy9");
            restore_defaults();
            kv_mrs("restored");
        }
    }
    ex_kv("phy_tune_div", phyDiv);
    check(phyDiv != 0u, "OSPI_phyTuneDDR (PHY unusable: legs B and C not run)");
    if (phyDiv != 0u && !gAbort) {
        OSPI_setPhyEnableSuccess(gH, 1u);
        kv_clocks("phy", phyDiv);
        st = OSPI_enablePhy(gH);
        check(st == SystemP_SUCCESS, "OSPI_enablePhy");
        kv_regs("phy_tuned");                                /* PHY on at the tuned point: which rdDelay / txDLL / rxDLL / dummy / capture delay the tuner chose */
        ex_kv("attack_vector_phy_words_ok", av_match(NULL, NULL));
        OSPI_disablePhyPipeline(gH);
        for (uint32_t s = 0; s < 2u && !gAbort; s++) {
            run_leg("phy", K_INDAC_Q, sizes[s], 4u);
            run_leg("phy", K_INDAC_SEQ, sizes[s], 4u);
        }
#if BENCH5_EXTRA
        bench5_wm();                                         /* bench5 parts 1 and 2: INDAC only, so before the pipelined DAC leg */
        bench5_shmoo();
#endif
#if PSRAM_SOAK_SECONDS > 0
        soak();
#endif
    }
    if (!gAbort) {                                           /* bench6: INDAC legs per (PHY, divider), so before the pipelined DAC leg. Leaves the PHY off */
        bench6(bestV6);
        phyUp = 0;
        if (phyDiv != 0u) {                                  /* re-tune and enable at the leg B divider for leg C */
            phyUp = phy_bringup(bestV6, phyDiv, "b6_restore") == SystemP_SUCCESS;
            check(phyUp, "bench6 PHY re-bring-up at the leg B divider");
        }
    }
    if (phyDiv != 0u && phyUp && !gAbort) {
        /* leg C: pipelined chained DAC frames. Must stay the last INDAC-relevant transfer of the run (see the file header). */
        for (uint32_t s = 0; s < 2u && !gAbort; s++) {
            OSPI_enablePhyPipeline(gH);
            run_leg("phy_pipe", K_DAC_CHAIN, sizes[s], 0u);
            if (sizes[s] == XFER_MAX) {                      /* bench5 part 3: CPU-triggered frames vs the ITCCHEN chain above, then the chain again (order effect) */
                run_leg("phy_pipe", K_DAC_MANUAL, sizes[s], 0u);
                run_leg("phy_pipe2", K_DAC_CHAIN, sizes[s], 0u);
            }
            OSPI_disablePhyPipeline(gH);
        }
        OSPI_disablePhy(gH);
        if (bestV6 != 0xFFFFFFFFu) bench6_pipe(bestV6);      /* pipelined DAC at the lower PHY dividers, last of all */
    }
    ex_kv("edma_abort", gAbort);
    ex_kv_s("abort_why", gWhy);
    ex_result("ospi_psram_bench", gOk && !gAbort);
#endif /* PSRAM_DIAG */
}

int main(void)
{
    System_init();
    Board_init();

    ospi_psram_bench_main();

    Board_deinit();
    System_deinit();
    return 0;
}
