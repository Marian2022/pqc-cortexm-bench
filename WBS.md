# Work Breakdown Structure - pqc-cortexm-bench

Overview of the whole benchmarking workbench: milestones, work packages and the small tasks
under each. Kept in the repo so it stays next to the code it describes.

Student: Andrisoaie Marian 
Thesis: implement and benchmark NIST PQC on a
resource-constrained ARM Cortex-M IoT device and compare it head-to-head with classical RSA/ECDSA.
Board: NUCLEO-H753ZI (STM32H753ZI, Cortex-M7 at 480 MHz).

## Project arc

The primitive benchmarks are the means, not the end. The destination is a working secure channel:
the board completes a post-quantum handshake over Ethernet with a server running on the host, and
then exchanges application data. The numbers that ultimately matter are protocol-level - handshake
latency, bytes on the wire, peak RAM, energy per handshake - measured against the same channel
built on RSA/ECDSA. WP1 to WP3 build the instrument; WP5 is the thing being measured.

## How to read this

| Mark | Meaning |
|---|---|
| `[x]` | Done and verified |
| `[~]` | Partially done, or done but not verified on hardware |
| `[ ]` | Not started |
| `[!]` | Blocked - see Blockers |

"Verified" means observed working, not merely compiled. Anything that only compiles is marked
`[~]` and says so - a benchmark project that confuses the two produces numbers nobody can trust.

## Thesis objectives

| ID | Objective | Phase | Status |
|---|---|---|---|
| O1 | Implement ML-KEM + ML-DSA from pqm4, validate with NIST KAT | now | `[x]` **DONE 2026-09-24** - all 6 schemes pass the official NIST ACVP vectors on device, 0 mismatches |
| O2 | Benchmark per op: cycles, latency, RAM, Flash, energy | now | `[~]` cycles/latency/Flash/stack captured for every scheme (cache ON); cache OFF and energy outstanding |
| O3 | Compare directly with RSA-2048 / ECDSA P-256 | now | `[x]` measured 2026-09-24 against a FAIRLY configured Mbed TLS (see T1.5.8); the pre-2026-09-24 rows are void |
| O4 | Secure channel over Ethernet: PQC handshake against a host server, then DTLS 1.3 / MQTT | now (WP5) | `[ ]` |
| O5 | QRNG study | later | `[ ]` |
| O6 | Side-channel analysis | later | `[ ]` |

## Status at a glance

| WP | Scope | Status |
|---|---|---|
| WP1 | Firmware: Zephyr + pqm4 + bench harness | `[x]` complete and exercised end to end on hardware |
| WP2 | Energy measurement with PPK2 | `[ ]` PPK2 is in hand; the software seam is in place, PPK2Controller is not written |
| WP3 | Windows host application | `[x]` engine + CLI + GUI all driven runs on hardware 2026-09-24 |
| WP4 | Benchmark suite and dissertation | `[~]` the cache-ON dataset exists; cache-OFF, energy and the writing do not |
| WP5 | PQC secure channel over Ethernet (device plus host server) | `[~]` spec written (T5.2); board client and independent host server complete real handshakes, all three security levels (M7, 2026-10-28); per-phase timing, record layer, classical counterpart and the handshake dataset still open - **the critical path** |
| WP6 | Optional depth studies | `[ ]` not started, none blocking |

## Milestones

| ID | Milestone | Exit criteria | Status |
|---|---|---|---|
| M0 | Platform bring-up | Zephyr builds and flashes; LED test runs on board | `[x]` |
| M1 | First PQC scheme validated | ML-KEM-768 passes the official NIST ACVP KAT on device | `[x]` and superseded: ALL SIX pass, 0 mismatches (2026-09-24) |
| M2 | Measurement harness credible | Self-describing rows, percentiles, CV, real stack figure, DWT selftest | `[x]` |
| M3 | Host app usable end-to-end | One full run driven from the GUI produces a report | `[x]` GUI drove build, flash, verify and a 72-row capture on 2026-09-24 |
| M4 | Full scheme matrix builds | All 8 schemes produce a flashable image | `[x]` one image carries all of them; D1 resolved by the vendored tree |
| M5 | Complete speed + memory dataset | All 8 schemes x their ops measured and validated (O2 partial, O3) | `[~]` cache-ON captured in one 72-row run (`results/20260924-232804`); cache-OFF outstanding |
| M6 | Energy dataset | Energy per op for all schemes (O2 complete) | `[ ]` needs PPK2Controller (WP2) |
| M7 | First PQC handshake | Board and host server complete a post-quantum handshake over Ethernet and exchange data | `[x]` handshake part reached 2026-10-28 (`results/20261028-232032`): all three profiles, 100/100 each, against the independent host server. "Exchange data" waits on the record layer (T5.3.3) |
| M8 | Handshake dataset | Handshake metrics for PQC and classical across security levels (O4) | `[ ]` |
| M9 | Thesis chapters | Tables, figures and written analysis for O1-O4 | `[ ]` |

M3 and M4 are independent and can proceed in parallel. M5 needs both. M6 needs M5 plus hardware.
M7 depends on M4 for the schemes it exercises, but its transport spike (T5.1.3) can be done at any
time and should be done early - Ethernet bring-up is the least predictable part of WP5.

---

## Measured results (2026-09-24)

Everything below comes from ONE capture - `results/20260924-232804`, image `unified`, caches ON,
100 iterations, 480 MHz, flash_ws=2. Single run, single board, single configuration, so the
comparisons are internally consistent. Medians in cycles.

### PQC primitives (pqm4)

