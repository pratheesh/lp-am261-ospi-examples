# ospi_psram_bench (E2)

Standalone OSPI PSRAM benchmark for the **APS12808L** 16 MB octal DDR PSRAM of the **LP-AM261** (OSPI1, DAC window `0xA0000000`), MCU+ SDK 26.01.00.08 LTS + tiarmclang 4.0.4 + SysConfig 1.27.0.
Synthetic workload only: a fixed pseudo-random pattern (seed `0x5EEDC0DE`, `ex_pat()` in `../common/ex_common.h`) is written once; every transfer is checked word by word and by CRC32 against the regenerated pattern.

## Status (read this first)

* **`Ram_open()` of SDK 26.01 tunes the OSPI1 PHY at the 125 MHz input clock**; reads use the PHY with four INDAC read rules ("option (e)": +4 B INDAC over-read, 32 B-aligned PSRAM start, 1 KB chunks, no write under PIPELINE_PHY). A tuning failure or a fallback to non-PHY ends in `RESULT ospi_psram_bench FAIL`.
* **Passed on silicon once** (2026-12-08, one LP-AM261, RAM-loaded over JTAG, built with `PSRAM_SOAK_SECONDS=300`; an image rebuilt from this source loads the same bytes).
* **The PHY covers reads only.** Writes run with the PHY off at the SysConfig divider (`KV write_phy=0`, `write_sck_hz=15625000`). `ospi1_sck_hz` is that divided clock, not the 125 MHz of the PHY reads. Clock values come from the firmware's clock settings and divider registers; SCK was not probed.
* The earlier SDK 11.00 results are under "History" at the end. SDK 11.00 does not support PSRAM PHY tuning (known issue MCUSDK-14636), so its PHY-on failures say nothing about 26.01.

## What it does (default build, `shipped_flow()` in `main.c`)
1. `Board_driversOpen()`: PMIC TPS65036xx open + `PMIC_configure` (watchdog disabled), then `Ram_open()` (8D-8D-8D, mode registers, PHY tuning). `KV phy_enable_success=1` is required.
2. Pattern fill through the DAC window with the PHY off, CPU read-back check.
3. PHY on, PIPELINE_PHY off: 128 B attack-vector check (a short count is a FAIL, the INDAC legs still run), then `indac_q` and `indac_seq` at 1 KB and 64 KB, mean of 7, every word and the CRC32 checked.
4. Write (PHY off) + read-back (PHY, INDAC queued and sequential) of the 128 KB window with three patterns.
5. Optional soak (`PSRAM_SOAK_SECONDS=N`, N seconds of CPU cycle-counter time): rotating 4 patterns, written with the PHY off, read back by **INDAC queued only** (not INDAC sequential, not EDMA DAC).
6. Last: PHY + PIPELINE_PHY chained DAC frames through EDMA at 1 KB and 64 KB (skipped if the attack vector was short). No INDAC access follows: an earlier harness saw an INDAC read after a pipelined DAC read never deliver data.
7. `RESULT ospi_psram_bench PASS|FAIL` last.

Before every switch to PHY-on the last written word is read back and the controller's IDLE bit is polled with a bounded timeout (`KV ospi_idle_*`; a timeout prints a `CHECK FAIL:` line and stops the legs).

Output: `KV <cfg>_<path>_<bytes>_{mbps,cycles,us,bad_words,crc_ok}`; MB/s values are hundredths; PMU cycles, converted at a 500 MHz core clock, interrupts masked during the timed transfers.

## Build
```
gmake all                                   # shipped flow. SDK / compiler / SysConfig paths default to ../common/ex_rules.mak
gmake all PSRAM_SOAK_SECONDS=300            # + 300 s soak (the image that ran)
```
Outputs `ospi_psram_bench.release.out` and `.mcelf`. The default, `PSRAM_SOAK_SECONDS=300` and `PSRAM_DIAG=1` builds compile with 0 warnings. The `PSRAM_DIAG=1` diagnostic legs have not been run on SDK 26.01, and `PSRAM_PHY_LEG` has no effect on the shipped flow.
This application does not access the TCA6408 expander (U42, `OSPI1_MUX_SEL` = P7). In the 2026-12-08 run the board was power cycled and a lab helper (not in this repository) restored the expander first; whether that is needed was not established.
`example.syscfg` carries the memory layout.

