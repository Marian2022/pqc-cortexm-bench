"""Turning a selection into board commands, and rows back into results.

plan_commands is what keeps a full sweep to a handful of commands instead of
seventy; parse_rows is what turns a command's reply into result rows.
"""
from __future__ import annotations

from pqbench import catalog
from pqbench.runner import RunPlan, parse_rows, plan_commands

HEADER = ("kind,provider,scheme,op,cpu_hz,icache,dcache,flash_ws,rev,iters,min,mean,"
          "p50,p95,p99,max,cv_ppm,first,stack,rc,image,heap,warmup").split(",")


def _row(provider="pqm4", scheme="ml-kem-768", op="keygen", rc=0, p50=605000):
    return (f"OP,{provider},{scheme},{op},480000000,1,1,4,0x2003,100,600000,610000,"
            f"{p50},612000,615000,620000,1200,700000,4096,{rc},unified,,0")


def test_everything_collapses_to_one_command_per_provider():
    cells = catalog.cells_for_image(catalog.UNIFIED_IMAGE)
    commands = plan_commands(catalog.UNIFIED_IMAGE, cells, 0)
    assert len(commands) == len(catalog.provider_schemes(catalog.UNIFIED_IMAGE))
    assert all(c.text.endswith("* *") for c in commands)


def test_whole_scheme_collapses_to_one_command():
    cells = [c for c in catalog.cells_for_image(catalog.UNIFIED_IMAGE)
             if c[0] == catalog.PROVIDER_PQM4 and c[1] == "ml-kem-768"]
    commands = plan_commands(catalog.UNIFIED_IMAGE, cells, 0)
    assert [c.text for c in commands] == ["RUN pqm4 ml-kem-768 *"]


def test_partial_selection_goes_one_operation_at_a_time():
    cells = [(catalog.PROVIDER_PQM4, "ml-kem-768", "keygen"),
             (catalog.PROVIDER_PQM4, "ml-kem-768", "encap")]
    commands = plan_commands(catalog.UNIFIED_IMAGE, cells, 0)
    assert [c.text for c in commands] == ["RUN pqm4 ml-kem-768 keygen",
                                          "RUN pqm4 ml-kem-768 encap"]


def test_iterations_are_appended_when_given():
    cells = [(catalog.PROVIDER_PQM4, "ml-kem-768", "keygen")]
    assert plan_commands(catalog.UNIFIED_IMAGE, cells, 500)[0].text.endswith(" 500")
    assert not plan_commands(catalog.UNIFIED_IMAGE, cells, 0)[0].text.endswith(" 0")


def test_per_cell_mode_never_groups():
    """Energy attribution needs one command per cell."""
    cells = catalog.cells_for_image(catalog.UNIFIED_IMAGE)
    commands = plan_commands(catalog.UNIFIED_IMAGE, cells, 0, per_cell=True)
    assert len(commands) == len(cells)
    assert all(len(c.cells) == 1 for c in commands)


def test_commands_cover_exactly_the_selected_cells():
    cells = [c for c in catalog.cells_for_image(catalog.UNIFIED_IMAGE)
             if c[1] in ("ml-dsa-44", "rsa-2048")]
    covered = [cell for command in plan_commands(catalog.UNIFIED_IMAGE, cells, 0)
               for cell in command.cells]
    assert sorted(covered) == sorted(cells)


def test_unknown_selection_produces_no_commands():
    assert plan_commands(catalog.UNIFIED_IMAGE, [("nobody", "nothing", "never")], 0) == []


def test_plan_selected_cells_defaults_to_the_whole_image():
    plan = RunPlan(image=catalog.UNIFIED_IMAGE)
    assert plan.selected_cells() == catalog.cells_for_image(catalog.UNIFIED_IMAGE)


def test_plan_ignores_cells_the_image_cannot_measure():
    plan = RunPlan(image="classic", cells=[(catalog.PROVIDER_PQM4, "ml-kem-768", "keygen"),
                                           (catalog.PROVIDER_MBEDTLS, "rsa-2048", "sign")])
    assert plan.selected_cells() == [(catalog.PROVIDER_MBEDTLS, "rsa-2048", "sign")]


def test_parse_rows_reads_the_header_from_the_reply():
    header = []
    results, problems = parse_rows([",".join(HEADER), _row()], header)
    assert header == HEADER
    assert len(results) == 1 and not problems
    assert results[0].scheme == "ml-kem-768" and results[0].cyc_p50 == 605000


def test_parse_rows_collects_failures_as_problems():
    results, problems = parse_rows(
        ["SELFTEST FAIL (ml-dsa-87) rc=2", "# WARNING: something odd", _row(rc=7)],
        list(HEADER))
    assert len(results) == 1 and results[0].rc == 7 and not results[0].ok
    assert len(problems) == 2
