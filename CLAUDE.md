# CLAUDE.md - pqc-cortexm-bench

Context for any Claude session working in this folder. Read this first.

## What this project is

Master's thesis work: **implement and benchmark NIST post-quantum cryptography (PQC) on a
resource-constrained ARM Cortex-M IoT device, and compare it head-to-head with classical
RSA/ECDSA.** This folder (`pqc-cortexm-bench`) is the **benchmarking workbench**.

- Student: Andrisoaie Marian - Master, year I.
- Thesis brief: `../../Doc/Problema_4_Tema_Disertatie_TRL.docx` (a copy also sits in `docs/`)
- Bare-metal 3-month bench plan (superseded as the *base platform*, still valid for the
  measurement methodology / energy / plots): `../../Doc/Plan_Bench_PQC_3luni.md`
- Approved plan for this Zephyr re-base: `~/.claude/plans/enumerated-weaving-sphinx.md`

### Algorithms under comparison
- **ML-KEM** (Kyber) - key encapsulation - levels **512 / 768 / 1024**.
- **ML-DSA** (Dilithium) - digital signatures - levels **44 / 65 / 87**.
- **RSA-2048** and **ECDSA P-256** - classical baselines (the "cost of transition" reference).

### Thesis objectives (scope for THIS phase = O1-O4)
- **O1** implement ML-KEM + ML-DSA from **pqm4**, validate with NIST KAT vectors.
- **O2** benchmark each op (KeyGen/Encap/Decap, Sign/Verify): CPU cycles, latency, RAM stack/heap,
  Flash, energy/op.
- **O3** compare directly with RSA-2048 / ECDSA P-256 on the same board.
- **O4** secure channel over Ethernet: a PQC handshake against a host server, then DTLS 1.3 / MQTT.
  This is the integration goal (WBS WP5) - the primitive benchmarks are the instrument, not the end.
- Later (not now): O5 QRNG study, O6 side-channel.

`WBS.md` is the authority on what is actually done; this file describes how the work is arranged.

## Base platform & the hard architectural rule

**Base platform = Zephyr RTOS**, using the **T2 "workspace / star" application topology**: this repo
is the manifest repo (`west.yml` at its root, `self: path: pqc-cortexm-bench`) and the west topdir is
its PARENT, so the pinned upstream projects are pulled as this repo's SIBLINGS. Set up with
`west init -l pqc-cortexm-bench` from the workspace dir + `west update`. Clone the repo under that
exact name so the directory and `self: path:` agree.

The manifest used to live in `manifest/` for a while, when the workspace was in-tree (repo root ==
topdir): a root manifest then made west register the topdir as a project, Zephyr scanned it as a
module, found `<root>/zephyr/Kconfig` and died with "recursive source of zephyr/Kconfig". Under T2
this repo contains no `zephyr/`, so the workaround is unnecessary - and it was also what blocked T2,
since `west init -l <dir>` makes the PARENT of the manifest directory the topdir. The legacy in-tree
layout still builds: both the CMake build and the host app resolve the topdir by walking up to the
nearest `.west/`. See the README for the migration.

> **HARD RULE - never edit `../zephyr`, `../pqm4` or `../wolfssl`.**
> They are pinned upstream `west` projects, pulled untouched, and under T2 they are not inside this
> repo at all. **ALL of my code lives in this repo's own tracked files.** This keeps upstream
> pristine and makes my part fully replaceable. Verify from the topdir with `git -C zephyr status`,
> `git -C wolfssl status`, `git -C pqm4 status` -> no changes.
>
> Exception: `build/` and `results/` DO live inside this repo - the host app resolves both against
> the repo root, not the topdir.

- **Board:** `nucleo_h753zi` (STM32H753ZI, Cortex-M7 @ 480 MHz, 2 MB Flash / 1 MB SRAM).
  Has CRYP/HASH accelerators (AES/hash) but **no public-key accelerator** -> RSA/ECDSA run in
  software, which is the fair comparison against software PQC.
- **Host:** Windows 11 (in-place upgraded from Windows 10 on 2026-10-21 - see
  `docs/bench-setup.md`), built **natively** (not WSL) from the topdir's `.venv`; Zephyr SDK 1.0.1
  via `west sdk install -t arm-zephyr-eabi`. WSL2 also works but is not what these builds use (on
  this PC it is installed but cannot mount C:, and there is no native gcc, so
  `scripts/check.py --only ctest` cannot run here).

## PQC source strategy (decided)

