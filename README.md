# lp-am261-ospi-examples

Standalone LP-AM261 (TI AM261x R5F) OSPI flash / PSRAM examples for MCU+ SDK 26.01.00.08 and tiarmclang 4.0.4 (the E4 PIC DLLs are built with tiarmclang 5.1.1; E1 is still an SDK 11.00 build): NOR and PSRAM throughput, a PSRAM-backed linker overlay and a position-independent DLL overlay loader.
**2026-12-08:** E2, E3 and E4 are now SDK 26.01 builds and each has passed on one LP-AM261, see "Results on SDK 26.01" below. The earlier E2 PHY-on findings were measured on SDK 11.00, which does not support PSRAM PHY tuning (MCUSDK-14636); they are not a result for SDK 26.01. The cleaned-up SDK 11.00 source is at commit `1d0dab9`.

Synthetic workloads only. Every example prints a fixed, parseable result block on the UART console:

```
RESULT <name> PASS|FAIL
KV key=value          (one line per number: MB/s as hundredths "166.00", cycles, us, counts)
```

| # | example | what | status |
|---|---|---|---|
| E1 | `ospi_flash_bench/` | the two on-board NOR flashes of the E1-revision LP-AM261: INDAC / DAC cached / DAC uncached / DMA at SCK 10.4 and 20.8 MHz, random-word latency, optional scratch erase/program + code XIP | not run on silicon as published (it needs the E1-revision LP-AM261 board, with its two on-board NOR flashes). **Do not run it on the E2-revision board**, which has one NOR flash on OSPI0 and a PSRAM on OSPI1, see its README. Not ported to SDK 26.01; builds with SDK 11.00 |
| E2 | `ospi_psram_bench/` | APS12808L PSRAM: PHY reads at the 125 MHz OSPI input clock (writes with the PHY off), INDAC / EDMA DAC throughput, INDAC-queued soak; PMIC watchdog disabled | SDK 26.01: PASS, one run (2026-12-08). Earlier SDK 11.00 build (PHY off, divider 2): PASS, run `b3-20261202-1436`, see `docs/results-e2-e3.md` |
| E3 | `linker_overlay_demo/` | LOAD/RUN overlay of cold code + a 95,680 B const table (PSRAM image -> shared OCRAM run region) with TI `table()` + `copy_in()`, CRC poisoned before / checked after the copy, OCRAM freed, copy cost | SDK 26.01 with E2's PSRAM settings: PASS, one run (2026-12-08). Earlier SDK 11.00 build (divider 4): PASS, runs `e34-20261202-1158` and `b2-20261202-1345` |
| E4 | `dll_overlay_demo/` | two PIC DLLs (`-fPIC --dynamic=lib`) loaded by `dload` (PT_LOAD copy, .bss, ABS32/REL32) into a two-slot manager (acquire / evict, ICIALLU on every swap), plus a red arm that skips ICIALLU and must fail | SDK 26.01 with E2's PSRAM settings: PASS, one run (2026-12-08). Earlier SDK 11.00 build (divider 4): PASS, run `e34-20261202-1158` |

## Results on SDK 26.01.00.08 (2026-12-08)

One LP-AM261, images loaded to RAM over JTAG, **one run of each**. APS12808L PSRAM, 8D-8D-8D, OSPI1 input clock 125 MHz, PHY tuned by `Ram_open()`. E2, E3 and E4 images rebuilt from the sources of this commit load the same bytes as the images that passed (the sources differ from those only in comments).

**E2 read throughput** (PHY on, 64 KB, mean of 7; MB = 10^6 bytes, cycles converted at a 500 MHz core clock):

| read path | MB/s | earlier SDK 26.01 harness (other code) |
|---|---|---|
| INDAC queued, 1 KB chunks, PHY pipeline off | 165.7 | 166 |
| INDAC sequential, 1 KB chunks, PHY pipeline off | 112.1 | 116 |
| PHY pipeline on, chained DAC frames through EDMA | 143.2 | 143 |

Every word and the CRC32 matched in these legs.

* **The PHY covers reads only.** Writes ran with the PHY off at 15.625 MHz SCK and reached 24 to 29 MB/s.
* **Soak:** 37,476 iterations of a 128 KiB write and read-back, 0 bad words. This is 300 s of CPU cycle time (about 380 s elapsed with debugger console output). It covers INDAC queued reads only.

