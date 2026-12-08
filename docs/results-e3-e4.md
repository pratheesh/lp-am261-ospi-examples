# E3 + E4 bench results (LP-AM261, run `e34-20261202-1158`)

**These are runs of the earlier SDK 11.00 build (cleaned-up source at commit `1d0dab9`), not of the current SDK 26.01 source.**

Generated from `done.json`, `e3/console.log`, `e4/console.log` of the run directory. Images built from commit `81b9d9d`; started 2026-12-02T06:29:19.918Z, finished 2026-12-02T06:30:16.185Z. One run, one board.

## Step 0: validity

| check | expected | found | verdict |
|---|---|---|---|
| done.json rc | 0 | 0 | OK |
| both arms present | e3, e4 | e3, e4 | OK |
| image md5 linker_overlay_demo.release.out | 75dabdcff84aadf7e5d940c6adf0fd1b | 75dabdcff84aadf7e5d940c6adf0fd1b | OK |
| image md5 dll_overlay_demo.release.out | e5ab0d4a19ff3b9dde73d7df86b2bdb2 | e5ab0d4a19ff3b9dde73d7df86b2bdb2 | OK |
| segment md5 seg_700c0000.bin (0x700c0000, 95680 B, crc 0x10433f35) | 8ccf5dd3086d269411e4fb8562dabc03 | 8ccf5dd3086d269411e4fb8562dabc03 | OK |
| segment md5 seg_700d75c0.bin (0x700d75c0, 7904 B, crc 0x5a63b836) | 56f56c1b461a8f92ec64e9883f4a5328 | 56f56c1b461a8f92ec64e9883f4a5328 | OK |
| E3 SEGWRITE 0x700c0000 | size=95680 want_crc=0x10433f35 match=1 | SEGWRITE addr=0x700c0000 size=95680 want_crc=0x10433f35 read_crc=0x10433f35 match=1 | OK |
| E3 SEGWRITE 0x700d75c0 | size=7904 want_crc=0x5a63b836 match=1 | SEGWRITE addr=0x700d75c0 size=7904 want_crc=0x5a63b836 read_crc=0x5a63b836 match=1 | OK |
| e3 startup banners (KV board_open_status=0) | 1 | 1 | OK |
| e3 ARM_ERROR | 0 | 0 | OK |
| e3 RESULT line present | yes | RESULT linker_overlay_demo PASS | OK |
| e3 ARM_DONE | - | ARM_DONE why=stop-file ran_ms=6814 PC=0x70055b60 | info |
| e4 startup banners (KV board_open_status=0) | 1 | 1 | OK |
| e4 ARM_ERROR | 0 | 0 | OK |
| e4 RESULT line present | yes | RESULT dll_overlay_demo PASS | OK |
| e4 ARM_DONE | - | ARM_DONE why=stop-file ran_ms=19984 PC=0x7005c860 | info |

Step-0 outcome: **run valid, results interpretable**


## E3 linker_overlay_demo: criteria

| criterion | verdict | console line / evidence |
|---|---|---|
| RESULT linker_overlay_demo PASS | MET | RESULT linker_overlay_demo PASS |
| poison_eq_after_copy=0 | MET | KV poison_eq_after_copy=0 (want 0) |
| fail_why=none | MET | KV fail_why=none (want none) |
| n_funcs=190 | MET | KV n_funcs=190 (want 190) |
| swaps=8 | MET | KV swaps=8 (want 8) |
| T_loads=8 | MET | KV T_loads=8 (want 8) |
| I_loads=8 | MET | KV I_loads=8 (want 8) |
| T_stage_crc=0x10433f35 | MET | KV T_stage_crc=0x10433f35 (want 0x10433f35) |
| I_stage_crc=0x5a63b836 | MET | KV I_stage_crc=0x5a63b836 (want 0x5a63b836) |
| stage_reuse_bad_words=0 | MET | KV stage_reuse_bad_words=0 (want 0) |
| static_resident_bytes=103584 | MET | KV static_resident_bytes=103584 (want 103584) |
| shared_run_region_bytes=95680 | MET | KV shared_run_region_bytes=95680 (want 95680) |
| ocram_freed_bytes=7904 | MET | KV ocram_freed_bytes=7904 (want 7904) |
| OVBOOT T line `ok`, crc stage=psram=10433f35 | MET | OVBOOT T: stage 0x700c0000 -> psram 0xa0010000 size 95680 crc stage=10433f35 psram=10433f35 ok |
| OVBOOT I line `ok`, crc stage=psram=5a63b836 | MET | OVBOOT I: stage 0x700d75c0 -> psram 0xa00275c0 size 7904 crc stage=5a63b836 psram=5a63b836 ok |
| OVQ1 T poisoned=2261c54e after_copy=want=10433f35 ok | MET | OVQ1 T: run 0x700e0000 size 95680 crc poisoned=2261c54e after_copy=10433f35 want=10433f35 copy_cycles=3229617 ok |
| OVQ1 I poisoned=8a8ca330 after_copy=want=5a63b836 ok | MET | OVQ1 I: run 0x700e0000 size 7904 crc poisoned=8a8ca330 after_copy=5a63b836 want=5a63b836 copy_cycles=266252 ok |
| OVCHAIN swap 0 acc=E806297E want=E806297E | MET | OVCHAIN swap 0: acc=e806297e want=e806297e |
| OVCHAIN all 8 swaps equal (lines printed: 1) | NOT MEASURABLE | only 1 OVCHAIN line(s) printed (OVCHAIN swap 0: acc=e806297e want=e806297e); swaps 1..7 are covered only by KV poison_eq_after_copy/fail_why/RESULT, not by their own lines |