| Scheme | keygen | encap / sign (p50) | decap / verify |
|---|---|---|---|
| ML-KEM-512 | 323,141 | 323,730 | 348,374 |
| ML-KEM-768 | 521,237 | 534,642 | 569,375 |
| ML-KEM-1024 | 814,792 | 825,044 | 869,055 |
| ML-DSA-44 | 1,121,750 | 2,861,290 | 1,137,318 |
| ML-DSA-65 | 1,996,394 | 3,675,616 | 1,926,543 |
| ML-DSA-87 | 3,362,056 | 5,709,637 | 3,360,703 |

ML-DSA signing is rejection sampling and its spread is the point, not noise: cv runs 40-57% and
p99 is about 3x the median (ML-DSA-65: p50 3,675,616 -> p99 11,244,070). Report percentiles; a
mean here would be indefensible.

### Classical baselines (Mbed TLS PSA, fairly configured - see T1.5.8)

| Scheme | keygen | sign / derive | verify |
|---|---|---|---|
| RSA-2048 | 1,707,747,346 (p50; cv saturated) | 77,582,800 | 3,103,108 |
| ECDSA P-256 | 4,235,114 | 5,121,038 | 21,949,845 |
| ECDH P-256 | 4,239,092 | 11,889,047 | - |

RSA keygen is a prime search: min 301,944,170, max 6,212,323,438 over 100 samples. It has to be
reported as a distribution, never as one number.

### The headline comparison (O3 / O4)

Client side of a handshake - generate an ephemeral key, do one operation on what the peer sent,
verify one signature:

| | PQC (ML-KEM-768 + ML-DSA-65) | Classical (ECDHE + ECDSA P-256) |
|---|---|---|
| key establishment | 1,090,612 | 16,128,139 |
| authentication (verify) | 1,926,543 | 21,949,845 |
| **total** | **3,017,155 cyc = 6.29 ms** | **38,077,984 cyc = 79.3 ms** |

**PQC is 12.6x faster on compute.** It sends 4,397 B against 128 B (34x more), which on this link
costs ~825 us extra - so roughly 7.2 ms against 79.4 ms end to end. On a constrained link the byte
cost would dominate and this could invert; that is T5.6.4, and it is the honest caveat.

### First real handshakes (2026-10-28, `results/20261028-232032`)

Image `handshake-test`, caches ON, 100 iterations per profile, board client against the
independent Python server (`pqcrypto`). One `connect` row is one full attempt timed on the board:
TCP connect, the three flights, close - so it includes the network and the PC's encap + sign.

| Profile | Median | Time | CV | Stack | Board crypto, inferred | Remainder, inferred |
|---|---|---|---|---|---|---|
| pqc-512 (ML-KEM-512 + ML-DSA-44) | 2,600,151 | 5.417 ms | 0.36% | 9,695 B | ~1.81 M | ~0.79 M |
| pqc-768 (ML-KEM-768 + ML-DSA-65) | 3,968,959 | 8.269 ms | 0.29% | 10,735 B | ~3.02 M | ~0.95 M |
| pqc-1024 (ML-KEM-1024 + ML-DSA-87) | 6,256,596 | 13.035 ms | 0.22% | 12,775 B | ~5.04 M | ~1.22 M |

"Inferred" columns are NOT measured: board crypto = keygen + decap + verify medians from the same
run's primitive rows; the remainder (network, PC-side work, TCP, key schedule) is the difference.
Measuring the split directly is T5.3.6. The heap column read 0 and is not trustworthy for PSA
allocations. The pqc-768 total (8.27 ms) sits close to the 7.2 ms estimated above from primitives
plus transport, which is a useful sanity check rather than a result.

### pqm4 versus wolfCrypt

Hand-written Cortex-M assembly against portable C, same schemes, same run: pqm4 is consistently
**1.5x to 1.9x** faster (ML-KEM-768 decap 569,375 vs 1,095,884; ML-DSA-87 verify 3,360,703 vs
5,789,212). Memory is the opposite story and is not yet trustworthy - see T1.3.12.

### Reproducibility evidence

The classical rows were measured in the `classic` image and again in `unified` half an hour later
and agree within 2.8%. The transport rows reproduce the 2026-09-22 `net-test` capture within 2%
(64 B: 59,390 vs 59,371). Independent agreement across images and days is the main reason to
believe the harness.

---

## WP1 - Firmware

One firmware image carries every scheme, selected with `-DIMAGE=` (see `images.json`); the scheme
and operation to measure are chosen at run time over the serial port. pqm4 schemes share symbol
names, so they are namespaced at compile time by the generated rename headers in
`modules/pqc_core/gen/`. Code lives in `src/`, `modules/pqm4_glue/` and the vendored
`modules/pqc_core/`; `zephyr/`, `wolfssl/` and `pqm4/` stay untouched.

### WP1.1 Platform (done)

- `[x]` T1.1.1 Zephyr 4.4 west workspace (T2 out-of-tree / star), native Windows, SDK 1.0.1
- `[x]` T1.1.2 Board config, device tree overlay, bench-trigger GPIO alias
- `[x]` T1.1.3 LED bring-up scheme (`ledtest`) to prove the toolchain
- `[x]` T1.1.4 pqm4 wired in as a Zephyr module with the glue contract
      (randombytes, HAL, fips202), vendored into `modules/pqc_core/` with symlinks resolved
- `[x]` T1.1.5 Build fixes: `CONFIG_FPU=y` for the m4f assembly, `-std=gnu17` for the GNU
      `asm` keyword

### WP1.2 Correctness (O1)