**Primary = pqm4 optimized C + Cortex-M4 assembly**, **vendored** into `modules/pqc_core/` and
built by the Zephyr module `modules/pqm4_glue`. Two more providers are measured alongside it for
comparison: **wolfCrypt** (`src/wolf_bench.c`, needs the gitignored `wolfssl/` checkout) and
**Mbed TLS PSA** (`src/baseline_classic.c`, the RSA-2048 / ECDSA P-256 baselines). Do **not**
promote Zephyr's built-in PSA PQC to primary - as of mid-2026 mainline Zephyr's Mbed TLS backend
does not reliably ship ML-KEM. The **KAT correctness oracle is host-side**; the board replays
official NIST ACVP vectors in the `kat` image.

### The vendored tree (`modules/pqc_core/`)
pqm4 is a harness, not a library, and upstream expresses shared code as ~1145 git symlinks that do
not survive a native-Windows checkout. `modules/pqc_core/vendor.py` resolves every symlink into a
real file and records a SHA-256 per file in `UPSTREAM.md`, so the tree stays **byte-identical to
upstream** while being buildable anywhere. It is **tracked** - it is what makes a clone
self-contained (no pqm4 checkout needed to build). `scripts/check.py` verifies the hashes.
`pqm4/` is pulled only to regenerate it.

### The glue contract
pqm4 sources need a small platform contract normally supplied by pqm4's own Makefile/HAL.
`modules/pqm4_glue` supplies Zephyr-native versions:

| pqm4 expects | Provided by glue |
|---|---|
| `randombytes(uint8_t*, size_t)` | `randombytes.c` -> Zephyr CSPRNG / STM32 TRNG; swapped for scripted RNGs in the `kat` image (`randombytes_kat.c`, `randombytes_nistkat.c`, SURF) |
| `hal_get_time()` / cycles | `hal_zephyr.c` -> DWT `CYCCNT` (overflow-guarded) |
| `hal_send_str()` | `hal_zephyr.c` -> `printk` |
| `<hal.h>` | `include/hal.h` in the glue module |
| Keccak / `fips202` | compiled from `modules/pqc_core/src/common/` |
| one scheme per image | **no longer true.** Every scheme is namespaced at compile time by generated rename headers (`gen/*_syms.h`, applied with `-include`), so all six link into one image and are picked at run time through `gen/pqc_registry.h` |

## Layout

Tracked (mine). Everything beside this repo in the topdir is west-pulled and outside git entirely.

```
<workspace>/                 <- west topdir (.west/); zephyr/ wolfssl/ pqm4/ modules/ live HERE
pqc-cortexm-bench/           <- this repo == manifest repo, a sibling of those
  west.yml                   <- pins zephyr, wolfssl, pqm4; self: path: pqc-cortexm-bench
  CMakeLists.txt             <- reads images.json, layers conf/ fragments per feature
  prj.conf, Kconfig          <- base config; bench/command-loop knobs (in the boot banner)
  images.json                <- the image catalog: features, conf fragments, sources
  boards/nucleo_h753zi.{conf,overlay}
  conf/                      <- cache-off, kat, mbedtls, net, wolfssl, handshake, debug fragments
  src/
    main.c command.c fault.c          <- boot, run-time command loop, fault reporting
    bench.c bench_stats.c             <- the measurement harness and statistics
    bench_provider.h image_features.h <- provider dispatch, per-image feature flags
    pqm4_bench.c wolf_bench.c baseline_classic.c   <- the three crypto providers
    kat_classic.c kat/                <- known-answer tests and vectors
    net_bench.c net_diag.c rng_bench.c led_play.c  <- transport rows, NET/PING diagnostics
    handshake.c handshake_wire.c handshake_crypto.c <- WP5 client (docs/wp5-protocol-spec.md)
  modules/pqm4_glue/         <- glue module (zephyr/module.yml, CMakeLists.txt, Kconfig,
                                pqc_glue.c, hal_zephyr.c, randombytes*.c, include/)
  modules/pqc_core/          <- VENDORED pqm4 + generated rename headers + vendor.py
  host/                      <- pqbench engine, CLI, GUI, host/tests; echo_server.py and
                                handshake_server.py (WP5 server, pqbench/handshake_*.py)
  tools/                     <- generators, force-added (gitignored dir): gen_classic_kat.py,
                                gen_handshake_keys.py
  scripts/{check.py,build_app.py}, tests/host_c/, docs/, start_gui.bat
```

