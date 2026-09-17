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
| O1 | Implement ML-KEM + ML-DSA from pqm4, validate with NIST KAT | now | `[~]` 1 of 6 schemes validated |
| O2 | Benchmark per op: cycles, latency, RAM, Flash, energy | now | `[~]` speed+memory path done, energy pending |
| O3 | Compare directly with RSA-2048 / ECDSA P-256 | now | `[~]` builds, never executed on device |
| O4 | Secure channel over Ethernet: PQC handshake against a host server, then DTLS 1.3 / MQTT | now (WP5) | `[ ]` |
| O5 | QRNG study | later | `[ ]` |
| O6 | Side-channel analysis | later | `[ ]` |

## Status at a glance

| WP | Scope | Status |
|---|---|---|
| WP1 | Firmware: Zephyr + pqm4 + bench harness | `[~]` core done; command loop and full scheme matrix open |
| WP2 | Energy measurement with PPK2 | `[!]` deferred - hardware not yet owned; software seam in place |
| WP3 | Windows host application | `[~]` engine + CLI + GUI written; GUI runtime unverified |
| WP4 | Benchmark suite and dissertation | `[ ]` not started |
| WP5 | PQC secure channel over Ethernet (device plus host server) | `[ ]` not started - the integration goal |
| WP6 | Optional depth studies | `[ ]` not started, none blocking |

## Milestones

| ID | Milestone | Exit criteria | Status |
|---|---|---|---|
| M0 | Platform bring-up | Zephyr builds and flashes; LED test runs on board | `[x]` |
| M1 | First PQC scheme validated | ML-KEM-768 passes the official NIST ACVP KAT on device | `[x]` |
| M2 | Measurement harness credible | Self-describing rows, percentiles, CV, real stack figure, DWT selftest | `[x]` |
| M3 | Host app usable end-to-end | One full run driven from the GUI produces a report | `[~]` |
| M4 | Full scheme matrix builds | All 8 schemes produce a flashable image | `[!]` |
| M5 | Complete speed + memory dataset | All 8 schemes x their ops measured and validated (O2 partial, O3) | `[ ]` |
| M6 | Energy dataset | Energy per op for all schemes (O2 complete) | `[!]` |
| M7 | First PQC handshake | Board and host server complete a post-quantum handshake over Ethernet and exchange data | `[ ]` |
| M8 | Handshake dataset | Handshake metrics for PQC and classical across security levels (O4) | `[ ]` |
| M9 | Thesis chapters | Tables, figures and written analysis for O1-O4 | `[ ]` |

M3 and M4 are independent and can proceed in parallel. M5 needs both. M6 needs M5 plus hardware.
M7 depends on M4 for the schemes it exercises, but its transport spike (T5.1.3) can be done at any
time and should be done early - Ethernet bring-up is the least predictable part of WP5.

---

## WP1 - Firmware

One firmware image carries every scheme, selected with `-DIMAGE=` (see `images.json`); the scheme
and operation to measure are chosen at run time over the serial port. pqm4 schemes share symbol
names, so they are namespaced at compile time by the generated rename headers in
`modules/pqc_core/gen/`. Code lives in `src/`, `modules/pqm4_glue/` and the vendored
`modules/pqc_core/`; `zephyr/`, `wolfssl/` and `pqm4/` stay untouched.

### WP1.1 Platform (done)

- `[x]` T1.1.1 Zephyr 4.4 in-tree west workspace, native Windows, SDK 1.0.1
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
- `[ ]` T1.2.4 KAT for ML-KEM-512 and ML-KEM-1024 (needs M4)
- `[ ]` T1.2.5 KAT for ML-DSA-44/65/87 (needs M4; ML-DSA KAT also needs the signing seed path)
- `[ ]` T1.2.6 Known-answer or interop check for RSA-2048 and ECDSA-P256

### WP1.3 Measurement harness (O2)

- `[x]` T1.3.1 DWT CYCCNT cycle counting with 32-bit wrap handling
- `[x]` T1.3.2 Self-describing CSV rows: clock, cache state, flash wait states, silicon revision
- `[x]` T1.3.3 Cache state read from `SCB->CCR` rather than Kconfig, with a mismatch warning
- `[x]` T1.3.4 Statistics: min, mean, p50, p95, p99, max, coefficient of variation
- `[x]` T1.3.5 Cold-cache first iteration reported separately, never averaged away
- `[x]` T1.3.6 Stack high-water via `k_thread_stack_space_get`
- `[x]` T1.3.7 DWT selftest so a dead cycle counter is caught before a whole run of zeros
- `[x]` T1.3.8 Trigger GPIO toggled around each measured op (reused by WP2 and O6)
- `[ ]` T1.3.9 Flash and RAM footprint per scheme captured from the map file into the results
- `[ ]` T1.3.10 Heap usage figure for the classical schemes (Mbed TLS heap is sized 98 KB)

### WP1.4 Runtime command loop

The current image autoruns its benchmark at boot. A small UART command loop makes operation
and iteration count runtime-selectable, which is what the GUI controls need and what per-op
energy windows require.

- `[ ]` T1.4.1 Define the protocol: `ID`, `INFO`, `RUN <op> <iters>`, `MEM`, `KAT`
- `[ ]` T1.4.2 Implement the loop in `src/main.c`, keeping autorun as a fallback mode
- `[ ]` T1.4.3 Make `BENCH_ITERS` a runtime parameter rather than a compile-time constant
- `[ ]` T1.4.4 Update `DeviceController.run_capture` to drive commands instead of waiting for boot
- `[ ]` T1.4.5 Emit explicit per-op trigger markers so WP2 can slice energy per operation

### WP1.5 Full scheme coverage

