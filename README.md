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

**One image holds every scheme.** `-DIMAGE=<name>` selects which providers an image carries;
which algorithm and operation is measured is chosen at RUN time over the serial port, so
changing what you measure never needs a rebuild. Run from the repo root (`.` is the app dir).

| IMAGE | Contains |
|---|---|
| `unified` | pqm4 (all six schemes) + wolfCrypt + Mbed TLS PSA + TCP transport - the measurement instrument |
| `all` | pqm4 only |
| `classic` | Mbed TLS PSA only: RSA-2048 and ECDSA P-256 |
| `wolf-all` | wolfCrypt only |
| `net-test` | Ethernet and the bare TCP round trip |
| `kat` | Correctness only: NIST ACVP vectors plus classical known answers, scripted RNG |
| `ledtest` | Board bring-up light show, no crypto |

```powershell
# Board bring-up smoke test - flash this FIRST on a fresh board.
west build -b nucleo_h753zi . -p always -- -DIMAGE=ledtest

# The measurement image.
west build -b nucleo_h753zi . -d build/unified -p always -- -DIMAGE=unified

# Flash (SDK-bundled OpenOCD). Plain `west flash` uses the board default runner
# (stm32cubeprogrammer), which needs STM32CubeProgrammer installed.
west flash -d build/unified --runner openocd
```

After boot the board offers a command window, then either serves commands or runs its full
autorun sequence and idles - still listening, so the app can attach at any time:

```
# ready: send CMD within 3000 ms for command mode
ID / INFO / RUN <provider> <scheme> <op> [iters] / MEM / KAT / BYE
```

Bench results stream over the ST-Link VCP UART as a self-describing CSV - every row carries the
clock, cache and silicon state it was measured under, so a row is reproducible on its own:

```
# board: cpu=480000000 Hz icache=1(cfg 1) dcache=1(cfg 1) flash_ws=4 dev=0x450 rev=0x2003
kind,provider,scheme,op,cpu_hz,icache,dcache,flash_ws,rev,iters,min,mean,p50,p95,p99,max,cv_ppm,first,stack,rc,image,heap,warmup
OP,pqm4,ml-kem-768,keygen,480000000,1,1,4,8195,100,519140,521489,520377,...,6696,0,unified,,0
```

Read the VCP (115200 8N1) with the VS Code **Serial Monitor** extension or
`python -m serial.tools.miniterm <COMx> 115200`. For anything beyond a quick look, use the app.

## Host tooling: the PQC Bench app

`host/pqbench/` is the headless engine (build -> flash -> verify -> measure -> report) with two
front ends over it, so anything you can click stays scriptable.
Install once: `pip install -r host/requirements.txt`.

```powershell
python host/pq_bench_gui.py          # the desktop app
python scripts/build_app.py          # package it: dist/PQC-Bench/PQC-Bench.exe
```

The app walks through the work in order - **Home** (board, toolchain and what is built) ->
**Firmware** (build/flash, live log, footprint per component) -> **Verify** (NIST vectors on the
board) -> **Measure** (pick cells, live results) -> **Results** (tables, charts, report). Plus a
**Console** serial terminal, the **Transport server**, and **Settings**.

The same work, headlessly:

```powershell
python host/pq_bench.py doctor                       # tools, board, images
python host/pq_bench.py build --image unified --flash
python host/pq_bench.py verify --port COM4 --flash   # known-answer tests
python host/pq_bench.py measure --port COM4 --provider pqm4 --iterations 1000 --report
python host/pq_bench.py runs ; python host/pq_bench.py report --latest
```

Before measuring, the app asks the board `ID` and refuses to continue if it is not running the
image the plan names - measuring a stale image is the one failure that silently yields
plausible-but-wrong numbers. Results land in `results/<stamp>[-label]/` with `primitives.csv`,
`footprint.csv`, the full serial transcript, the archived `.config` and `zephyr.map`, and
`provenance.json` (west/git state, toolchain, device identity). Rows are written after every
board command, so a timeout or Stop still leaves the finished rows on disk.

The `energy_uj` / `avg_power_mw` columns exist but stay blank until the PPK2 work: the runner
brackets each measured window in a `PowerController` (`host/pqbench/power.py`), so adding energy
means implementing one class and nothing else changes.

Full detail: [`docs/host-app.md`](docs/host-app.md).

## Cache configurations (H7 methodology)

Measure both, per `../Plan_Bench_PQC_3luni.md`:
- **realistic** (real H7 use, default): caches on
- **deterministic** (comparable to Cortex-M4 literature): add `-DPQC_CACHE=off`, which layers
  `conf/cache-off.conf` and builds into `build/<image>-cacheoff`

In the app, tick both boxes under *Configurations* on the Measure page and each is built,
flashed and measured in turn. Every row records the cache state read from `SCB->CCR`, not from
Kconfig, so a row can never claim a configuration it was not measured under.

## Correctness validation (O1)

Correctness lives in its own image, `kat`, whose RNG is scripted - it replays fixed inputs and
never produces benchmark numbers:

- **NIST ACVP known-answer tests** for all six pqm4 schemes: ML-KEM key generation, encapsulation
  and decapsulation; ML-DSA key generation, signing (deterministic and hedged) and verification,
  including negative cases that must fail. Every field is byte-compared against NIST's expected
  answer and reported per scheme.
- **Classical known answers**: RFC 6979 deterministic ECDSA P-256 and RSA-2048 PKCS#1 v1.5,
  verified on the board against vectors generated on the PC.
- **Round-trip gates** run inside the measuring images too, before any scheme is benchmarked:
  KEM encap/decap agreement, and sign/verify plus a tamper-reject negative test. A scheme that
  fails its gate is reported and skipped rather than measured.

Run it from the app (Verify page) or with `python host/pq_bench.py verify --port COM4 --flash`.
The verdict, every checked field and the full transcript are saved as a run in `results/`.

## First-build caveats

pqm4 is pinned (see below) and `modules/pqm4_glue/CMakeLists.txt` is wired to that layout
(`crypto_kem/ml-kem-*/m4fspeed`, `crypto_sign/ml-dsa-*/m4f`, `common/keccakf1600.S`, and
`mupq/common/fips202.c` from the pqm4 `mupq` submodule). If you bump the pqm4 pin and a path moves,
the CMake fails with the expected path. Set `CONFIG_PQM4_GLUE_LOWRAM=y` to use pqm4's low-RAM
`m4fstack` variant (e.g. if ML-DSA-87 overflows the stack); pqm4 ships no portable-C fallback.

The classical baselines use Zephyr 4.4's PSA crypto model (`conf/mbedtls.conf`, `PSA_WANT_*`);
the legacy `CONFIG_MBEDTLS_*_C` symbols no longer exist and must not be reintroduced.

## Pinned revisions

- Zephyr: `v4.4.0` line (4.4.99), Zephyr SDK `1.0.1` (`west.yml` / `zephyr/SDK_VERSION`).
- pqm4: `cc2c1b992b602d285bd15991a566d5f17b34c1fa` (pinned in `west.yml`; bump deliberately).