- `[x]` T1.2.1 Functional round-trip self-test (KEM encap/decap, sign/verify plus tamper reject)
- `[x]` T1.2.2 Official NIST ACVP KAT for ML-KEM-768, run on device, byte-comparing ek/dk/c/K
- `[x]` T1.2.3 Verbose annotated KAT walkthrough for understanding and for the thesis appendix
- `[x]` T1.2.4 KAT for ML-KEM-512 and ML-KEM-1024 - PASS on device 2026-09-24, 0 mismatches
- `[x]` T1.2.5 KAT for ML-DSA-44/65/87 - PASS on device 2026-09-24, 0 mismatches. Covers keyGen
      from seed, deterministic AND hedged sigGen (`NistKat_SetRandomFeed` supplies `rnd`), and
      sigVer including the cases NIST expects to be rejected.
- `[x]` T1.2.6 Known-answer check for RSA-2048 and ECDSA-P256 - RFC 6979 A.2.5 and PKCS#1 v1.5
      in `src/kat_classic.c`
- `[x]` T1.2.7 Known-answer check for ECDH P-256, against a shared secret computed by OpenSSL,
      plus an off-curve peer key that must be refused (invalid-curve attack)

### WP1.3 Measurement harness (O2)

- `[x]` T1.3.1 DWT CYCCNT cycle counting with 32-bit wrap handling
- `[x]` T1.3.2 Self-describing CSV rows: clock, cache state, flash wait states, silicon revision
- `[x]` T1.3.3 Cache state read from `SCB->CCR` rather than Kconfig, with a mismatch warning
- `[x]` T1.3.4 Statistics: min, mean, p50, p95, p99, max, coefficient of variation
- `[x]` T1.3.5 Cold-cache first iteration reported separately, never averaged away
- `[x]` T1.3.6 Stack high-water via `k_thread_stack_space_get`
- `[x]` T1.3.7 DWT selftest so a dead cycle counter is caught before a whole run of zeros
- `[x]` T1.3.8 Trigger GPIO toggled around each measured op (reused by WP2 and O6)
- `[x]` T1.3.9 Flash and RAM footprint per scheme captured from the map file into the results
      (`footprint.csv`, written on every run)
- `[~]` T1.3.10 Heap usage figure for the classical schemes - probe and `conf/mem-profile.conf`
      exist and are exposed as a GUI overlay; never captured
- `[ ]` T1.3.12 Account for wolfCrypt's memory. The 2026-09-24 run shows pqm4 using 107,895 B of
      stack for ML-DSA-87 sign against wolfCrypt's 2,727 B - a 40x gap on the metric that decides
      whether this fits a real device - but wolfCrypt's `heap` column reads 0 because the only heap
      probe registered is Mbed TLS's. The RAM comparison is NOT publishable until wolfCrypt's usage
      is visible, since the two providers are plainly not storing state in the same place.
- `[x]` T1.3.11 Abort poll inside long rows, and the console FIFO that makes it work: without an
      RX FIFO the UART held one byte, so a CMD sent during a multi-second row was lost and the
      interruptible autorun did not actually work

### WP1.4 Runtime command loop

Done. The image serves a boot window, then either runs commands or autoruns and idles - still
listening either way, so a host can attach to a board that booted hours ago.

- `[x]` T1.4.1 Protocol defined: `ID`, `INFO`, `RUN <provider> <scheme> <op> [iters]`, `MEM`,
      `KAT`, `BYE`
- `[x]` T1.4.2 Implemented in `src/command.c`, with autorun as the fallback mode
- `[x]` T1.4.3 Iteration count is a runtime parameter of `RUN`
- `[x]` T1.4.4 The host drives commands rather than waiting for boot output
- `[x]` T1.4.5 Per-op trigger markers: a double pulse before each row, high around every call

### WP1.5 Full scheme coverage

- `[x]` T1.5.1 ML-KEM-768 builds and runs
- `[x]` T1.5.2 ML-KEM-512, ML-KEM-1024, ML-DSA-44/65/87 - UNBLOCKED. The vendored tree resolves
      every symlink, the generated rename headers namespace all six, and one image carries them
      all. Built, but no row captured yet.
- `[x]` T1.5.3 RSA-2048 via PSA Crypto - executed on device 2026-09-22
- `[x]` T1.5.4 ECDSA-P256 via PSA Crypto - executed on device 2026-09-22
- `[~]` T1.5.5 PSA RNG at runtime: `psa-drbg` passes its gate and measures 6,097 cycles per 32 B,
      within 1.3% of `zephyr-csprng` (6,027) and `stm32-trng` (6,019). That closeness is the
      finding, not a coincidence: with `CONFIG_ENTROPY_DEVICE_RANDOM_GENERATOR` +
      `CONFIG_HARDWARE_DEVICE_CS_GENERATOR`, `sys_csrand_get()` IS the entropy driver, so those
      three rows are ONE source under three names (`src/rng_bench.c` now says so at run time).
      Only `wolfcrypt-drbg` (7,471) is a genuinely separate path. Still to confirm: that the PSA
      DRBG is seeded from the STM32 TRNG rather than something weaker.
      For O5 this matters - a QRNG study needs distinct sources to compare, so a software DRBG
      should be put behind `sys_csrand_get` to make the comparison real.
      NOTE: the same rows cost 5,175 / 5,130 / 5,241 in the `classic` image, ~17% less than in
      `unified`. RNG cost is image-dependent, so only compare RNG rows within one run.
- `[x]` T1.5.6 Symlink fix decided and applied (Decision D1, option B - the vendored tree)
- `[x]` T1.5.7 ECDH P-256 key agreement via PSA - `keygen` and `derive`. ML-KEM's counterpart is
      ECDH, not ECDSA, so without this the classical side of a handshake comparison had no
      key-establishment cost at all. Gate passed on device 2026-09-23.
