"""Extract the LOAD-only executable segment(s) of a linker-overlay ELF as raw files, for a JTAG session that must write them itself.

  python tools/ovseg.py <app.out> <outdir> [stage_lo stage_hi]      (default stage window 0x700C0000..0x700E0000, E3 OV_STAGE)

Why: in an earlier bench CCS loadProgram did NOT write the executable LOAD segment whose RUN address equals that of another union member (the data member loaded, the
code member's staged bytes stayed zero / stale). linker_overlay_demo refuses to run on an all-zero stage (KV fail_why = "LOAD image not written ..."); the bench session then
writes <outdir>/seg_<paddr>.bin at <paddr> after loadProgram, exactly like the earlier `extra load`. Prints one line per segment:  paddr size crc32 file
"""
import os, struct, sys, zlib

def main():
    out_elf, outdir = sys.argv[1], sys.argv[2]
    lo = int(sys.argv[3], 0) if len(sys.argv) > 3 else 0x700C0000
    hi = int(sys.argv[4], 0) if len(sys.argv) > 4 else 0x700E0000
    d = open(out_elf, "rb").read()
    assert d[:4] == b"\x7fELF" and d[4] == 1 and d[5] == 1, "not an ELF32 LE file"
    phoff, = struct.unpack_from("<I", d, 28)
    phentsize, phnum = struct.unpack_from("<HH", d, 42)
    os.makedirs(outdir, exist_ok=True)
    n = 0
    for i in range(phnum):
        t, off, vaddr, paddr, filesz, memsz, flags, _ = struct.unpack_from("<8I", d, phoff + i * phentsize)
        if t != 1 or not filesz or not (lo <= paddr < hi):
            continue
        seg = d[off:off + filesz]
        fn = os.path.join(outdir, "seg_%08x.bin" % paddr)
        open(fn, "wb").write(seg)
        print("0x%08x %d 0x%08x %s run=0x%08x flags=%s" % (paddr, filesz, zlib.crc32(seg) & 0xFFFFFFFF, fn, vaddr, "R" + ("W" if flags & 2 else "") + ("E" if flags & 1 else "")))
        n += 1
    sys.exit(0 if n else "no LOAD segment with paddr in the stage window")

if __name__ == "__main__":
    main()
