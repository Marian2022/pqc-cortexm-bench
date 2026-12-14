"""figures.py - the thesis charts, as matplotlib Figures.

Qt-free on purpose: the app embeds these Figures in its Results page, and the
report writer saves the very same Figures as PNG/PDF. Built on
matplotlib.figure.Figure (no pyplot), so they are safe off the main thread.

Every figure keys its series on (provider, scheme, variant): pqm4 and wolfCrypt
both measure "ml-kem-768", and merging them would average two implementations -
and the same cell measured with the cache on and off is two measurements, not
two samples of one, so those are never merged either.
"""
from __future__ import annotations

import statistics
from dataclasses import dataclass

from matplotlib.figure import Figure

from . import catalog

# Distinguishable in both themes and for common colour-vision deficiencies.
SERIES_COLORS = ["#4c8dff", "#f0a33a", "#35b979", "#b979f0", "#e8606d", "#3fc1c9",
                 "#c9b33f", "#8a94a6"]
PROVIDER_COLORS = {
    catalog.PROVIDER_PQM4: "#4c8dff",
    catalog.PROVIDER_WOLFCRYPT: "#f0a33a",
    catalog.PROVIDER_MBEDTLS: "#35b979",
    catalog.PROVIDER_RNG: "#b979f0",
    catalog.PROVIDER_TRANSPORT: "#3fc1c9",
}


@dataclass
class Style:
    background: str = "#ffffff"
    text: str = "#1a1f27"
    muted: str = "#5d6878"
    grid: str = "#d8dee7"


def _figure(style: Style, width: float = 9.0, height: float = 5.0) -> tuple:
    figure = Figure(figsize=(width, height), dpi=100, facecolor=style.background)
    axes = figure.add_subplot(111)
    _style_axes(axes, style)
    return figure, axes


def _style_axes(axes, style: Style) -> None:
    axes.set_facecolor(style.background)
    for spine in axes.spines.values():
        spine.set_color(style.grid)
    axes.tick_params(colors=style.muted, labelsize=8)
    axes.xaxis.label.set_color(style.text)
    axes.yaxis.label.set_color(style.text)
    axes.title.set_color(style.text)
    axes.grid(True, color=style.grid, linewidth=0.6, alpha=0.8)
    axes.set_axisbelow(True)


def _legend(axes, style: Style) -> None:
    legend = axes.legend(fontsize=8, frameon=False)
    for text in legend.get_texts():
        text.set_color(style.text)


def _empty(style: Style, message: str) -> Figure:
    figure, axes = _figure(style)
    axes.axis("off")
    axes.text(0.5, 0.5, message, ha="center", va="center", color=style.muted, fontsize=11)
    return figure


def _ms(row) -> float:
    return row.latency_ms


def _average_by(rows, key_function) -> dict:
    """key -> the rows under that key, for a caller to average over REPEATS.

    The key must already separate anything that must not be averaged together.
    In particular it must include the cache variant: a run measuring cache on
    and cache off produces two rows per cell, and their mean is a figure that
    was never measured under either configuration.
    """
    groups: dict = {}
    for row in rows:
        groups.setdefault(key_function(row), []).append(row)
    return groups


# ---- figures -------------------------------------------------------------------------

def latency_by_scheme(results: list, op: str, style: Style) -> Figure:
    """Median latency per scheme for one operation, one bar per provider."""
    rows = [r for r in results if r.op == op and r.ok and r.provider != catalog.PROVIDER_RNG]
    if not rows:
        return _empty(style, f"No successful '{op}' rows in this run")
    schemes = list(dict.fromkeys(r.scheme for r in rows))
    series_keys = list(dict.fromkeys((r.provider, r.variant) for r in rows))
    groups = _average_by(rows, lambda r: (r.provider, r.variant, r.scheme))
    # Only name the variant when the run holds more than one, so a
    # single-configuration run keeps its plain per-provider legend.
    show_variant = len({variant for _, variant in series_keys}) > 1
    figure, axes = _figure(style)
    width = 0.8 / max(len(series_keys), 1)
    for s_index, (provider, variant) in enumerate(series_keys):
        values = []
        for scheme in schemes:
            members = groups.get((provider, variant, scheme), [])
            values.append(statistics.mean(_ms(m) for m in members) if members else 0.0)
        positions = [i + (s_index - (len(series_keys) - 1) / 2) * width
                     for i in range(len(schemes))]
        label = catalog.provider_label(provider)
        color = PROVIDER_COLORS.get(provider, SERIES_COLORS[s_index % 8])
        if show_variant:
            label += f" (cache {variant})"
            color = SERIES_COLORS[s_index % 8]
        axes.bar(positions, values, width=width * 0.92, label=label, color=color)
    axes.set_xticks(range(len(schemes)))
    axes.set_xticklabels(schemes, rotation=25, ha="right")
    axes.set_ylabel("median latency (ms)")
    axes.set_title(f"{op}: median latency by scheme", fontsize=11)
    if max((_ms(r) for r in rows), default=0) / max(min((_ms(r) for r in rows), default=1), 1e-9) > 200:
        axes.set_yscale("log")
        axes.set_ylabel("median latency (ms, log scale)")
    _legend(axes, style)
    figure.tight_layout()
    return figure