- `[x]` T1.5.8 Make the classical baseline a FAIR comparison: Zephyr leaves `ECP_NIST_OPTIM` and
      `HAVE_ASM` off on ARM and hard-codes the two curve tuning knobs at their slowest values, which
      cost the ECC code roughly an order of magnitude. Measuring PQC against that would overstate
      the benefit of migrating. Fixed in `conf/mbedtls.conf` + `src/mbedtls_user_config.h`; needs
      re-measurement to quantify.
- `[x]` T1.5.9 Keygen rows must produce a transmittable public key: PSA's ECC keygen generates only
      the private scalar and defers the base-point multiplication to the first export, so the
      keygen rows were measuring ~8.5 k cycles of random draw instead of a key generation.

---

## WP2 - Energy measurement (PPK2)

Deferred until the Nordic Power Profiler Kit 2 is in hand. The software seam already exists, so
this work is additive: implement one class and enable the UI.

- `[x]` T2.0.1 `PowerController` interface with `NullPowerController` active; energy columns
      exist and render blank
- `[x]` T2.0.2 Trigger GPIO already toggled around each measured op
- `[ ]` T2.1.1 Acquire the PPK2 hardware
- `[ ]` T2.1.2 Wire ampere-meter mode through the Nucleo IDD jumper; confirm the board runs
- `[ ]` T2.1.3 Connect the trigger GPIO to a PPK2 digital input
- `[ ]` T2.2.1 Implement `PPK2Controller` against the `ppk2-api` package
- `[ ]` T2.2.2 Slice energy by trigger edges, not host timestamps (host timing is far too coarse)
- `[ ]` T2.2.3 Move energy attribution inside the per-op window - today the seam samples per
      scheme, which would misattribute once real data arrives
- `[ ]` T2.3.1 Enable the PPK2 controls in the GUI Configuration tab
- `[ ]` T2.3.2 Live current plot in the Run tab
- `[ ]` T2.4.1 Validate against a known load before trusting any figure
- `[ ]` T2.4.2 Report energy per operation in microjoules plus average power

---

## WP3 - Host application

`host/pqbench/` is the engine; the CLI and the GUI are two thin front ends over it, so every
run stays scriptable for the thesis.

### WP3.1 Engine (done)

- `[x]` T3.1.1 `catalog.py` - single source of truth for schemes, kinds, ops, sizes
- `[x]` T3.1.2 `device.py` - build, flash, serial capture, image identity verification
- `[x]` T3.1.3 `runner.py` - orchestrate a plan, collect results, write provenance
- `[x]` T3.1.4 `metrics.py` - result model, CSV and JSON writers
- `[x]` T3.1.5 `power.py` - the WP2 seam
- `[x]` T3.1.6 `report.py` - bridge to the existing analyze.py writers
- `[x]` T3.1.7 Guard against measuring the wrong image (identity check on the boot banner)
- `[x]` T3.1.8 Guard against a dropped CSV header being read as a passing all-zero row
- `[x]` T3.1.9 Clean cancellation mid-capture that keeps already-completed results

### WP3.2 Command line front end

- `[x]` T3.2.1 `list`, `plan`, `run`, `report` subcommands
- `[x]` T3.2.2 Verified against real captured data offline

### WP3.3 Graphical front end

- `[x]` T3.3.1 Four tabs: Configuration, Run Tests, Results, Settings
- `[x]` T3.3.2 Run executes on a worker thread so the window stays responsive and Stop works
- `[x]` T3.3.3 Live device log streaming
- `[x]` T3.3.4 Results table with export to CSV and JSON, and report generation
- `[x]` T3.3.5 Energy controls present but disabled, labelled as requiring the PPK2
- `[x]` T3.3.6 PySide6 installed; the GUI drove build, flash, verify and measure on hardware
      (2026-09-24)
- `[ ]` T3.3.7 Stream build output live instead of only on failure
- `[ ]` T3.3.8 Persist settings between sessions
- `[ ]` T3.3.9 Write report artifacts into the run directory rather than the working directory

### WP3.4 Reporting

- `[x]` T3.4.1 Professional report with descriptive column titles and an acronym legend
- `[x]` T3.4.2 Tables: primitives, PQC vs classical, M7 vs M4 reference, object sizes
- `[x]` T3.4.3 Figures: cycles by scheme, signing latency distribution
- `[ ]` T3.4.4 Skip empty or malformed CSVs when loading a glob
- `[ ]` T3.4.5 Add energy columns to the tables and figures once WP2 lands
- `[ ]` T3.4.6 Footprint table (Flash and RAM per scheme)

### WP3.5 Build farm

- `[ ]` T3.5.1 Script that builds every scheme image (under WSL until D1 is resolved)
- `[ ]` T3.5.2 Publish images to a directory the app can flash from
- `[ ]` T3.5.3 Record the toolchain and commit for each image alongside it

---

## WP4 - Benchmark suite and dissertation

- `[ ]` T4.1.1 Fix the measurement protocol: iterations, cache configuration, clock, warm-up rules
- `[ ]` T4.1.2 Run the full matrix with caches OFF (deterministic, comparable to M4 literature)
- `[ ]` T4.1.3 Run the full matrix with caches ON (realistic deployment)
- `[ ]` T4.1.4 Repeat runs on separate days to establish run-to-run variance
- `[ ]` T4.2.1 O1 chapter: implementation and KAT validation evidence
- `[ ]` T4.2.2 O2 chapter: speed, memory and energy per operation
- `[ ]` T4.2.3 O3 chapter: PQC vs RSA-2048 and ECDSA-P256, the cost of transition
- `[ ]` T4.2.4 Methodology chapter: how measurements were taken and why they are trustworthy
- `[ ]` T4.2.5 Threats to validity: single board, single toolchain, wait states, RNG differences
- `[ ]` T4.3.1 Reproducibility appendix: exact commands, pinned revisions, raw data

