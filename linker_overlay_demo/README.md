# linker_overlay_demo (E3)

TI linker **LOAD/RUN overlay** on the LP-AM261 R5F, SDK 11.00 + tiarmclang 5.1.1. A 95,680 B const table and ~7.9 KB of cold code are LOADed in the PSRAM image and RUN in **one shared OCRAM region**
(linker `UNION`), brought in with the linker-generated copy tables (`table()` operator) and TI `copy_in()` (`<cpy_tbl.h>`). **Synthetic payload only** (`gen_ov.py`: fixed-seed table, 190 integer-hash functions).
The design and every reference number come from an earlier H.264 overlay prototype harness (arm `cold_ov`, results not published); this example does not contain any H.264 code.

Status: **builds from a clean clone; host check of the payload passes.** This firmware (one `OVCHAIN` line per swap) **passed on silicon** on 2026-12-02 (run `b2-20261202-1345`, one board, one run). An earlier run used the previous firmware (one `OVCHAIN` line, swap 0 only, and the key `T_copy_cyc_per_byte_x100`).

**Silicon result:** the current firmware ran `RESULT linker_overlay_demo PASS` in run `b2-20261202-1345` (8 `OVCHAIN` lines with acc == want, both segment writes match, 33.78 cycles/byte); see `docs/results-e2-e3.md`. Before that, the previous firmware ran `RESULT linker_overlay_demo PASS` on LP-AM261, bench run `e34-20261202-1158` (one run, one board, image loaded over JTAG as `.release.out` with the two LOAD-only segments written and read back by the session; PSRAM divider 4 = 41.67 MHz). Details and every row: `docs/results-e3-e4.md`.
**Expected output:** `RESULT linker_overlay_demo PASS`, `poison_eq_after_copy=0`, `fail_why=none`, `n_funcs=190`, `swaps=8`, `OVCHAIN swap 0..7: acc=e806297e want=e806297e`, `T_stage_crc=0x10433f35`, `OVQ1 T ... copy_cycles` about 3.23 M and `OVQ1 I` about 0.27 M at divider 4 (33.77 cycles/byte, 14.8 MB/s).
**Limits:** one board only; one run; no repeat or variance; SBL / `.mcelf` boot path not verified; only divider 4 measured (`PSRAM_DIV=2` untested); the table copy (3.23 M cycles) is at 41.67 MHz and is not the 100 MHz reference (2.54 M).

