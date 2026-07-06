# pqc-cortexm-bench

Zephyr-based benchmark workbench comparing **NIST PQC (ML-KEM, ML-DSA from pqm4)** against
**RSA-2048 / ECDSA P-256** on **NUCLEO-H753ZI** (Cortex-M7 @ 480 MHz).

Master's thesis (Andrisoaie Marian) - objectives O1 (implement + KAT-validate PQC), O2 (benchmark
cycles/RAM/Flash/energy), O3 (classical comparison). See [`CLAUDE.md`](CLAUDE.md) for full context.

## Architecture (T2 workspace / star topology)

This repo is the **west manifest repo** and holds **all** project code. Zephyr and pqm4 are pulled
**untouched** as pinned upstream `west` projects. The `modules/pqm4_glue` module compiles selected
files out of the untouched pqm4 tree and supplies a Zephyr-native HAL (RNG, DWT timing, output).

> **Hard rule:** never edit `../zephyr` or `../pqm4`. All changes live in `pqc-cortexm-bench/`.

```
<workspace>/
  pqc-cortexm-bench/  <- this repo (manifest)
  zephyr/             <- pinned upstream, untouched
  pqm4/               <- pinned upstream, untouched
  modules/...         <- Zephyr's own modules (hal_stm32, cmsis, mbedtls), untouched
```

## Prerequisites (WSL2 / Ubuntu recommended on Windows)

- Zephyr SDK + `west` + `cmake`, `ninja`, `dtc`, `python3` (follow Zephyr's Getting Started).
- ST-Link tools / OpenOCD for flashing the Nucleo.

## Set up the workspace (from zero)

```sh
# 1) Create a dedicated workspace dir (NOT the Windows thesis folder) and put this repo in it.
mkdir pqc-workspace && cd pqc-workspace
git clone <your-fork-or-copy> pqc-cortexm-bench     # or copy this folder here

# 2) Initialize west against this repo's manifest and pull untouched zephyr + pqm4.
west init -l pqc-cortexm-bench
west update
west zephyr-export

# 3) Confirm the upstream trees are pristine.
git -C zephyr status && git -C pqm4 status          # must show no changes
```

## Build, flash, benchmark

One firmware image = one scheme (selected via `-DSCHEME`, pqm4 convention):

```sh
# PQC - ML-KEM / ML-DSA at any level
west build -b nucleo_h753zi pqc-cortexm-bench -- -DSCHEME=ml-kem-768
west flash

# Classical baselines
west build -b nucleo_h753zi pqc-cortexm-bench -p -- -DSCHEME=rsa-2048
west build -b nucleo_h753zi pqc-cortexm-bench -p -- -DSCHEME=ecdsa-p256
```

Valid `SCHEME`: `ml-kem-512|768|1024`, `ml-dsa-44|65|87`, `rsa-2048`, `ecdsa-p256`.

Results stream over the ST-Link VCP UART as CSV:

```
scheme,op,iters,cyc_median,cyc_min,cyc_max,stack_bytes,rc
ml-kem-768,keygen,100,...
```

Capture with any serial terminal (115200 8N1) or `pyserial` into `results/data.csv`.

## Cache configurations (H7 methodology)

Measure both, per `../Plan_Bench_PQC_3luni.md`:
- **deterministic** (comparable to Cortex-M4 literature): set `CONFIG_ICACHE=n`, `CONFIG_DCACHE=n`
- **realistic** (real H7 use, default): both `=y`

Edit `boards/nucleo_h753zi.conf`.

## KAT validation (O1)

`pqc_kat_selftest()` in `modules/pqm4_glue/pqc_glue.c` is a weak stub returning pass. To wire real
NIST Known-Answer Tests: generate expected vectors **host-side** (liboqs / PQClean) per scheme into
`src/kat/`, compile them in, and have the self-test run a fixed-seed KeyGen/Encap (or Sign) and
compare hashes. The correctness oracle is the host, not on-device Zephyr PSA.

## First-build caveats (adjust for your pinned pqm4 commit)

pqm4 directory/impl names vary across commits. `modules/pqm4_glue/CMakeLists.txt` assumes a recent
layout (`crypto_kem/ml-kem-768/m4fspeed`, `crypto_sign/ml-dsa-65/m4f`, `common/keccakf1600.S`). If a
path doesn't exist, the CMake errors with the expected path - fix `_kem_impl` / `_sign_impl` / dir
naming there. Set `CONFIG_PQM4_GLUE_FORCE_PORTABLE_C=y` to fall back to portable C for a scheme
whose M4 assembly won't assemble.

## Pinned revisions

- Zephyr: `v4.4.0` (see `west.yml` - bump deliberately)
- pqm4: replace `master` with a specific commit SHA once validated
