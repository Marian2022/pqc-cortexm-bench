"""The catalog is generated from images.json and pqc_sizes.json - check that
what it exposes matches those files and stays self-consistent."""
from __future__ import annotations

import json

import pytest

from pqbench import catalog, workspace


def test_images_match_images_json():
    document = json.loads((workspace.root() / "images.json").read_text())
    assert set(catalog.IMAGES) == set(document["images"])
    assert catalog.DEFAULT_IMAGE in catalog.IMAGES


def test_every_image_has_a_description_and_features():
    for name, entry in catalog.IMAGES.items():
        assert entry.get("features"), f"{name} declares no features"
        assert entry.get("description"), f"{name} has no description"


def test_removed_images_point_at_a_replacement():
    for removed, replacement in catalog.REMOVED_IMAGES.items():
        assert replacement in catalog.IMAGES, f"{removed} points at unknown {replacement}"


def test_unified_carries_every_measuring_feature():
    features = set(catalog.image_features(catalog.UNIFIED_IMAGE))
    assert {"pqm4", "wolf", "classic", "net"} <= features


def test_kat_image_is_not_a_benchmark_image():
    assert not catalog.is_benchmark_image("kat")
    assert "kat" not in catalog.benchmark_images()
    assert catalog.provider_schemes("kat") == {}


def test_scheme_sizes_are_the_fips_values():
    assert catalog.SIZES["ml-kem-768"] == dict(pk=1184, sk=2400, ct_or_sig=1088)
    assert catalog.SIZES["ml-dsa-87"] == dict(pk=2592, sk=4896, ct_or_sig=4627)
    assert catalog.SIZES["rsa-2048"]["ct_or_sig"] == 256


@pytest.mark.parametrize("scheme,expected_kind", [
    ("ml-kem-512", "kem"), ("ml-dsa-65", "sign"), ("rsa-2048", "classic"),
    ("ecdh-p256", "classic-kex"),
    ("tcp-echo-4627", "transport"), ("zephyr-csprng", "rng"),
    ("pqc-768", "handshake"), ("nonsense", "unknown"),
])
def test_kind(scheme, expected_kind):
    assert catalog.kind(scheme) == expected_kind


def test_ecdh_is_key_agreement_not_a_signature_scheme():
    # ML-KEM's counterpart is ECDH; ECDSA only authenticates. The signature
    # figures and tables select on CLASSIC_SCHEMES, so an agreement scheme
    # listed there would render with every sign/verify cell empty.
    assert "ecdh-p256" not in catalog.CLASSIC_SCHEMES
    assert "ecdh-p256" in catalog.ALL_SCHEMES
    assert catalog.ops_for("ecdh-p256") == ["keygen", "derive"]
    assert "sign" not in catalog.ops_for("ecdh-p256")


def test_classic_images_can_measure_key_establishment():
    # Without this cell the classical side of a handshake comparison has no
    # key-establishment cost at all.
    for image in ("classic", catalog.UNIFIED_IMAGE):
        cells = catalog.cells_for_image(image)
        assert (catalog.PROVIDER_MBEDTLS, "ecdh-p256", "derive") in cells
        assert (catalog.PROVIDER_MBEDTLS, "ecdh-p256", "keygen") in cells


def test_every_op_is_declared_in_all_ops():
    for scheme in catalog.ALL_SCHEMES + catalog.TRANSPORT_SCHEMES + catalog.RNG_SCHEMES:
        for op in catalog.ops_for(scheme):
            assert op in catalog.ALL_OPS, f"{scheme}/{op} missing from ALL_OPS"


def test_handshake_test_image_exposes_its_cells():
    # The gap this closes: cells_for_image("handshake-test") used to come
    # back empty because provider_schemes() had no "handshake" branch, so
    # the GUI Measure page and the CLI measure/verify commands could not see
    # what src/handshake.c's own INFO command already reports.
    cells = catalog.cells_for_image("handshake-test")
    for profile in catalog.HANDSHAKE_SCHEMES:
        assert (catalog.PROVIDER_HANDSHAKE, profile, "connect") in cells
    assert catalog.ops_for("pqc-768") == ["connect"]


def test_cells_cover_every_provider_of_the_image():
    cells = catalog.cells_for_image(catalog.UNIFIED_IMAGE)
    providers = {c[0] for c in cells}
    assert providers == set(catalog.provider_schemes(catalog.UNIFIED_IMAGE))
    # No duplicates: a cell is one (provider, scheme, op).
    assert len(cells) == len(set(cells))


def test_transport_payloads_match_the_firmware_table():
    # src/net_bench.c exchanges exactly these sizes; the largest covers an
    # ML-DSA-87 signature (4627 B).
    assert catalog.TRANSPORT_PAYLOAD_BYTES[-2] == 4627
    assert 4627 in catalog.TRANSPORT_PAYLOAD_BYTES


def test_firmware_default_iterations_match_the_source_constants():
    """The app states what a Default run will do, so these must track src/.

    They are not one number: NET_BENCH_DEFAULT_ITERATION_COUNT is lower because
    each transport sample is a whole network round trip, and RSA keygen runs
    once because a prime search takes seconds with an enormous spread.
    """
    assert catalog.default_iterations("transport", "tcp-echo-1440", "roundtrip") == 50
    assert catalog.default_iterations("mbedtls", "rsa-2048", "keygen") == 1
    assert catalog.default_iterations("mbedtls", "rsa-2048", "sign") == 100
    assert catalog.default_iterations("pqm4", "ml-kem-768", "keygen") == 100
    assert catalog.default_iterations("mbedtls", "ecdh-p256", "derive") == 100