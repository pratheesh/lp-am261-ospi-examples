/*
 * dll_overlay_demo (E4): two position-independent DLLs (tiarmclang -fPIC, -Wl,--dynamic=lib) loaded at run time by the portable loader dload/dload.c into a two-slot overlay
 * manager on the LP-AM261 R5F. Synthetic kernel only (dll/kern.c); the two DLLs are layout-identical (same offsets, different code words).
 *
 *   load     ovd_open -> ovd_copy (PT_LOAD segments + .bss) -> ovd_reloc (.rel.dyn / .rel.plt: ABS32 / REL32 against the base export table) -> ex_sync_code():
 *            D-cache clean over the slot + ICIALLU + BPIALL + dsb/isb ("ICIALLU on every swap") -> ovd_find(t_run, t_reset, t_calls)
 *   manager  od_acquire(dll): hit / load into a free slot / evict the least recently used unpinned slot (evict clears the API entry first, then poisons the slot with 0xA5) /
 *            refuse (OD_BUSY) when every usable slot is pinned
 *   check    after every acquire: t_reset(), t_run() for four fixed seeds, every result compared bit-exact with the Python mirror of the kernel (build_dlls.py);
 *            the poison of the slot is verified before every load; the relocation counts must equal readelf's
 *   phases   P1 two slots, DLL image in OCRAM   | P2 one slot, A/B alternate (every acquire evicts + loads) | P3 pin refusal | P4 one slot, DLL image staged from the PSRAM
 *            | RED: P2 again with the ICIALLU + BPIALL left out: stale instruction lines of the other DLL execute -> wrong results are REQUIRED (a red arm that passes means the check is blind)
 * Output: "RESULT dll_overlay_demo PASS|FAIL" last, "KV key=value" per number. Nothing is printed between a load and the kernel run of the same iteration (a log call would
 * run enough code to evict the stale lines the red arm depends on); results are collected and printed after each phase.
 */
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <kernel/dpl/DebugP.h>
#include <kernel/dpl/CacheP.h>
#include <drivers/ospi.h>
#include "ti_drivers_config.h"
#include "ti_drivers_open_close.h"
#include "ti_board_config.h"
#include "ti_board_open_close.h"
#include "ex_common.h"
#include "ex_mpu.h"
#include "dload/dload.h"
#include "dll_gen.h"

#ifndef PSRAM_DIV
#define PSRAM_DIV 0
#endif
#define OD_BUSY        (-100)
#define OD_NDLL        2u
#define OD_NSLOT       2u
#define PSRAM_IMG_OFF  0x10000u
#define ITERS          16u
#define IMG_MAX        4096u           /* staging buffer for a DLL image taken from the PSRAM; the build checks the image fits */

/* ---- the base image API the DLLs import (dll/base_api.c is its link-time stand-in) ---- */
int base_scale = 3;
int base_clip(int x) { return x < 0 ? 0 : (x > 255 ? 255 : x); }
static unsigned gBaseLog[4];
static volatile uint32_t gBaseNotes;
void base_note(unsigned v) { gBaseLog[gBaseNotes++ & 3u] = v; }
static const ovd_export gExp[] = { { "base_scale", (uint32_t)(uintptr_t)&base_scale }, { "base_clip", (uint32_t)(uintptr_t)&base_clip }, { "base_note", (uint32_t)(uintptr_t)&base_note } };
static const ovd_exports gImp = { gExp, 3u };

static int gOk = 1;
static const char *gWhy = "";
static void check(int cond, const char *what)
{
    if (!cond) { if (gOk) gWhy = what; gOk = 0; DebugP_log("CHECK FAILED: %s\r\n", what); }
}

typedef uint32_t (*run_fn)(uint32_t);
typedef void (*reset_fn)(void);
typedef struct { int dll; uint32_t lru, pin; ovd_info in; ovd_dest dst[OVD_MAX_SEG]; run_fn run; reset_fn reset; } slot_t;

