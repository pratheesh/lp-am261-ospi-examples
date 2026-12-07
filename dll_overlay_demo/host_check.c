/* Host-side structural self-test of the build output and of dload (no ARM execution; the reference repo's unicorn-based execution test is NOT repeated here):
 *   zig cc -O2 -Wall -Wextra -std=c99 -Idload -Igenerated -o host_check host_check.c dload/dload.c generated/dll_gen.c && ./host_check
 * For both DLL images: ovd_open succeeds, two PT_LOAD, ovd_load into host memory with fake run addresses and fake base-export addresses reports exactly the relocation
 * counts readelf gave build_dlls.py, t_run / t_reset / t_calls / g_ops / g_tabp / k_tab are found inside the RX / RW run ranges, the relocated g_ops words point into the RX
 * segment with the Thumb bit set, the relocated g_tabp points at k_tab, and the three base exports appear as the relocated import slots. Negative controls: a missing export
 * must give OVD_E_UNDEF; a slot that is too small must give OVD_E_PLACE; a truncated image must be rejected. */
#include <stdio.h>
#include <string.h>
#include "dload.h"
#include "dll_gen.h"

#define SLOT DLL_SLOT_BYTES
static uint8_t gMem[SLOT] __attribute__((aligned(4096)));
static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL: " __VA_ARGS__); printf("\n"); } } while (0)
static uint32_t rd32(const uint8_t *p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24); }

static const ovd_export kExp[] = { { "base_scale", 0x70040100u }, { "base_clip", 0x70040201u }, { "base_note", 0x70040301u } };
static const ovd_exports kImp = { kExp, 3 };
static const ovd_exports kImpShort = { kExp, 2 };

static int in_seg(const ovd_info *in, const ovd_dest *d, uint32_t a, uint32_t k)
{
    return a >= d[k].run && a < d[k].run + in->seg[k].memsz;
}

static void one(const char *nm, const uint8_t *img, uint32_t len, uint32_t nreloc, uint32_t nabs, uint32_t nrel)
{
    ovd_info in; ovd_dest dst[OVD_MAX_SEG]; uint32_t cap[OVD_MAX_SEG] = { 0 }, run = 0x70100000u, t_run = 0, t_reset = 0, t_calls = 0, g_ops = 0, g_tabp = 0, k_tab = 0;
    ovd_stats st;
    int rc;
    CHECK(ovd_open(&in, img, len) == OVD_OK, "%s: ovd_open", nm);
    CHECK(in.nseg == DLL_NSEG, "%s: nseg %u != %u", nm, in.nseg, DLL_NSEG);
    for (uint32_t i = 0; i < in.nseg; i++) {
        uint32_t off = in.seg[i].vaddr - in.seg[0].vaddr;
        dst[i].wr = gMem + off; dst[i].run = run + off; cap[i] = SLOT - off;
    }
    memset(gMem, 0xA5, sizeof gMem);
    rc = ovd_load(&in, dst, cap, &kImp, &st);
    CHECK(rc == OVD_OK, "%s: ovd_load rc %d", nm, rc);
    CHECK(st.nreloc == nreloc && st.n_abs32 == nabs && st.n_rel32 == nrel, "%s: relocs %u/%u/%u want %u/%u/%u", nm, st.nreloc, st.n_abs32, st.n_rel32, nreloc, nabs, nrel);
    CHECK(ovd_find(&in, dst, "t_run", &t_run) == 0 && in_seg(&in, dst, t_run & ~1u, 0) && (t_run & 1u), "%s: t_run in RX with Thumb bit (0x%08x)", nm, t_run);
    CHECK(ovd_find(&in, dst, "t_reset", &t_reset) == 0 && in_seg(&in, dst, t_reset & ~1u, 0), "%s: t_reset", nm);
    CHECK(ovd_find(&in, dst, "t_calls", &t_calls) == 0 && in_seg(&in, dst, t_calls & ~1u, 0), "%s: t_calls", nm);
    CHECK(ovd_find(&in, dst, "g_ops", &g_ops) == 0 && ovd_find(&in, dst, "g_tabp", &g_tabp) == 0 && ovd_find(&in, dst, "k_tab", &k_tab) == 0, "%s: data exports", nm);
    {   /* g_ops: two code addresses (ABS32 in .data) */
        uint32_t seg_i = in_seg(&in, dst, g_ops, 1) ? 1u : 0u;
        const uint8_t *w = gMem + (g_ops - dst[seg_i].run) + (dst[seg_i].wr - gMem);
        uint32_t a0 = rd32(w), a1 = rd32(w + 4);
        CHECK(in_seg(&in, dst, a0 & ~1u, 0) && (a0 & 1u) && in_seg(&in, dst, a1 & ~1u, 0) && (a1 & 1u) && a0 != a1, "%s: g_ops -> RX, Thumb (0x%08x 0x%08x)", nm, a0, a1);
        uint32_t k_seg = in_seg(&in, dst, g_tabp, 1) ? 1u : 0u;
        const uint8_t *tp = gMem + (g_tabp - dst[k_seg].run) + (dst[k_seg].wr - gMem);
        CHECK(rd32(tp) == k_tab, "%s: g_tabp 0x%08x == k_tab 0x%08x", nm, rd32(tp), k_tab);
    }
    {   /* the import slots hold the fake base addresses (S + 0): every export must appear as a word of the RW or RX segment */
        int seen[3] = { 0, 0, 0 };
        for (uint32_t k = 0; k < in.nseg; k++)
            for (uint32_t o = 0; o + 4 <= in.seg[k].memsz; o += 4) {
                uint32_t v = rd32(dst[k].wr + o);
                for (int e = 0; e < 3; e++) if (v == kExp[e].addr) seen[e] = 1;
            }
        CHECK(seen[0] && seen[1] && seen[2], "%s: base exports in the relocated image (%d %d %d)", nm, seen[0], seen[1], seen[2]);
    }
    CHECK(ovd_load(&in, dst, cap, &kImpShort, &st) == OVD_E_UNDEF, "%s: missing export must give OVD_E_UNDEF", nm);
    cap[0] = 16;
    CHECK(ovd_load(&in, dst, cap, &kImp, &st) == OVD_E_PLACE, "%s: slot too small must give OVD_E_PLACE", nm);
    CHECK(ovd_open(&in, img, 40) == OVD_E_TRUNC, "%s: truncated image rejected", nm);
}

int main(void)
{
    one("A", dll_img_a, dll_len_a, DLL_A_NRELOC, DLL_A_NABS32, DLL_A_NREL32);
    one("B", dll_img_b, dll_len_b, DLL_B_NRELOC, DLL_B_NABS32, DLL_B_NREL32);
    CHECK(dll_len_a == dll_len_b, "layout-identical (same size)");
    CHECK(memcmp(dll_img_a, dll_img_b, dll_len_a) != 0, "images differ");
    printf("%s\n", fails ? "HOST CHECK FAIL" : "HOST CHECK PASS");
    return fails ? 1 : 0;
}
