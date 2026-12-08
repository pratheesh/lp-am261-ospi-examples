# ospi_psram_bench (E2)

Standalone OSPI PSRAM benchmark for the **APS12808L** 16 MB octal DDR PSRAM of the **LP-AM261** (OSPI1, DAC window `0xA0000000`), SDK 11.00 + tiarmclang 5.1.1.
Synthetic workload only: a fixed pseudo-random pattern (seed `0x5EEDC0DE`, `ex_pat()` in `../common/ex_common.h`) is written once; every transfer is checked word by word and by CRC32 against the regenerated pattern.

## Status (read this first)

* **Correction (2026-12-08): the PHY-on results in this README were measured on SDK 11.00, which does not support PSRAM PHY tuning (MCU+ SDK known issue MCUSDK-14636).** They describe an unsupported configuration and say nothing about the AM261x PHY in general. MCU+ SDK 26.01 adds out-of-box PSRAM PHY tuning at 125 MHz (MCUSDK-15740), and its `ospi_psram_io` example enables the PHY on OSPI1. The 166 / 116 / 143 MB/s reference numbers below were measured with SDK 26.01's PHY tuning at 125 MHz. A port of this example to SDK 26.01 and a rerun with the PHY on are in progress; this README will be updated with that result.
* **Default configuration of this SDK 11.00 build: PHY off, OSPI divider 2 (83.33 MHz SCK), no pipeline.** With SDK 11.00, enabling the PHY returned wrong data on this board (see "PHY-on with SDK 11.00").
* **PHY off at divider 2 is the only configuration this SDK 11.00 build has validated on silicon.** Treat it as evidence-backed on one board.
* **This exact source (the cleaned-up default image) ran on silicon in run `b3-20261202-1436`** (PHY off, divider 2, 83.33 MHz): `RESULT ospi_psram_bench PASS`, 300 ClockP-s soak, 29329 iterations, 0 bad words, INDAC MB/s within 5 % of the numbers below; see `docs/results-e2-e3.md` in the repo root. The PHY-on leg was not exercised by this image; its defect evidence comes from the diagnostic image of bench1..10.
* Builds from a clean clone, 0 warnings (default, `PSRAM_SOAK_SECONDS=1 PSRAM_PHY_LEG=1`, and `PSRAM_DIAG=1`).

## What it does (default build, `shipped_flow()` in `main.c`)
1. `Board_driversOpen()`: **PMIC TPS65036xx open + `PMIC_configure` (watchdog disabled)**, then the SDK RAM driver brings the PSRAM up (8D-8D-8D, mode registers, capture-delay search). `KV pmic_open=1` and `KV board_open_status=0` must both be present.
2. Pattern fill through the DAC window with the PHY off at the SDK divider 4, CPU read-back check (`KV fill_bad_words=0`).
3. Configure **PHY off, divider 2** (MR0 `0x29`, read dummy cycles 9, read-capture delay searched on the 128 B attack vector; `KV psram_d2_cap_delay`, `psram_d2_av_words=32`, `psram_d2_sck_hz=83333333`).
4. Legs `psram_d2`, each at **1 KB and 64 KB**, mean of 7, every word and the CRC32 checked:
   * `indac_seq`: INDAC, 1 KB reads, EDMA drain, sequential;
   * `indac_q`: INDAC, 1 KB reads, queued;
   * `dac_chain`: DAC window read through EDMA. 1 KB = **one frame**; 64 KB = 1 KB frames (chained by ITCCHEN). **No pipeline** (PIPELINE_PHY is never enabled).
