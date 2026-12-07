"""Build step of dll_overlay_demo (E4): two PIC DLLs with tiarmclang 5.1.1, checked, embedded as C arrays, plus their expected results. Python 3, standard library only.

  python build_dlls.py <outdir> <cgt_root>

  base_api.c -> base_api.out (--dynamic=exe stub exporting base_scale / base_clip / base_note, only for resolving the DLL imports at link time)
  kern.c (-DFK1/2/3 = variant A or B) -> filtA.dll / filtB.dll  (-fPIC, -Wl,--dynamic=lib, exports t_run t_calls t_reset g_ops g_tabp k_tab g_acc)
Checks that stop the build: A and B have the same file size, the same PT_LOAD layout (vaddr / memsz / flags) and the same dynamic symbol addresses (layout-identical: the red arm needs
the same code offsets), the code bytes differ (so a stale instruction line is detectable), only ABS32 / REL32 relocations, every import is one of the three base exports.
Writes <outdir>/dll_gen.h (sizes, relocation counts, expected t_run results from the Python mirror below, slot size) and <outdir>/dll_gen.c (the images, 4-byte aligned), and keeps
<outdir>/filtA.dll, <outdir>/filtB.dll for host_check.c.
"""
import os
import struct
import subprocess
import sys

M = 0xFFFFFFFF
SEEDS = (0x00000001, 0xDEADBEEF, 0x12345678, 0xFFFFFFFF)
BASE_SCALE = 3
VARIANTS = {"A": (0x9E3779B1, 0x7F4A7C15, 0x85EBCA6B), "B": (0xC2B2AE35, 0x27D4EB2F, 0x165667B1)}
EXPORTS = ["t_run", "t_calls", "t_reset", "g_ops", "g_tabp", "k_tab", "g_acc"]
BASE_EXPORTS = ["base_scale", "base_clip", "base_note"]
CFLAGS = "-mcpu=cortex-r5 -mfloat-abi=hard -mfpu=vfpv3-d16 -O2 -mthumb".split()


def run(cmd):
    r = subprocess.run(cmd, capture_output=True, text=True)
    if r.returncode:
        sys.exit("build_dlls: command failed: " + " ".join(cmd) + "\n" + r.stdout + r.stderr)
    return r.stdout


def clip(x):
    return 0 if x < 0 else (255 if x > 255 else x)


def rol(x, r):
    return ((x << r) | (x >> (32 - r))) & M


def expect(k1, k2, k3):
    """Python mirror of t_run (kern.c): t_reset() then the four seeds in order; g_acc accumulates over the four calls. Returns the four results."""
    ktab = (1, 3, 3, 1)
    g_acc, out = 0x1234, []
    for seed in SEEDS:
        acc = seed
        for i in range(8):
            if ((acc ^ i) & 1) == 0:
                acc = (((acc * k1 + k2) & M) ^ (acc >> 7)) & M
            else:
                acc = (rol(acc, 5) + k3) & M
            acc = (acc + ktab[i & 3] * BASE_SCALE) & M
            acc ^= clip((acc & 0x3FF) - 100)
        g_acc = (g_acc + acc) & M
        out.append(acc ^ g_acc ^ ktab[0])
    return out


def elf_info(d):
    """program headers, dynamic table, relocation counts, dynamic symbols (name -> value, shndx)"""
    assert d[:4] == b"\x7fELF" and d[4] == 1 and d[5] == 1
    phoff, = struct.unpack_from("<I", d, 28)
    phentsize, phnum = struct.unpack_from("<HH", d, 42)
    loads, dyn = [], None
    for i in range(phnum):
        t, off, vaddr, paddr, filesz, memsz, flags, align = struct.unpack_from("<8I", d, phoff + i * phentsize)
        if t == 1:
            loads.append((off, vaddr, filesz, memsz, flags))
        elif t == 2:
            dyn = (off, filesz)
    tags = {}
    for i in range(0, dyn[1], 8):
        tag, val = struct.unpack_from("<II", d, dyn[0] + i)
        if tag == 0:
            break
        tags.setdefault(tag, val)
    hashoff, symoff, stroff, reloff, relsz = tags[4], tags[6], tags[5], tags.get(17, 0), tags.get(18, 0)
    nsym, = struct.unpack_from("<I", d, hashoff + 4)
    syms = {}
    und = []
    for i in range(1, nsym):
        nm, val, size, info, other, shndx = struct.unpack_from("<IIIBBH", d, symoff + 16 * i)
        name = d[stroff + nm:d.index(b"\0", stroff + nm)].decode()
        if shndx == 0:
            und.append(name)
        else:
            syms[name] = val
    n_abs = n_rel = n_other = 0
    for i in range(0, relsz, 8):
        off, info = struct.unpack_from("<II", d, reloff + i)
        t = info & 0xFF
        if t == 2: n_abs += 1
        elif t == 3: n_rel += 1
        else: n_other += 1
    return dict(loads=loads, syms=syms, und=und, n_abs=n_abs, n_rel=n_rel, n_other=n_other)


