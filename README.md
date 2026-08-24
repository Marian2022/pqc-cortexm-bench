# pqc-cortexm-bench

Zephyr-based benchmark workbench comparing **NIST PQC (ML-KEM, ML-DSA from pqm4)** against
**RSA-2048 / ECDSA P-256** on **NUCLEO-H753ZI** (Cortex-M7 @ 480 MHz).

Master's thesis (Andrisoaie Marian) - objectives O1 (implement + KAT-validate PQC), O2 (benchmark
cycles/RAM/Flash/energy), O3 (classical comparison). See [`CLAUDE.md`](CLAUDE.md) for full context.

## Architecture (T2 workspace / star topology)

This repo is the **west manifest repo** and holds **all** project code. Zephyr and pqm4 are pulled
**untouched** as pinned upstream `west` projects. The `modules/pqm4_glue` module compiles selected
files out of the untouched pqm4 tree and supplies a Zephyr-native HAL (RNG, DWT timing, output).

> **Hard rule:** never edit `zephyr/` or `pqm4/`. All changes live in this repo's own files
> (`src/`, `boards/`, `modules/pqm4_glue/`, `CMakeLists.txt`, `prj.conf`, `west.yml`).

This repo is initialized **in-tree**: the repo root is also the `west` workspace topdir, so the
pinned upstream projects are pulled as subdirectories here (all `west`-managed and `.gitignore`d).

```
pqc-cortexm-bench/    <- this repo == manifest repo == west topdir
  CMakeLists.txt, prj.conf, west.yml, src/, boards/   <- my app code
  modules/pqm4_glue/  <- my glue module (tracked)
  zephyr/             <- pinned upstream, untouched  (west-pulled, gitignored)
  pqm4/               <- pinned upstream, untouched  (west-pulled, gitignored)
  modules/...         <- Zephyr's own modules (hal_stm32, cmsis, mbedtls), gitignored
  bootloader/ tools/  <- west-pulled, gitignored
```

## Prerequisites

Verified on **native Windows** with a Python virtualenv (WSL2 / Ubuntu also works - follow Zephyr's
Getting Started there instead). Into an activated venv:

- `pip install west` and this repo's host tools: `pip install -r requirements.txt`.
- CMake + Ninja: `pip install cmake ninja` (or system installs).
- Zephyr SDK **1.0.1** (matches `zephyr/SDK_VERSION`) - installed in step 3 below.
- A flash tool for the on-board ST-Link: the Zephyr SDK bundles **OpenOCD** (what these docs use).
  ST's STM32CubeProgrammer also works and is the board's default runner.

## Set up the workspace (from zero)

All commands run from the **repo root** (which is the west workspace topdir). Activate the venv first.

```powershell
# 1) Initialize west in-tree against this repo's own manifest (west.yml at the root),
#    then pull untouched zephyr + pqm4 (with submodules) into subdirectories here.
west init -l .
west update

# 2) Install Zephyr's OWN Python build deps (jsonschema, pyelftools, ...), now that zephyr/ exists.
#    This is separate from requirements.txt and only possible after `west update`.
pip install -r zephyr/scripts/requirements.txt

# 3) Install the matching ARM toolchain (Zephyr SDK 1.0.1, ARM only, ~1 GB).
west sdk install -t arm-zephyr-eabi

# 4) Confirm the upstream trees are pristine (hard rule).
git -C zephyr status && git -C pqm4 status          # must show no changes
```

> `west sdk install` downloads from `release-assets.githubusercontent.com` (a CDN host distinct from
> github.com); a DNS/proxy that only allows github.com will fail there.

## Build, flash, benchmark

One firmware image = one scheme (selected via `-DSCHEME`, pqm4 convention). Run from the repo root;
the app source dir is the current directory (`.`). `-p` forces a pristine rebuild - always use it
when changing `-DSCHEME`.

```powershell
# Board bring-up smoke test (no crypto): light play across LD1 green / LD2 yellow / LD3 red.
# Flash this FIRST on a fresh board - if the LEDs dance, the toolchain, flash, clock tree, and
# scheduler all work, so bench numbers can be trusted.
west build -b nucleo_h753zi . -p -- -DSCHEME=ledtest

# PQC - ML-KEM / ML-DSA at any level
west build -b nucleo_h753zi . -p -- -DSCHEME=ml-kem-768

# Flash (SDK-bundled OpenOCD). Plain `west flash` uses the board default runner
# (stm32cubeprogrammer), which needs STM32CubeProgrammer installed.
west flash --runner openocd
```

Valid `SCHEME`: `ledtest`, `ml-kem-512|768|1024`, `ml-dsa-44|65|87`, `rsa-2048`, `ecdsa-p256`.
(`rsa-2048` / `ecdsa-p256` do not build yet - see First-build caveats.)

Each crypto image self-tests before benchmarking and prints `SELFTEST PASS/FAIL` (see O1 below).
Bench results then stream over the ST-Link VCP UART as a self-describing CSV - every row carries
the clock, cache and silicon state it was measured under, so a row is reproducible on its own:

