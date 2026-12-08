# linker_overlay_demo (E3)

TI linker **LOAD/RUN overlay** on the LP-AM261 R5F, SDK 26.01.00.08 + tiarmclang 4.0.4. A 95,680 B const table and 8,032 B of cold code are LOADed in the PSRAM image and RUN in **one shared OCRAM region**
(linker `UNION`), brought in with the linker-generated copy tables (`table()` operator) and TI `copy_in()` (`<cpy_tbl.h>`). **Synthetic payload only** (`gen_ov.py`: fixed-seed table, 190 integer-hash functions).
The design and every reference number come from an earlier H.264 overlay prototype harness (arm `cold_ov`, results not published); this example does not contain any H.264 code.

Status: **builds from a clean clone; host check of the payload passes.** This source **passed on silicon on SDK 26.01** once (2026-12-08, one LP-AM261, image loaded over JTAG, the two LOAD-only segments written and read back by the session, power cycle and TCA6408 IO expander restore first).

**It passed with E2's PSRAM settings** (dummy cycles 9 / 4 / 9, 125 MHz OSPI1 clock, PHY tuning at open, divider 8), now in `example.syscfg`. With the settings carried over from the SDK 11.00 build it stopped at PSRAM open twice, in a first run (after E2, no power cycle) and again after a power cycle. The same retest session passed with E2's settings. That points to the settings, from **very few runs**: an intermittent open is not excluded, and which setting matters is not known.
**Observed (SDK 26.01, one run):** `RESULT linker_overlay_demo PASS`, `psram_baud_div=8`, `poison_eq_after_copy=0`, `fail_why=none`, `n_funcs=190`, `swaps=8`, `OVCHAIN swap 0..7: acc=e806297e want=e806297e`, `T_stage_crc=0x10433f35`, table copy 3,652,333 cycles (mean of 8) and code copy 306,639 cycles: 38.17 cycles/byte, 13.09 MB/s, PHY off at 15.625 MHz SCK.
**Earlier SDK 11.00 build (divider 4, 41.67 MHz):** PASS in runs `e34-20261202-1158` (previous firmware) and `b2-20261202-1345` (33.78 cycles/byte); see `docs/results-e3-e4.md` and `docs/results-e2-e3.md`. Those cycle counts are not the expectation for the current settings.
**Limits:** one board only; one run on SDK 26.01; no variance; SBL / `.mcelf` boot path not verified; `PSRAM_DIV` other than the default not run.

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
| `.ov_I` cold code | `.ov_cold_text` | `0x700D75C0` | `0x700E0000` | 8,032 B (`0x1F60`) |

Copy tables `ov_T_tab` / `ov_I_tab` are linker-generated (`num_recs 1`).

## The loader caveat (earlier finding, still applies)
CCS `loadProgram` did **not** write the executable LOAD-only segment whose RUN address equals another union member's (the data member loaded, the code member's stage stayed zero or stale). `main.c` refuses
to run on an all-zero stage, so this fails loudly. Workaround of the bench session: `python tools/ovseg.py linker_overlay_demo.release.out <dir>` writes `seg_<paddr>.bin` for both stage segments with
their load addresses and CRC32 (the table's must print `0x10433f35`), and the session writes them at those addresses after `loadProgram`. Booting the `.mcelf` through the SBL has NOT been checked for this.

## MPU rules
`common/ex_mpu.h`: PSRAM window Normal write-back cacheable and **execute-never** (code is copied into OCRAM, never run from the window); code just written by the CPU is made fetchable with D clean + ICIALLU + BPIALL + dsb/isb.
The OCRAM run region is covered by SysConfig MPU region 3 (Normal, cacheable, executable).

## Acceptance table (reference = the earlier H.264 overlay prototype, arm `cold_ov`, OSPI no PHY, 100 MHz SCLK, 500 MHz core)
Reference numbers of the original harness, **not** reproduced by this example (SDK 26.01 at 15.625 MHz: 38.17 cyc/B; SDK 11.00 at 41.67 MHz: 33.77 cyc/B).

| quantity | reference | this example expects |
|---|---|---|
| table member size | 95,680 B | exactly 95,680 B (`KV T_bytes`) |
| code member size | 7,840 B (12 functions of the decoder) | 8,032 B on SDK 26.01 (`KV I_bytes`; synthetic) |
| `copy_in()` table PSRAM -> OCRAM | 2,543,602 cycles = 26.58 cyc/B, 18.8 MB/s | no pass criterion: no divider of the 125 MHz clock gives the reference's 100 MHz. Observed at the default divider (8): 38.17 cyc/B |
| `copy_in()` code | 208,354 cycles for 7,840 B = 26.58 cyc/B | same cyc/B as the table (same path): observed 38.17 |
| CRC poisoned vs after copy | differ / equal | `KV poison_eq_after_copy=0` |
| OCRAM freed | 7,840 B (member I; the table is the larger member) | `static_resident - run_region` = 8,032 B |
| bit-exact | CRC ok / chain ok | `RESULT linker_overlay_demo PASS` |

The current `example.syscfg` clocks OSPI1 at 125 MHz with SysConfig divider 8 (15.625 MHz SCLK). `Ram_open()` tunes the PHY, and this example's own window accesses stay PHY off. The reference ran 100 MHz (earlier safe baseline). `PSRAM_DIV=N` re-programs the divider with `OSPI_configBaudrate` after the driver opened the part (`PSRAM_DIV=2` = 62.5 MHz); the capture delay is NOT re-searched there (not run on silicon).

## Limits
No timing of code executed from the PSRAM window (the earlier prototype's arms `cold_psram` / `cold_code` did that; here code only runs from OCRAM); no EDMA copy path (CPU `copy_in()` only); the code member is synthetic, so the
decoder-specific numbers of the reference (cycles per frame, +0.03 %) are not reproduced; no SBL boot check; no stress of more than `OV_SWAPS` swaps.