---

## WP5 - PQC secure channel over Ethernet

The integration goal, and arguably the point of the whole project: the board completes a
post-quantum handshake with a server running on the host, over Ethernet, then exchanges
application data. WP1 supplies the primitives; the metrics that matter here are protocol-level.

Why a stack of our own rather than an off-the-shelf one. Zephyr's Mbed TLS backend does not ship
ML-KEM, and adopting a full PQC-enabled TLS library (wolfSSL plus liboqs) would displace pqm4 and
with it the optimized Cortex-M assembly that O1-O3 rest on. A minimal stack keeps pqm4 as the
crypto core and gives complete instrumentation control over every handshake phase.

Design intent (Decision D4): a minimal handshake whose SHAPE mirrors TLS 1.3 - the same flights,
transcript hashing, HKDF key schedule and an AEAD record layer - without claiming standards
compliance. The measurements then read as "what TLS 1.3 with ML-KEM and ML-DSA costs on this class
of device", while the implementation stays small enough to be correct and fully measurable. It is
a research vehicle, not a product, and the thesis has to say so plainly.

### WP5.1 Transport bring-up

- `[x]` T5.1.1 Enable Zephyr networking and the STM32 Ethernet driver on the board
- `[x]` T5.1.2 Static IP configuration, so runs are reproducible and free of DHCP timing noise
- `[x]` T5.1.3 Plain TCP echo between board and host as a spike, proving the link before any crypto
- `[x]` T5.1.4 Measure the bare transport round trip - captured 2026-09-22, six payload sizes.
      64 B costs 58,692 cycles (122 us) and 4627 B costs 451,525 (941 us); the jump in spread at
      2048 B (cv 3,000 -> 32,713 ppm) is the MTU segmentation cost, which is the part a PQC flight
      pays and a classical one does not.