def main():
    out, cgt = sys.argv[1], sys.argv[2]
    here = os.path.dirname(os.path.abspath(__file__))
    cc = cgt + "/bin/tiarmclang"
    os.makedirs(out, exist_ok=True)
    b_o, b_out = out + "/base_api.o", out + "/base_api.out"
    run([cc, "-c"] + CFLAGS + ["-fPIC", here + "/dll/base_api.c", "-o", b_o])
    run([cc] + CFLAGS + ["-fPIC", "-nostdlib", "-Wl,--dynamic=exe"] + ["-Wl,--export=" + e for e in BASE_EXPORTS] + [b_o, "-o", b_out])
    info, raw = {}, {}
    for v, (k1, k2, k3) in VARIANTS.items():
        o, dll = out + "/filt%s.o" % v, out + "/filt%s.dll" % v
        run([cc, "-c"] + CFLAGS + ["-fPIC", "-DFK1=0x%08Xu" % k1, "-DFK2=0x%08Xu" % k2, "-DFK3=0x%08Xu" % k3, here + "/dll/kern.c", "-o", o])
        run([cc] + CFLAGS + ["-fPIC", "-nostdlib", "-Wl,--dynamic=lib"] + ["-Wl,--export=" + e for e in EXPORTS] + [o, b_out, "-o", dll])
        raw[v] = open(dll, "rb").read()
        info[v] = elf_info(raw[v])
    a, b = info["A"], info["B"]
    if len(raw["A"]) != len(raw["B"]):
        sys.exit("build_dlls: A and B differ in file size (%d vs %d): not layout-identical" % (len(raw["A"]), len(raw["B"])))
    if [l[1:] for l in a["loads"]] != [l[1:] for l in b["loads"]]:
        sys.exit("build_dlls: PT_LOAD layout of A and B differs: %s vs %s" % (a["loads"], b["loads"]))
    if a["syms"] != b["syms"]:
        sys.exit("build_dlls: dynamic symbol addresses of A and B differ")
    if raw["A"] == raw["B"]:
        sys.exit("build_dlls: A and B are byte-identical: the red arm could not tell them apart")
    for v in "AB":
        i = info[v]
        if i["n_other"]:
            sys.exit("build_dlls: DLL %s has %d relocations that are neither ABS32 nor REL32" % (v, i["n_other"]))
        if sorted(set(i["und"])) != sorted(BASE_EXPORTS):
            sys.exit("build_dlls: DLL %s imports %s, expected exactly %s" % (v, sorted(set(i["und"])), sorted(BASE_EXPORTS)))
        if len(i["loads"]) > 4:
            sys.exit("build_dlls: DLL %s has %d PT_LOAD (the loader takes at most 4)" % (v, len(i["loads"])))
    slot = max(l[1] + l[3] for l in a["loads"])
    slot = (slot + 4095) & ~4095
    # count of code words that differ: must be several cache lines worth, so a stale line is detectable
    rx = [l for l in a["loads"] if l[4] & 1][0]
    diff = sum(1 for i in range(0, rx[2], 4) if raw["A"][rx[0] + i:rx[0] + i + 4] != raw["B"][rx[0] + i:rx[0] + i + 4])
    h = ["/* generated by build_dlls.py - do not edit */", "#ifndef DLL_GEN_H", "#define DLL_GEN_H", "#include <stdint.h>",
         "#define DLL_SLOT_BYTES %du      /* one slot: max(vaddr + memsz) over the PT_LOADs, rounded up to 4 KB */" % slot,
         "#define DLL_N_SEEDS 4u", "#define DLL_NSEG %du" % len(a["loads"]), "#define DLL_CODE_WORDS_DIFF %du   /* 32-bit words of the RX segment that differ between A and B */" % diff,
         "extern const uint8_t dll_img_a[], dll_img_b[];", "extern const uint32_t dll_len_a, dll_len_b;", ""]
    for v in "AB":
        i, lv = info[v], v.lower()
        h.append("#define DLL_%s_LEN %du" % (v, len(raw[v])))
        h.append("#define DLL_%s_NRELOC %du" % (v, i["n_abs"] + i["n_rel"]))
        h.append("#define DLL_%s_NABS32 %du" % (v, i["n_abs"]))
        h.append("#define DLL_%s_NREL32 %du" % (v, i["n_rel"]))
        h.append("#define DLL_%s_EXPECT { %s }" % (v, ", ".join("0x%08Xu" % x for x in expect(*VARIANTS[v]))))
    h += ["#define DLL_SEEDS { %s }" % ", ".join("0x%08Xu" % s for s in SEEDS), "#endif", ""]
    open(out + "/dll_gen.h", "w", newline="\n").write("\n".join(h))
    c = ["/* generated by build_dlls.py - do not edit */", '#include "dll_gen.h"']
    for v in "AB":
        d = raw[v]
        c.append("const uint8_t dll_img_%s[%d] __attribute__((aligned(32))) = {" % (v.lower(), len(d)))
        for i in range(0, len(d), 16):
            c.append("    " + ",".join("0x%02x" % x for x in d[i:i + 16]) + ",")
        c.append("};")
        c.append("const uint32_t dll_len_%s = %d;" % (v.lower(), len(d)))
    open(out + "/dll_gen.c", "w", newline="\n").write("\n".join(c) + "\n")
    print("build_dlls: A %d B, B %d B, %d PT_LOAD, slot %d B, relocs A %d (abs %d rel %d) B %d, %d code words differ" %
          (len(raw["A"]), len(raw["B"]), len(a["loads"]), slot, a["n_abs"] + a["n_rel"], a["n_abs"], a["n_rel"], b["n_abs"] + b["n_rel"], diff))


if __name__ == "__main__":
    main()
