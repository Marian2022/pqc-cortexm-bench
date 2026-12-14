"""report.py - a self-contained report for one run, written into its folder.

  results/<run>/report.md       configuration, results, comparisons, legend
  results/<run>/tables/*.csv    every table, machine-readable
  results/<run>/figures/*.png   every chart (and .pdf for the thesis)

Plain Python and matplotlib only - no pandas - so the packaged app stays small.
"""
from __future__ import annotations

import csv
import datetime as dt
import pathlib
import statistics

from . import catalog, figures, results_store

# pqm4 Cortex-M4 reference cycle counts (pqm4 benchmarks, m4fspeed/m4f). The M4
# figures are at 24 MHz with no flash wait states; the M7 rows are at the clock
# shown, so a ratio mixes microarchitecture with memory stalls - see the note in
# the table.
M4_BASELINE = {
    ("ml-kem-512", "keygen"): 392_423, ("ml-kem-512", "encap"): 390_881,
    ("ml-kem-512", "decap"): 428_167,
    ("ml-kem-768", "keygen"): 642_096, ("ml-kem-768", "encap"): 658_754,
    ("ml-kem-768", "decap"): 707_827,
    ("ml-kem-1024", "keygen"): 1_018_976, ("ml-kem-1024", "encap"): 1_031_565,
    ("ml-kem-1024", "decap"): 1_094_008,
    ("ml-dsa-44", "keygen"): 1_426_025, ("ml-dsa-44", "sign"): 3_943_121,
    ("ml-dsa-44", "verify"): 1_421_623,
    ("ml-dsa-65", "keygen"): 2_516_006, ("ml-dsa-65", "sign"): 6_193_171,
    ("ml-dsa-65", "verify"): 2_415_944,
    ("ml-dsa-87", "keygen"): 4_275_859, ("ml-dsa-87", "sign"): 7_947_380,
    ("ml-dsa-87", "verify"): 4_193_104,
}

OP_PRETTY = {
    "keygen": "Key generation", "encap": "Encapsulation", "decap": "Decapsulation",
    "decap-reject": "Decapsulation (tampered)", "sign": "Signing (hash interface)",
    "verify": "Verification (hash interface)", "verify-reject": "Verification (tampered)",
    "sign-msg": "Signing (message interface)", "verify-msg": "Verification (message interface)",
    "gen32": "RNG: 32-byte draw", "roundtrip": "TCP echo round trip",
    "derive": "Key agreement (one end)", "connect": "Handshake (full attempt)",
}

LIGHT_STYLE = figures.Style()


def _fmt_int(value) -> str:
    return "-" if value is None else f"{int(value):,}"


def _md_table(headers: list, rows: list) -> list:
    lines = ["| " + " | ".join(headers) + " |", "|" + "|".join(["---"] * len(headers)) + "|"]
    for row in rows:
        lines.append("| " + " | ".join(str(c) for c in row) + " |")
    return lines


def _write_csv(path: pathlib.Path, headers: list, rows: list) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    with path.open("w", newline="") as handle:
        writer = csv.writer(handle)
        writer.writerow(headers)
        writer.writerows(rows)


def _save_figure(figure, directory: pathlib.Path, name: str) -> str:
    directory.mkdir(parents=True, exist_ok=True)
    figure.savefig(directory / f"{name}.png", dpi=150, facecolor=figure.get_facecolor())
    figure.savefig(directory / f"{name}.pdf", facecolor=figure.get_facecolor())
    return f"figures/{name}.png"


def resolve_targets(paths, latest: bool = False, every: bool = False) -> list:
    """Run directories named explicitly, plus the newest and/or all of them.

    Shared by host/analyze.py and `pq_bench.py report` so the two front ends
    cannot disagree about what --latest and --all select.
    """
    targets = list(paths)
    runs = results_store.list_runs()
    if latest and runs:
        targets.append(runs[0].path)
    if every:
        targets += [r.path for r in runs]
    return targets


