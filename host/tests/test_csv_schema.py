"""The firmware/host contract, checked against the firmware sources themselves.

src/bench.c's bench_columns[] is the ONE definition of the CSV schema, and
host/pqbench/metrics.py has to agree with it column for column. Several other
host constants likewise mirror a table or a #define in src/. All of that used to
be asserted only in comments - and a column mis-mapping does not crash anything,
it silently relabels every number in the thesis, which is the one failure mode
this project cannot afford to discover late.

So these tests PARSE src/ rather than restating its values: a test that compares
two hand-written copies of a number cannot detect the drift it exists to catch.
"""
from __future__ import annotations

import pathlib
import re

import pytest

from pqbench import catalog, metrics, workspace

SRC = workspace.root() / "src"


def _read(relative: str) -> str:
    path = SRC / relative
    if not path.is_file():
        pytest.skip(f"src/{relative} is not in this workspace")
    return path.read_text(encoding="ascii", errors="replace")


# ---- the CSV schema -------------------------------------------------------

# BENCH_COLUMN("name", KIND, member) and BENCH_COLUMN_CONSTANT("name", KIND),
# in the order the table lists them - which is the order of the printed row.
BENCH_COLUMN_RE = re.compile(r'BENCH_COLUMN(?:_CONSTANT)?\(\s*"([^"]+)"')


def firmware_columns() -> list:
    text = _read("bench.c")
    table = re.search(r"bench_columns\[\]\s*=\s*\{(.*?)\n\};", text, re.S)
    assert table, "bench_columns[] not found in src/bench.c - has it been renamed?"
    return BENCH_COLUMN_RE.findall(table.group(1))


def test_device_columns_match_the_firmware_table():
    """metrics.DEVICE_COLUMNS must equal bench_columns[], in order.

    Order matters as much as membership: a row is positional once the header
    line is missed, and OpResult.from_row() falls back to these names by width.
    """
    assert firmware_columns() == metrics.DEVICE_COLUMNS


def test_the_firmware_table_was_actually_found():
    """Guards the test above against a regex that silently matches nothing."""
    columns = firmware_columns()
    assert len(columns) > 10
    assert columns[0] == "kind"


def test_csv_row_arity_matches_the_result_header():
    """write_csv() writes RESULT_COLUMNS as the header and to_csv_row() as the
    body, from two independent definitions of one order. If their lengths ever
    diverge every column after the divergence carries the wrong name."""
    row = metrics.OpResult(
        provider="pqm4", scheme="ml-kem-768", op="encap", cpu_hz=480_000_000,
        icache=1, dcache=1, flash_ws=4, rev="0x2003", iters=100,
        cyc_min=1, cyc_mean=2, cyc_p50=3, cyc_p95=4, cyc_p99=5, cyc_max=6,
        cv_ppm=7, cyc_first=8, stack_bytes=9, rc=0)
    assert len(row.to_csv_row()) == len(metrics.RESULT_COLUMNS)


def test_csv_row_starts_with_the_op_tag_and_the_name_columns():
    """The first four fields are positional for every consumer of a capture."""
    row = metrics.OpResult(
        provider="wolfcrypt", scheme="ml-dsa-44", op="sign", cpu_hz=1,
        icache=0, dcache=0, flash_ws=0, rev="0", iters=1,
        cyc_min=0, cyc_mean=0, cyc_p50=None, cyc_p95=None, cyc_p99=None,
        cyc_max=0, cv_ppm=0, cyc_first=0, stack_bytes=None, rc=0)
    assert row.to_csv_row()[:4] == ["OP", "wolfcrypt", "ml-dsa-44", "sign"]


def test_blank_fields_stay_blank_not_zero():
    """"not measured" and "used nothing" must never look alike in a capture."""
    row = metrics.OpResult(
        provider="mbedtls", scheme="rsa-2048", op="keygen", cpu_hz=1,
        icache=0, dcache=0, flash_ws=0, rev="0", iters=1,
        cyc_min=0, cyc_mean=0, cyc_p50=None, cyc_p95=None, cyc_p99=None,
        cyc_max=0, cv_ppm=0, cyc_first=0, stack_bytes=None, rc=0)
    fields = dict(zip(metrics.RESULT_COLUMNS, row.to_csv_row()))
    for name in ("p50", "p95", "p99", "stack", "heap"):
        assert fields[name] == "", f"{name} should be blank, got {fields[name]!r}"