def distribution(results: list, op: str, style: Style) -> Figure:
    """min / p50 / p95 / p99 / max per (provider, scheme) for one operation."""
    rows = [r for r in results if r.op == op and r.ok]
    if not rows:
        return _empty(style, f"No successful '{op}' rows in this run")
    groups = _average_by(rows, lambda r: (r.provider, r.scheme))
    labels = [f"{p} / {s}" for p, s in groups]
    figure, axes = _figure(style, 9.0, max(3.0, 0.42 * len(labels) + 1.2))
    for index, ((provider, scheme), members) in enumerate(groups.items()):
        row = members[0]
        hz = row.cpu_hz or 1
        to_ms = lambda c: (c or 0) / hz * 1e3
        low, high = to_ms(row.cyc_min), to_ms(row.cyc_p99 or row.cyc_max)
        color = PROVIDER_COLORS.get(provider, SERIES_COLORS[index % 8])
        axes.barh(index, max(high - low, 1e-6), left=low, height=0.5, color=color, alpha=0.35)
        axes.plot([to_ms(row.cyc_typical)], [index], "|", color=color, markersize=16,
                  markeredgewidth=2.5)
        axes.plot([to_ms(row.cyc_max)], [index], "x", color=style.muted, markersize=6)
    axes.set_yticks(range(len(labels)))
    axes.set_yticklabels(labels)
    axes.invert_yaxis()
    axes.set_xlabel("latency (ms)   bar = min..p99,  | = median,  x = max")
    axes.set_title(f"{op}: latency distribution", fontsize=11)
    figure.tight_layout()
    return figure


def pqc_vs_classical(results: list, style: Style) -> Figure:
    """Signature cost of transition: sign and verify, PQC next to RSA/ECDSA."""
    wanted = {"sign", "verify", "sign-msg", "verify-msg"}
    rows = [r for r in results if r.ok and r.op in wanted and
            (r.scheme in catalog.SIGN_SCHEMES or r.scheme in catalog.CLASSIC_SCHEMES)]
    if not rows:
        return _empty(style, "Measure ML-DSA and RSA/ECDSA signatures to see this chart")
    # Like-for-like work: ML-DSA hashes the message internally, so compare it with
    # the classical message-interface rows when those exist.
    has_msg = any(r.op in ("sign-msg", "verify-msg") for r in rows)
    pairs = [("sign", "sign-msg" if has_msg else "sign"),
             ("verify", "verify-msg" if has_msg else "verify")]
    labels, series = [], {"sign": [], "verify": []}
    groups = _average_by(rows, lambda r: (r.provider, r.scheme, r.variant, r.op))
    keys = list(dict.fromkeys((r.provider, r.scheme, r.variant) for r in rows))
    show_variant = len({variant for _, _, variant in keys}) > 1
    for provider, scheme, variant in keys:
        classic = scheme in catalog.CLASSIC_SCHEMES
        values = {}
        for base, classic_op in pairs:
            op = classic_op if classic else base
            members = groups.get((provider, scheme, variant, op), [])
            values[base] = statistics.mean(_ms(m) for m in members) if members else 0.0
        if not any(values.values()):
            continue
        labels.append(f"{provider}\n{scheme}" + (f"\ncache {variant}" if show_variant else ""))
        for base in series:
            series[base].append(values[base])
    figure, axes = _figure(style, 10.0, 5.0)
    width = 0.38
    axes.bar([i - width / 2 for i in range(len(labels))], series["sign"], width, label="sign",
             color=SERIES_COLORS[0])
    axes.bar([i + width / 2 for i in range(len(labels))], series["verify"], width,
             label="verify", color=SERIES_COLORS[2])
    axes.set_xticks(range(len(labels)))
    axes.set_xticklabels(labels, fontsize=7)
    axes.set_yscale("log")
    axes.set_ylabel("median latency (ms, log scale)")
    note = " (classical: message interface, hashing included)" if has_msg else ""
    axes.set_title("Signatures: PQC vs classical" + note, fontsize=11)
    _legend(axes, style)
    figure.tight_layout()
    return figure


