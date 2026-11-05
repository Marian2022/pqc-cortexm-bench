#!/usr/bin/env python3
"""pq_bench.py - the PQC bench from the command line.

The headless twin of the desktop app: both drive host/pqbench/, so anything the
app does is scriptable for thesis runs.

  python host/pq_bench.py doctor                     check tools, board, images
  python host/pq_bench.py images                     what each image contains
  python host/pq_bench.py cells --image unified      every measurable cell
  python host/pq_bench.py build --image unified --flash
  python host/pq_bench.py verify --port COM4 --flash
  python host/pq_bench.py measure --port COM4 --provider pqm4 --iterations 1000
  python host/pq_bench.py runs                       list saved runs
  python host/pq_bench.py report --latest

Energy columns stay blank until the PPK2 hardware arrives (see pqbench/power.py).
"""
from __future__ import annotations

import argparse
import pathlib
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))

from pqbench import catalog, kat, report as report_mod, results_store, toolchain  # noqa: E402
from pqbench.device import BuildOptions, DeviceController  # noqa: E402
from pqbench.runner import RunPlan, TestRunner, plan_commands  # noqa: E402
from pqbench.session import BoardSession  # noqa: E402


def _controller(args) -> DeviceController:
    return DeviceController(board=args.board, west=args.west, runner=args.runner,
                            log=lambda m: print(f"  {m}", flush=True))


def _port(args) -> str:
    port = args.port or toolchain.guess_board_port()
    if not port:
        raise SystemExit("no board found - pass --port (e.g. --port COM4)")
    return port


def cmd_doctor(args) -> int:
    status = toolchain.check_toolchain(args.west)
    print(f"workspace     {toolchain.repo()}")
    layout = "in-tree" if toolchain.is_in_tree() else "out-of-tree"
    print(f"west topdir   {status.topdir}  ({layout})")
    print(f"west          {status.west or 'NOT FOUND'}  {status.west_version or ''}")
    print(f"cmake         {status.cmake or 'NOT FOUND'}")
    print(f"ninja         {status.ninja or 'NOT FOUND'}")
    print(f"Zephyr SDK    {status.sdk_version or '?'}")
    print(f"zephyr/       {'present' if status.zephyr_present else 'MISSING'}")
    print(f"wolfssl/      {'present' if status.wolfssl_present else 'MISSING'}")
    ports = toolchain.list_serial_ports()
    print(f"serial ports  {', '.join(p.label for p in ports) if ports else 'none'}")
    print(f"addresses     {', '.join(toolchain.local_ipv4_addresses())}")
    from pqbench import device

    print("images:")
    for name in catalog.IMAGES:
        info = device.load_build_info(name)
        print(f"  {name:10} {'built ' + info.age_text if info else 'not built'}")
    for problem in status.problems:
        print(f"PROBLEM  {problem}")
    return 0 if status.is_ready else 1


def cmd_images(args) -> int:
    for name, entry in catalog.IMAGES.items():
        print(f"{name:10} {' / '.join(entry['features']):38} {entry.get('description', '')}")
    return 0


def cmd_cells(args) -> int:
    cells = catalog.cells_for_image(args.image)
    for provider, scheme, op in cells:
        print(f"{provider:11} {scheme:14} {op}")
    print(f"\n{len(cells)} cell(s); "
          f"{len(plan_commands(args.image, cells, args.iterations))} board command(s)")
    return 0


def cmd_build(args) -> int:
    options = BuildOptions(image=args.image, cache=args.cache, peer_ip=args.peer_ip,
                           peer_port=args.peer_port, pristine=not args.no_pristine)
    controller = _controller(args)
    info = controller.build(options, on_line=lambda l: print(l, flush=True))
    print(f"\nbuilt {info.image} in {info.duration_s:.0f} s")
    if info.flash:
        print(f"  FLASH {info.flash.used_bytes:,} B ({info.flash.percent:.2f}%)")
    if info.ram:
        print(f"  RAM   {info.ram.used_bytes:,} B ({info.ram.percent:.2f}%)")
    if args.flash:
        controller.flash(options.build_dir, on_line=lambda l: print(l, flush=True))
    return 0