static uint8_t gSlotMem[OD_NSLOT][DLL_SLOT_BYTES] __attribute__((aligned(4096)));
static uint8_t gStage[IMG_MAX] __attribute__((aligned(32)));
static slot_t gSl[OD_NSLOT];
static uint32_t gUsable = OD_NSLOT, gClock, gRed;
static uint32_t gPsramImg[OD_NDLL];
static uint32_t gA5Crc;
static const uint32_t kExp[OD_NDLL][DLL_N_SEEDS] = { DLL_A_EXPECT, DLL_B_EXPECT };
static const uint32_t kSeed[DLL_N_SEEDS] = DLL_SEEDS;
static const uint32_t kNReloc[OD_NDLL] = { DLL_A_NRELOC, DLL_B_NRELOC };
static const uint32_t kNAbs[OD_NDLL] = { DLL_A_NABS32, DLL_B_NABS32 };
static const uint32_t kNRel[OD_NDLL] = { DLL_A_NREL32, DLL_B_NREL32 };

typedef struct { uint32_t stage, open, copy, reloc, cache, total, nreloc, nabs, nrel; int rc; uint32_t poison_ok; } tm_t;
typedef struct { uint32_t loads, evicts, hits, refused, bad_results, errs; uint64_t s_stage, s_open, s_copy, s_reloc, s_cache, s_total; } stats_t;

static const uint8_t *img_of(uint32_t dll) { return dll ? dll_img_b : dll_img_a; }
static uint32_t len_of(uint32_t dll) { return dll ? dll_len_b : dll_len_a; }

static uint32_t slot_is_poison(uint32_t s)
{
    CacheP_inv(gSlotMem[s], DLL_SLOT_BYTES, CacheP_TYPE_L1D);
    return ex_crc32(gSlotMem[s], DLL_SLOT_BYTES) == gA5Crc;
}
static void slot_poison(uint32_t s)
{
    memset(gSlotMem[s], 0xA5, DLL_SLOT_BYTES);
    CacheP_wbInv(gSlotMem[s], DLL_SLOT_BYTES, CacheP_TYPE_L1D);
}

/* evict: the API entry goes first (a call finds NULL, never freed code), then the slot is poisoned; the I-cache is NOT touched here (the next load's sync does that) */
static void od_evict(uint32_t s, stats_t *st, int count)
{
    gSl[s].run = 0; gSl[s].reset = 0;
    slot_poison(s);
    gSl[s].dll = -1;
    if (count) st->evicts++;
}
static void od_reset_all(stats_t *st) { for (uint32_t s = 0; s < OD_NSLOT; s++) { gSl[s].pin = 0; gSl[s].lru = 0; od_evict(s, st, 0); } gClock = 0; }