## Results on SDK 26.01.00.08 (one board, one run, 2026-12-08)

`RESULT ospi_psram_bench PASS`, `phy_enable_success=1`, attack vector 32/32 words.

| path (PHY, 125 MHz) | 64 KB MB/s | 1 KB MB/s | bad words | earlier SDK 26.01 harness, 64 KB (other code) |
|---|---|---|---|---|
| INDAC queued, +4 B over-read, PIPELINE_PHY off | 165.71 | 108.79 | 0 | 166 |
| INDAC sequential, +4 B over-read, PIPELINE_PHY off | 112.13 | 106.62 | 0 | 116 |
| chained DAC frames through EDMA, PIPELINE_PHY on | 143.24 | 112.13 | 0 | 143 |

* 128 KiB write + read-back, 3 patterns: 0 bad words; read-back 165.6 to 165.7 MB/s (INDAC queued) and 112.1 MB/s (INDAC sequential); **write 24.29 to 28.93 MB/s with the PHY off** at 15.625 MHz.
* Soak: 37,476 iterations, 0 bad words, 0 failed transfers, INDAC queued reads only. `phy125_soak_seconds=300` is CPU cycle-counter time; about 380 s elapsed with debugger console output. `ClockP` counted 160 s over the same soak, so do not use it for timing here.
* Not shown: other boards, temperature or voltage corners, boot from flash, PHY writes, longer soaks, a repeat run. The core clock and SCK were not measured directly.

# History: SDK 11.00 build, PHY off, divider 2 (not the current source)

The cleaned-up source of that build is at commit `1d0dab9` of this repository. Its default image passed in run `b3-20261202-1436` (PHY off, divider 2, 83.33 MHz): 300 ClockP-s soak, 29329 iterations, 0 bad words, INDAC MB/s within 5 % of the numbers below; see `docs/results-e2-e3.md`. The PHY-on leg was not exercised by that image; the PHY-on evidence comes from the diagnostic image of bench1..10.

## Measured throughput at PHY off, 83.33 MHz (diagnostic runs 7 and 6, one board; 64 KB unless noted)
| path | MB/s | bad words |
|---|---|---|
| INDAC sequential, EDMA drain, 1 KB reads | 95.67 (bench7), 92.05 for a single 1 KB read (bench6) | 0 |
| INDAC queued | 124.72 | 0 |
| DAC window through EDMA, 1 KB frames | 19.81 | 0 |
| write of the 128 KB window (CPU stores) | 23.2 .. 27.8 | read back 0 bad (3 patterns, DAC and INDAC) |

Soak (bench10, diagnostic image): 300 PMU seconds, **15599 iterations, 0 bad words, 0 failed transfers**, one console banner (no reset). Earlier partial soaks (bench7/8): 4223 and 4186 iterations, 0 bad, before an unexplained console stall.

**In the SDK 11.00 build, soak seconds were ClockP seconds** (the current source uses the CPU cycle counter). `PSRAM_SOAK_SECONDS` ended the soak on `ClockP_getTimeUsec()`, and on this board ClockP advanced at about 0.55 of PMU/real time. Evidence: bench10 timed its soak in PMU cycles, 300 PMU s = 15,599 iterations = about 165 ClockP s and about 336 s of host time (PMU/host about 0.89); the default image in run `b2-20261202-1345` printed `t_s:167` (ClockP s) at `soak_it_16384`, about 10,150 ClockP-us per iteration, and was still progressing when the 360 s session cap stopped it. So in that build `PSRAM_SOAK_SECONDS=300` meant about 29,550 iterations and about 640 s of real time, and its iteration count is not comparable to bench10's 15,599.