def cmd_verify(args) -> int:
    import datetime as dt
    import json

    port = _port(args)
    controller = _controller(args)
    options = BuildOptions(image=kat.KAT_IMAGE)
    stamp = dt.datetime.now().strftime("%Y%m%d-%H%M%S")
    run_dir = toolchain.results_root() / f"{stamp}-kat"
    run_dir.mkdir(parents=True, exist_ok=True)
    if args.build:
        controller.build(options, on_line=lambda l: print(l, flush=True))
    session = BoardSession(port, args.baud, on_line=lambda l: print(l, flush=True),
                           transcript_path=run_dir / "kat.log")
    session.open()
    try:
        if args.flash:
            controller.flash(options.build_dir, on_line=lambda l: print(l, flush=True))
        report = kat.run_known_answer_tests(session)
    finally:
        session.close()
    kat.save_report(report, run_dir)
    (run_dir / "provenance.json").write_text(json.dumps(
        {"timestamp_utc": dt.datetime.now(dt.timezone.utc).isoformat(timespec="seconds"),
         "plan": {"image": kat.KAT_IMAGE, "label": "kat"}, "port": port,
         "device_git": report.device_git}, indent=2))
    passed = sum(1 for c in report.checks if c.passed)
    print(f"\n{'PASS' if report.passed else 'FAIL'}: {passed}/{len(report.checks)} checks "
          f"-> {run_dir}")
    return 0 if report.passed else 2


def cmd_measure(args) -> int:
    port = _port(args)
    cells = [c for c in catalog.cells_for_image(args.image)
             if (not args.provider or c[0] in args.provider)
             and (not args.scheme or c[1] in args.scheme)
             and (not args.op or c[2] in args.op)]
    if not cells:
        raise SystemExit("the filters exclude every cell - try pq_bench.py cells")
    plan = RunPlan(image=args.image, cells=cells, iterations=args.iterations,
                   repeats=args.repeats, cache_variants=args.cache,
                   build=args.build, flash=not args.no_flash,
                   build_options=BuildOptions(image=args.image, peer_ip=args.peer_ip,
                                              peer_port=args.peer_port),
                   label=args.label or "")

    def on_result(r):
        # cyc_p50 is blank below 20 samples (rsa-2048 keygen runs once by
        # default) and stack_bytes is blank in a build without stack info, so
        # neither may be handed to a numeric format spec.
        typical = f"{r.cyc_typical:>12,}"
        stack = f"{r.stack_bytes:>7,}" if r.stack_bytes is not None else f"{'-':>7}"
        print(f"    {r.provider:10} {r.scheme:13} {r.op:13} "
              f"{typical} cyc  {r.latency_ms:9.3f} ms  "
              f"stack={stack} B  {'OK' if r.ok else f'rc={r.rc}'}", flush=True)

    runner = TestRunner(_controller(args), port, args.baud,
                        on_progress=lambda i, n, label: print(f"\n[{i}/{n}] {label}", flush=True),
                        on_line=(lambda l: print(l, flush=True)) if args.verbose else None,
                        on_result=on_result,
                        on_status=lambda s: print(f"  {s}", flush=True))
    outcome = runner.run(plan)
    print(f"\n{len(outcome.results)} row(s) -> {outcome.run_dir}")
    for problem in outcome.problems:
        print(f"  PROBLEM {problem}")
    if args.report and outcome.results:
        print(f"report: {report_mod.write_report(outcome.run_dir)}")
    return 0 if outcome.ok else 1


def cmd_runs(args) -> int:
    for summary in results_store.list_runs():
        kind = "KAT " if summary.kind == "kat" else "rows"
        print(f"{summary.started_text}  {summary.name:28} {summary.image:10} "
              f"{summary.rows:5} {kind} "
              f"{'problems: ' + str(summary.problems) if summary.problems else ''}")
    return 0


