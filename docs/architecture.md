# Architecture

How pqc-cortexm-bench is put together, from the physical setup down to a single timed call.
Seven views, each answering one question:

| # | View | Question it answers |
|---|---|---|
| 1 | [System context](#1-system-context) | What are the parts, and which link joins them? |
| 2 | [Firmware layers](#2-firmware-layers) | How is one firmware image structured? |
| 3 | [Build pipeline](#3-build-pipeline) | How do `images.json` and the vendored pqm4 tree become one image? |
| 4 | [Runtime state machine](#4-runtime-state-machine) | What does the board do after reset? |
| 5 | [Measurement flow](#5-measurement-flow) | What exactly happens on the board for one `RUN`? |
| 6 | [Host application](#6-host-application) | How is the PC side organised? |
| 7 | [Host measurement run](#7-host-measurement-run) | What does `pq_bench.py measure` do, step by step? |

The diagrams are Graphviz. The `.dot` files in [`architecture/`](architecture/) are the source
of truth; the `.svg` next to each is committed so it renders on GitHub and in VS Code without
Graphviz installed. After editing a `.dot`, regenerate with:

```powershell
python docs/architecture/render.py          # needs Graphviz `dot` on PATH
python docs/architecture/render.py --check  # lists SVGs older than their source
```

### Colour key (all diagrams)

| Colour | Meaning |
|---|---|
| Blue | This repo's firmware (`src/`) |
| Green | pqm4 code: vendored `modules/pqc_core/` and the `modules/pqm4_glue/` contract |
| Grey, dashed border | Pinned upstream, never edited (`zephyr/`, `wolfssl/`, `pqm4/`, Mbed TLS) |
| Orange | Hardware: the NUCLEO-H753ZI and the STM32H753ZI peripherals |
| Purple | Host application (`host/`) |
| Yellow | Data and artefacts (config files, CSV rows, run folders) and correctness-only code |
| Red | Failure paths |

Arrow styles: a solid arrow is a call or data flow; a dashed arrow with a hollow head means
"implements this interface"; a dashed arrow on its own is a loop back or an optional path; a
dotted arrow is an out-of-band signal (abort poll, fault).

---

## 1. System context

![System context](architecture/01-system-context.svg)

Everything the host does goes through the **pqbench engine**; the desktop app and the CLI are
two front ends over it. Host and board are joined by three links:

- **Build and flash**: `west build` produces the image and OpenOCD writes it over SWD through
  the on-board ST-LINK. Flashing resets the board.
- **The measurement channel**: the ST-LINK's USB virtual COM port (115200 8N1). The host sends
  line commands (`CMD`, `ID`, `INFO`, `RUN`, ...) and the board answers with `#` commentary,
  one CSV row per measured cell, and a final `OK` / `ERR`. All numbers travel over this link.
- **Ethernet**: used only by the `transport` provider, which times a TCP round trip against the
  echo server on the PC (port 5001, set at build time with `-DPEER_IP` / `-DPEER_PORT`).

**PC8** goes high around every measured call and double-pulses at the start of every row. It is
the seam for energy measurement: when the PPK2 arrives it will trigger on PC8, and the runner
already brackets every command with a `PowerController`, so `energy_uj` fills in without any
firmware change.

## 2. Firmware layers

![Firmware layers](architecture/02-firmware-layers.svg)

From top to bottom:

1. **Application** (`main.c`, `command.c`, `fault.c`). `main()` prints the identity banner,
   initialises the harness, and hands a `Command_Config_t` (the provider table, the autorun
   function, the KAT function) to `Command_Run()`. That call normally never returns: it serves
   commands forever. The single exception is a build with the command window disabled
   (`PQC_COMMAND_WAIT_MS=0`) or no usable console, where it runs the autorun once and returns.
   `fault.c` replaces Zephyr's fatal handler, so a crash prints `=== FAULT reason=N ===` and
   the host stops at once instead of waiting for a timeout.
2. **Measurement harness** (`bench.c`, `bench_stats.c`). This is the only code that times
   anything. Every provider measures through it - `Bench_RunOperation()`, or
   `Bench_RunOperationEx()` where the operation needs a cleanup hook - so rows from pqm4,
   wolfCrypt and Mbed TLS are comparable by construction. It also defines the CSV schema that
   `host/pqbench/metrics.py` parses.
3. **The provider contract** (`BenchProvider_t` in `bench_provider.h`): a name, `run(request)`
   and `list_cells(visitor)`. The command loop and the autorun only ever see this interface.
   A new provider is one `.c` file that fills this struct, plus its registration: an entry in
   `main.c`'s provider table, and - if it comes with a new feature - that feature in
   `images.json`, in `PQC_ALL_FEATURES` in `CMakeLists.txt`, and in the guard list in
   `image_features.h`.
4. **Providers**, selected by the image's features. Each runs its own correctness gate before
   it measures anything, `rng` and `transport` included. `transport` measures the network cost
   for O4. `rng` draws 32 bytes from every entropy path the image carries - the unit the
   lattice schemes consume - so the host can report the RNG share of each operation; it is the
   one provider with no feature of its own, being compiled into every image that carries any
   crypto provider.
5. **Crypto libraries**. pqm4 is reached through generated function-pointer tables
   (`pqc_registry`), so one image holds all six schemes. The **pqm4 platform contract**
   (`modules/pqm4_glue/`) supplies what pqm4 normally gets from its own HAL: `randombytes()`
   backed by Zephyr's CSPRNG, and DWT-based `hal_get_time()`.
6. **Zephyr and the hardware**, both untouched.

The **Correctness** column exists only in `IMAGE=kat`. There, the scripted RNG replaces
`randombytes.c`, and no benchmark provider is registered, so a predictable RNG can never produce
published numbers. `modules/pqm4_glue/CMakeLists.txt` refuses to configure a scripted RNG in
any other image.

## 3. Build pipeline

![Build pipeline](architecture/03-build-pipeline.svg)

- **`images.json` is the single source of truth.** An image is a list of features; a feature
  brings Kconfig fragments (`conf/*.conf`) and sources. `CMakeLists.txt` knows no image names;
  it reads the JSON and turns it into `EXTRA_CONF_FILE`, `target_sources` and a
  `PQC_FEATURE_<X>=0|1` definition for **every** feature. `image_features.h` refuses to compile
  if one is missing, and `-Wundef` catches typos. The host's `catalog.py` reads the same file,
  so the app and the build always agree on which images exist.
- **Vendoring is offline and rare.** `vendor.py` turns a pqm4 checkout into
  `modules/pqc_core/`: every symlink resolved into a real file, a SHA-256 of each file in
  `UPSTREAM.md`, and the generated headers. `scripts/check.py` re-verifies the hashes, so the
  byte-identical claim is checked, not just asserted.
- **Namespacing lets six schemes share one link.** The same vendored sources are compiled once
  per scheme, each time with `-include <scheme>_syms.h`, which renames every symbol
  (`crypto_kem_keypair`, `poly_ntt`, ...). One library per scheme is also what lets
  `footprint.py` attribute flash and RAM to each scheme from `zephyr.map`.
- **Build identity is baked in**: the git revision, the dirty flag and the compiler come back in
  the `ID` reply, and the host records them in `provenance.json`.

## 4. Runtime state machine

![Runtime state machine](architecture/04-runtime-state-machine.svg)

The design goal is that **the host can take control at any time without resetting the board**:

- For `PQC_COMMAND_WAIT_MS` (8 s by default) after boot, the board waits for `CMD`.
- If nothing arrives, it starts the full autorun. `Bench_SetInterruptPoll()` makes the harness
  check the UART **between rows, never inside a measured window**. A `CMD` seen there latches an
  abort, every provider loop unwinds at the next row boundary, and the board enters command
  mode (`# autorun interrupted`).
- After the autorun, or after `BYE`, the board prints `=== done ===` and idles until the next
  `CMD`.

This matters because `west flash` resets the board and then spends seconds shutting OpenOCD
down, so the host often misses the boot window. Because the board also listens between rows
and when idle, missing the window costs one row, not the whole sequence.

UART input is **polled** (`uart_poll_in`), not interrupt-driven. The command loop only runs
between measurements, and polling needs no RX buffer and no extra thread.

## 5. Measurement flow

![Measurement flow](architecture/05-measurement-flow.svg)

For `RUN pqm4 ml-kem-768 * 100`:

1. **`command.c`** tokenises the line, validates the iteration count, and calls `run()` on every
   provider whose name matches. `*` matches everything at all three levels.
2. **The provider** loops over its registry schemes. It skips a scheme with no selected
   operation before gating it, so a narrow `RUN` does not spend seconds proving schemes it will
   not measure.
3. **The gate** proves the implementation is correct before it is measured. For a KEM, the
   secrets must round-trip, and a one-bit-tampered ciphertext must decapsulate to a *different*
   secret (ML-KEM's implicit rejection). For a signature scheme, a valid signature must verify
   and a tampered one must be rejected. A failing scheme prints `SELFTEST FAIL` and yields no
   rows. It is never timed.
4. **Setup is outside the window.** After the keygen row, the provider re-keys and prepares a
   valid ciphertext or signature, plus a tampered copy, so that `decap`, `decap-reject`,
   `verify` and `verify-reject` each time exactly one code path.
5. **`Bench_MeasureOperation`** runs the timed loop. For each call, the window between the two
   `CYCCNT` reads contains only the operation. The uptime reads, the PC8 edges and the optional
   IRQ lock sit outside it. The 32-bit counter wraps after about 8.9 s at 480 MHz, so each
   sample is corrected with the millisecond uptime (`BenchStats_ReconstructCycleDelta`).
6. **Stack and heap belong to the row alone.** The unused stack is repainted before the first
   call and scanned after the last, and the heap probes reset their peak at the start of the row.
7. **`Bench_PrintRow`** emits one self-describing CSV row carrying the clock, the cache state
   read from `SCB->CCR` (not from Kconfig) and the silicon revision, so each row can be
   reproduced on its own.

## 6. Host application

![Host application](architecture/06-host-architecture.svg)

- **Two front ends, one engine.** The CLI and the GUI call the same `pqbench` functions; the GUI
  only adds `tasks.py`, which runs one job at a time on a worker thread and reports back through
  Qt signals. The rule is **no Qt in `pqbench/`, no measurement logic in `gui/`**, which keeps
  the engine testable without a screen (`host/tests/`).
- **Orchestration**: `runner.py` (measurements) and `kat.py` (verification) are the only modules
  that sequence the others.
- **Board I/O**: `session.py` owns the serial protocol. It enters command mode, detects
  `=== done ===` and `=== FAULT`, and writes the transcript as lines arrive. `device.py` wraps
  `west build` / `west flash`. `power.py` is the energy seam.
- **Results**: `metrics.py` is the row model and writer, `footprint.py` parses the linker map,
  and `report.py` / `figures.py` turn a run folder into thesis tables and charts.

## 7. Host measurement run

![Host measurement run](architecture/07-measure-run.svg)

The correctness guards, in the order they act:

1. **Pristine build** (`-p always`), so the build identity in the banner is exact.
2. **Image identity check**: after `ID`, the runner raises `IdentityError` if the board is not
   running the image the plan names. A stale image is the one failure that silently yields
   plausible but wrong numbers.
3. **Provenance before measuring**: the banner lines from `INFO`, the device identity, the
   archived `.config` and `zephyr.map`, and the planned commands all go into the run folder.
4. **Incremental writes**: `primitives.csv` is rewritten after **every** command, so a timeout, a
   board fault or Stop still leaves every finished row on disk. An error in one cache variant is
   recorded in `problems.txt` and the runner moves on to the next variant.

`plan_commands()` collapses the selected cells into as few `RUN` lines as possible. A whole
provider becomes `RUN pqm4 * *`, so a typical 70-cell selection costs about five commands and
one gate per scheme.