/* one complete load of DLL dll into slot s; src 0 = image in OCRAM .rodata, 1 = image taken from the PSRAM by a CPU copy into the staging buffer */
static int od_load(uint32_t dll, uint32_t s, uint32_t src, tm_t *t)
{
    uint8_t *base = gSlotMem[s];
    const uint8_t *img;
    uint32_t cap[OVD_MAX_SEG] = { 0 }, c0, c1, c2, c3, c4, c5, r1 = 0, r2 = 0;
    ovd_stats rs;
    slot_t *sl = &gSl[s];
    memset(t, 0, sizeof *t);
    t->poison_ok = slot_is_poison(s);                     /* the slot must hold nothing of an earlier DLL (outside the timed region) */
    c0 = ex_cyc();
    if (src) { memcpy(gStage, (const void *)gPsramImg[dll], len_of(dll)); img = gStage; } else img = img_of(dll);
    c1 = ex_cyc();
    t->rc = ovd_open(&sl->in, img, len_of(dll));
    c2 = ex_cyc();
    if (t->rc) return t->rc;
    if (sl->in.nseg > OVD_MAX_SEG) return OVD_E_NSEG;
    for (uint32_t i = 0; i < sl->in.nseg; i++) {
        uint32_t off = sl->in.seg[i].vaddr - sl->in.seg[0].vaddr;      /* keep the segments' relative layout: PC-relative references between RX and RW stay valid */
        sl->dst[i].wr = base + off; sl->dst[i].run = (uint32_t)(uintptr_t)(base + off);
        cap[i] = DLL_SLOT_BYTES - off;
    }
    t->rc = ovd_copy(&sl->in, sl->dst, cap);
    c3 = ex_cyc();
    if (t->rc) return t->rc;
    t->rc = ovd_reloc(&sl->in, sl->dst, &gImp, &rs);
    c4 = ex_cyc();
    if (t->rc) return t->rc;
    ex_sync_code((uint32_t)(uintptr_t)base, DLL_SLOT_BYTES, gRed ? 0u : 1u);      /* D clean + ICIALLU + BPIALL + dsb/isb; the red arm leaves the invalidate out */
    c5 = ex_cyc();
    t->stage = c1 - c0; t->open = c2 - c1; t->copy = c3 - c2; t->reloc = c4 - c3; t->cache = c5 - c4; t->total = c5 - c0;
    t->nreloc = rs.nreloc; t->nabs = rs.n_abs32; t->nrel = rs.n_rel32;
    if (ovd_find(&sl->in, sl->dst, "t_run", &r1) || ovd_find(&sl->in, sl->dst, "t_reset", &r2)) return OVD_E_NOTFOUND;
    sl->run = (run_fn)(uintptr_t)r1; sl->reset = (reset_fn)(uintptr_t)r2;
    sl->dll = (int)dll;
    return 0;
}

/* returns the slot holding dll (loading / evicting as needed), OD_BUSY when every usable slot is pinned; the slot is pinned (+1) on success */
static int od_acquire(uint32_t dll, uint32_t src, stats_t *st, tm_t *t, int *loaded)
{
    int s = -1;
    *loaded = 0;
    for (uint32_t i = 0; i < gUsable; i++) if (gSl[i].dll == (int)dll) s = (int)i;
    if (s >= 0) st->hits++;
    else {
        for (uint32_t i = 0; i < gUsable && s < 0; i++) if (gSl[i].dll < 0) s = (int)i;
        if (s < 0) {
            uint32_t best = 0xFFFFFFFFu;
            for (uint32_t i = 0; i < gUsable; i++) if (!gSl[i].pin && gSl[i].lru < best) { best = gSl[i].lru; s = (int)i; }
            if (s < 0) { st->refused++; return OD_BUSY; }
            od_evict((uint32_t)s, st, 1);
        }
        if (od_load(dll, (uint32_t)s, src, t)) { st->errs++; gSl[s].dll = -1; return -1; }
        st->loads++; *loaded = 1;
        st->s_stage += t->stage; st->s_open += t->open; st->s_copy += t->copy; st->s_reloc += t->reloc; st->s_cache += t->cache; st->s_total += t->total;
    }
    gSl[s].lru = ++gClock; gSl[s].pin++;
    return s;
}
static void od_release(int s) { if (s >= 0 && gSl[s].pin) gSl[s].pin--; }

/* t_reset + the four seeds; returns the number of wrong results (a NULL API entry counts as all wrong) */
static uint32_t run_kernel(int s, uint32_t dll, uint32_t *got)
{
    uint32_t bad = 0;
    if (s < 0 || !gSl[s].run) return DLL_N_SEEDS;
    gSl[s].reset();
    for (uint32_t i = 0; i < DLL_N_SEEDS; i++) { got[i] = gSl[s].run(kSeed[i]); bad += got[i] != kExp[dll][i]; }
    return bad;
}

typedef struct { int slot, loaded; uint32_t dll, bad; tm_t t; } rec_t;
static rec_t gRec[ITERS];