def cmd_report(args) -> int:
    targets = report_mod.resolve_targets(args.runs, args.latest, args.all)
    if not targets:
        raise SystemExit("name a run directory, or use --latest / --all")
    return 1 if report_mod.write_reports(targets) else 0


def cmd_serve(args) -> int:
    from pqbench.server import serve_forever

    serve_forever(args.bind, args.port_number, args.verbose)
    return 0


def main() -> int:
    p = argparse.ArgumentParser(description=__doc__,
                                formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--board", default=toolchain.DEFAULT_BOARD)
    p.add_argument("--west", default=None, help="path to west (default: auto-detect)")
    p.add_argument("--runner", default=toolchain.DEFAULT_RUNNER, help="west flash runner")
    p.add_argument("--baud", type=int, default=toolchain.DEFAULT_BAUD)
    sub = p.add_subparsers(dest="command", required=True)

    sub.add_parser("doctor", help="check tools, board and images").set_defaults(fn=cmd_doctor)
    sub.add_parser("images", help="what each image contains").set_defaults(fn=cmd_images)

    sp = sub.add_parser("cells", help="every measurable cell of an image")
    sp.add_argument("--image", default=catalog.UNIFIED_IMAGE)
    sp.add_argument("--iterations", type=int, default=0)
    sp.set_defaults(fn=cmd_cells)

    sp = sub.add_parser("build", help="build (and optionally flash) an image")
    sp.add_argument("--image", default=catalog.UNIFIED_IMAGE)
    sp.add_argument("--cache", default="on", choices=["on", "off"])
    sp.add_argument("--peer-ip", default=None, help="this PC's address for transport rows")
    sp.add_argument("--peer-port", type=int, default=5001)
    sp.add_argument("--no-pristine", action="store_true", help="incremental build")
    sp.add_argument("--flash", action="store_true", help="flash it afterwards")
    sp.set_defaults(fn=cmd_build)

    sp = sub.add_parser("verify", help="run the known-answer tests on the board")
    sp.add_argument("--port", default=None)
    sp.add_argument("--build", action="store_true")
    sp.add_argument("--flash", action="store_true")
    sp.set_defaults(fn=cmd_verify)

    sp = sub.add_parser("measure", help="measure cells and store a run")
    sp.add_argument("--port", default=None)
    sp.add_argument("--image", default=catalog.UNIFIED_IMAGE)
    sp.add_argument("--provider", nargs="*", help=f"filter: {' '.join(catalog.PROVIDERS)}")
    sp.add_argument("--scheme", nargs="*")
    sp.add_argument("--op", nargs="*")
    sp.add_argument("--iterations", type=int, default=0, help="0 = firmware default")
    sp.add_argument("--repeats", type=int, default=1)
    sp.add_argument("--cache", nargs="*", default=["on"], choices=["on", "off"])
    sp.add_argument("--build", action="store_true")
    sp.add_argument("--no-flash", action="store_true", help="board already carries the image")
    sp.add_argument("--peer-ip", default=None)
    sp.add_argument("--peer-port", type=int, default=5001)
    sp.add_argument("--label", default=None, help="name for the run directory")
    sp.add_argument("--verbose", action="store_true", help="stream the board output")
    sp.add_argument("--report", action="store_true", help="write report.md afterwards")
    sp.set_defaults(fn=cmd_measure)

    sub.add_parser("runs", help="list saved runs").set_defaults(fn=cmd_runs)

    sp = sub.add_parser("report", help="(re)generate a run's report, tables and figures")
    sp.add_argument("runs", nargs="*", type=pathlib.Path)
    sp.add_argument("--latest", action="store_true")
    sp.add_argument("--all", action="store_true")
    sp.set_defaults(fn=cmd_report)

    sp = sub.add_parser("serve", help="run the echo server for the transport rows")
    sp.add_argument("--bind", default="0.0.0.0")
    sp.add_argument("--port-number", type=int, default=5001)
    sp.add_argument("--verbose", action="store_true")
    sp.set_defaults(fn=cmd_serve)

    args = p.parse_args()
    return args.fn(args)


if __name__ == "__main__":
    sys.exit(main())