```
# board: cpu=480000000 Hz icache=1(cfg 1) dcache=1(cfg 1) flash_ws=2 dev=0x450 rev=0x2003
kind,scheme,op,cpu_hz,icache,dcache,flash_ws,rev,iters,min,mean,p50,p95,p99,max,cv_ppm,first,stack,rc
OP,ml-kem-768,keygen,480000000,1,1,2,8195,100,519140,521489,520377,...,6696,0
```

Read the VCP (115200 8N1) with the VS Code **Serial Monitor** extension
(`ms-vscode.vscode-serial-monitor`) or `python -m serial.tools.miniterm <COMx> 115200`. The VCP and
the SWD flash channel are independent, so you can keep the monitor open across `west flash`. For
anything beyond a single image, use the host tooling below instead of copy-pasting the console.

## Host tooling: automated sweeps and reports

`host/pqbench/` is the headless benchmark engine (build -> flash -> capture -> parse -> report),
with two front ends over it - a CLI and a Qt GUI - so anything you can click stays scriptable.
Install once: `pip install -r host/requirements.txt`.

```powershell
python host/pq_bench_gui.py                      # the GUI (needs PySide6)
```

Four tabs: **Configuration** (pick algorithms, operations, serial port) -> **Run Tests** (test
matrix, live device log, progress, stop) -> **Results** (table + export CSV/JSON + generate report)
-> **Settings** (board, west, flash runner, timeout).

The same runs, headlessly:

```powershell
python host/pq_bench.py list                     # the scheme catalog (ops, sizes, WSL-only flags)
python host/pq_bench.py plan --native            # preview the matrix - no board needed
python host/pq_bench.py run --port COM4 --native --report
python host/pq_bench.py report                   # (re)build report.md + tables/ + figures/
```

`run` builds and flashes each image in turn, captures its autorun output, and **verifies the boot
banner reports the scheme that was requested** - measuring a stale image is the one failure that
silently yields plausible-but-wrong numbers. Results land in `results/primitives-<stamp>/`
(`primitives.csv`, `primitives.json`, per-scheme `.log`, archived `.config` + `zephyr.map`, and
`provenance.json` with the west/git state). Add `--no-build` to reuse existing `build/<scheme>`
dirs, `--no-flash` to measure the image already on the board.

The `energy_uj` / `avg_power_mw` columns exist but stay blank until the PPK2 work: the engine
brackets every measured window in a `PowerController` (`host/pqbench/power.py`), so adding energy
means implementing one class and nothing else changes.

Note: every scheme now builds on native Windows. `modules/pqc_core` vendors the pqm4 sources with
all 258 symlinks resolved into real files, so the git-symlink problem that used to force a WSL
build is gone (see `modules/pqc_core/UPSTREAM.md` for provenance and per-file hashes). Build one
scheme with `-DSCHEME=ml-kem-768`, or all six PQC schemes into a single image with `-DSCHEME=all`,
where they are selected at run time.

## Cache configurations (H7 methodology)

Measure both, per `../Plan_Bench_PQC_3luni.md`:
- **deterministic** (comparable to Cortex-M4 literature): set `CONFIG_ICACHE=n`, `CONFIG_DCACHE=n`
- **realistic** (real H7 use, default): both `=y`

Edit `boards/nucleo_h753zi.conf`.

## Correctness validation (O1)

Every crypto image validates before benchmarking (`main.c` gates the bench on it):

- **Round-trip self-test** (`pqc_selftest()` in `modules/pqm4_glue/pqc_glue.c`): KEM
  keypair -> encap -> decap with shared-secret agreement; SIGN sign -> verify plus a tamper-reject
  negative test. Prints `SELFTEST PASS/FAIL`. No determinism required.
- **NIST KAT** (build with `-DCONFIG_PQM4_GLUE_KAT=y`): swaps in a deterministic PRNG, replays
  pqm4's own testvectors sequence, SHAKE256-hashes the stream, and prints a digest to compare
  against pqm4's `testvectors-host` on the PC. Full workflow in [`src/kat/README.md`](src/kat/README.md).

## First-build caveats

pqm4 is pinned (see below) and `modules/pqm4_glue/CMakeLists.txt` is wired to that layout
(`crypto_kem/ml-kem-*/m4fspeed`, `crypto_sign/ml-dsa-*/m4f`, `common/keccakf1600.S`, and
`mupq/common/fips202.c` from the pqm4 `mupq` submodule). If you bump the pqm4 pin and a path moves,
the CMake fails with the expected path. Set `CONFIG_PQM4_GLUE_LOWRAM=y` to use pqm4's low-RAM
`m4fstack` variant (e.g. if ML-DSA-87 overflows the stack); pqm4 ships no portable-C fallback.

**Classical baselines do not build yet.** `rsa-2048` / `ecdsa-p256` need their Mbed TLS
configuration reworked for Zephyr 4.4's PSA crypto model (the legacy `CONFIG_MBEDTLS_*_C` symbols no
longer exist), and `src/baseline_classic.c` likely ported to the PSA API - an O3 follow-up.

## Pinned revisions

- Zephyr: `v4.4.0` line (4.4.99), Zephyr SDK `1.0.1` (`west.yml` / `zephyr/SDK_VERSION`).
- pqm4: `cc2c1b992b602d285bd15991a566d5f17b34c1fa` (pinned in `west.yml`; bump deliberately).