## PHY-on with SDK 11.00 (unsupported configuration, MCUSDK-14636)
SDK 11.00 does not tune the PSRAM PHY; these results come from enabling it on that SDK anyway. They are not a statement about SDK 26.01. With the AM261x OSPI PHY **enabled** on SDK 11.00, INDAC reads of this PSRAM return stale / duplicated data: each bad word equals the data **32 B (16 halfwords, 16 SCK clocks) earlier**; pipelined DAC frames after the first have a stale first 32 B. It occurs at 41.67 and at 83.33 MHz alike, and no tx / rx / rdDelay tuning, watermark or dummy-cycle setting removed it (shmoo, bench5/6/8).
Evidence (diagnostic runs 6 and 10):

| config | leg | bad words | crc_ok |
|---|---|---|---|
| PHY off d4 (41.67 MHz) | 1 KB INDAC EDMA drain / CPU drain / 64 KB DAC chain | 0 / 0 / 0 | 1 |
| PHY off d2 (83.33 MHz) | same | 0 / 0 / 0 | 1 |
| **PHY on d4** | 1 KB INDAC EDMA drain / CPU drain / 64 KB DAC chain | **14 / 986 / 57344** | 0 |
| **PHY on d2** | same | **14 / 985 / 57344** | 0 |
| PHY on d4, pipelined DAC chain | 64 KB | 3528 (63 bad frames) | 0 |
| PHY on d2 control (bench8) | 1 KB INDAC | 16 | 0 |

(Per 1 KB read: about 2 bad words with the EDMA drain, about 131 with the CPU drain.) PHY-off, divider 2 was clean in all legs above, in the 3-pattern 128 KB write+readback and in the 300 s soak. The cause inside the controller/PHY is **not** established; an upstream question is drafted, not posted.

## Not shown by the SDK 11.00 runs
* Any other board, any temperature or voltage corner.
* The part's maximum SCK: only 83.33 MHz was tested with the PHY off.
* Divider 6 with the DAC chain: **bad** with the PHY off (63 words per repetition, frame head = previous frame's head), so do not use it. (Divider 2 does not show this.)
* The pipelined DAC chain with the PHY off at divider 2: **bad** (whole-frame lag). Not used here.
* PHY-on throughput: this SDK 11.00 build cannot tune the PHY (see the SDK 26.01 results above).
* A PHY-off soak longer than 300 s; the PMIC watchdog beyond about 8.4 min of host time.
* Why the diagnostic image's no-OSPI control loop ran about 7x slower in host time than in PMU time, and the bench7/8/9 console stalls (bench9's stall did not reproduce in bench10, cause unknown).
* 125 MHz SCK: SDK 11.00 clocks OSPI1 at 166.67 MHz and this example does not change the clock tree.
* Anything beyond one run of that default image (one board, JTAG/RAM load; PHY-on, 100 MHz SCK and the E1-revision board not run).

## No-PHY comparison, SDK 11.00 build against the earlier harness
| path | cfg | reference MB/s (64 KB) | SDK 11.00 build | comparison |
|---|---|---|---|---|
| INDAC queued | no PHY, **100 MHz** | 144 | 124.72 at **83.33 MHz** (PHY off) | **not comparable: SCK differs** |
| INDAC sequential | no PHY, 100 MHz | 108 | 95.67 at 83.33 MHz | not comparable: SCK differs |
| chained DAC frames | no PHY, 100 MHz | 24 | 19.81 at 83.33 MHz | not comparable: SCK differs |

No-PHY rows are only compared at **equal SCK**, and no run exists at 100 MHz on SDK 11.00, so there is **no** pass/fail comparison for them. (Linear SCK scaling, 83.33 / 100, would put the reference rows at about 120 / 90 / 20 MB/s; that is an estimate, not a measurement.)

## Limits of the SDK 11.00 build
No pipelined DAC, no PHY-on reads in the default flow, no mode-register experiments beyond the fixed MR0 `0x29` / dummy 9 of kVar[1]; writes are CPU stores through the window (Device memory, as the SDK maps it); the PHY-on leg is a demonstration of the failure in that unsupported configuration.
