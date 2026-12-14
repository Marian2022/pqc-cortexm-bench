# Benchmark results: PQC vs classical on Cortex-M7

> **Historical snapshot, kept for the record.** These figures were taken in the
> **per-scheme-image era**, when `-DSCHEME=<scheme>` built one algorithm per firmware
> image and the CSV had the short `scheme,op,iters,cyc_median,...` shape reproduced
> below. Both are gone: every image now carries all schemes and selects at run time
> (`-DIMAGE=`), and the harness emits a far wider self-describing row. The numbers
> themselves stand - same board, same clock, same pqm4 `m4fspeed` code - but they were
> produced by an older harness, so treat them as a first reading rather than as the
> thesis dataset.
>
> Authoritative results now live in the run directories that the host app writes:
> `results/<stamp>[-label]/` with `primitives.csv`, `footprint.csv`, `provenance.json`
> and the full serial transcript. See [`host-app.md`](host-app.md).

Results log for the thesis benchmark workbench; CSV is streamed over the ST-Link VCP
UART by the on-device bench harness.

## Test setup

- Board: NUCLEO-H753ZI - STM32H753ZI, Cortex-M7 @ 480 MHz, 2 MB Flash / 512 KB AXI SRAM.
- No public-key hardware accelerator -> RSA and ML-KEM both run in software (fair comparison).
- Zephyr 4.4.0, Zephyr SDK 1.0.1 (arm-zephyr-eabi gcc 14.3.0), built natively on Windows.
- Timing: DWT CYCCNT (cycle-accurate), captured around each measured op.
- Cache config: REALISTIC - ICACHE=y, DCACHE=y (the default; see boards/nucleo_h753zi.conf).
  A deterministic run (both caches OFF, comparable to Cortex-M4 literature) is still TODO.
- PQC (ML-KEM-768): pqm4 `m4fspeed` implementation (Cortex-M4 optimized C + asm), FPU enabled.
- Classical (RSA-2048): Mbed TLS via the PSA Crypto API (Zephyr TF-PSA-Crypto), software bignum.
- Clock-to-time conversion below uses 480 MHz exactly: `ms = cycles / 480000`.

## Raw data (as streamed)

```
=== pqc-cortexm-bench | scheme=rsa-2048 ===
scheme,op,iters,cyc_median,cyc_min,cyc_max,stack_bytes,rc
rsa-2048,keygen,1,596406577,596406577,596406577,0,0
rsa-2048,sign,100,129920188,129803021,130064102,0,0
rsa-2048,verify,100,5393734,5387825,5400066,0,0

=== pqc-cortexm-bench | scheme=ml-kem-768 ===
scheme,op,iters,cyc_median,cyc_min,cyc_max,stack_bytes,rc
SELFTEST PASS (ml-kem-768) rc=0
ml-kem-768,keygen,100,518254,516964,527504,0,0
ml-kem-768,encap,100,533646,533020,535896,0,0
ml-kem-768,decap,100,570275,569512,572992,0,0
```

All ops returned `rc=0` (functionally correct); the ML-KEM-768 KAT self-test PASSED (O1 validated
for this level).

## Cycles and wall-clock latency (median)

| Scheme      | Operation | Iters | Median cycles | Median (ms) | Min (ms) | Max (ms) |
|-------------|-----------|-------|---------------|-------------|----------|----------|
| RSA-2048    | keygen    | 1     | 596,406,577   | 1242.51     | 1242.51  | 1242.51  |
| RSA-2048    | sign      | 100   | 129,920,188   | 270.67      | 270.42   | 270.97   |
| RSA-2048    | verify    | 100   | 5,393,734     | 11.237      | 11.225   | 11.250   |
| ML-KEM-768  | keygen    | 100   | 518,254       | 1.080       | 1.077    | 1.099    |
| ML-KEM-768  | encap     | 100   | 533,646       | 1.112       | 1.110    | 1.116    |
| ML-KEM-768  | decap     | 100   | 570,275       | 1.188       | 1.186    | 1.194    |

