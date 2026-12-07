/*
 * Shared helpers of the am261-ospi-examples: fixed-format result printing, PMU cycle counter, CRC32 and the
 * fixed-seed pseudo-random pattern every self-check uses. Header only; every example includes it.
 *
 * Output contract (parsed by the bench session):
 *   RESULT <name> PASS|FAIL        one line per example, printed last
 *   KV <key>=<value>               one line per number (MB/s x100 as integers, cycles, us, counts)
 */
#ifndef EX_COMMON_H
#define EX_COMMON_H
#include <stdint.h>
#include <kernel/dpl/DebugP.h>

#define EX_CPU_HZ 500000000u     /* R5F core clock of the LP-AM261 as brought up by the SDK (checked at runtime: ex_kv("cpu_hz_probe", ...)) */

/* ---- PMU cycle counter ---- */
static inline void ex_pmu_init(void)
{
    uint32_t v;
    __asm volatile("mrc p15, 0, %0, c9, c12, 0" : "=r"(v));
    v |= 1u | 4u;                                                       /* enable, reset the cycle counter */
    __asm volatile("mcr p15, 0, %0, c9, c12, 0" :: "r"(v));
    __asm volatile("mcr p15, 0, %0, c9, c12, 1" :: "r"(0x80000000u));   /* enable the cycle counter */
}
static inline uint32_t ex_cyc(void)
{
    uint32_t v;
    __asm volatile("mrc p15, 0, %0, c9, c13, 0" : "=r"(v));
    return v;
}

/* ---- result lines ---- */
static inline void ex_kv(const char *key, uint32_t v)            { DebugP_log("KV %s=%u\r\n", key, (unsigned)v); }
static inline void ex_kv_s(const char *key, const char *v)       { DebugP_log("KV %s=%s\r\n", key, v); }
static inline void ex_kv_hex(const char *key, uint32_t v)        { DebugP_log("KV %s=0x%08x\r\n", key, (unsigned)v); }
/* MB/s x100 from bytes and cycles at the 500 MHz core clock: bytes * 500e6 / cycles / 1e6 * 100 */
static inline uint32_t ex_mbps_x100(uint32_t bytes, uint32_t cycles) { return cycles ? (uint32_t)(((uint64_t)bytes * 50000ull) / cycles) : 0u; }
/* prints "KV <key>=<int>.<2 decimals>" for a value in hundredths */
static inline void ex_kv_x100(const char *key, uint32_t v100)    { DebugP_log("KV %s=%u.%02u\r\n", key, (unsigned)(v100 / 100u), (unsigned)(v100 % 100u)); }
static inline void ex_result(const char *name, int pass)         { DebugP_log("RESULT %s %s\r\n", name, pass ? "PASS" : "FAIL"); }

/* ---- CRC32 (IEEE, reflected, 0xEDB88320), bitwise: small and not on a timed path ---- */
static inline uint32_t ex_crc32_update(uint32_t crc, const void *p, uint32_t n)
{
    const uint8_t *b = (const uint8_t *)p;
    while (n--) {
        crc ^= *b++;
        for (uint32_t k = 0; k < 8u; k++) crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
    }
    return crc;
}
static inline uint32_t ex_crc32(const void *p, uint32_t n) { return ~ex_crc32_update(0xFFFFFFFFu, p, n); }

/* ---- fixed pseudo-random pattern: word i of stream `seed`; the generator has no state, so any word can be recomputed ---- */
#define EX_PAT_SEED 0x5EEDC0DEu
static inline uint32_t ex_pat(uint32_t seed, uint32_t i)
{
    uint32_t x = (i + seed) * 2654435761u + 12345u;
    x ^= x >> 15; x *= 0x2c1b3c6du; x ^= x >> 12; x *= 0x297a2d39u; x ^= x >> 15;
    return x;
}
/* CRC32 of words [first, first + n) of the stream without materialising them */
static inline uint32_t ex_pat_crc32(uint32_t seed, uint32_t first, uint32_t n)
{
    uint32_t crc = 0xFFFFFFFFu;
    for (uint32_t i = 0; i < n; i++) { uint32_t w = ex_pat(seed, first + i); crc = ex_crc32_update(crc, &w, 4u); }
    return ~crc;
}
/* counts words of buf that differ from the stream (buf holds words [first, first + n)) */
static inline uint32_t ex_pat_bad(const volatile uint32_t *buf, uint32_t seed, uint32_t first, uint32_t n)
{
    uint32_t bad = 0;
    for (uint32_t i = 0; i < n; i++) if (buf[i] != ex_pat(seed, first + i)) bad++;
    return bad;
}
#endif