5. Write + readback of the 128 KB window with three patterns (incrementing bytes, `0x5555/0xAAAA`, seeded random), read back both by DAC and by INDAC (`KV psram_d2_wr_<pat>_*`).
6. **Optional soak**: `gmake all PSRAM_SOAK_SECONDS=300` writes and reads back the whole window for N seconds (rotating 4 patterns, DAC + INDAC readback), one `KV soak_it_N` line per 64 iterations and for every bad iteration, then `KV psram_d2_soak_*` totals. Default 0 = off.
7. **Optional PHY-on leg (unsupported on SDK 11.00)**: `gmake all PSRAM_PHY_LEG=1` adds, last, a PHY-on divider-2 1 KB INDAC leg (`KV phy_on_d2_*`, `phy_on_d2_known_broken=1`). It is expected to report bad words and **never changes RESULT**.
8. `RESULT ospi_psram_bench PASS|FAIL` last. FAIL if any word is wrong in the default legs / write-readback / soak, a transfer times out, the PMIC did not open, or the attack vector at divider 2 is not read.

`PSRAM_DIAG=1` builds the diagnostic legs instead (bench1..10: PHY tuning sweep, watermark and shmoo sweeps, per-divider legs, stall diagnostic, 300 s diagnostic soak). They are **not** part of the shipped example; they are kept so the evidence can be regenerated.

Output: `KV <cfg>_<path>_<bytes>_{mbps,cycles,us,bad_words,crc_ok}`; MB/s values are hundredths (`KV x_mbps=95.67`); PMU cycles at the 500 MHz core clock, interrupts masked.

## Build
```
gmake all                                   # shipped flow: PHY off, d2. MCU_PLUS_SDK_PATH / CGT_TI_ARM_CLANG_PATH / SYSCFG_PATH default to the paths in ../common/ex_rules.mak
gmake all PSRAM_SOAK_SECONDS=300            # + 300 s soak
gmake all PSRAM_PHY_LEG=1                   # + the known-broken PHY-on leg
gmake all PSRAM_DIAG=1                      # the diagnostic image instead
```
Outputs `ospi_psram_bench.release.out` and `.mcelf`. The TCA6408 expander (U42, `OSPI1_MUX_SEL` = P7) is **left as found**, like the SDK `ospi_psram_io` example; if the PSRAM does not answer on a board whose expander differs, check that first.
`example.syscfg` carries the memory layout.

## Expected output (default build; numbers from the diagnostic runs, reproduced by run `b3-20261202-1436`)
```
KV board_open_status=0        KV pmic_open=1          KV fill_bad_words=0
KV psram_d2_av_words=32       KV psram_d2_baud_div=2  KV psram_d2_sck_hz=83333333
KV psram_d2_indac_seq_1024_bad_words=0  ... crc_ok=1   (and indac_q, dac_chain, at 1024 and 65536)
KV psram_d2_wr_inc_dac_bad_words=0   KV psram_d2_wr_inc_indac_bad_words=0   (also 5555aaaa, rand)
RESULT ospi_psram_bench PASS
```
Every `*_bad_words` must be 0 and every `*_crc_ok` 1.

## Measured throughput at PHY off, 83.33 MHz (diagnostic runs 7 and 6, one board; 64 KB unless noted)
| path | MB/s | bad words |
|---|---|---|
| INDAC sequential, EDMA drain, 1 KB reads | 95.67 (bench7), 92.05 for a single 1 KB read (bench6) | 0 |
| INDAC queued | 124.72 | 0 |
| DAC window through EDMA, 1 KB frames | 19.81 | 0 |
| write of the 128 KB window (CPU stores) | 23.2 .. 27.8 | read back 0 bad (3 patterns, DAC and INDAC) |

Soak (bench10, diagnostic image): 300 PMU seconds, **15599 iterations, 0 bad words, 0 failed transfers**, one console banner (no reset). Earlier partial soaks (bench7/8): 4223 and 4186 iterations, 0 bad, before an unexplained console stall.

**Soak seconds are ClockP seconds.** `PSRAM_SOAK_SECONDS` ends the soak on `ClockP_getTimeUsec()`, and on this board ClockP advances at about 0.55 of PMU/real time. Evidence: bench10 timed its soak in PMU cycles, 300 PMU s = 15,599 iterations = about 165 ClockP s and about 336 s of host time (PMU/host about 0.89); the default image in run `b2-20261202-1345` printed `t_s:167` (ClockP s) at `soak_it_16384`, about 10,150 ClockP-us per iteration, and was still progressing when the 360 s session cap stopped it. So `PSRAM_SOAK_SECONDS=300` means about 29,550 iterations and about 640 s of real time, and its iteration count is not comparable to bench10's 15,599; allow at least 720 s of run time.