`../stm32-eth-echo/` (beside this repo in the topdir, NOT tracked here) is a minimal stock-Zephyr
Ethernet echo app used to isolate board/network faults from this project's code.

## Build / flash / bench (native Windows, from the repo root)

```powershell
west build -b nucleo_h753zi . -d build/unified -p always -- -DIMAGE=unified
west flash -d build/unified --runner openocd
```

`-DIMAGE` selects which **providers** an image carries; which scheme and operation gets measured is
chosen at RUN time over the serial port, so changing what you measure never needs a rebuild.
Images (canonical list in `images.json`): `unified` (default - pqm4 + wolfCrypt + PSA + TCP),
`all` (pqm4 only), `classic` (PSA only), `wolf-all`, `net-test`, `kat`, `ledtest`,
`handshake-test` (pqm4 + TCP + the WP5 handshake client).
`-DSCHEME=` is **removed**; CMake fails with a message pointing at `-DIMAGE`.

Console commands: `ID INFO MEM RUN ALL KAT BYE`, plus `NET` / `PING <ip> [count]` in images with
the `net` feature (network diagnostics, see `docs/bench-setup.md`). The handshake rows need the
host handshake server (`python host/handshake_server.py` or the GUI "Handshake server" page) on
port 5001 instead of the echo server.

Drive it from the host app rather than by hand: `python host/pq_bench.py doctor|build|verify|measure`,
or `python host/pq_bench_gui.py`. See `docs/host-app.md`.

## Conventions & gotchas
- **ASCII-only files (HARD RULE).** Every file I own - source (`.c/.h`), build (`CMakeLists.txt`,
  `Kconfig`, `prj.conf`, `.overlay`), YAML, and docs (`.md`) - must contain only 7-bit ASCII
  (bytes 0x00-0x7F). No Unicode "special" characters: em/en dashes (use `-`), arrows (use `->`),
  box-drawing (draw trees with plain indentation), section signs (use `sec.`), curly quotes, or
  diacritics (write the author name as `Andrisoaie`, matching the git identity). This keeps sources
  portable across the Windows/WSL toolchain and avoids compiler encoding warnings. Verify with:
  `git ls-files -z | xargs -0 grep -lP '[^\x00-\x7F]' | grep -v modules/pqc_core/src/`
  -> must print nothing. `python scripts/check.py` runs this and the rest of the checks.
  **Exception: `modules/pqc_core/src/` is vendored upstream code, not mine.** Those files are
  byte-identical to pqm4 (SHA-256 of each is recorded in `modules/pqc_core/UPSTREAM.md`) and a
  few carry non-ASCII in paper citations. Editing them to satisfy this rule would destroy the
  byte-identical provenance claim, so they are excluded from the check instead.
- **C style is documented in `docs/coding-style.md`** and is NOT Zephyr's: `camelCase` functions,
  `PascalCase` types, banner comment blocks, MISRA-informed with a deviation table. Layout is
  enforced by `.clang-format`, which is the authority: **3 spaces, never a tab, 120 columns**
  (not the tabs-at-8 / 80-column rule this file used to state). File-scope statics are prefixed
  per module (`bench_`, `baseline_`, `command_`), matching the surrounding file. It deliberately differs from Zephyr and pqm4 so a
  reader can tell the three bodies of code apart. Identifiers fixed by an external contract
  (`randombytes`, `hal_*`, `crypto_kem_*`, `crypto_sign_*`) keep their upstream spelling.
- Every image carries every scheme; selection is at run time. Symbol clashes are avoided by the
  generated rename headers in `modules/pqc_core/gen/`, and dispatch goes through `pqc_registry.h`.
- DWT `CYCCNT` is 32-bit: guard overflow on long ops (ML-DSA KeyGen at 480 MHz).
- Keep the trigger-GPIO toggle (PC8) around each measured op - it is the seam for PPK2 energy and
  later side-channel work.
- Measure two cache configs on H7 (cache OFF = deterministic/comparable to M4 literature; cache ON =
  realistic) - `-DPQC_CACHE=off` layers `conf/cache-off.conf`. Every row records the cache state
  read from `SCB->CCR`, not from Kconfig, so a row cannot claim a config it was not measured under.
- **One `west build` at a time.** Two concurrent builds on this workspace corrupt the generated
  linker script (duplicated `eth_stm32` NOLOAD section) -> "cannot move location counter backwards".
- Before measuring, the host asks the board `ID` and refuses to run if the flashed image is not the
  one the plan names. Measuring a stale image is the failure mode that silently produces
  plausible-but-wrong numbers.
