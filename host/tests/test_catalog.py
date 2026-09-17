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
    ("tcp-echo-4627", "transport"), ("zephyr-csprng", "rng"), ("nonsense", "unknown"),
])
def test_kind(scheme, expected_kind):
    assert catalog.kind(scheme) == expected_kind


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