- `[ ]` T5.1.5 Record the Flash and RAM cost of the network stack alone - it is far from free
- `[x]` T5.1.6 Network diagnostics on the console (`src/net_diag.c`, every image with `net`): `NET`
      brings the interface up and leaves it up (so the board answers ARP/ping), and prints the
      applied address, the MAC address and the Ethernet MAC's own MMC frame counters; `PING <ip>
      [count]` pings from the board and reports the MMC TX/RX deltas. `CONFIG_PQC_NET_HOLD_DOWN=n`
      skips the boot-time hold-down (debug only). Written during the 2026-10-21..28 outage (see
      "Network outage" under Blockers); how to read the output is in `docs/bench-setup.md`

### WP5.2 Protocol design

- `[x]` T5.2.1 Settle Decision D4 and write the protocol specification down before coding -
      [`docs/wp5-protocol-spec.md`](docs/wp5-protocol-spec.md), 2026-10-21
- `[x]` T5.2.2 Define the message flights, wire format and length fields - spec SS3
- `[x]` T5.2.3 Define the key schedule: transcript hash, HKDF-SHA256 derivation, traffic keys -
      spec SS4
- `[x]` T5.2.4 Define authentication: ML-DSA signature over the transcript, with a certificate or a
      pre-provisioned public key - spec SS5 (pre-provisioned raw key, D6)
- `[x]` T5.2.5 Define the record layer: AES-GCM, nonce construction, sequence numbers - spec SS6
- `[x]` T5.2.6 Define the classical counterpart protocol so the comparison is like for like -
      spec SS7
- `[x]` T5.2.7 State the security caveats explicitly: no downgrade protection, no resumption, no
      formal analysis, not interoperable with real TLS - spec SS8

### WP5.3 Device implementation

Image `handshake-test` (`features: pqm4, net, handshake`), kept separate from `unified` for now.
First run on hardware against the host server: `results/20261028-232032` (see M7).

- `[x]` T5.3.1 Handshake state machine on the board - `src/handshake.c`, a `HandshakeBench_Provider`
      (scheme = security-level profile `pqc-512`/`pqc-768`/`pqc-1024`, op `connect`), gated and
      measured through `Bench_RunOperation` like every other provider. Client side of spec
      SS3-SS5: ClientHello, receive and verify ServerHello (pin check, ML-DSA signature,
      Finished_S), send ClientFinished. VERIFIED ON HARDWARE 2026-10-28: all three profiles
      complete 100/100 handshakes against `host/pqbench/handshake_server.py`. The first real build
      found one bug (a stray `*/` in the file's banner comment); nothing else needed changing.
- `[x]` T5.3.2 Wire it to the pqm4 glue for ML-KEM and ML-DSA - `src/handshake.c` calls
      `pqc_kem_impls[]`/`pqc_sign_impls[]` directly (`kem->keypair`, `kem->dec`, `sign->verify` only -
      the client never encapsulates or signs, that is the server's job). Verified by the same run.
- `[ ]` T5.3.3 Record layer using the STM32 CRYP AES accelerator where available
- `[x]` T5.3.4 Static buffer sizing for the largest scheme (an ML-DSA-87 signature is 4627 bytes) -
      `HANDSHAKE_TX_BUFFER_BYTES`/`HANDSHAKE_RX_BUFFER_BYTES` in `src/handshake.c`, from the
      registry's own `PQC_REG_MAX_*` constants
- `[x]` T5.3.5 Handle handshake messages spanning several TCP segments - `Handshake_RecvExact`/
      `Handshake_RecvMessage` loop like `net_bench.c`'s echo read; `HandshakeWire_Decode*` reports
      `HANDSHAKE_WIRE_ERR_TRUNCATED` distinctly from a malformed message, so a short read is
      "wait for more", never an error. The pqc-1024 ServerHello (~8.9 KB) proves it on hardware
- `[ ]` T5.3.6 Instrument each handshake phase with the existing cycle counter and trigger GPIO -
      today one `connect` row times the WHOLE attempt (TCP connect through ClientFinished and
      close), including the network and the PC's own work; splitting it is this task
- `[ ]` T5.3.7 Classical variant of the same state machine (ECDHE-P256 with ECDSA-P256, and RSA-2048)

Supporting modules: `src/handshake_wire.c/.h` (byte-level framing, spec SS3; plain C11, host-tested
by `tests/host_c/test_handshake_wire.c`, 41 checks) and `src/handshake_crypto.c/.h` (HKDF-SHA256 key
schedule and Finished HMAC on PSA, spec SS4; config in `conf/handshake.conf`). The C host test has
so far been run with MSVC only - this machine has no gcc and its WSL cannot mount C:, so
`scripts/check.py --only ctest` cannot run here; treat a gcc/WSL run as still owed.

### WP5.4 Host server

- `[x]` T5.4.1 Python server speaking the same protocol, reusing the existing host tooling -
      `host/pqbench/handshake_server.py` (`HandshakeServer`, same start/stop/status shape as
      `server.py`'s `EchoServer`) and the CLI `python host/handshake_server.py` (port 5001, the
      firmware's default `PQC_PEER_PORT`). Ports the C framing and key schedule to
      `host/pqbench/handshake_wire.py` and `host/pqbench/handshake_crypto.py` (same separate
      Extract/Expand and "pqcb " HkdfLabel prefix). `host/tests/test_handshake_protocol.py` runs a
      from-scratch Python client against it over loopback for all three profiles plus a
      tampered-signature case. Verified against the real board 2026-10-28 (M7).
- `[x]` T5.4.2 Independent PQC implementation on the host, so the server doubles as an interop
      oracle. Uses `pqcrypto` (PyPI, Rust-backed FIPS 203/204, prebuilt wheels; see
      `host/requirements.txt` for why not liboqs-python), a codebase independent of the firmware's
      pqm4 - so the 2026-10-28 run is a cross-implementation handshake, not code agreeing with
      itself. Marked done on that claim; it is not liboqs specifically. The server's three static
      ML-DSA keypairs come from `tools/gen_handshake_keys.py` (force-added, like
      `tools/gen_classic_kat.py`, because `/tools/` is gitignored); the secret halves live in
      `host/pqbench/handshake_dev_keys.json`, the public halves are pinned in `src/handshake.c`'s
      `handshake_pinned_keys[]`. Development keys only - spec SS8 disclaims any security property.
- `[ ]` T5.4.3 Deterministic test mode with fixed seeds, for reproducible transcripts - the server
      currently draws `server_random` from `os.urandom`; needs a scripted-RNG mode mirroring the
      firmware's `kat` image approach
- `[ ]` T5.4.4 Capture per-flight byte counts and timing on the server side - `HandshakeServer`
      counts connections/completions/failures only, no per-flight byte/timing capture yet
- `[ ]` T5.4.5 Negative tests: tampered signature (covered in `test_handshake_protocol.py`), wrong
      ciphertext, truncated flight, replayed record - every one must fail closed. The other three
      from spec SS9's table are still to do
- `[x]` T5.4.6 Surface the server in the host application - GUI page "Handshake server"
      (`host/gui/pages/handshake_server.py`, TOOLS section after "Transport server"; bind address,
      port, Start/Stop, status, event log) on the same `HandshakeServer` object, with its own
      settings keys and a second status-bar pill. If the dev keys are missing the page shows the
      fix (`tools/gen_handshake_keys.py`) instead of crashing the app. Verified headlessly
      (`QT_QPA_PLATFORM=offscreen`: construction, start/stop, degraded path). `start_gui.bat` at the
      repo root launches the app.

### WP5.5 Handshake measurements

- `[ ]` T5.5.1 Handshake latency, split into device compute cycles and network time
- `[ ]` T5.5.2 Bytes on the wire per flight and per handshake - the headline protocol-level cost
- `[ ]` T5.5.3 Round trips required to complete
- `[ ]` T5.5.4 Peak RAM during the handshake - the figure that decides whether this fits a real
      constrained device, rather than this comparatively luxurious 1 MB board
- `[ ]` T5.5.5 Flash footprint of the stack, with and without the network stack counted
- `[ ]` T5.5.6 Energy per handshake (needs WP2)
- `[ ]` T5.5.7 Record layer throughput once the handshake is complete
- `[ ]` T5.5.8 Sustained handshakes per second, and per joule

### WP5.6 Comparison and analysis

- `[ ]` T5.6.1 PQC handshake versus classical handshake on every metric above
- `[ ]` T5.6.2 Cost attribution: how much of a handshake is key exchange, signature, transport, framing
- `[ ]` T5.6.3 Sensitivity to security level (ML-KEM 512/768/1024 crossed with ML-DSA 44/65/87)
- `[ ]` T5.6.4 Behaviour on a constrained link: lower MTU or a slower medium, where PQC flight sizes
      hurt most
- `[ ]` T5.6.5 Extrapolate to DTLS 1.3 and MQTT, the original O4 target, including why datagram
      transport makes large PQC flights harder than TCP does

---

## WP6 - Optional depth studies

None of these block the thesis; each adds analytical weight if time allows.

- `[ ]` T6.1 Memory placement matrix (ITCM/DTCM/AXI, cache on and off) via `zephyr_code_relocate`
- `[ ]` T6.2 Keccak share of total cycles, measured with a linker `--wrap` on the permutation
- `[ ]` T6.3 RTOS overhead figure: identical workload with interrupts locked versus unlocked
- `[ ]` T6.4 TRNG throughput in cycles per word
- `[ ]` T6.5 A 24 MHz build so the M7 versus M4 comparison isolates microarchitecture from
      flash wait states

---

## Critical path

```
[done] D1 -> M4 all schemes build -> M5 cache-ON dataset ----+
[done] M3 app verified end-to-end -------------------------->+
                                                             |
