# dll_overlay_demo (E4)

Two **position-independent DLLs** (tiarmclang 5.1.1 `-fPIC`, `-Wl,--dynamic=lib`) loaded at run time by the portable loader `dload/dload.c` (copied unmodified from
the author's R5F overlay loader) into a **two-slot overlay manager** on the LP-AM261 R5F (SDK 26.01.00.08; the application is built with tiarmclang 4.0.4, the two DLLs with 5.1.1). **Synthetic kernel only** (`dll/kern.c`): no libavc / H.264 code.
A **red arm** leaves out the instruction-cache invalidate and must fail. Reference numbers: the earlier H.264 overlay prototype's DLL jobs and its DLL follow-up (15 DLL overlay jobs).

Status: **builds from a clean clone; ran `RESULT dll_overlay_demo PASS` on silicon on SDK 26.01** once (2026-12-08, one LP-AM261, image loaded over JTAG, power cycle and TCA6408 IO expander restore first; `psram_baud_div=8`, `green_ok=1`, `red_detected=1`, `red_wrong_iters=8`, `base_note_calls=164`, load / evict / hit / refuse counts as in the phase table).
**It passed with E2's PSRAM settings** (dummy cycles 9 / 4 / 9, 125 MHz OSPI1 clock, PHY tuning at open, divider 8), now in `example.syscfg`; its own PSRAM accesses run with the PHY off at 15.625 MHz. With the settings carried over from the SDK 11.00 build it stopped at PSRAM open (one run, after E2, no power cycle). E4 was not retried with those settings; E3 was, after a power cycle, and failed again. Reading the settings as the cause rests on **very few runs**: an intermittent open is not excluded.
**Earlier SDK 11.00 build:** PASS in run `e34-20261202-1158` (divider 4 = 41.67 MHz), see `docs/results-e3-e4.md`.
**Expected output:** `RESULT dll_overlay_demo PASS`, `green_ok=1`, `red_detected=1`, `fail_why=none`, `base_note_calls=164`, every `OVD pN` load line `nreloc=13 abs32=6 rel32=7 rc=0 poison_ok=1 bad=0`, counts as in the phase table; cycle rows as in the acceptance table.
**Limits:** one board only; one run per SDK, no variance; SBL / `.mcelf` path and `PSRAM_DIV=2` not run; the cycle rows deviate from the original estimate (explanation untested, see below).

## What it does (`main.c`)
* `build_dlls.py` (runs when make parses the makefile): builds `filtA.dll` / `filtB.dll` from `dll/kern.c` (variant constants `-DFK1/2/3`), **fails the build** unless A and B have the same file size, the same
  PT_LOAD layout and the same dynamic symbol addresses (layout-identical), the code bytes differ (6 words), only ABS32 / REL32 relocations occur, and the imports are exactly `base_scale`, `base_clip`, `base_note`.
  It embeds both images (`generated/dll_gen.c`) and the expected `t_run` results of a Python mirror of the kernel (`generated/dll_gen.h`).
* Load sequence (`od_load`): `ovd_open` -> `ovd_copy` (PT_LOAD segments + .bss to the slot, segment offsets kept) -> `ovd_reloc` (`.rel.dyn` / `.rel.plt`, ABS32 / REL32, imports resolved against the base export table of
  `main.c`) -> `ex_sync_code()` (D clean over the slot + **ICIALLU + BPIALL** + dsb/isb on every load) -> `ovd_find(t_run, t_reset)`. Per-phase cycles: stage, open, copy, reloc, cache, total.
* Manager (`od_acquire`): hit / load into a free slot / evict the LRU unpinned slot / refuse (`OD_BUSY`) when every usable slot is pinned. Evict clears the API entry first, then poisons the slot (`0xA5`);
  the poison is verified before every load.
* After every acquire `t_reset()` + `t_run()` for 4 fixed seeds, bit-exact against the Python mirror; relocation counts must equal readelf's (`DLL_*_NRELOC / NABS32 / NREL32`).

| phase | what | designed counts |
|---|---|---|
| P1 | two slots, A B A B A B, DLL image in OCRAM | loads 2, evicts 0, hits 4 |
| P2 | one slot, A/B alternate x16 (every acquire evicts + loads) | loads 16, evicts 15, hits 0 |
| P3 | pin refusal: A pinned in the only slot, B refused, A still correct, unpin, B loads | loads 2, evicts 1, refused 1 |
| P4 | as P2, DLL image staged from the PSRAM by a CPU copy | loads 16, evicts 15 |
| RED | as P2 with ICIALLU + BPIALL left out | loads 16; at least 1 wrong iteration required |

`RESULT dll_overlay_demo PASS` needs every green phase bit-exact with the designed counts **and** the red arm producing at least one wrong result (`KV red_detected=1`); a red arm that passes means the check is blind
and is reported as FAIL (`KV fail_why`). Nothing is printed between a load and the kernel run (logging would evict the stale lines the red arm depends on); results are printed after each phase.

## Build
```
gmake all                       # MCU_PLUS_SDK_PATH / CGT_TI_ARM_CLANG_PATH / SYSCFG_PATH default to the paths in ../common/ex_rules.mak
gmake all PSRAM_DIV=2
```
Outputs `dll_overlay_demo.release.out` and `.mcelf`. Host structural check (no board, no ARM execution): run `gmake all` once (creates `generated/`), then compile
`host_check.c dload/dload.c generated/dll_gen.c` with any C99 compiler (`-O2 -Wall -Wextra -std=c99 -Idload -Igenerated`) and run it -> `HOST CHECK PASS`.
It checks open / load / relocation counts / exports / relocated pointers and three negative controls (missing export -> `OVD_E_UNDEF`, small slot -> `OVD_E_PLACE`, truncated image). The unicorn-based execution test of the
reference repo (`overlay/dload/test/check_dload.py`) was not repeated (needs the `unicorn` package).

## MPU rules
`common/ex_mpu.h`: the slots are in OCRAM `.bss` (SysConfig MPU region 3: Normal, cacheable, executable); the PSRAM window is Normal write-back cacheable and execute-never (DLL images are only read from it);
after the CPU wrote code into a slot: D clean, ICIALLU, BPIALL, dsb, isb.

## Acceptance table
Reference = the earlier H.264 overlay prototype, DLL job 1 `oc:load` (OCRAM destination, 5 repeats; pad4k: 4,456 B RX+RW / 7 relocs), a **different DLL** from this example's kernel (about 3.9 KB file, 3,928 B in a clean clone: the file embeds its build path, so size and md5 depend on the directory; 13 relocations = 6 ABS32 + 7 REL32; 4,096 B slot).
Exact criteria (counts, bit-exact results, red arm) are in the phase table above and **all passed on silicon** (see Status). The cycle rows are different: the "original design range" is an estimate scaled from the reference DLL, **not a spec**.

**On the SDK 11.00 build, seven of the cost rows measured on silicon fall outside the original design range, all seven (run `e34-20261202-1158`, divider 4 = 41.67 MHz, one board, one run).** They are not claimed as passed. The last two columns are single runs, not expectations with a tolerance. The "vs range" column judges the SDK 11.00 values only.
The explanation is **UNTESTED**: the reference DLL is a different, larger image (4,456 B, 7 relocs) in a different cache/memory state, which would fit copy and cache being lower and reloc and open being higher; `p2_stage` 73 vs 0 may be a harness artefact. No experiment was run.

| quantity (this run's key) | reference | original design range | SDK 11.00, divider 4, one run | vs range | SDK 26.01, divider 8, one run |
|---|---|---|---|---|---|
| copy (`p2_copy_mean`) | 1.7 cyc/B (7,557 cycles / 4,456 B) | 5,000 .. 9,500 | 1,254 | OUT | 1,310 |
| reloc (`p2_reloc_mean`) | 184 cycles / reloc at 7 relocs | 1,800 .. 2,700 (13 relocs) | 3,032 | OUT | 3,163 |
| cache: D clean + ICIALLU + BPIALL (`p2_cache_mean`) | 3,031 cycles for 4 KB | about 3,000 (analysis assumed 2,700 .. 3,300) | 2,170 | OUT | 2,167 |
| open (`p2_open_mean`) | 0.67 .. 1.0 K cycles | 700 .. 1,000 | 1,234 | OUT | 1,159 |
| total, image in OCRAM (`p2_total_mean`) | 12,562 cycles | 10,000 .. 15,000 | 7,765 | OUT | 7,892 |
| stage, image in OCRAM (`p2_stage_mean`) | 0 | 0 | 73 | OUT | 92 |
| total, image from PSRAM, CPU copy: stage (`p4_stage_mean`) | 345,740 cycles total (`psram_cpu`, reference mapping differs, not comparable) | 102 K .. 250 K (26 .. 64 cyc/B of ~3.9 KB) | 83,079 | OUT | 74,765 |
| red arm without ICIALLU (`red_wrong_iters`) | OCRAM, Thumb pair: 11 of 18 loads wrong; ATCM: 0 wrong | >= 1 of 16 | 8 | MET | 8 |
| load / evict / refuse counts | 144 / 142 / 20 in 200 iterations | exactly the designed counts of the phase table | exactly the designed counts | MET | exactly the designed counts |

Full per-row evidence: `docs/results-e3-e4.md`.

## Limits
Only two DLLs and two slots (so the pin refusal is shown with one usable slot); no libavc-density relocation counts (the reference libavc groups had 23 .. 99); no ATCM slot variant (the reference showed TCM fetches
bypass the I-cache); no thunk / function-pointer layer; no unicorn execution test; the red arm's wrong-result count is not predictable (stale lines are partial); nothing runs from the PSRAM window.