/* a sequence of acquires without any log call in between (the red arm's stale lines would be evicted by the logging code) */
static void run_seq(const uint32_t *dlls, uint32_t n, uint32_t src, stats_t *st)
{
    for (uint32_t i = 0; i < n; i++) {
        uint32_t got[DLL_N_SEEDS];
        rec_t *r = &gRec[i];
        r->dll = dlls[i];
        r->slot = od_acquire(dlls[i], src, st, &r->t, &r->loaded);
        r->bad = run_kernel(r->slot, dlls[i], got);
        st->bad_results += r->bad != 0u;
        od_release(r->slot);
    }
}

static void print_seq(const char *phase, uint32_t n)
{
    for (uint32_t i = 0; i < n; i++) {
        const rec_t *r = &gRec[i];
        if (r->loaded)
            DebugP_log("OVD %s it=%u dll=%c slot=%d load stage=%u open=%u copy=%u reloc=%u cache=%u total=%u nreloc=%u abs32=%u rel32=%u rc=%d poison_ok=%u bad=%u\r\n", phase, i, 'A' + r->dll, r->slot,
                       r->t.stage, r->t.open, r->t.copy, r->t.reloc, r->t.cache, r->t.total, r->t.nreloc, r->t.nabs, r->t.nrel, r->t.rc, r->t.poison_ok, r->bad);
        else DebugP_log("OVD %s it=%u dll=%c slot=%d %s bad=%u\r\n", phase, i, 'A' + r->dll, r->slot, r->slot == OD_BUSY ? "refused" : "hit", r->bad);
    }
}

static void check_seq(const char *phase, uint32_t n, const stats_t *st)
{
    for (uint32_t i = 0; i < n; i++) {
        const rec_t *r = &gRec[i];
        if (!r->loaded) continue;
        char w[64];
        snprintf(w, sizeof w, "%s: slot poison before load", phase); check(r->t.poison_ok == 1u, w);
        snprintf(w, sizeof w, "%s: relocation counts == readelf", phase);
        check(r->t.nreloc == kNReloc[r->dll] && r->t.nabs == kNAbs[r->dll] && r->t.nrel == kNRel[r->dll], w);
    }
    char w[64];
    snprintf(w, sizeof w, "%s: no loader error", phase); check(st->errs == 0u, w);
}

static void kv_stats(const char *p, const stats_t *st)
{
    char k[48];
    snprintf(k, sizeof k, "%s_loads", p); ex_kv(k, st->loads);
    snprintf(k, sizeof k, "%s_evicts", p); ex_kv(k, st->evicts);
    snprintf(k, sizeof k, "%s_hits", p); ex_kv(k, st->hits);
    snprintf(k, sizeof k, "%s_refused", p); ex_kv(k, st->refused);
    snprintf(k, sizeof k, "%s_bad_iters", p); ex_kv(k, st->bad_results);
    if (st->loads) {
        uint32_t n = st->loads;
        snprintf(k, sizeof k, "%s_stage_mean", p); ex_kv(k, (uint32_t)(st->s_stage / n));
        snprintf(k, sizeof k, "%s_open_mean", p); ex_kv(k, (uint32_t)(st->s_open / n));
        snprintf(k, sizeof k, "%s_copy_mean", p); ex_kv(k, (uint32_t)(st->s_copy / n));
        snprintf(k, sizeof k, "%s_reloc_mean", p); ex_kv(k, (uint32_t)(st->s_reloc / n));
        snprintf(k, sizeof k, "%s_cache_mean", p); ex_kv(k, (uint32_t)(st->s_cache / n));
        snprintf(k, sizeof k, "%s_total_mean", p); ex_kv(k, (uint32_t)(st->s_total / n));
    }
}

static void expect_counts(const char *phase, const stats_t *st, uint32_t loads, uint32_t evicts, uint32_t hits, uint32_t refused)
{
    char w[64];
    snprintf(w, sizeof w, "%s: loads/evicts/hits/refused as designed", phase);
    check(st->loads == loads && st->evicts == evicts && st->hits == hits && st->refused == refused, w);
    snprintf(w, sizeof w, "%s: every result bit-exact", phase);
    check(st->bad_results == 0u, w);
}

