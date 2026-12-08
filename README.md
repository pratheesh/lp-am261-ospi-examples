# lp-am261-ospi-examples

Standalone LP-AM261 (TI AM261x R5F) OSPI flash / PSRAM examples for MCU+ SDK 11.00 and tiarmclang 5.1.1: NOR and PSRAM throughput, a PSRAM-backed linker overlay and a position-independent DLL overlay loader.
**Correction (2026-12-08):** E2's PHY-on findings were measured on SDK 11.00, which does not support PSRAM PHY tuning (MCUSDK-14636). They are not a result for SDK 26.01, which tunes the PSRAM PHY at 125 MHz. A port to SDK 26.01 is in progress; see `ospi_psram_bench/README.md`.

Synthetic workloads only. Every example prints a fixed, parseable result block on the UART console:

```
RESULT <name> PASS|FAIL
KV key=value          (one line per number: MB/s as hundredths "166.00", cycles, us, counts)
```

| # | example | what | status |
|---|---|---|---|
| E1 | `ospi_flash_bench/` | the two on-board NOR flashes of the E1-revision LP-AM261: INDAC / DAC cached / DAC uncached / DMA at SCK 10.4 and 20.8 MHz, random-word latency, optional scratch erase/program + code XIP | not run on silicon (E1 needs the E1-revision LP-AM261 board, with its two on-board NOR flashes; nothing has been run) |
| E2 | `ospi_psram_bench/` | APS12808L PSRAM: PHY + PIPELINE_PHY, the INDAC queueing rules, INDAC / DAC / EDMA throughput, no-PHY comparison, soak; PMIC watchdog disabled | this image ran on silicon: run `b3-20261202-1436` (PHY off, divider 2, 300 s soak, 29,329 iterations, 0 bad words), see `docs/results-e2-e3.md`; the PHY-on defect evidence is from the diagnostic image (`PSRAM_DIAG=1`) |
| E3 | `linker_overlay_demo/` | LOAD/RUN overlay of cold code + a 95,680 B const table (PSRAM image -> shared OCRAM run region) with TI `table()` + `copy_in()`, CRC poisoned before / checked after the copy, OCRAM freed, copy cost | PASS on one LP-AM261 (run `e34-20261202-1158`, one run, JTAG load, divider 4) with the previous firmware; the current firmware (one `OVCHAIN` line per swap) PASS in run `b2-20261202-1345` (8 swaps acc == want, both segment writes match), see `docs/results-e2-e3.md` |
| E4 | `dll_overlay_demo/` | two PIC DLLs (`-fPIC --dynamic=lib`) loaded by `dload` (PT_LOAD copy, .bss, ABS32/REL32) into a two-slot manager (acquire / evict, ICIALLU on every swap), plus a red arm that skips ICIALLU and must fail | PASS on one LP-AM261 (run `e34-20261202-1158`, one run, JTAG load, divider 4); seven cost rows outside the old predicted ranges are reported as observed values, see the README |

## Build (all examples)
Needs GNU make 4.x and python 3 on PATH. Inputs (defaults in `common/ex_rules.mak`): `MCU_PLUS_SDK_PATH` (`C:/ti/mcu_plus_sdk_am261x_11_00_00_29`), `CGT_TI_ARM_CLANG_PATH`
(`C:/ti/ti-cgt-armllvm_5.1.1.LTS`), `SYSCFG_PATH` (`C:/ti/sysconfig_1.28.0`). Nothing else (no CCS path) is read.
```
cd ospi_flash_bench && gmake all MCU_PLUS_SDK_PATH=... CGT_TI_ARM_CLANG_PATH=...
```

## Layout
`common/` shared helpers (`ex_common.h`: PMU cycle counter, CRC32, fixed-seed pattern, `RESULT`/`KV` printing; `ex_mpu.h`: the OSPI MPU rules + the PSRAM window mapping and `ex_sync_code()` for E3/E4) and the shared makefile rules (`ex_rules.mak`).
Each example: `makefile`, `example.syscfg`, `main.c`, `README.md` (board, expected output, acceptance table, limits). The memory layout lives in `example.syscfg`
(SysConfig memory configurator, generated into `generated/linker.cmd`); a hand-written `linker.cmd` in an example directory is appended to the link when present. E3/E4 generate their synthetic payload / DLL images into `generated/` when make parses the makefile (python 3 only). `tools/ovseg.py` extracts the LOAD-only segments of an overlay ELF for a JTAG session (E3).

## Honesty rule
Reference numbers in the READMEs come from the earlier JTAG-mailbox / H.264-harness runs. Evidence levels (one board, JTAG/RAM load, one run each): E3 and E4 PASS (run `e34-20261202-1158`); E2 PASS (run `b3-20261202-1436`; E3 re-confirmed in `b2-20261202-1345`; PHY-on: diagnostic image only, `PSRAM_DIAG=1`); E1 never ran (needs the E1-revision LP-AM261 board, with its two on-board NOR flashes). The reference numbers have not been reproduced except where an example README states a measured value from these runs.

## Tools
`tools/ovseg.py` extracts LOAD-only segments of an overlay ELF; `tools/parse_console.py` turns a captured UART console log into a markdown results table. Measured results are in `docs/`.

## Licence
BSD-3-Clause (`LICENSE`) for the code in this repository. The examples build against TI's MCU+ SDK, SysConfig and compiler, which are not included and carry their own licences. Not affiliated with or endorsed by Texas Instruments.