- `[x]` T1.5.1 ML-KEM-768 builds and runs
- `[!]` T1.5.2 ML-KEM-512, ML-KEM-1024, ML-DSA-44/65/87 - blocked on the pqm4 symlink problem
- `[~]` T1.5.3 RSA-2048 via PSA Crypto - builds, never executed on device
- `[~]` T1.5.4 ECDSA-P256 via PSA Crypto - builds, never executed on device
- `[ ]` T1.5.5 Confirm PSA RNG seeds correctly from the STM32 TRNG at runtime
- `[ ]` T1.5.6 Decide and apply the symlink fix (see Decision D1)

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
- `[ ]` T3.3.6 Install PySide6 and verify the window actually renders and behaves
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

- `[ ]` T5.1.1 Enable Zephyr networking and the STM32 Ethernet driver on the board
- `[ ]` T5.1.2 Static IP configuration, so runs are reproducible and free of DHCP timing noise
- `[ ]` T5.1.3 Plain TCP echo between board and host as a spike, proving the link before any crypto
- `[ ]` T5.1.4 Measure the bare transport round trip, so handshake figures can be reported net of it
- `[ ]` T5.1.5 Record the Flash and RAM cost of the network stack alone - it is far from free

### WP5.2 Protocol design

- `[ ]` T5.2.1 Settle Decision D4 and write the protocol specification down before coding
- `[ ]` T5.2.2 Define the message flights, wire format and length fields
- `[ ]` T5.2.3 Define the key schedule: transcript hash, HKDF-SHA256 derivation, traffic keys
- `[ ]` T5.2.4 Define authentication: ML-DSA signature over the transcript, with a certificate or a
      pre-provisioned public key
- `[ ]` T5.2.5 Define the record layer: AES-GCM, nonce construction, sequence numbers
- `[ ]` T5.2.6 Define the classical counterpart protocol so the comparison is like for like
- `[ ]` T5.2.7 State the security caveats explicitly: no downgrade protection, no resumption, no
      formal analysis, not interoperable with real TLS

### WP5.3 Device implementation

- `[ ]` T5.3.1 Handshake state machine on the board
- `[ ]` T5.3.2 Wire it to the pqm4 glue for ML-KEM and ML-DSA
- `[ ]` T5.3.3 Record layer using the STM32 CRYP AES accelerator where available
- `[ ]` T5.3.4 Static buffer sizing for the largest scheme (an ML-DSA-87 signature is 4627 bytes)
- `[ ]` T5.3.5 Handle handshake messages spanning several TCP segments
- `[ ]` T5.3.6 Instrument each handshake phase with the existing cycle counter and trigger GPIO
- `[ ]` T5.3.7 Classical variant of the same state machine (ECDHE-P256 with ECDSA-P256, and RSA-2048)

### WP5.4 Host server

- `[ ]` T5.4.1 Python server speaking the same protocol, reusing the existing host tooling
- `[ ]` T5.4.2 Independent PQC implementation on the host (liboqs or PQClean) so the server doubles
      as an interop oracle - a handshake that completes against an independent implementation is
      strong evidence that the device side is correct
- `[ ]` T5.4.3 Deterministic test mode with fixed seeds, for reproducible transcripts
- `[ ]` T5.4.4 Capture per-flight byte counts and timing on the server side
- `[ ]` T5.4.5 Negative tests: tampered signature, wrong ciphertext, truncated flight, replayed
      record - every one must fail closed
- `[ ]` T5.4.6 Surface the server in the host application as a tab or a subcommand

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
D1 symlink decision -> M4 all schemes build -> M5 full dataset -----+
                                                    ^               |
PySide6 install -> M3 app verified end-to-end ------+               |
                                                    ^               v
PPK2 purchase -> WP2 -> M6 energy dataset ----------+     M9 thesis chapters
                                                                    ^
D4 protocol decision -> WP5.2 spec -> WP5.3/5.4 -> M7 handshake ----+
        ^                                             |
T5.1.3 Ethernet spike ------------------------------->+  -> M8 handshake dataset
```

Two independent chains feed the thesis: the primitive dataset (D1 is its gate) and the secure
channel (D4 is its gate). The symlink decision remains the single highest-value unblock, because
it gates five of eight schemes for BOTH chains - WP5 needs working ML-DSA images just as much as
WP5 needs ML-KEM ones.

The Ethernet spike (T5.1.3) is the cheapest way to de-risk WP5 and does not depend on anything
else. Doing it early converts the largest unknown in the project into a known.

## Blockers

| ID | Blocker | Effect | Way out |
|---|---|---|---|
| B1 | pqm4 sources are unresolved git symlinks on native Windows | 5 of 8 schemes cannot build | Decision D1 |
| B2 | PPK2 not yet owned | No energy data (O2 incomplete) | Purchase; software seam is ready |
| B3 | PySide6 not installed | GUI cannot be verified | `pip install PySide6` |
| B4 | Board not connected during recent sessions | Nothing can be measured | Connect ST-LINK USB |
| B5 | Iterations fixed at build time | GUI iteration control is inert | T1.4.3 |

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
| Classical baselines have never executed | O3 could collapse late | Run them early; verify PSA RNG seeding (T1.5.5) |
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

1. Connect the board and push one ML-KEM-768 run through the GUI end to end (closes M3, B3, B4).
2. Resolve D1 and get all eight schemes building (unblocks M4, and both critical-path chains).
3. Execute the classical baselines on device for the first time (de-risks O3, T1.5.5).
4. Run the Ethernet spike, T5.1.3: a plain TCP echo between board and host, no crypto. It is
   cheap, depends on nothing, and turns the biggest remaining unknown in the project into a
   known quantity.
