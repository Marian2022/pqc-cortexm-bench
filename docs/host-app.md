# PQC Bench - the host application

The workbench that drives the board: build firmware, flash it, prove it is correct, measure
it, and turn the results into thesis tables and figures.

Two front ends over one engine (`host/pqbench/`):

- **desktop app** - `python host/pq_bench_gui.py`, or the packaged `PQC-Bench.exe`
- **command line** - `python host/pq_bench.py <command>`, for scripted and repeatable runs

Anything the app can do, the CLI can do, so a thesis run never depends on clicking.

## Quick start

1. **Connect the board.** Plug the Nucleo's ST-LINK USB port in. The app finds the virtual
   COM port by itself (Home, step 1).
2. **Build the firmware.** Firmware page -> select `unified` -> **Build and flash**
   (about 4 minutes for a pristine build).
3. **Verify it.** Verify page -> **Run verification**. This flashes the `kat` image and
   replays the official NIST vectors on the board. Do this after every firmware change;
   numbers from unverified firmware are not evidence.
4. **Measure.** Measure page -> choose a preset (for example *PQC vs classical signatures*)
   -> **Start measurement**. Rows stream in as the board finishes each one.
5. **Analyze.** Results page -> pick the run -> **Generate report**. You get `report.md`,
   `tables/*.csv` and `figures/*.png` inside the run folder.

## The pages

| Page | What it is for |
|---|---|
| **Home** | The six steps with live status: board, toolchain, firmware, verification, measurements, runs. |
| **Firmware** | One card per image from `images.json`, build options, the equivalent `west` command (copyable), live build log, and flash/RAM per component. |
| **Verify** | Runs the known-answer tests and shows a pass/fail grid per scheme and per checked field. Saved as a run. |
| **Measure** | Provider / scheme / operation tree with presets, iterations, repeats, cache configurations; live results, board output and problems. |
| **Results** | Every saved run: summary and provenance, filterable table, charts, footprint, files, export and report. |
| **Console** | A serial terminal that knows the protocol: quick buttons, a RUN builder, command history. |
| **Transport server** | The echo server the board talks to for the TCP rows, plus this PC's addresses. |
| **Settings** | Workspace, west, board, flash runner, baud, timeouts, theme. |

## How the app talks to the board

The firmware carries every scheme and selects at run time, so measuring something different
never needs a rebuild. After boot the board prints `# ready: send CMD within 8000 ms`; the
app answers `CMD` and then sends commands:

```
ID                          image, git revision, dirty flag, compiler
INFO                        board configuration, CSV header, one CELL line per cell
RUN <provider> <scheme> <op> [iterations]     any of the three may be '*'
MEM                         stack figures
KAT                         known-answer tests (kat image only)
BYE                         back to idle
```

Each reply ends with `OK rows=<n>` or `ERR <code> <text>`.

Missing the boot window is harmless. The board starts its autorun, but the harness reads the
console between rows, so the app keeps offering `CMD` and takes over at the next row boundary
(`# autorun interrupted`) - it only has to wait for the row in flight, not for the whole
sequence. A board that finished its autorun hours ago is idle and still listening, so the app
can attach to it at any time without a reset.

This matters because `west flash` resets the board and then spends seconds verifying and
shutting OpenOCD down, so the host often cannot answer inside the boot window at all.

The app collapses a selection into the fewest commands: everything selected for a provider
becomes `RUN pqm4 * *`, a whole scheme becomes `RUN pqm4 ml-kem-768 *`, and only a partial
selection goes operation by operation. Seventy cells usually cost five commands.

## What a run directory contains

```
results/20260915-143012-baseline/
  provenance.json        plan, toolchain, git revision, device identity, board banner
  primitives.csv/.json   every row, tagged with cache variant and repeat
  footprint.csv          flash/RAM per component, per variant
  unified-cacheon.log    the complete serial transcript, written as it arrived
  unified-cacheon.map    the linker map the footprint came from
  unified-cacheon.config the exact Kconfig that was measured
  problems.txt           anything that went wrong
  report.md, tables/, figures/    after Generate report
```

Rows are written after **every** board command, so a timeout, a crash or Stop still leaves
the completed rows on disk.

## Command line

```sh
python host/pq_bench.py doctor                      # tools, board, images
python host/pq_bench.py images                      # what each image contains
python host/pq_bench.py cells --image unified       # every measurable cell
python host/pq_bench.py build --image unified --flash
python host/pq_bench.py verify --port COM4 --flash
python host/pq_bench.py measure --port COM4 --provider pqm4 --iterations 1000 --report
python host/pq_bench.py measure --port COM4 --scheme ml-dsa-65 --op sign --repeats 5
python host/pq_bench.py runs
python host/pq_bench.py report --latest
python host/pq_bench.py serve                       # echo server for transport rows
```

## Packaging the executable

```sh
python scripts/build_app.py             # dist/PQC-Bench/PQC-Bench.exe  (about 190 MB)
python scripts/build_app.py --onefile   # a single file, slower to start
python scripts/build_app.py --console   # keep a console window, for debugging
```

The executable contains the app and Qt, **not** the firmware sources: building and flashing
still need this checkout, its `.venv` and `west`. It locates the checkout from
`PQBENCH_WORKSPACE`, from the folder remembered in Settings, or by searching upward from its
own location - so keeping `dist/PQC-Bench/` inside the repository needs no configuration.
A copy of `images.json` and the size table is bundled so the app starts and explains itself
before a workspace is chosen.

## Engine layout

```
host/pqbench/
  workspace.py     where the checkout is (source tree or packaged app)
  catalog.py       images, providers, schemes, operations, sizes - from images.json
  toolchain.py     west, SDK, ST-LINK port and local IP detection
  device.py        build and flash with live output; what was built
  session.py       the serial connection and the command protocol
  runner.py        a plan -> results, provenance, artifacts
  kat.py           known-answer tests and their verdicts
  footprint.py     flash/RAM per component from the linker map
  results_store.py browse and load past runs
  metrics.py       the result row model, CSV and JSON writers
  figures.py       the charts (Qt-free, shared by the app and the report)
  report.py        report.md, tables/ and figures/ for a run
  power.py         the energy seam (PPK2, WP2)
  server.py        the TCP echo server
```

Rule: no Qt in `pqbench/`, no measurement logic in `gui/`. That keeps the engine testable
without a screen (`host/tests/`, run by `python scripts/check.py`).

## Correctness guards

- **Image identity.** Before measuring, the app asks the board `ID` and refuses to continue
  if it is not running the image the plan names.
- **Verification is separate from measurement.** The `kat` image uses a scripted RNG and
  never produces benchmark numbers; the measuring images never replay fixed vectors.
- **One job at a time.** The board is a single resource and concurrent `west` builds corrupt
  the generated linker script.
- **The port has one owner.** Starting a job closes the Console session automatically.
- **Faults are detected.** `=== FAULT reason=N ===` from the board aborts the capture
  immediately instead of waiting for a timeout.

## Energy (WP2, pending hardware)

`power.py` defines the seam; `NullPowerController` is active, so `energy_uj` and
`avg_power_mw` are emitted but blank. When the PPK2 arrives: implement `PPK2Controller`,
and the runner will bracket each `RUN` command with it. Per-operation attribution uses the
bench-trigger GPIO (PC8), which the firmware already pulses around every measured operation
and double-pulses at the start of each row.