def write_reports(targets, log=print) -> int:
    """Write a report per target. Returns how many failed.

    A missing or unreadable run directory is reported and skipped, so one bad
    path in a --all batch does not discard the reports for every other run.
    """
    failures = 0
    for target in targets:
        try:
            log(f"wrote {write_report(target)}")
        except (FileNotFoundError, OSError, ValueError) as e:
            log(f"skipped {target}: {e}")
            failures += 1
    return failures


def write_report(run_dir) -> pathlib.Path:
    run = results_store.load_run(run_dir)
    run_dir = run.summary.path
    results = run.results
    tables = run_dir / "tables"
    figure_dir = run_dir / "figures"
    provenance = run.provenance
    plan = provenance.get("plan", {})
    first = results[0] if results else None

    lines = ["# PQC Bench report", "",
             f"Run `{run_dir.name}`, generated {dt.datetime.now().strftime('%Y-%m-%d %H:%M')}.", ""]

    # ---- configuration ----
    lines += ["## Configuration", ""]
    device = next(iter(provenance.get("device", {}).values()), {})
    config_rows = [
        ("Board", provenance.get("board", "nucleo_h753zi")),
        ("Image", plan.get("image", run.summary.image)),
        ("Firmware revision", f"{device.get('git', '?')}" + (" (dirty)" if device.get("dirty") == "1" else "")),
        ("Compiler", device.get("cc", "?")),
        ("Zephyr SDK", provenance.get("toolchain", {}).get("zephyr_sdk", "?")),
        ("CPU clock", f"{round(first.cpu_hz / 1e6)} MHz" if first else "?"),
        ("Cache configurations", ", ".join(plan.get("cache_variants", ["on"]))),
        ("Iterations", plan.get("iterations") or "firmware default"),
        ("Repeats", plan.get("repeats", 1)),
        ("Flash wait states", first.flash_ws if first else "?"),
        ("Silicon revision", first.rev if first else "?"),
        ("Host app revision", f"{provenance.get('app_git', '?')}" + (" (dirty)" if provenance.get("app_dirty") else "")),
    ]
    lines += _md_table(["Parameter", "Value"], config_rows)
    banner = next(iter(provenance.get("banner", {}).values()), [])
    if banner:
        lines += ["", "Board banner:", "", "```"] + banner + ["```"]

    if not results:
        lines += ["", "_This run produced no result rows._"]

    # ---- results ----
    if results:
        lines += ["", "## Results", ""]
        headers = ["Provider", "Scheme", "Operation", "Cache", "Rep", "Iters", "Median (cyc)",
                   "Min", "p99", "Max", "CV %", "Latency (ms)", "Stack (B)", "Heap (B)", "Status"]
        rows = [[r.provider, r.scheme, OP_PRETTY.get(r.op, r.op), r.variant, r.repeat, r.iters,
                 _fmt_int(r.cyc_p50), _fmt_int(r.cyc_min), _fmt_int(r.cyc_p99),
                 _fmt_int(r.cyc_max), f"{r.cv_pct:.3f}", f"{r.latency_ms:.3f}",
                 _fmt_int(r.stack_bytes), _fmt_int(r.heap_bytes),
                 "PASS" if r.ok else f"rc={r.rc}"] for r in results]
        lines += _md_table(headers, rows)
        _write_csv(tables / "results.csv", headers, rows)

        chart_ops = [op for op in ("keygen", "sign", "verify", "encap", "decap")
                     if any(r.op == op for r in results)]
        for op in chart_ops:
            path = _save_figure(figures.latency_by_scheme(results, op, LIGHT_STYLE),
                                figure_dir, f"latency_{op}")
            lines += ["", f"![{op} latency]({path})"]
        if any(r.op == "sign" for r in results):
            path = _save_figure(figures.distribution(results, "sign", LIGHT_STYLE),
                                figure_dir, "distribution_sign")
            lines += ["", f"![signing distribution]({path})"]

    # ---- PQC vs classical ----
    signature_rows = [r for r in results if r.op in ("keygen", "sign", "verify", "sign-msg", "verify-msg")
                      and (r.scheme in catalog.SIGN_SCHEMES or r.scheme in catalog.CLASSIC_SCHEMES)]
    if signature_rows and any(r.scheme in catalog.CLASSIC_SCHEMES for r in signature_rows):
        lines += ["", "## Cost of transition: signatures (median ms)", "",
                  "ML-DSA's sign/verify hash the message internally; compare them with the "
                  "classical *message interface* rows for like-for-like work."]
        ops = [op for op in ("keygen", "sign", "verify", "sign-msg", "verify-msg")
               if any(r.op == op for r in signature_rows)]
        # Keyed on the cache variant as well as the cell: a run measuring
        # cache on and cache off holds two rows per cell, and their mean is a
        # figure that was never measured under either configuration.
        groups: dict = {}
        for r in signature_rows:
            groups.setdefault((r.provider, r.scheme, r.variant), {}).setdefault(
                r.op, []).append(r.latency_ms)
        rows = [[p, s, v] + [f"{statistics.mean(m[op]):.3f}" if op in m else "-" for op in ops]
                for (p, s, v), m in groups.items()]
        lines += [""] + _md_table(["Provider", "Scheme", "Cache"] + ops, rows)
        _write_csv(tables / "pqc_vs_classical.csv",
                   ["provider", "scheme", "variant"] + ops, rows)
        path = _save_figure(figures.pqc_vs_classical(results, LIGHT_STYLE), figure_dir,
                            "pqc_vs_classical")
        lines += ["", f"![PQC vs classical]({path})"]

    # ---- Cost of transition: key establishment ----
    # The other half of the comparison. ML-KEM replaces ECDH, not ECDSA, so the
    # signature table above says nothing about the key-exchange side of a
    # handshake; without this one it would simply be missing from the report.
    kex_ops = ("keygen", "encap", "decap", "derive")
    kex_rows = [r for r in results if r.op in kex_ops
                and catalog.kind(r.scheme) in ("kem", "classic-kex")]
    if kex_rows and any(catalog.kind(r.scheme) == "classic-kex" for r in kex_rows):
        lines += ["", "## Cost of transition: key establishment (median ms)", "",
                  "ML-KEM's classical counterpart is ECDHE P-256, not ECDSA. One end of an "
                  "exchange costs `keygen` plus one operation on what the peer sent - "
                  "`decap` for ML-KEM, `derive` for ECDH - so those two columns are the "
                  "like-for-like pair."]
        ops = [op for op in kex_ops if any(r.op == op for r in kex_rows)]
        # Keyed on the cache variant too, for the reason given above.
        groups = {}
        for r in kex_rows:
            groups.setdefault((r.provider, r.scheme, r.variant), {}).setdefault(
                r.op, []).append(r.latency_ms)
        rows = [[p, s, v] + [f"{statistics.mean(m[op]):.3f}" if op in m else "-" for op in ops]
                for (p, s, v), m in groups.items()]
        lines += [""] + _md_table(["Provider", "Scheme", "Cache"] + ops, rows)
        _write_csv(tables / "key_establishment.csv",
                   ["provider", "scheme", "variant"] + ops, rows)
        path = _save_figure(figures.key_establishment(results, LIGHT_STYLE), figure_dir,
                            "key_establishment")
        lines += ["", f"![Key establishment]({path})"]

    # ---- RNG share ----
    share_rows = figures.rng_share_rows(results)
    if share_rows:
        lines += ["", "## RNG share", "",
                  "Randomness drawn inside each measured window, from the provider's own "
                  "source (pqm4: Zephyr CSPRNG, wolfCrypt: Hash-DRBG), using the FIPS 203/204 "
                  "draw sizes and the measured 32-byte draw cost."]
        rows = [[p, s, o, f"{rng:.4f}", f"{op_ms:.3f}", f"{share:.1f}"]
                for p, s, o, rng, op_ms, share in share_rows]
        headers = ["Provider", "Scheme", "Operation", "RNG (ms)", "Operation (ms)", "Share %"]
        lines += [""] + _md_table(headers, rows)
        _write_csv(tables / "rng_share.csv", headers, rows)
        path = _save_figure(figures.rng_share(results, LIGHT_STYLE), figure_dir, "rng_share")
        lines += ["", f"![RNG share]({path})"]

    # ---- M7 vs M4 ----
    m4_rows = []
    for r in results:
        reference = M4_BASELINE.get((r.scheme, r.op))
        if r.provider == catalog.PROVIDER_PQM4 and reference and r.ok:
            m4_rows.append([r.scheme, r.op, r.variant, _fmt_int(r.cyc_typical),
                            f"{reference:,}", f"{reference / max(r.cyc_typical, 1):.2f}"])
    if m4_rows:
        lines += ["", "## Cortex-M7 vs pqm4 Cortex-M4 reference (cycles)", "",
                  "The M4 reference runs at 24 MHz with no flash wait states; these rows run "
                  "at the clock above, where wait states add cycles. A ratio below 1 at "
                  "480 MHz is the H7 memory penalty, not a regression."]
        headers = ["Scheme", "Operation", "Cache", "M7 median", "M4 reference", "M4 / M7"]
        lines += [""] + _md_table(headers, m4_rows)
        _write_csv(tables / "m7_vs_m4.csv", headers, m4_rows)

    # ---- run-to-run variation ----
    if plan.get("repeats", 1) and int(plan.get("repeats", 1)) > 1:
        path = _save_figure(figures.run_variation(results, LIGHT_STYLE), figure_dir,
                            "run_variation")
        lines += ["", "## Run-to-run variation", "", f"![run variation]({path})"]

    # ---- footprint ----
    if run.footprint:
        lines += ["", "## Memory footprint by component", "",
                  "From the linker map. Each pqm4 scheme is its own library; Keccak/SHAKE "
                  "shared by all schemes is counted once."]
        headers = ["Variant", "Component", "Code", "Constants", "Init data", "Zero RAM",
                   "Flash", "RAM"]
        rows = [[f["variant"], f["component"], _fmt_int(f["text"]), _fmt_int(f["rodata"]),
                 _fmt_int(f["data"]), _fmt_int(f["bss"]), _fmt_int(f["flash_bytes"]),
                 _fmt_int(f["ram_bytes"])] for f in run.footprint]
        lines += [""] + _md_table(headers, rows)
        path = _save_figure(figures.footprint_chart(run.footprint, LIGHT_STYLE,
                                                    plan.get("image", "")),
                            figure_dir, "footprint")
        lines += ["", f"![footprint]({path})"]

    # ---- problems & legend ----
    if run.problems:
        lines += ["", "## Problems", ""] + [f"- {p}" for p in run.problems]

    lines += ["", "## Legend", ""]
    lines += _md_table(["Term", "Meaning"], [
        ("cyc", "CPU clock cycles from the Cortex-M7 DWT cycle counter, wrap-corrected."),
        ("Median / p99", "Nearest-rank percentiles over all iterations; blank below 20 samples."),
        ("Min", "Fastest iteration - the least-perturbed figure (interrupts stay enabled)."),
        ("CV %", "Standard deviation / mean. Large for rejection sampling (ML-DSA signing)."),
        ("Stack (B)", "Stack used by that row alone (the stack is repainted before each row)."),
        ("Heap (B)", "Peak heap growth during the row, when a heap probe is available."),
        ("Cache", "CPU instruction/data cache configuration the row was measured under."),
        ("Status", "PASS = every iteration returned 0; the scheme had passed its gate first."),
    ])
    report = run_dir / "report.md"
    report.write_text("\n".join(lines) + "\n", encoding="utf-8")
    return report