### E3 cost rows (measured vs spec range; 41.67 MHz SCLK, divider 4, KV psram_baud_div=4)

| row | measured | spec range | reference | status | line |
|---|---|---|---|---|---|
| OVQ1 T copy_cycles | 3229617 | 2.54e+06 .. 6.1e+06 | 2,543,602 @100 MHz | IN RANGE | OVQ1 T: run 0x700e0000 size 95680 crc poisoned=2261c54e after_copy=10433f35 want=10433f35 copy_cycles=3229617 ok |
| OVQ1 I copy_cycles | 266252 | 210000 .. 510000 | ~210,100 @100 MHz | IN RANGE | OVQ1 I: run 0x700e0000 size 7904 crc poisoned=8a8ca330 after_copy=5a63b836 want=5a63b836 copy_cycles=266252 ok |
| T_copy_cycles_mean | 3.23204e+06 | 2.54e+06 .. 6.1e+06 | 2,543,602 | IN RANGE | KV T_copy_cycles_mean=3232045 |
| I_copy_cycles_mean | 266261 | 210000 .. 510000 | ~210,100 | IN RANGE | KV I_copy_cycles_mean=266261 |
| T_copy_cyc_per_byte | 33.77 cycles/byte | 26.58 .. 64.00 | 26.58 | IN RANGE | KV T_copy_cyc_per_byte_x100=33.77 (old key name; value is cycles/byte) |

Other E3 rows (informational): boot_cycles=34621055, T_copy_cycles_min=3229617, T_copy_cycles_max=3236855, T_copy_mbps=14.80, I_copy_cycles_min=266219, I_copy_cycles_max=266279, I_copy_cyc_per_byte_x100=33.68, I_copy_mbps=14.84.

## E4 dll_overlay_demo: criteria

| criterion | verdict | console line / evidence |
|---|---|---|
| RESULT dll_overlay_demo PASS | MET | RESULT dll_overlay_demo PASS |
| every OVD pN load line: nreloc=13 abs32=6 rel32=7 rc=0 poison_ok=1 bad=0 (34 p1..p4 load lines) | MET | all 34 p1..p4 load lines match |
| p1_loads=2 | MET | KV p1_loads=2 (want 2) |
| p1_evicts=0 | MET | KV p1_evicts=0 (want 0) |
| p1_hits=4 | MET | KV p1_hits=4 (want 4) |
| p1_refused=0 | MET | KV p1_refused=0 (want 0) |
| p1_bad_iters=0 | MET | KV p1_bad_iters=0 (want 0) |
| p2_loads=16 | MET | KV p2_loads=16 (want 16) |
| p2_evicts=15 | MET | KV p2_evicts=15 (want 15) |
| p2_hits=0 | MET | KV p2_hits=0 (want 0) |
| p2_refused=0 | MET | KV p2_refused=0 (want 0) |
| p2_bad_iters=0 | MET | KV p2_bad_iters=0 (want 0) |
| p3_loads=2 | MET | KV p3_loads=2 (want 2) |
| p3_evicts=1 | MET | KV p3_evicts=1 (want 1) |
| p3_hits=0 | MET | KV p3_hits=0 (want 0) |
| p3_refused=1 | MET | KV p3_refused=1 (want 1) |
| p3_bad_iters=0 | MET | KV p3_bad_iters=0 (want 0) |
| p4_loads=16 | MET | KV p4_loads=16 (want 16) |
| p4_evicts=15 | MET | KV p4_evicts=15 (want 15) |
| p4_hits=0 | MET | KV p4_hits=0 (want 0) |
| p4_bad_iters=0 | MET | KV p4_bad_iters=0 (want 0) |
| base_note_calls=164 | MET | KV base_note_calls=164 (want 164) |
| green_ok=1 | MET | KV green_ok=1 (want 1) |
| red_detected=1 | MET | KV red_detected=1 (want 1) |
| fail_why=none | MET | KV fail_why=none (want none) |
| p3 line: b_first=-100 bad_a=0 bad_a_after_refusal=0 bad_b=0 | MET | OVD p3 a_slot=0 b_first=-100 (OD_BUSY=-100) b_after_unpin_slot=0 bad_a=0 bad_a_after_refusal=0 bad_b=0 |