void dll_overlay_demo_main(void)
{
    int32_t stt;
    stats_t p1 = { 0 }, p2 = { 0 }, p3 = { 0 }, p4 = { 0 }, pr = { 0 };
    uint32_t seq[ITERS];
    uint8_t a5[64];

    Drivers_open();
    stt = Board_driversOpen();
    ex_pmu_init();
    ex_kv("board_open_status", (uint32_t)stt);
    check(stt == SystemP_SUCCESS && gRamHandle[CONFIG_RAM0] != NULL, "Board_driversOpen / Ram_open");
    if (!gOk) { ex_result("dll_overlay_demo", 0); return; }
    {
        OSPI_Handle h = OSPI_getHandle(CONFIG_OSPI0);
        uint32_t div = 0;
#if PSRAM_DIV
        ex_kv("psram_div_set_status", (uint32_t)OSPI_configBaudrate(h, PSRAM_DIV));
#endif
        OSPI_readBaudRateDivFromReg(h, &div);
        ex_kv("psram_baud_div", div);
        OSPI_enableDacMode(h);
    }
    memset(a5, 0xA5, sizeof a5);
    {   /* CRC of DLL_SLOT_BYTES bytes of 0xA5 */
        uint32_t c = 0xFFFFFFFFu;
        for (uint32_t i = 0; i < DLL_SLOT_BYTES / sizeof a5; i++) c = ex_crc32_update(c, a5, sizeof a5);
        gA5Crc = ~c;
    }
    ex_kv("dll_a_bytes", dll_len_a); ex_kv("dll_b_bytes", dll_len_b); ex_kv("slot_bytes", DLL_SLOT_BYTES);
    ex_kv("dll_code_words_differ", DLL_CODE_WORDS_DIFF);
    check(dll_len_a <= IMG_MAX && dll_len_b <= IMG_MAX, "DLL image fits the staging buffer");
    check(dll_len_a == dll_len_b, "DLLs are layout-identical (same size)");

    /* ---- the images into the PSRAM (CPU, window cacheable) and read back ---- */
    ex_mpu_psram_window(1u);
    for (uint32_t d = 0; d < OD_NDLL; d++) {
        uint32_t pa = EX_PSRAM_BASE + PSRAM_IMG_OFF + d * 0x1000u, c;
        memcpy((void *)pa, img_of(d), len_of(d));
        CacheP_wbInv((void *)pa, (len_of(d) + 31u) & ~31u, CacheP_TYPE_L1D);
        CacheP_inv((void *)pa, (len_of(d) + 31u) & ~31u, CacheP_TYPE_L1D);
        c = ex_crc32((const void *)pa, len_of(d));
        gPsramImg[d] = pa;
        ex_kv_hex(d ? "dll_b_psram_crc" : "dll_a_psram_crc", c);
        check(c == ex_crc32(img_of(d), len_of(d)), "DLL image PSRAM read-back CRC");
    }
    if (!gOk) { ex_result("dll_overlay_demo", 0); return; }
    for (uint32_t s = 0; s < OD_NSLOT; s++) gSl[s].dll = -1;

    /* ---- P1: two slots, A B A B A B (image in OCRAM): 2 loads, 4 hits ---- */
    gRed = 0; gUsable = 2u; od_reset_all(&p1);
    for (uint32_t i = 0; i < 6u; i++) seq[i] = i & 1u;
    run_seq(seq, 6u, 0u, &p1);
    print_seq("p1", 6u); check_seq("p1", 6u, &p1); expect_counts("p1", &p1, 2u, 0u, 4u, 0u);
    {   /* the two resident DLLs sit in different slots, at different addresses */
        check(gSl[0].dll >= 0 && gSl[1].dll >= 0 && gSl[0].dst[0].run != gSl[1].dst[0].run, "P1: both DLLs resident in different slots");
        ex_kv_hex("p1_slot0_code_run", gSl[0].dst[0].run); ex_kv_hex("p1_slot1_code_run", gSl[1].dst[0].run);
    }

    /* ---- P2: one slot, A B alternate x16 (image in OCRAM): 16 loads, 15 evicts ---- */
    gUsable = 1u; od_reset_all(&p2);
    for (uint32_t i = 0; i < ITERS; i++) seq[i] = i & 1u;
    run_seq(seq, ITERS, 0u, &p2);
    print_seq("p2", ITERS); check_seq("p2", ITERS, &p2); expect_counts("p2", &p2, ITERS, ITERS - 1u, 0u, 0u);

    /* ---- P3: pin refusal: A pinned in the only slot, B refused, A still correct, unpin, B loads (evicts A) ---- */
    gUsable = 1u; od_reset_all(&p3);
    {
        uint32_t gotA[DLL_N_SEEDS], gotB[DLL_N_SEEDS];
        tm_t t; int ld, sA, sB, sB2;
        uint32_t bA, bA2, bB;
        sA = od_acquire(0u, 0u, &p3, &t, &ld);                 /* pinned (not released) */
        bA = run_kernel(sA, 0u, gotA);
        sB = od_acquire(1u, 0u, &p3, &t, &ld);                 /* must be refused */
        bA2 = run_kernel(sA, 0u, gotA);                        /* the pinned DLL keeps working */
        od_release(sA);
        sB2 = od_acquire(1u, 0u, &p3, &t, &ld);
        bB = run_kernel(sB2, 1u, gotB);
        od_release(sB2);
        DebugP_log("OVD p3 a_slot=%d b_first=%d (OD_BUSY=%d) b_after_unpin_slot=%d bad_a=%u bad_a_after_refusal=%u bad_b=%u\r\n", sA, sB, OD_BUSY, sB2, bA, bA2, bB);
        check(sA == 0 && sB == OD_BUSY && sB2 == 0, "P3: pin refusal / acquire after unpin");
        p3.bad_results = (bA != 0u) + (bA2 != 0u) + (bB != 0u);
    }
    expect_counts("p3", &p3, 2u, 1u, 0u, 1u);

    /* ---- P4: one slot, A B alternate x16, image staged from the PSRAM (CPU copy into the staging buffer) ---- */
    gUsable = 1u; od_reset_all(&p4);
    run_seq(seq, ITERS, 1u, &p4);
    print_seq("p4", ITERS); check_seq("p4", ITERS, &p4); expect_counts("p4", &p4, ITERS, ITERS - 1u, 0u, 0u);

    kv_stats("p1", &p1); kv_stats("p2", &p2); kv_stats("p3", &p3); kv_stats("p4", &p4);
    ex_kv("base_note_calls", gBaseNotes);
    ex_kv("green_ok", gOk);

    /* ---- RED: P2 again with ICIALLU + BPIALL left out of the load sequence: stale lines of the other DLL must make results wrong ---- */
    gRed = 1; gUsable = 1u; od_reset_all(&pr);
    run_seq(seq, ITERS, 0u, &pr);
    gRed = 0;
    print_seq("red", ITERS);
    {
        uint32_t wrong_iters = pr.bad_results, wrong_words = 0;
        for (uint32_t i = 0; i < ITERS; i++) wrong_words += gRec[i].bad;
        ex_kv("red_loads", pr.loads); ex_kv("red_wrong_iters", wrong_iters); ex_kv("red_wrong_results", wrong_words);
        ex_kv("red_detected", wrong_iters > 0u);
        check(pr.loads == ITERS && pr.errs == 0u, "RED: every load completed");
        check(wrong_iters > 0u, "RED arm (no ICIALLU) produced no wrong result: the check is blind");
    }
    ex_kv_s("fail_why", gOk ? "none" : gWhy);
    ex_result("dll_overlay_demo", gOk);
}

int main(void)
{
    System_init();
    Board_init();

    dll_overlay_demo_main();

    Board_deinit();
    System_deinit();
    return 0;
}
