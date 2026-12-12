# ospi_flash_bench (E1)

Standalone OSPI NOR benchmark for the two octal NOR flashes of the E1-revision **LP-AM261**: ISSI IS25WX064 on OSPI0 = dev 0, Macronix MX25UW6445G on OSPI1 = dev 1 (expected JEDEC IDs: see `identify()` in `main.c`).
1S-1S-1S `0x03` reads, PHY off. SDK 11.00 + tiarmclang 5.1.1 + SysConfig 1.28.0, set in its `makefile` (not ported to SDK 26.01: `main.c` does not compile there). No libavc / H.264 code; synthetic checks only.

Status: **builds from a clean clone. It has never run on silicon.** It needs the E1-revision LP-AM261 board with its two on-board NOR flashes. Correction (2026-12-13): an earlier version of this README said the E2-revision board (the PSRAM board, used for the other examples) carries no NOR flash. It has one, on OSPI0 (JEDEC ID C2 81 37, Macronix), and a PSRAM on OSPI1. **Do not run this example on the E2-revision board:** it sends NOR commands to OSPI1, and by the board schematic its OSPI0 reset pin (GPIO66) is the PSRAM reset there (the flash reset is GPIO61). Expected output: the `RESULT`/`KV` block in "Expected output" below. Limits: no measured number exists; every reference value in the acceptance table is unreproduced, and the flash write/XIP leg is off by default.

## What it measures
| leg | what |
|---|---|
| id | flash reset, `0x9F` ID, SFDP signature `SFDP` (any failure = FAIL) |
| throughput | INDAC / DAC cached / DAC uncached / DMA (`OSPI_readDirect` over EDMA), 512 KiB window at flash offset 0 (DAC uncached: 128 KiB), 2 reps per cell, SCK 10.4 and 20.8 MHz (dev 0 divider 8 / 4, dev 1 divider 16 / 8 of the 83.3 / 166.7 MHz input clock) |
| latency | 2000 dependent random-word loads over 4 MiB at SCK 10.4 MHz: DAC cached, DAC uncached, INDAC 4 B |
| code XIP, scratch erase/program | **only with `gmake all E1_ENABLE_FLASH_WRITE=1`, default OFF** (below) |

## Self-check (bit exact)
The INDAC read of the window is the reference CRC32. DAC cached, DAC uncached (first 128 KiB), DMA, the second divider and the second rep must reproduce it; the latency
chain (final xorshift state and word sum) must be identical across the three paths. A blank flash (dev 1 is all `0xFF` in the reference runs) is a weak check:
`KV devN_divM_window_uniform=1` flags it. The buffer is pre-filled with `0x5A` before every read, so a read that does not happen cannot pass by accident.

## MPU rules
* The DAC window is **non-cacheable whenever an INDAC read runs** (the INDAC FIFO is popped through that window); `flash_read()` sets it for every INDAC read.
* The uncached **XIP** region is Normal non-cacheable (TEX 1, C 0, B 0), never Strongly-ordered; it is the only region with execute permission.
* The uncached *data* windows keep the reference configuration (TEX 0, C 0, B 0) so the uncached MB/s are comparable with the reference table. Whether Normal non-cacheable
  would change the uncached numbers is UNKNOWN (not measured).

## Flash write (OFF by default)
`E1_ENABLE_FLASH_WRITE=1` compiles one 4 KiB scratch sector erase + 256 B-page program of **dev 1, offset 0x7FF000** and the XIP leg (a 140-byte position-independent Thumb
kernel is programmed there, then called through the DAC window with the window cached and uncached; result checked against a C reference). Every erase/program passes
`e1_flash_write_ok(dev, off, len)`, which refuses anything outside that sector (and any other device). Without the flag no write command is compiled in.
The write leg has never run; it only compiles.

## Build
```
gmake all                       # MCU_PLUS_SDK_PATH / CGT_TI_ARM_CLANG_PATH / SYSCFG_PATH default to the paths in ../common/ex_rules.mak
gmake all MCU_PLUS_SDK_PATH=... CGT_TI_ARM_CLANG_PATH=...
```
Outputs `ospi_flash_bench.release.out` (ELF, JTAG load) and `ospi_flash_bench.release.mcelf` (SBL image). `example.syscfg` carries the memory layout (SysConfig memory
configurator -> `generated/linker.cmd`); a hand-written `linker.cmd` next to the makefile would be appended to the link automatically (none is needed here).
The expander (TCA6408 U42) and the OSPI mux are left as found; nothing here writes them.

## Expected output
```
ospi_flash_bench: LP-AM261, 2 x octal NOR, 1S 0x03 reads, flash write off
KV cpu_cycles_per_ms_probe=500000        (about)
KV dev0_id_manf=...   KV dev0_id_dev=...   KV dev0_input_clk_hz=83333333 ...
KV dev0_div8_sck_khz=10416
KV dev0_div8_indac_r0_mbps=1.30   KV dev0_div8_indac_r0_cycles=...   KV dev0_div8_indac_crc=0x...
...
KV dev1_div16_lat_dac_cached_ns=...
RESULT ospi_flash_bench PASS
```
`RESULT ospi_flash_bench FAIL` plus `CHECK FAIL devN: <what>` lines if any check failed.

## Acceptance table (reference = earlier E1 flash measurements, 1S read-only; within 5 % or explained)
These are the numbers of the original JTAG-mailbox firmware, **not** reproduced by this example (this example has never run on silicon).

| dev | div | SCK MHz | INDAC MB/s | DAC cached | DMA | DAC uncached |
|---|---|---|---|---|---|---|
| 1 | 16 | 10.417 | 1.302 | 1.302 | 1.296 | 0.127 |
| 1 | 8 | 20.833 | 2.604 | 2.604 | 2.582 | 0.249 |
| 0 | 8 | 10.417 | 1.302 | 1.3025 | 1.296 | 0.125 |
| 0 | 4 | 20.833 | 2.604 | 2.604 | 2.582 | 0.241 |

Latency at 10.417 MHz (reference: median minus empty loop, ns): dev 1 div 16: cached DAC 55438, uncached DAC 9358, INDAC 7556; dev 0 div 8: 55618 / 9538 / 7772.
This example reports the **mean** per dependent load with the loop overhead included (about 76 ns empty loop in the reference) and N is 2000 instead of 10000, so expect INDAC and
uncached values slightly above the reference; the cached value may also depend on the hit rate (untested), so a difference beyond 5 % there is unexplained until a run shows the cause.
To compare with the reference, use `lat_*_ns - 2 * lat_empty_loop_cycles_per_load` (2 ns per cycle) and shows the printed value next to it.
Every rep of a cached DAC cell is cold, not only the first (`flash_read()` invalidates the range before each read); the reference excluded warm reps.

Differences to the reference firmware that can move a number (all UNKNOWN until a run): data window at offset 0 instead of the reference's "most non-uniform 512 KiB";
buffer and code cached in OCRAM instead of the reference's non-cacheable mailbox/buffer regions; no JTAG host traffic during the cells.

## Limits
1S only (no 8D, no PHY, no DQS tuning); no both-flashes-at-once cell; no kernel/CoreMark XIP numbers (only the synthetic kernel, only with the write flag); the INDAC and DMA
paths are the SDK driver's blocking calls.