def key_establishment(results: list, style: Style) -> Figure:
    """Key-establishment cost of transition: ML-KEM next to ECDHE P-256.

    The companion to pqc_vs_classical(), which only covers signatures. ML-KEM's
    classical counterpart is ECDH, not ECDSA - one agrees a secret, the other
    authenticates - so without this chart the half of a handshake that ML-KEM
    actually replaces has no comparison at all.

    Both sides are shown as ONE END of an exchange, which is what makes them
    comparable: each party generates an ephemeral key, then does one operation
    with what the peer sent.

        ML-KEM   keygen + decap    (the side that publishes an encapsulation key)
        ECDH     keygen + derive   (symmetric; either end does the same work)
    """
    peer_op = {"kem": "decap", "classic-kex": "derive"}
    rows = [r for r in results if r.ok
            and catalog.kind(r.scheme) in peer_op
            and r.op in ("keygen", "decap", "derive")]
    if not rows:
        return _empty(style, "Measure ML-KEM and ECDH P-256 to see this chart")

    groups = _average_by(rows, lambda r: (r.provider, r.scheme, r.variant, r.op))
    keys = list(dict.fromkeys((r.provider, r.scheme, r.variant) for r in rows))
    show_variant = len({variant for _, _, variant in keys}) > 1
    labels, series = [], {"keygen": [], "peer": []}
    for provider, scheme, variant in keys:
        values = {}
        for name, op in (("keygen", "keygen"), ("peer", peer_op[catalog.kind(scheme)])):
            members = groups.get((provider, scheme, variant, op), [])
            values[name] = statistics.mean(_ms(m) for m in members) if members else 0.0
        if not any(values.values()):
            continue
        labels.append(f"{provider}\n{scheme}" + (f"\ncache {variant}" if show_variant else ""))
        for name in series:
            series[name].append(values[name])
    if not labels:
        return _empty(style, "Measure ML-KEM and ECDH P-256 to see this chart")

    figure, axes = _figure(style, 10.0, 5.0)
    width = 0.38
    axes.bar([i - width / 2 for i in range(len(labels))], series["keygen"], width,
             label="keygen", color=SERIES_COLORS[0])
    axes.bar([i + width / 2 for i in range(len(labels))], series["peer"], width,
             label="decap / derive", color=SERIES_COLORS[2])
    axes.set_xticks(range(len(labels)))
    axes.set_xticklabels(labels, fontsize=7)
    axes.set_yscale("log")
    axes.set_ylabel("median latency (ms, log scale)")
    axes.set_title("Key establishment: ML-KEM vs ECDHE P-256 (one end of the exchange)",
                   fontsize=11)
    _legend(axes, style)
    figure.tight_layout()
    return figure


def footprint_chart(rows: list, style: Style, image: str = "", variant: str = "on") -> Figure:
    """Flash and RAM per component (rows as read from footprint.csv)."""
    selected = [r for r in rows if (not image or r.get("image") == image)
                and (not variant or r.get("variant") in (variant, ""))]
    if not selected:
        return _empty(style, "No footprint recorded for this run")
    selected = sorted(selected, key=lambda r: int(r["flash_bytes"]) + int(r["ram_bytes"]),
                      reverse=True)[:14]
    labels = [r["component"] for r in selected]
    flash = [int(r["flash_bytes"]) / 1024 for r in selected]
    ram = [int(r["ram_bytes"]) / 1024 for r in selected]
    figure, axes = _figure(style, 9.0, max(3.5, 0.38 * len(labels) + 1.2))
    height = 0.38
    axes.barh([i - height / 2 for i in range(len(labels))], flash, height, label="flash",
              color=SERIES_COLORS[0])
    axes.barh([i + height / 2 for i in range(len(labels))], ram, height, label="RAM",
              color=SERIES_COLORS[1])
    axes.set_yticks(range(len(labels)))
    axes.set_yticklabels(labels, fontsize=8)
    axes.invert_yaxis()
    axes.set_xlabel("KiB")
    axes.set_title("Memory footprint by component", fontsize=11)
    _legend(axes, style)
    figure.tight_layout()
    return figure


