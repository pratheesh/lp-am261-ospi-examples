# Bench results: E2 `ospi_psram_bench` default image (run `b3-20261202-1436`) and E3 (run `b2-20261202-1345`)

**These are runs of the earlier SDK 11.00 build (cleaned-up source at commit `1d0dab9`), not of the current SDK 26.01 source.**

Generated from the run logs. E2 from run `b3-20261202-1436` (board am261 image md5 02103a1b897ad3cefeb520ff29703159, pin bc99944, started 2026-12-02T09:06:40.340Z, finished 2026-12-02T09:17:21.711Z). E3 `linker_overlay_demo` from run `b2-20261202-1345` (not rerun in b3). One board, one run each, JTAG/RAM load.

**Verdict: PASS** (all E2 and E3 acceptance criteria below).

## E2 step 0 and criteria

| criterion | expected | found | verdict |
|---|---|---|---|
| done.json rc | 0 | 0 | MET |
| E2 status | result-line-found | result-line-found | MET |
| image md5 | 02103a1b897ad3cefeb520ff29703159 | 02103a1b897ad3cefeb520ff29703159 | MET |
| power_events | [] | [] | MET |
| tca6408 touched | False | False | MET |
| board_open_status=0 banners | 1 | 1 | MET |
| pmic_open=1 banners | 1 | 1 | MET |
| RESULT is last console line | RESULT ospi_psram_bench PASS | RESULT ospi_psram_bench PASS | MET |
| edma_abort | 0 | 0 | MET |
| abort_why | none | none | MET |
| fill_bad_words | 0 | 0 | MET |
| shipped_phy | 0 | 0 | MET |
| shipped_div | 2 | 2 | MET |
| psram_d2_baud_div | 2 | 2 | MET |
| psram_d2_sck_hz | 83333333 | 83333333 | MET |
| psram_d2_av_words | 32 | 32 | MET |
| psram_d2_soak_bad_words | 0 | 0 | MET |
| psram_d2_soak_bad_words_dac | 0 | 0 | MET |
| psram_d2_soak_bad_words_indac | 0 | 0 | MET |
| psram_d2_soak_bad_iterations | 0 | 0 | MET |
| psram_d2_soak_failed_transfers | 0 | 0 | MET |
| psram_d2_soak_seconds | 300 | 300 | MET |
| leg/soak *_bad_words nonzero (count) | 0 | 0 | MET |
| *_crc_ok not 1 (count) | 0 | 0 | MET |
| soak iterations in 28000..31000 (about 29.5k expected) | in range | 29329 | MET |
| phy_on_d2_ lines | 0 | 0 | MET |
| xfer_failed / CHECK FAILED / FAIL / soak badpos lines | 0 | 0 | MET |
| psram_d2_indac_seq_65536_mbps within 5% of README 95.67 | within 5% | 96.21 | MET |
| psram_d2_indac_q_65536_mbps within 5% of README 124.72 | within 5% | 124.69 | MET |
| psram_d2_dac_chain_65536_mbps within 5% of README 19.81 | within 5% | 19.81 | MET |
| psram_d2_indac_seq_1024_mbps within 5% of README 92.05 | within 5% | 91.78 | MET |
| psram_d2_wr_inc_write_mbps in 23.2..27.8 | in range | 26.30 | MET |
| psram_d2_wr_5555aaaa_write_mbps in 23.2..27.8 | in range | 27.76 | MET |
| psram_d2_wr_rand_write_mbps in 23.2..27.8 | in range | 23.24 | MET |

`ARM_DONE why=stop-file ran_ms=633752 PC=0x7005ffb8`; board `seconds` 641 s (about 10.7 min), inside the 15 min bound.

## Running vs hung (console.growth.log)

615 growth samples over 638 s; largest gaps between growths: 5.1 s after t+2s, 1.7 s after t+152s, 1.7 s after t+497s. Last growth at t+641s against ran_ms 633752: the console was still growing at the end, no stall; the soak ended itself and RESULT printed before the stop file ended the arm.

## Soak

- Soak seconds 300 (ClockP s, target 300); iterations **29329** (expected about 29,550); 0 bad words (dac 0, indac 0), 0 bad iterations, 0 failed transfers.
- Printed iteration lines (every 64th): 459, mean `us` 10184 (min 8778, max 10783); 300 s / that mean = 29459 iterations. Not comparable to bench10 (15,599 iterations, soak timed in PMU s).

## INDAC MB/s vs README (PHY off, 83.33 MHz)

| key | b3 | README | delta | within 5 % |
|---|---|---|---|---|
| psram_d2_indac_seq_65536_mbps | 96.21 | 95.67 | +0.6 % | yes |
| psram_d2_indac_q_65536_mbps | 124.69 | 124.72 | -0.0 % | yes |
| psram_d2_dac_chain_65536_mbps | 19.81 | 19.81 | +0.0 % | yes |
| psram_d2_indac_seq_1024_mbps | 91.78 | 92.05 | -0.3 % | yes |

Write legs (MB/s, README band 23.2..27.8): wr_inc 26.30, wr_5555aaaa 27.76, wr_rand 23.24.

## PHY leg

Not exercised: the image is built with `PSRAM_PHY_LEG=0` and no `phy_on_d2_*` line appears. The PHY-on defect evidence still rests on the diagnostic image (bench1-10).

## E3 `linker_overlay_demo` (run `b2-20261202-1345`)

| criterion | verdict |
|---|---|
| RESULT linker_overlay_demo PASS | MET |
| 8 OVCHAIN lines, swap 0..7 once each | MET |
| every OVCHAIN acc==want | MET |
| both SEGWRITE match=1 | MET |

`T_copy_cyc_per_byte=33.78`, `T_copy_cycles_mean=3232333`, `I_copy_cycles_mean=266261`.

## Not shown

One board, one run each, JTAG/RAM load; PHY-on not run; no 100 MHz SCK; E1 (E1 board) not run; E4 ran in `e34-20261202-1158` (see `docs/results-e3-e4.md`). The PMIC watchdog stays disabled by the firmware. PHY off at divider 2 is the shipped configuration; PHY-on is not supported on this board with SDK 11.00.