cache-OFF run ---------------------------------------------->+
T1.3.12 wolfCrypt memory ----------------------------------->+
                                                             v
WP2 PPK2Controller -> M6 energy dataset ----------> M9 thesis chapters
                                                             ^
D4 protocol decision -> WP5.2 spec -> WP5.3/5.4 -> M7 -------+
                                                   |
                                                   +-> M8 handshake dataset
```

Two independent chains feed the thesis: the primitive dataset and the secure channel (D4 is its
gate). D1 is settled, the Ethernet spike is done, and as of 2026-09-24 the primitive chain has
produced its dataset - all six schemes KAT-validated and measured against a fairly configured
classical baseline, in one reproducible run.

So the primitive chain is no longer the critical path. What remains on it is narrow and known:
the cache-OFF configuration, wolfCrypt's memory, and energy. **WP5 is now the critical path**, and
it is the only work left that stands between TRL 4 and the TRL 5 the brief commits to. As of
2026-10-28 its first gate, M7's handshake, is passed; what is left is turning it into a dataset
(M8): per-phase timing, the classical counterpart, bytes on the wire and the record layer.

## Blockers

| ID | Blocker | Effect | Way out |
|---|---|---|---|
| B1 | ~~pqm4 sources are unresolved git symlinks on native Windows~~ | CLEARED by the vendored tree (D1, option B) | - |
| B2 | PPK2 owned, but `PPK2Controller` is not written | No energy data (O2 incomplete, M6 unmet) | Implement one class against `host/pqbench/power.py` |
| B3 | ~~PySide6 not installed~~ | CLEARED - the GUI drove the 2026-09-24 runs | - |
| B4 | ~~Board not connected~~ | CLEARED - board measured on 22 and 24 September | - |
| B5 | ~~Iterations fixed at build time~~ | CLEARED - `RUN <provider> <scheme> <op> [iters]` (T1.4.3) | - |
| B6 | wolfCrypt's memory is invisible to the harness | The RAM half of the provider comparison cannot be published | T1.3.12 |
| B7 | ~~`src/handshake.c` never built or run on hardware~~ | CLEARED - builds with the real ARM toolchain (one stray `*/` fixed) and completed 100/100 handshakes per profile on the board, 2026-10-28 | - |
| B8 | ~~Board-to-PC Ethernet carries no frames~~ | CLEARED 2026-10-28 without an established cause - see "Network outage" below | - |

Only B2 and B6 are live. Both are small, and neither blocks WP5.

### Network outage 2026-10-21..28 (cause not established)

From 2026-10-21 every board-to-PC connection timed out (`ETIMEDOUT`, handshake `rc=-3`) although
the link negotiated 100 Mbps full duplex on both ends. It cleared before the 2026-10-28 run; what
changed was not recorded, so the root cause is unknown. An interim conclusion that the board's
Ethernet transmit path was damaged was wrong. What was measured, for next time:

- The PC's adapter counted 0 received bytes from the board (direct, through a router, and on a
  laptop), while the board's MAC MMC counter `tx_good` rose and the PHY (LAN8742A, MDIO address 0)
  read healthy: link up, auto-negotiation done, 0 symbol errors.
- Firmware was ruled out: same Ethernet code, DMA buffer placement and pin setup as the September
  build that worked, and the out-of-repo stock-Zephyr app `../stm32-eth-echo` failed the same way.
- Host changes in that window: a Windows 11 in-place upgrade on 2026-10-21 replaced the Realtek NIC
  driver with Microsoft's generic `rtcx21x64` 1.0.0.14 (2017); Realtek's 10.80.20.407 was then
  installed. Recorded in `docs/bench-setup.md`.
- Tools that came out of it: the `NET` / `PING` console diagnostics (T5.1.6) and `stm32-eth-echo`.

## Open decisions

| ID | Decision | Options | Recommendation |
|---|---|---|---|
| D1 | How to build the symlinked pqm4 schemes | A: build under WSL, flash and measure from Windows. B: resolve the ~1145 symlink stubs once so Windows builds everything | B - removes WSL from every future iteration, and the full matrix gets rebuilt many times |
| D2 | Firmware command loop now or after the first dataset | Now (unlocks runtime control and per-op energy) or later | Now, before WP2 - energy slicing depends on it |
| D3 | Cache configuration for the headline numbers | Cache off, cache on, or report both | Report both; cache off is comparable to the pqm4 literature, cache on is realistic |
| D4 | What "custom TLS stack" means concretely | A: integrate a standards-compliant PQC TLS (wolfSSL plus liboqs). B: a bespoke minimal handshake. C: bespoke, but shaped like TLS 1.3 - same flights, transcript hash, HKDF schedule, AEAD records | C - A displaces pqm4 and loses the optimized assembly O1-O3 depend on, while B produces numbers that transfer to nothing. C keeps pqm4, stays small enough to be correct, and its results are interpretable as TLS 1.3 costs |
| D5 | Transport for the handshake | TCP, or UDP now to head straight for DTLS | TCP first - it removes fragmentation from the variables while the protocol is being debugged. Large PQC flights over datagrams is a real result, but it belongs after M7, not during it |
| D6 | Certificate handling | Real X.509 with ML-DSA, or pre-provisioned raw public keys | Raw public keys first; X.509 parsing is a large, separate cost that would muddy the handshake figures. Add certificates later as an explicit measured increment |

## Risks

| Risk | Impact | Mitigation |
|---|---|---|
| Numbers taken from a wrongly flashed image | Plausible but wrong thesis results | Already mitigated: image identity is verified from the boot banner |
| Classical baselines measured against an unfairly slow Mbed TLS | O3 would overstate the benefit of migrating, and "PQC beats ECDSA" is the first claim a reviewer checks | Fixed in T1.5.8; re-measure and discard the pre-2026-09-23 classical rows |
| pqm4 is hand-written Cortex-M assembly, Mbed TLS is generic C at `-Os` | The comparison flatters PQC for a reason that has nothing to do with the algorithms | State it explicitly in the methodology, or level the optimisation settings |
| ML-DSA signing has a wide latency tail | A single mean would misrepresent it | Percentiles, CV and the distribution figure are already captured |
| Single board, single silicon revision | Limits generality | State it in threats to validity; record silicon revision per row |
| Losing raw data | Unreproducible results | Every run writes provenance, logs and archived config |
| A bespoke handshake is subtly wrong and nobody notices | Protocol results would be meaningless | Independent implementation on the host as an interop oracle (T5.4.2), plus negative tests that must fail closed (T5.4.5) |
| Network jitter and TCP retransmission pollute handshake latency | Latency figures become noise | Measure device compute cycles separately from wall clock; subtract the bare transport round trip (T5.1.4) |
| Peak RAM during a handshake exceeds what a real constrained device has | The conclusion would not generalize beyond this 1 MB board | Measure and report peak RAM explicitly (T5.5.4); discuss what it implies for smaller parts |
| WP5 is large and could crowd out the dissertation | Thesis unfinished | M5 (primitive dataset) already satisfies O1-O3 on its own; WP5 extends rather than replaces it, so it can be scoped down to a single security level if time runs short |

## Definition of done for a measured scheme

A scheme counts as complete only when all of these hold:

1. Its KAT or functional self-test passes on device.
2. All its operations are measured with the iteration count fixed by the protocol.
3. Cycles, latency, stack high-water, Flash and RAM footprint are recorded.
4. The run carries provenance: clock, cache state, flash wait states, silicon revision, toolchain
   and repository commit.
5. Energy per operation is recorded, or the row is explicitly marked as energy-pending.
6. The measurement was reproduced at least once in a separate run.

## Definition of done for the secure channel

The channel counts as complete only when all of these hold:

1. A handshake completes between the board and an INDEPENDENT host implementation, not just
   against code sharing the same assumptions.
2. Every negative test fails closed: tampered signature, wrong ciphertext, truncated flight.
3. Handshake latency, bytes on the wire, round trips, peak RAM and Flash footprint are recorded.
4. The same metrics exist for the classical counterpart, gathered the same way.
5. Energy per handshake is recorded, or explicitly marked pending.
6. The protocol specification is written down and its security caveats stated.

## Next actions

1. **Per-phase handshake timing (T5.3.6)** - split each `connect` into board compute (keygen,
   decap, verify, key schedule) and waiting on the network/PC, so T5.5.1 is measured rather than
   inferred from the primitive rows as in the 2026-10-28 table.
2. **Classical counterpart (T5.3.7)** - ECDHE-P256 + ECDSA-P256 (and RSA-2048) through the same
   state machine and wire format. Without it there is no O4 comparison, only PQC numbers.
3. **Host-server items T5.4.3-T5.4.5** - deterministic server RNG, per-flight byte counts and
   timing (feeds T5.5.2), and the rest of spec SS9's negative tests (wrong ciphertext, truncated
   flight, replayed record).
4. **Record layer (T5.3.3)** - the "exchange data" half of M7, and T5.5.7 throughput.
5. **Re-run the handshake on a cache-OFF build** and repeat the cache-ON run on another day, so the
   handshake rows meet the same definition of done as the primitives.
6. **Run the cache-OFF configuration** to finish M5. Cache-off is what compares with the
   Cortex-M4 literature, and the methodology asks for both. Same run, tick Caches OFF.
7. **Make wolfCrypt's memory visible** (T1.3.12) before any RAM figure goes in a chapter.
8. **Implement `PPK2Controller`** (WP2). This is the last piece of O2 and the only thing keeping
   M6 open. Doing it BEFORE re-running the matrix avoids running the whole matrix twice, since
   energy is captured per measured window alongside the cycles.
9. Capture the classical heap figure with `conf/mem-profile.conf` (T1.3.10).
10. Settle O4's scope against the thesis brief: the brief promises DTLS 1.3 + MQTT against a
   Mosquitto broker on a Raspberry Pi, while D4 commits to a bespoke TLS-1.3-shaped handshake over
   TCP with DTLS/MQTT demoted to extrapolation (T5.6.5). The October-February window is sized for
   one of those, not both, and the TRL 5 claim rests on whichever is chosen.

### Where this sits against the thesis timetable

The brief's summer window (July-September 2026) asked for cycles, RAM, Flash, energy and the
RSA/ECC comparison. Four of those five exist as of 2026-09-24; **energy is the one that does
not**, and it is the only reason the window does not close cleanly. Energy does not block WP5, so
it becomes a debt rather than a blocker - but the debt compounds, because repaying it means
running the matrix again.

Position: **TRL 4** - component validated in a laboratory environment, on the target silicon,
against official NIST vectors. TRL 5 needs the integrated chain, i.e. WP5.