Approximate throughput (median): RSA-2048 keygen ~0.8/s, sign ~3.7/s, verify ~89/s;
ML-KEM-768 keygen ~926/s, encap ~899/s, decap ~842/s.

## Observations

- ML-KEM-768 is uniform at ~1.1 ms across all three ops, and extremely stable (min/max within
  ~2% -> caches warm, working set fits fast memory, no data-dependent branching of note).
- RSA-2048 is dominated by two very expensive operations:
  - keygen ~1.24 SECONDS (596M cycles) - prohibitive for on-demand key generation on an MCU.
  - sign ~271 ms (private-key operation, full-width modular exponentiation).
  - verify is cheap at ~11 ms (public exponent 65537 -> short exponentiation).
- Order-of-magnitude gap on the shared "public-key" work:
  - keygen: RSA needs ~1151x the cycles of ML-KEM (596.4M vs 0.518M).
  - A full ML-KEM keygen+encap+decap (~1.62M cycles, ~3.4 ms) costs less than 2% of a single
    RSA-2048 sign, and ~0.3% of one RSA-2048 keygen.
- Takeaway for the "cost of transition": on this class of device the PQC KEM is far CHEAPER in
  compute/latency than RSA. The real cost of PQC is in message SIZE, not CPU time (see context).

## Context: object sizes (NIST/spec constants, not measured here)

| Scheme      | Public key | Ciphertext / signature | Secret key |
|-------------|------------|------------------------|------------|
| ML-KEM-768  | 1184 B     | 1088 B (ciphertext)    | 2400 B     |
| RSA-2048    | ~256 B (+e)| 256 B (signature)      | ~256 B (n) |

These are fixed by the algorithms, included only to frame the compute-vs-bandwidth trade-off.

## Caveats

- NOT a same-primitive comparison yet. ML-KEM is a KEM (key establishment); RSA-2048 here is a
  SIGNATURE scheme. The proper head-to-head pairs are:
  - key establishment: ML-KEM vs ECDH / RSA-encrypt,
  - signatures: ML-DSA vs RSA / ECDSA.
  This page compares per-operation public-key cost across both; treat cross-primitive ratios as
  illustrative, not as a like-for-like verdict.
- RAM metric missing **in this snapshot**: `stack_bytes` reads 0 for every op. The stack
  high-water measurement has since been wired (stack painting with
  `CONFIG_PQC_BENCH_STACK_PAINT_MARGIN`), so current runs do report it - these rows predate it.
- RSA keygen measured with 1 iteration only (too slow to repeat); its min/max/median are identical.
- Single cache configuration (caches ON). Deterministic (caches OFF) run pending.
- Energy per op (PPK2) not captured yet.

## What has changed since

- **The ML-KEM-512/1024 and ML-DSA blocker is gone.** It was pqm4's git symlinks not surviving a
  native-Windows checkout. Rather than requiring WSL2 or `core.symlinks=true`, the sources are now
  vendored into `modules/pqc_core/` with every symlink resolved into a byte-identical real file,
  so all six schemes build anywhere. Re-measuring the full matrix needs no workaround.
- **Per-scheme images are gone**; one image carries every scheme and the host picks cells at run
  time, so the full matrix is one flash rather than eight.
- **Two more providers** are measured through the same harness: wolfCrypt, and Mbed TLS PSA for
  the RSA-2048 / ECDSA P-256 baselines.

## Next steps

- Re-measure the whole matrix on the current harness, so one dataset carries all schemes, both
  cache configurations and the RAM column - and supersedes this page.
- Add ML-DSA-{44,65,87} and ECDSA P-256 rows so the SIGNATURE comparison is like-for-like.
- Repeat with caches OFF (deterministic) and capture per-op energy (O2 energy, WP2/PPK2).
