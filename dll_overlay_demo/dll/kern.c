/* Synthetic DLL kernel of dll_overlay_demo (E4). Built twice from this one file (variant A / B, -DFK1/-DFK2/-DFK3): same layout and size, different code words at the same offsets
 * (the three 32-bit constants), so loading B over A in the same slot without an instruction-cache invalidate executes stale A code (the red arm).
 * Uses everything the loader has to get right: own initialised data (.data), a table of code addresses (ABS32 in .data), a pointer to own rodata,
 * own bss, an imported function through the PLT (base_clip, base_note) and an imported data word through the GOT (base_scale).
 * build_dlls.py holds the Python mirror of t_run (the expected values go into generated/dll_gen.h). */
#include <stdint.h>
extern int base_scale;
extern int base_clip(int x);
extern void base_note(unsigned v);
#ifndef FK1
#define FK1 0x9E3779B1u
#define FK2 0x7F4A7C15u
#define FK3 0x85EBCA6Bu
#endif
typedef uint32_t (*op_fn)(uint32_t);
uint32_t g_acc = 0x1234u;
int g_calls;
const uint32_t k_tab[4] = { 1, 3, 3, 1 };
/* non-static + hidden: the 5.1.1 linker drops the relocation of a static symbol in initialised data  */
__attribute__((visibility("hidden"))) uint32_t op_a(uint32_t x) { return (x * FK1 + FK2) ^ (x >> 7); }
__attribute__((visibility("hidden"))) uint32_t op_b(uint32_t x) { return ((x << 5) | (x >> 27)) + FK3; }
op_fn g_ops[2] = { op_a, op_b };
const uint32_t *g_tabp = k_tab;
uint32_t t_run(uint32_t seed)
{
    uint32_t acc = seed;
    for (int i = 0; i < 8; i++) {
        acc = g_ops[(acc ^ (uint32_t)i) & 1u](acc);
        acc += k_tab[i & 3] * (uint32_t)base_scale;
        acc ^= (uint32_t)base_clip((int)(acc & 0x3ffu) - 100);
    }
    g_acc += acc; g_calls++; base_note(acc);
    return acc ^ g_acc ^ *g_tabp;
}
uint32_t t_calls(void) { return (uint32_t)g_calls; }
void t_reset(void) { g_acc = 0x1234u; g_calls = 0; }   /* a cache hit resets the DLL state so the expected values of a fresh load apply again */