## PHY-on with SDK 11.00 (unsupported configuration, MCUSDK-14636)
SDK 11.00 does not tune the PSRAM PHY; these results come from enabling it on that SDK anyway. They are not a statement about SDK 26.01, whose PHY tuning at 125 MHz produced the reference numbers. With the AM261x OSPI PHY **enabled** on SDK 11.00, INDAC reads of this PSRAM return stale / duplicated data: each bad word equals the data **32 B (16 halfwords, 16 SCK clocks) earlier**; pipelined DAC frames after the first have a stale first 32 B. It occurs at 41.67 and at 83.33 MHz alike, and no tx / rx / rdDelay tuning, watermark or dummy-cycle setting removed it (shmoo, bench5/6/8).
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

## Not shown (UNKNOWN)
* Any other board, any temperature or voltage corner.
* The part's maximum SCK: only 83.33 MHz was tested with the PHY off.
* Divider 6 with the DAC chain: **bad** with the PHY off (63 words per repetition, frame head = previous frame's head), so do not use it. (Divider 2 does not show this.)
* The pipelined DAC chain with the PHY off at divider 2: **bad** (whole-frame lag). Not used here.
* PHY-on throughput of the reference (166 / 116 / 143 MB/s, measured with SDK 26.01 PHY tuning at 125 MHz) is not reproduced by this SDK 11.00 build, which cannot tune the PHY. A 26.01 rerun is pending.
* A PHY-off soak longer than 300 s; the PMIC watchdog beyond about 8.4 min of host time.
* Why the diagnostic image's no-OSPI control loop ran about 7x slower in host time than in PMU time, and the bench7/8/9 console stalls (bench9's stall did not reproduce in bench10, cause unknown).
* 125 MHz SCK: SDK 11.00 clocks OSPI1 at 166.67 MHz and this example does not change the clock tree.
* Anything beyond one run of this default image (one board, JTAG/RAM load; PHY-on, 100 MHz SCK and the E1-revision board not run).

## Acceptance table (reference = an earlier SDK 26.01 PSRAM harness, 64 KB, mean of 7, 500 MHz core, SDK 26.01)
The reference numbers are of the original harness, **not** reproduced by this example.

| path | cfg | reference MB/s (64 KB) | this example | comparison |
|---|---|---|---|---|
| INDAC queued (x4 under PHY) | PHY, 125 MHz | 166 | not tested: the reference used SDK 26.01 PHY tuning; this is an SDK 11.00 build | pending 26.01 rerun |
| INDAC sequential | PHY, 125 MHz | 116 | same | deviation, not a pass |
| chained DAC frames, PHY pipeline on | PHY + pipeline | 143 | same (pipelined frames are stale) | deviation, not a pass |
| INDAC queued | no PHY, **100 MHz** | 144 | 124.72 at **83.33 MHz** (PHY off) | **not comparable: SCK differs** |
| INDAC sequential | no PHY, 100 MHz | 108 | 95.67 at 83.33 MHz | not comparable: SCK differs |
| chained DAC frames | no PHY, 100 MHz | 24 | 19.81 at 83.33 MHz | not comparable: SCK differs |

No-PHY rows are only compared at **equal SCK**, and no run exists at 100 MHz on SDK 11.00, so there is **no** pass/fail comparison for them. (Linear SCK scaling, 83.33 / 100, would put the reference rows at about 120 / 90 / 20 MB/s; that is an estimate, not a measurement.)

## Limits
No pipelined DAC, no PHY-on reads in the default flow, no mode-register experiments beyond the fixed MR0 `0x29` / dummy 9 of kVar[1]; writes are CPU stores through the window (Device memory, as the SDK maps it); the PHY-on leg is a documented defect demonstration.
