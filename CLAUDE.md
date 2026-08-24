# CLAUDE.md - pqc-cortexm-bench

Context for any Claude session working in this folder. Read this first.

## What this project is

Master's thesis work: **implement and benchmark NIST post-quantum cryptography (PQC) on a
resource-constrained ARM Cortex-M IoT device, and compare it head-to-head with classical
RSA/ECDSA.** This folder (`pqc-cortexm-bench`) is the **benchmarking workbench**.

- Student: Andrisoaie Marian - Master, year I.
- Thesis brief: [`../Problema_4_Tema_Disertatie_TRL.docx`](../Problema_4_Tema_Disertatie_TRL.docx)
- Bare-metal 3-month bench plan (superseded as the *base platform*, still valid for the
  measurement methodology / energy / plots): [`../Plan_Bench_PQC_3luni.md`](../Plan_Bench_PQC_3luni.md)
- Approved plan for this Zephyr re-base: `~/.claude/plans/enumerated-weaving-sphinx.md`

### Algorithms under comparison
- **ML-KEM** (Kyber) - key encapsulation - levels **512 / 768 / 1024**.
- **ML-DSA** (Dilithium) - digital signatures - levels **44 / 65 / 87**.
- **RSA-2048** and **ECDSA P-256** - classical baselines (the "cost of transition" reference).

### Thesis objectives (scope for THIS phase = O1-O3)
- **O1** implement ML-KEM + ML-DSA from **pqm4**, validate with NIST KAT vectors.
- **O2** benchmark each op (KeyGen/Encap/Decap, Sign/Verify): CPU cycles, latency, RAM stack/heap,
  Flash, energy/op.
- **O3** compare directly with RSA-2048 / ECDSA P-256 on the same board.
- Later (not now): O4 DTLS 1.3 + MQTT, O5 QRNG study, O6 side-channel.

## Base platform & the hard architectural rule

**Base platform = Zephyr RTOS**, using the **T2 "workspace / star" application topology**.

> **HARD RULE - never edit `zephyr/` or `pqm4/`.**
> They are pinned upstream `west` projects, pulled untouched. **ALL of my code lives in
> `pqc-cortexm-bench/`.** This keeps Zephyr pristine and makes my part fully replaceable.
> Verify with: `git -C ../zephyr status` and `git -C ../pqm4 status` -> must show *no changes*.

- **Board:** `nucleo_h753zi` (STM32H753ZI, Cortex-M7 @ 480 MHz, 2 MB Flash / 1 MB SRAM).
  Has CRYP/HASH accelerators (AES/hash) but **no public-key accelerator** -> RSA/ECDSA run in
  software, which is the fair comparison against software PQC.
- **Host:** Windows 10. Build the Zephyr/`west` toolchain under **WSL2 (Ubuntu)**.

## PQC source strategy (decided)

**Primary = pqm4 optimized C + Cortex-M4 assembly**, wrapped as a Zephyr module (`modules/pqm4_glue`).
Portable C (PQClean `clean`/`ref` variant) is a **per-scheme fallback** only where the M4 asm won't
assemble on M7. Do **not** use Zephyr's built-in PSA PQC as the primary implementation - as of
mid-2026 mainline Zephyr's Mbed TLS backend does not reliably ship ML-KEM (ML-DSA only nascent), so
it's unreliable. The **KAT correctness oracle is host-side** (liboqs / PQClean on the PC).

### pqm4 is a harness, not a library - the glue contract
pqm4 crypto sources need a small platform contract normally supplied by pqm4's own Makefile/HAL.
`modules/pqm4_glue` supplies Zephyr-native versions:

| pqm4 expects | Provided by glue |
|---|---|
| `randombytes(uint8_t*, size_t)` | `randombytes.c` -> Zephyr CSPRNG / STM32 TRNG |
| `hal_get_time()` / cycles | `hal_zephyr.c` -> DWT `CYCCNT` (overflow-guarded) |
| `hal_send_str()` | `hal_zephyr.c` -> `printk` |
| `<hal.h>` | `include/hal.h` in the glue module |
| Keccak / `fips202` | compiled from pqm4 `common/` |
| one scheme per image | CMake `-DSCHEME=...` picks one `crypto_kem`/`crypto_sign` dir (avoids `crypto_kem_*` symbol clashes) |