## What it does (`main.c`)
1. `Board_driversOpen()` (PMIC watchdog off, SDK RAM driver brings the PSRAM up), PMU cycle counter.
2. **Stage check**: the LOAD image the loader wrote at `OV_STAGE` must not be all zero (`KV fail_why` says so if it is) and the table's CRC32 must equal the generator's CRC (`OV_TABLE_CRC32`).
3. The window is mapped Normal write-back cacheable, execute-never (`common/ex_mpu.h`); stage -> PSRAM image (CPU `memcpy`), written back, read back, CRC compared.
4. The staging area is **reused as scratch** after the boot copy (pattern fill + word check): that OCRAM is free once the PSRAM holds the image.
5. **Q1, `OV_SWAPS` times (default 8)**: for the table member and the code member, in turn: poison the shared run region with `0xA5` (written back), CRC it, `copy_in()` from the PSRAM image (the only timed part),
   CRC it again. The CRC must **differ before and equal the expected value after** (table: the generator's CRC; code: the CRC of the staged bytes). Code member: `ex_sync_code()` = D clean + `ICIALLU` + `BPIALL` + `dsb/isb`,
   then all 190 cold functions run in a chain and the result is compared bit-exact with the value the **generator** computed in Python. Table and code alternate in the same region, so every swap overwrites the other member.
6. **OCRAM freed**: `static_resident_bytes` (what a static link keeps resident: table + code) minus `shared_run_region_bytes` (the one region) = `ocram_freed_bytes`.
7. Copy cost: `{T,I}_copy_cycles_{min,mean,max}`, `_copy_cyc_per_byte` (cycles per byte, 2 decimals; before 2026-12-02 the key was named `_x100` but printed cycles/byte), `_copy_mbps` (500 MHz core clock).

Output: one `OVCHAIN swap N: acc=%08x want=%08x` line per swap (N = 0..`OV_SWAPS`-1, 8 by default; each must show acc == want), `KV key=value` lines, last line `RESULT linker_overlay_demo PASS|FAIL`. FAIL when any check failed (first reason in `KV fail_why`).

## Build
```
gmake all                       # MCU_PLUS_SDK_PATH / CGT_TI_ARM_CLANG_PATH / SYSCFG_PATH default to the paths in ../common/ex_rules.mak
gmake all OV_SWAPS=16 PSRAM_DIV=2 OV_NFUNCS=190
```
`gen_ov.py` runs when make parses the makefile and writes `generated/ov_gen.{c,h}` (removed by `gmake clean`). Outputs `linker_overlay_demo.release.out` (ELF) and `.mcelf`.
`example.syscfg` adds two OCRAM regions to the memory configurator (`OV_STAGE 0x700C0000/128 KB`, `OV_RUN 0x700E0000/128 KB`); `linker.cmd` (appended to `generated/linker.cmd`) holds the UNION.
Host check of the payload (no board): `python gen_ov.py generated 190`, then compile `host_check.c generated/ov_gen.c` with any C99 compiler (`-Igenerated`) and run it -> `HOST CHECK PASS`.

## Layout from the linker map (clean build, 190 functions)
| member | input section | LOAD (stage) | RUN | size |
|---|---|---|---|---|
| `.ov_T` table | `.ov_cold_const` | `0x700C0000` | `0x700E0000` | 95,680 B (`0x175C0`) |
| `.ov_I` cold code | `.ov_cold_text` | `0x700D75C0` | `0x700E0000` | 7,904 B (`0x1EE0`) |

Copy tables `ov_T_tab` / `ov_I_tab` are linker-generated (`rec_size 12, num_recs 1`).

## The loader caveat (earlier finding, still applies)
CCS `loadProgram` did **not** write the executable LOAD-only segment whose RUN address equals another union member's (the data member loaded, the code member's stage stayed zero or stale). `main.c` refuses
to run on an all-zero stage, so this fails loudly. Workaround of the bench session: `python tools/ovseg.py linker_overlay_demo.release.out <dir>` writes `seg_<paddr>.bin` for both stage segments with
their load addresses and CRC32 (the table's must print `0x10433f35`), and the session writes them at those addresses after `loadProgram`. Booting the `.mcelf` through the SBL has NOT been checked for this.

## MPU rules
`common/ex_mpu.h`: PSRAM window Normal write-back cacheable and **execute-never** (code is copied into OCRAM, never run from the window); code just written by the CPU is made fetchable with D clean + ICIALLU + BPIALL + dsb/isb.
The OCRAM run region is covered by SysConfig MPU region 3 (Normal, cacheable, executable).

## Acceptance table (reference = the earlier H.264 overlay prototype, arm `cold_ov`, OSPI no PHY, 100 MHz SCLK, 500 MHz core)
Reference numbers of the original harness, **not** reproduced by this example (the 2026-12-02 run measured 33.77 cyc/B at divider 4; see `docs/results-e3-e4.md`).

| quantity | reference | this example expects |
|---|---|---|
| table member size | 95,680 B | exactly 95,680 B (`KV T_bytes`) |
| code member size | 7,840 B (12 functions of the decoder) | 7,904 B (`KV I_bytes`, from the map; synthetic) |
| `copy_in()` table PSRAM -> OCRAM | 2,543,602 cycles = 26.58 cyc/B, 18.8 MB/s | same SCK only (`PSRAM_DIV=2`, see below): within 5 % of 26.58 cyc/B; at the default divider (4) expect more cycles, bound 26.6 .. 64 cyc/B (D: SCK ratio 100 / 41.67 = 2.4 as the upper bound) |
| `copy_in()` code | 208,354 cycles for 7,840 B = 26.58 cyc/B | same cyc/B as the table (same path); about 210,100 cycles at the reference SCK |
| CRC poisoned vs after copy | differ / equal | `KV poison_eq_after_copy=0` |
| OCRAM freed | 7,840 B (member I; the table is the larger member) | `static_resident - run_region` = 7,904 B |
| bit-exact | CRC ok / chain ok | `RESULT linker_overlay_demo PASS` |

SDK 11.00 clocks OSPI1 at 166.67 MHz; the SysConfig divider is 4 (41.67 MHz SCLK). The reference ran 100 MHz (earlier safe baseline). The PHY is not used here. `PSRAM_DIV=2` re-programs the divider
with `OSPI_configBaudrate` after the driver opened the part (83.33 MHz); the capture delay is NOT re-searched there (UNVERIFIED on silicon; E2's PHY-off d2 soak was clean with its own capture-delay search).

## Limits
No timing of code executed from the PSRAM window (the earlier prototype's arms `cold_psram` / `cold_code` did that; here code only runs from OCRAM); no EDMA copy path (CPU `copy_in()` only); the code member is synthetic, so the
decoder-specific numbers of the reference (cycles per frame, +0.03 %) are not reproduced; no SBL boot check; no stress of more than `OV_SWAPS` swaps.