def rng_share_rows(results: list) -> list:
    """(provider, scheme, op, rng_ms, op_ms, share %) for rows that draw randomness."""
    gen32 = {}
    for row in results:
        if row.provider == catalog.PROVIDER_RNG and row.op == "gen32" and row.ok:
            gen32.setdefault((row.scheme, row.variant), []).append(_ms(row))
    out = []
    for row in results:
        source = catalog.PROVIDER_RNG_SOURCE.get(row.provider)
        draws = catalog.RNG_DRAWS_OF_32_BYTES.get((catalog.kind(row.scheme), row.op))
        if not source or not draws or not row.ok:
            continue
        samples = gen32.get((source, row.variant))
        if not samples:
            continue
        rng_ms = statistics.mean(samples) * draws
        op_ms = _ms(row)
        share = 100.0 * rng_ms / op_ms if op_ms else 0.0
        out.append((row.provider, row.scheme, row.op, rng_ms, op_ms, share))
    return out


def rng_share(results: list, style: Style) -> Figure:
    rows = rng_share_rows(results)
    if not rows:
        return _empty(style, "Measure the RNG rows together with keygen/encap/sign "
                             "to see the RNG share")
    labels = [f"{p} / {s} / {o}" for p, s, o, *_ in rows]
    shares = [share for *_, share in rows]
    colors = [PROVIDER_COLORS.get(p, SERIES_COLORS[0]) for p, *_ in rows]
    figure, axes = _figure(style, 9.0, max(3.5, 0.36 * len(labels) + 1.2))
    axes.barh(range(len(labels)), shares, color=colors)
    axes.set_yticks(range(len(labels)))
    axes.set_yticklabels(labels, fontsize=8)
    axes.invert_yaxis()
    axes.set_xlabel("share of the operation's median latency spent drawing randomness (%)")
    axes.set_title("RNG share per operation", fontsize=11)
    figure.tight_layout()
    return figure


def run_variation(results: list, style: Style) -> Figure:
    """Spread of the median across repeats, per (provider, scheme, op)."""
    groups = _average_by([r for r in results if r.ok],
                         lambda r: (r.provider, r.scheme, r.op, r.variant))
    rows = []
    for (provider, scheme, op, variant), members in groups.items():
        medians = [m.cyc_typical for m in members]
        if len(medians) < 2:
            continue
        mean = statistics.mean(medians)
        spread = 100.0 * statistics.pstdev(medians) / mean if mean else 0.0
        rows.append((f"{provider} / {scheme} / {op} ({variant})", spread))
    if not rows:
        return _empty(style, "Run with 2 or more repeats to see run-to-run variation")
    rows.sort(key=lambda r: r[1], reverse=True)
    rows = rows[:24]
    figure, axes = _figure(style, 9.0, max(3.5, 0.34 * len(rows) + 1.2))
    axes.barh(range(len(rows)), [s for _, s in rows], color=SERIES_COLORS[3])
    axes.set_yticks(range(len(rows)))
    axes.set_yticklabels([label for label, _ in rows], fontsize=8)
    axes.invert_yaxis()
    axes.set_xlabel("coefficient of variation of the median across repeats (%)")
    axes.set_title("Run-to-run variation", fontsize=11)
    figure.tight_layout()
    return figure


CHARTS = [
    ("latency", "Latency by scheme"),
    ("distribution", "Latency distribution"),
    ("pqc_vs_classical", "PQC vs classical signatures"),
    ("key_establishment", "PQC vs classical key establishment"),
    ("rng_share", "RNG share"),
    ("variation", "Run-to-run variation"),
    ("footprint", "Memory footprint"),
]


def build(chart: str, results: list, style: Style, op: str = "keygen",
          footprint_rows: list | None = None, image: str = "") -> Figure:
    if chart == "latency":
        return latency_by_scheme(results, op, style)
    if chart == "distribution":
        return distribution(results, op, style)
    if chart == "pqc_vs_classical":
        return pqc_vs_classical(results, style)
    if chart == "key_establishment":
        return key_establishment(results, style)
    if chart == "rng_share":
        return rng_share(results, style)
    if chart == "variation":
        return run_variation(results, style)
    if chart == "footprint":
        return footprint_chart(footprint_rows or [], style, image)
    return _empty(style, f"unknown chart {chart}")