### E4 cost rows (cycles; measured vs spec range)

| row | observed, one board, one run | original design range (estimate, not a spec) | reference | status vs the original range | line |
|---|---|---|---|---|---|
| p2_copy_mean | 1254 | 5000 .. 9500 | 7,557 (4,456 B) | OUT OF RANGE | KV p2_copy_mean=1254 |
| p2_reloc_mean | 3032 | 1800 .. 2700 | 184 x 13 = 2,392 | OUT OF RANGE | KV p2_reloc_mean=3032 |
| p2_cache_mean | 2170 | 2700 .. 3300 | 3,031 (spec '~3,000'; +-10 % band assumed) | OUT OF RANGE | KV p2_cache_mean=2170 |
| p2_open_mean | 1234 | 700 .. 1000 |  | OUT OF RANGE | KV p2_open_mean=1234 |
| p2_total_mean | 7765 | 10000 .. 15000 | 12,562 | OUT OF RANGE | KV p2_total_mean=7765 |
| p2_stage_mean | 73 | 0 .. 0 | 0 (image in OCRAM) | OUT OF RANGE | KV p2_stage_mean=73 |
| p4_stage_mean | 83079 | 102000 .. 250000 | derived | OUT OF RANGE | KV p4_stage_mean=83079 |

**All seven E4 cost rows above fall outside the ranges this example originally predicted** (p2_copy_mean 1254 vs 5,000..9,500; p2_reloc_mean 3032 vs 1,800..2,700; p2_cache_mean 2170 vs ~3,000 (band 2,700..3,300 is the analysis' own assumption); p2_open_mean 1234 vs 700..1,000; p2_total_mean 7765 vs 10,000..15,000; p2_stage_mean 73 vs 0; p4_stage_mean 83,079 vs 102 K..250 K). The old ranges are **not claimed as passed**. They were design estimates scaled from the earlier reference DLL, which is a different, larger image. The 'observed' column is this example's own expectation from now on, valid for one board, one run, divider 4 (41.67 MHz); a second run may differ and none exists. No criterion (counts, bit-exact results, red arm) depends on these rows.

**Explanation (UNTESTED, hypothesis only):** the reference DLL (4,456 B, 7 relocs) differs from this kernel (3,928 B, 13 relocs) and ran in a different cache/memory state; that would fit copy and cache being lower and reloc and open being higher, and p2_stage 73 vs 0 may be a harness artefact. No experiment was run to confirm any of this.


Red arm: `KV red_wrong_iters=8` (>= 1 of 16 required): **MET**; `KV red_wrong_results=32`, informational. In the red OVD lines `bad=4` occurs on the A iterations only (8 of 16 red loads), B iterations show `bad=0`.

Other E4 rows (informational): dll_a_bytes=3928, dll_b_bytes=3928, dll_a_psram_crc=0xd2042ce4, dll_b_psram_crc=0x7527a662, p1_total_mean=8102, p3_total_mean=7984, p4_total_mean=90711, p4_copy_mean=1189, p4_reloc_mean=3022, p4_cache_mean=2186, p4_open_mean=1233.

## NOT measured

- PSRAM_DIV=2 (83.33 MHz) variant: both images ran at divider 4 (KV psram_baud_div=4 / 4); capture delay at div 2 untested.
- SBL / `.mcelf` boot path: images were loaded over JTAG (.release.out).
- Other SCK values; only 41.67 MHz.
- Single run on one board; no repeat, no run-to-run or board-to-board variance (the in-run variation is the min/mean/max rows only).
- TCA6408 not read or touched (done.json tca6408: touched=False, read=False).
- E4 DLL code was never executed on the host; the board run is its only execution evidence.
