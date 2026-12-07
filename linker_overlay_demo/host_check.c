/* Host-side self-test of the generated payload (no target needed): the C functions of generated/ov_gen.c must reproduce the Python-computed expectations of gen_ov.py.
 *   python gen_ov.py generated 190 && gcc -O2 -Wall -Igenerated -I../common -o host_check host_check.c generated/ov_gen.c && ./host_check
 * (the x86 compiler is only checking 32-bit integer semantics; the section attributes are ignored or accepted by the host compiler) */
#include <stdio.h>
#include <string.h>
#include "ov_gen.h"
static uint32_t crc32(const uint8_t *p, uint32_t n)
{
    uint32_t c = 0xFFFFFFFFu;
    while (n--) { c ^= *p++; for (int k = 0; k < 8; k++) c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1u))); }
    return ~c;
}
int main(void)
{
    uint8_t b[OV_TABLE_BYTES];
    for (uint32_t i = 0; i < OV_TABLE_WORDS; i++) { uint32_t w = ov_cold_table[i]; b[4*i] = (uint8_t)w; b[4*i+1] = (uint8_t)(w >> 8); b[4*i+2] = (uint8_t)(w >> 16); b[4*i+3] = (uint8_t)(w >> 24); }
    uint32_t crc = crc32(b, sizeof b), acc = OV_CHAIN_SEED;
    for (uint32_t i = 0; i < OV_N_FUNCS; i++) acc = ov_cold_fns[i](acc + i);
    printf("table crc %08x want %08x, chain %08x want %08x\n", crc, OV_TABLE_CRC32, acc, OV_CHAIN_EXPECT);
    int ok = crc == OV_TABLE_CRC32 && acc == OV_CHAIN_EXPECT;
    puts(ok ? "HOST CHECK PASS" : "HOST CHECK FAIL");
    return ok ? 0 : 1;
}