## Layout

```
pqc-cortexm-bench/           <- manifest repo (my code - the replaceable part)
  west.yml                   <- imports pinned zephyr + pqm4
  .gitignore
  CMakeLists.txt, prj.conf
  boards/nucleo_h753zi.{conf,overlay}
  src/{main.c,bench.c,bench.h,baseline_classic.c,kat/}
  modules/pqm4_glue/         <- glue module:
    zephyr/module.yml        <- registers the module (build.cmake + build.kconfig)
    CMakeLists.txt, Kconfig
    pqc_glue.c               <- scheme-agnostic API -> selected pqm4 crypto_* symbols
    hal_zephyr.c, randombytes.c
    include/{hal.h,pqc_api.h}
```
After `west init -l pqc-cortexm-bench` + `west update`, `zephyr/` and `pqm4/` appear as **siblings**
of `pqc-cortexm-bench/` in the west topdir. Use a dedicated workspace dir (in WSL) - do **not** make
the thesis folder the topdir.

## Build / flash / bench (from WSL, inside the west workspace)

```sh
west build -b nucleo_h753zi pqc-cortexm-bench -- -DSCHEME=ml-kem-768
west flash
# read cycle/KAT output over the ST-Link VCP UART (or RTT)
```
`SCHEME` selects one algorithm+level per firmware image (pqm4 convention). Valid values:
`ml-kem-512|768|1024`, `ml-dsa-44|65|87`, `rsa-2048`, `ecdsa-p256`, `ledtest`
(LED board bring-up, no crypto - see `src/led_play.c`).

## Conventions & gotchas
- **ASCII-only files (HARD RULE).** Every file I own - source (`.c/.h`), build (`CMakeLists.txt`,
  `Kconfig`, `prj.conf`, `.overlay`), YAML, and docs (`.md`) - must contain only 7-bit ASCII
  (bytes 0x00-0x7F). No Unicode "special" characters: em/en dashes (use `-`), arrows (use `->`),
  box-drawing (draw trees with plain indentation), section signs (use `sec.`), curly quotes, or
  diacritics (write the author name as `Andrisoaie`, matching the git identity). This keeps sources
  portable across the Windows/WSL toolchain and avoids compiler encoding warnings. Verify with:
  `git ls-files -z | xargs -0 grep -lP '[^\x00-\x7F]' | grep -v modules/pqc_core/src/`
  -> must print nothing.
  **Exception: `modules/pqc_core/src/` is vendored upstream code, not mine.** Those files are
  byte-identical to pqm4 (SHA-256 of each is recorded in `modules/pqc_core/UPSTREAM.md`) and a
  few carry non-ASCII in paper citations. Editing them to satisfy this rule would destroy the
  byte-identical provenance claim, so they are excluded from the check instead.
- One scheme per firmware image for the pqm4 `-DSCHEME=ml-*` builds. `-DSCHEME=all` is the
  exception: `modules/pqc_core` namespaces every scheme's symbols at compile time (generated
  rename headers applied with `-include`), so all six link into one image and are selected at
  run time through the dispatch tables in `gen/pqc_registry.h`.
- DWT `CYCCNT` is 32-bit: guard overflow on long ops (ML-DSA KeyGen at 480 MHz).
- Keep the trigger-GPIO toggle around each measured op (reused later for PPK2 energy + side-channel).
- Measure two cache configs on H7 (cache OFF = deterministic/comparable to M4 literature; cache ON =
  realistic) - see `../Plan_Bench_PQC_3luni.md` sec. Faza 2.
- pqm4 scheme dir names may be `mlkem`/`mldsa` (recent) or `kyber`/`dilithium` (older) - verify in
  the pinned commit before wiring CMake globs.