**E3 and E4 passed with E2's PSRAM settings** (read / write / command dummy cycles 9 / 4 / 9, the 125 MHz OSPI1 clock, PHY tuning at open, divider 8), which their `example.syscfg` now carries. Their own PSRAM accesses run with the PHY off (15.625 MHz SCK).

| run | image | result |
|---|---|---|
| first run, after E2 without a power cycle | E3 and E4 with the settings carried over from the SDK 11.00 build | both stopped at PSRAM open (`RAM open failed`) |
| retest, power cycle before each image | E3 with those same settings (the same binary) | stopped at PSRAM open again |
| retest, power cycle before each image | E3 with E2's PSRAM settings | PASS |
| retest, power cycle before each image | E4 with E2's PSRAM settings | PASS |

The reading is that the PSRAM settings caused the failed open. It rests on few runs (the old-settings E3 image failed twice, the old-settings E4 image once, each new image passed once): an intermittent open is not excluded. The settings were changed as a set, so which of them matters is not known.

After each power cycle in these runs, and before the test image, a lab helper that is not part of this repository set the board's TCA6408 IO expander to a state recorded earlier for that board. Whether the examples need this was not established.

**Not shown:** other boards, temperature or voltage corners, boot from flash, PHY writes, longer soaks, repeat runs, E1.

## Build (all examples)
Needs GNU make 4.x and python 3 on PATH. Inputs (defaults in `common/ex_rules.mak`): `MCU_PLUS_SDK_PATH` (`C:/ti/mcu_plus_sdk_am261x_26_01_00_08`), `CGT_TI_ARM_CLANG_PATH`
(`C:/ti/ti-cgt-armllvm_4.0.4.LTS`), `SYSCFG_PATH` (`C:/ti/sysconfig_1.27.0`). Nothing else (no CCS path) is read. E4 also needs tiarmclang 5.1.1 for its two PIC DLLs (`EX_DLL_CGT`, default `C:/ti/ti-cgt-armllvm_5.1.1.LTS`, set it on the `gmake` command line). E1 is not ported and its makefile defaults to SDK 11.00 (`C:/ti/mcu_plus_sdk_am261x_11_00_00_29`), tiarmclang 5.1.1 and SysConfig 1.28.0.
```
cd ospi_psram_bench && gmake all MCU_PLUS_SDK_PATH=... CGT_TI_ARM_CLANG_PATH=...
```

## Layout
`common/` shared helpers (`ex_common.h`: PMU cycle counter, CRC32, fixed-seed pattern, `RESULT`/`KV` printing; `ex_mpu.h`: the OSPI MPU rules + the PSRAM window mapping and `ex_sync_code()` for E3/E4) and the shared makefile rules (`ex_rules.mak`).
Each example: `makefile`, `example.syscfg`, `main.c`, `README.md` (board, expected output, acceptance table, limits). The memory layout lives in `example.syscfg`
(SysConfig memory configurator, generated into `generated/linker.cmd`); a hand-written `linker.cmd` in an example directory is appended to the link when present. E3/E4 generate their synthetic payload / DLL images into `generated/` when make parses the makefile (python 3 only). `tools/ovseg.py` extracts the LOAD-only segments of an overlay ELF for a JTAG session (E3).

## Honesty rule
Reference numbers in the READMEs come from the earlier JTAG-mailbox / H.264-harness runs. Evidence levels (one board, JTAG/RAM load, one run each): SDK 26.01: E2, E3 and E4 PASS (2026-12-08; E3 and E4 with E2's PSRAM settings). SDK 11.00 (earlier source): E3 and E4 PASS (run `e34-20261202-1158`), E2 PASS with the PHY off (run `b3-20261202-1436`), E3 re-confirmed in `b2-20261202-1345`. E1 as published never ran (it needs the E1-revision LP-AM261 board, with its two on-board NOR flashes; the E2-revision board has one NOR flash, on OSPI0). Reference numbers count as reproduced only where a README states a measured value from these runs.

## Tools
`tools/ovseg.py` extracts LOAD-only segments of an overlay ELF; `tools/parse_console.py` turns a captured UART console log into a markdown results table. Detailed result tables of the SDK 11.00 runs are in `docs/`.

## Licence
BSD-3-Clause (`LICENSE`) for the code in this repository. The examples build against TI's MCU+ SDK, SysConfig and compiler, which are not included and carry their own licences. Not affiliated with or endorsed by Texas Instruments.