# ---- the transport payload table ------------------------------------------

def test_transport_payloads_are_read_from_net_bench_c():
    """catalog.TRANSPORT_PAYLOAD_BYTES names the rows src/net_bench.c emits.

    Drift here is invisible until a run: the host offers a cell the firmware
    has no label for, and the RUN comes back "ERR 4 no rows".
    """
    text = _read("net_bench.c")
    table = re.search(r"net_bench_payload_sizes\[\]\s*=\s*\{([^}]*)\}", text, re.S)
    assert table, "net_bench_payload_sizes[] not found in src/net_bench.c"
    sizes = [int(n) for n in re.findall(r"(\d+)U?", table.group(1))]
    assert sizes == catalog.TRANSPORT_PAYLOAD_BYTES
    assert catalog.TRANSPORT_SCHEMES == [f"tcp-echo-{n}" for n in sizes]


# ---- the per-provider default iteration counts ----------------------------

def _define(text: str, name: str) -> int:
    m = re.search(r"#define\s+%s\s+(\d+)U?" % re.escape(name), text)
    assert m, f"{name} not found"
    return int(m.group(1))


def test_transport_default_iterations_match_net_bench_c():
    value = _define(_read("net_bench.c"), "NET_BENCH_DEFAULT_ITERATION_COUNT")
    assert value == catalog.TRANSPORT_DEFAULT_ITERATIONS
    assert catalog.default_iterations("transport", "tcp-echo-1440", "roundtrip") == value


def test_rsa_keygen_default_iterations_match_baseline_classic_c():
    value = _define(_read("baseline_classic.c"), "BASELINE_RSA_KEYGEN_DEFAULT_ITERATIONS")
    assert value == catalog.RSA_KEYGEN_DEFAULT_ITERATIONS
    assert catalog.default_iterations("mbedtls", "rsa-2048", "keygen") == value


def test_general_default_iterations_match_kconfig():
    """CONFIG_PQC_BENCH_ITERATIONS is what every other cell falls back to."""
    kconfig = workspace.root() / "Kconfig"
    if not kconfig.is_file():
        pytest.skip("Kconfig is not in this workspace")
    body = re.search(r"config PQC_BENCH_ITERATIONS\n(.*?)(?:\nconfig |\Z)",
                     kconfig.read_text(encoding="ascii", errors="replace"), re.S)
    assert body, "config PQC_BENCH_ITERATIONS not found in Kconfig"
    default = re.search(r"^\s*default\s+(\d+)\s*$", body.group(1), re.M)
    assert default, "PQC_BENCH_ITERATIONS has no default"
    value = int(default.group(1))
    assert value == catalog.DEFAULT_ITERATIONS
    assert catalog.default_iterations("pqm4", "ml-kem-768", "keygen") == value


# ---- the operation names each provider prints -----------------------------

@pytest.mark.parametrize("source,macro_prefix,ops", [
    ("pqm4_bench.c", "PQM4_BENCH_OP_", set(catalog.KEM_OPS) | set(catalog.SIGN_OPS)),
    ("wolf_bench.c", "WOLF_BENCH_OP_", set(catalog.KEM_OPS) | set(catalog.SIGN_OPS)),
    ("baseline_classic.c", "BASELINE_OP_",
     set(catalog.CLASSIC_OPS) | set(catalog.CLASSIC_KEX_OPS)),
])
def test_operation_names_exist_in_the_catalog(source, macro_prefix, ops):
    """Every op name a provider can print must be one the host knows.

    The reverse does not hold - catalog lists ops across all providers - so this
    checks the direction that would otherwise produce an unparseable row.
    """
    text = _read(source)
    printed = set(re.findall(r'#define\s+%s\w+\s+"([^"]+)"' % re.escape(macro_prefix), text))
    assert printed, f"no {macro_prefix}* operation names found in src/{source}"
    assert printed <= ops, f"src/{source} prints ops the catalog does not list: {printed - ops}"


def test_handshake_profiles_match_the_catalog():
    """src/handshake.c's profile names are catalog.HANDSHAKE_SCHEMES."""
    text = _read("handshake.c")
    table = re.search(r"handshake_profiles\[\]\s*=\s*\{(.*?)\n\};", text, re.S)
    assert table, "handshake_profiles[] not found in src/handshake.c"
    names = re.findall(r'\{\s*"([^"]+)"', table.group(1))
    assert names == catalog.HANDSHAKE_SCHEMES
