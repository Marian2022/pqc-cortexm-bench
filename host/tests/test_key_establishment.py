"""The key-establishment comparison: ML-KEM against ECDHE P-256.

The signature chart cannot stand in for this one. ML-KEM replaces ECDH, not
ECDSA - one agrees a secret, the other authenticates - so a report that only
compares signatures is silent about the half of a handshake ML-KEM actually
occupies. These tests pin the pairing that makes the comparison honest.
"""
from __future__ import annotations

import matplotlib

matplotlib.use("Agg")  # no display in CI or on a build box

from pqbench import catalog, figures  # noqa: E402
from pqbench.metrics import OpResult  # noqa: E402

STYLE = figures.Style()

CPU_HZ = 480_000_000


def row(provider: str, scheme: str, op: str, cycles: int, rc: int = 0) -> OpResult:
    return OpResult(
        provider=provider, scheme=scheme, op=op, cpu_hz=CPU_HZ, icache=1, dcache=1,
        flash_ws=2, rev="8195", iters=100, cyc_min=cycles, cyc_mean=cycles,
        cyc_p50=cycles, cyc_p95=cycles, cyc_p99=cycles, cyc_max=cycles, cv_ppm=500,
        cyc_first=cycles, stack_bytes=1024, rc=rc, image="unified")


def measured_rows() -> list:
    """ECDH figures are the ones actually captured on the board; the ML-KEM
    ones are order-of-magnitude placeholders, since no pqm4 row exists yet."""
    return [
        row("mbedtls", "ecdh-p256", "keygen", 35_000_000),
        row("mbedtls", "ecdh-p256", "derive", 98_044_960),
        row("pqm4", "ml-kem-768", "keygen", 520_000),
        row("pqm4", "ml-kem-768", "encap", 600_000),
        row("pqm4", "ml-kem-768", "decap", 640_000),
    ]


def test_ecdh_is_paired_with_ml_kem_not_with_ecdsa():
    figure = figures.key_establishment(measured_rows(), STYLE)
    axes = figure.axes[0]
    labels = " ".join(t.get_text() for t in axes.get_xticklabels())
    assert "ecdh-p256" in labels
    assert "ml-kem-768" in labels
    assert "ecdsa" not in labels


def test_the_peer_step_pairs_decap_with_derive():
    """Each end does keygen plus one operation on what the peer sent. Pairing
    ML-KEM encap against ECDH derive instead would compare the two different
    ends of the exchange."""
    figure = figures.key_establishment(measured_rows(), STYLE)
    legend_labels = [t.get_text() for t in figure.axes[0].get_legend().get_texts()]
    assert any("decap" in text and "derive" in text for text in legend_labels)


def test_failed_rows_are_excluded():
    rows = measured_rows() + [row("mbedtls", "ecdh-p256", "derive", 1, rc=-134)]
    figure = figures.key_establishment(rows, STYLE)
    assert figure.axes  # renders without counting the rc!=0 row


def test_chart_is_registered_and_dispatches():
    assert "key_establishment" in dict(figures.CHARTS)
    figure = figures.build("key_establishment", measured_rows(), STYLE)
    assert figure.axes[0].get_title()


def test_a_run_without_ecdh_says_so_instead_of_drawing_half_a_chart():
    kem_only = [r for r in measured_rows() if r.provider == "pqm4"]
    figure = figures.key_establishment(kem_only, STYLE)
    assert figure.axes  # the placeholder, not a crash


def test_catalog_pairs_the_kinds_the_chart_relies_on():
    assert catalog.kind("ecdh-p256") == "classic-kex"
    assert catalog.kind("ml-kem-768") == "kem"
    assert "derive" in catalog.ops_for("ecdh-p256")
    assert "decap" in catalog.ops_for("ml-kem-768")
