"""Headless command-line interface for EDA STUDIO (`python -m edastudio.cli`)."""

from __future__ import annotations

import argparse
import json
import sys
import time
from pathlib import Path
from typing import Any, Dict, List, Optional, Sequence

from .core import (
    VERSION,
    ensure_dir,
    get_core_info,
    get_nangate45_liberty_paths,
    load_nangate45,
    require_core,
)
from .external_tools import (
    check_rtl_iverilog,
    lint_rtl_verilator,
    probe_tools,
    synthesize_rtl_yosys,
)


def _print_json(data: Any) -> None:
    print(json.dumps(data, indent=2, default=str))


def _load_design_arg(
    path_str: str,
    use_nangate45: bool = False,
    liberty_path: Optional[str] = None,
    top_module: str = "",
) -> Any:
    core = require_core()
    p = Path(path_str)
    if not p.is_file():
        raise FileNotFoundError(f"Design file not found: {p}")
    ext = p.suffix.lower()
    if ext == ".json":
        # Detect EDA STUDIO checkpoint JSON vs Yosys JSON cleanly.
        raw = json.loads(p.read_text(encoding="utf-8"))
        if isinstance(raw, dict) and "modules" in raw and "instances" not in raw:
            d = core.Design()
            if use_nangate45:
                load_nangate45(d, include_sram=False, load_liberty=True)
            else:
                d.tech.ensure_default_layers()
                if liberty_path and Path(liberty_path).is_file():
                    core.parse_liberty(liberty_path, d.lib)
                else:
                    core.ensure_generic_stdcell_lib(d.lib)
            pr = core.parse_yosys_json(str(p), d, top_module)
            if not pr.ok:
                raise RuntimeError(f"Failed parsing Yosys JSON: {'; '.join(pr.messages[:5])}")
            d.sync_instance_sizes_from_lib()
            return d
        return core.Design.load_json(str(p))

    d = core.Design()
    if use_nangate45:
        load_nangate45(d, include_sram=False, load_liberty=True)
    else:
        d.tech.ensure_default_layers()
        if liberty_path and Path(liberty_path).is_file():
            core.parse_liberty(liberty_path, d.lib)
        else:
            core.ensure_generic_stdcell_lib(d.lib)

    if ext in (".v", ".sv"):
        pr = core.parse_structural_verilog(str(p), d, top_module)
    elif ext == ".def":
        pr = core.parse_def(str(p), d)
    elif ext == ".aux":
        pr = core.parse_bookshelf(str(p), d)
    else:
        raise ValueError(f"Unsupported design extension: {ext}")
    if not pr.ok:
        raise RuntimeError(f"Failed parsing {p.name}: {'; '.join(pr.messages[:5])}")
    d.sync_instance_sizes_from_lib()
    return d


def _cmd_tools(args: argparse.Namespace) -> int:
    probed = probe_tools(oss_cad_dir=args.oss_cad_dir)
    core_info = get_core_info()
    if args.json:
        _print_json({"core": core_info, "external_tools": probed})
        return 0

    print(f"EDA STUDIO v{VERSION} — Runtime & External Tool Probe")
    print("=" * 78)
    core_status = (
        f"AVAILABLE (v{core_info['version']}, OpenMP threads={core_info['omp_max_threads']})"
        if core_info["available"]
        else f"UNAVAILABLE ({core_info['error']})"
    )
    print(f"[AUTONOMOUS] _edastudio_core : {core_status}")
    print("-" * 78)
    for name, info in probed.items():
        status = "OK" if info["installed"] else "MISSING"
        ver = info["version"] or info["note"] or "—"
        print(f"{info['provenance']:<28} {name:<10} [{status:<7}] {ver}")
        if info["path"]:
            print(f"{'':<28} {'':<10}  path: {info['path']}  (license: {info['license']})")
    return 0


def _cmd_synth(args: argparse.Namespace) -> int:
    rtl_files = args.rtl or []
    if not rtl_files:
        print("ERROR: --rtl requires at least one Verilog file.", file=sys.stderr)
        return 2

    lib_path: Optional[str] = args.liberty
    if not lib_path and args.nangate45:
        libs = get_nangate45_liberty_paths(include_sram=False)
        if libs:
            lib_path = str(libs[0])

    extra: Dict[str, Any] = {}
    ok = True

    if args.check_iverilog:
        iv_res = check_rtl_iverilog(rtl_files, top_module=args.top, oss_cad_dir=args.oss_cad_dir)
        extra["iverilog_check"] = iv_res
        if not iv_res["ok"]:
            ok = False
        if not args.json:
            print(f"[EXTERNAL: Icarus Verilog] syntax check: {'OK' if iv_res['ok'] else 'FAIL'} ({iv_res['runtime_ms']:.1f} ms)")
            if iv_res.get("error"):
                print(f"  {iv_res['error']}")

    if args.lint:
        vl_res = lint_rtl_verilator(rtl_files, top_module=args.top, oss_cad_dir=args.oss_cad_dir)
        extra["verilator_lint"] = vl_res
        if not vl_res["ok"]:
            ok = False
        if not args.json:
            print(f"[EXTERNAL: Verilator] lint: {'OK' if vl_res['ok'] else 'FAIL'} (warnings={vl_res['warning_count']}, errors={vl_res['error_count']})")

    out_dir = ensure_dir(args.out_dir) if args.out_dir else None
    out_json = args.out_json or (str(out_dir / f"{args.top}_yosys.json") if out_dir else None)
    out_verilog = args.out_verilog or (str(out_dir / f"{args.top}_yosys.v") if out_dir else None)
    log_path = args.log or (str(out_dir / f"{args.top}_yosys.log") if out_dir else None)

    res = synthesize_rtl_yosys(
        rtl_files=rtl_files,
        top_module=args.top,
        liberty_path=lib_path,
        out_json=out_json,
        out_verilog=out_verilog,
        log_path=log_path,
        flatten=not args.no_flatten,
        oss_cad_dir=args.oss_cad_dir,
        timeout=args.timeout,
    )
    ok = ok and bool(res["ok"])
    if args.json:
        payload = dict(res)
        if extra:
            payload["checks"] = extra
        _print_json(payload)
    else:
        print(
            f"{res['provenance']} top={args.top} ok={res['ok']} "
            f"cells={res['cell_count']} area_um2={res['area_um2']:.2f} "
            f"liberty={res['used_liberty']} runtime_ms={res['runtime_ms']:.1f}"
        )
        if res.get("tool_version"):
            print(f"  tool: {res['tool_version']}")
        if res.get("note"):
            print(f"  note: {res['note']}")
        if res.get("error"):
            print(f"  error: {res['error']}", file=sys.stderr)
        if out_json and res["ok"]:
            print(f"  json: {out_json}")
        if out_verilog and res["ok"]:
            print(f"  verilog: {out_verilog}")
    return 0 if ok else 1


def _cmd_flow(args: argparse.Namespace) -> int:
    from .flow import STAGES, FlowConfig, FlowController

    if args.resume:
        state_path = Path(args.resume)
        ctrl = FlowController.load_checkpoint(state_path)
        def _cb(ev: Dict[str, Any]) -> None:
            if not args.json and ev.get("event") in ("stage_done", "stage_error", "flow_paused", "flow_complete"):
                print(f"[{ev.get('progress_pct', 0):5.1f}%] {ev.get('stage')} {ev.get('provenance', '')} -> {ev.get('status', ev.get('event'))} ({ev.get('runtime_ms', 0):.1f} ms) {ev.get('message', '')}")
        results = ctrl.resume(callback=_cb)
    else:
        cfg = FlowConfig(
            mode=args.mode,
            design_name=args.name or (args.top or (Path(args.netlist).stem if args.netlist else (Path(args.rtl[0]).stem if args.rtl else "design"))),
            top_module=args.top or "",
            rtl_files=list(args.rtl or []),
            netlist_path=args.netlist or "",
            def_path=args.def_file or "",
            bookshelf_aux_path=args.bookshelf or "",
            sdc_path=args.sdc or "",
            liberty_path=args.liberty or "",
            use_nangate45=bool(args.pdk),
            work_dir=args.work_dir,
            seed=args.seed,
            oss_cad_dir=args.oss_cad_dir,
            macro_algo=args.macro_algo,
            place_algo=args.place_algo,
            place_backend=args.place_backend,
            place_max_iters=args.max_iters,
            legalize_algo=args.legalize_algo,
            route_algo=args.route_algo,
            cts_algo=args.cts_algo,
            clock_period_ns=args.clock_period,
            sa_iterations=args.sa_iters,
            gcell_nx=args.gcell,
            gcell_ny=args.gcell,
            export_html=not args.no_report,
            record_frames=False,
        )
        design = None
        if args.checkpoint:
            design = require_core().Design.load_json(args.checkpoint)
        elif not cfg.rtl_files and not cfg.netlist_path and not cfg.def_path and not cfg.bookshelf_aux_path:
            # Default helpful diagnostic when no input supplied.
            print("ERROR: Supply one of --rtl, --netlist, --def, --bookshelf, --checkpoint, or --resume.", file=sys.stderr)
            return 2

        ctrl = FlowController(design=design, config=cfg)

        def _cb(ev: Dict[str, Any]) -> None:
            if not args.json and ev.get("event") in ("stage_done", "stage_error", "flow_paused", "flow_complete"):
                print(f"[{ev.get('progress_pct', 0):5.1f}%] {ev.get('stage'):<15} {ev.get('provenance', ''):<24} {str(ev.get('status', ev.get('event'))).upper():<6} {ev.get('runtime_ms', 0):8.1f} ms | {ev.get('message', '')}")

        start_s = args.start_stage or STAGES[0]
        end_s = args.end_stage or STAGES[-1]
        results = ctrl.run_from(start_s, end_s, callback=_cb)

    failed = [r for r in results if r.status == "fail"]
    summary = ctrl.collect_summary_metrics()
    if args.json:
        _print_json({
            "ok": not failed,
            "mode": ctrl.config.mode,
            "stages": [r.to_dict() for r in results],
            "metrics": summary,
            "exported_files": ctrl.exported_files,
        })
    else:
        print("-" * 78)
        print(f"Flow finished: {'OK' if not failed else 'FAILED'} | HPWL={summary.get('hpwl_um')} um | RoutedWL={summary.get('routed_wl_um')} um | WNS={summary.get('setup_wns_ns')} ns | Power={summary.get('total_power_mw')} mW")
        if ctrl.exported_files.get("html_report"):
            print(f"HTML Report: {ctrl.exported_files['html_report']}")
    return 0 if not failed else 1


def _cmd_bench(args: argparse.Namespace) -> int:
    from . import benchmarks

    core = require_core()
    out_dir = ensure_dir(args.out_dir) if args.out_dir else None
    if args.sizes:
        sizes = [int(s.strip()) for s in args.sizes.split(",") if s.strip()]
    elif args.suite == "quick":
        sizes = [100, 1000]
    elif args.suite == "scaling":
        sizes = [100, 1000, 10000, 100000]
    elif args.suite == "full":
        sizes = [100, 1000, 10000, 100000, 1000000]
    else:
        sizes = [100, 1000]

    records: List[Dict[str, Any]] = []
    all_ok = True

    if args.suite in ("quick", "scaling", "full"):
        for n in sizes:
            t0 = time.perf_counter()
            d = benchmarks.make_synthetic_grid_design(n, seed=args.seed)
            gen_ms = (time.perf_counter() - t0) * 1000.0
            hpwl_cpp = float(d.compute_hpwl(False))
            rec: Dict[str, Any] = {
                "name": d.name,
                "instances": len(d.instances),
                "nets": len(d.nets),
                "pins": len(d.pins),
                "gen_ms": round(gen_ms, 2),
                "cpp_hpwl_um": round(hpwl_cpp, 3),
            }
            if args.verify and n <= 100000:
                hv = benchmarks.independent_verify_hpwl(d, False, hpwl_cpp)
                cv = benchmarks.independent_verify_connectivity(d)
                rec["hpwl_verify_ok"] = hv["ok"]
                rec["conn_verify_ok"] = cv["ok"]
                if not (hv["ok"] and cv["ok"]):
                    all_ok = False
            if out_dir and n <= 100000:
                d.save_json(str(out_dir / f"{d.name}.json"))
            records.append(rec)
            if not args.json:
                print(f"[BENCH] {d.name:<18} insts={len(d.instances):>8,} nets={len(d.nets):>8,} gen={gen_ms:8.1f} ms hpwl={hpwl_cpp:12.2f} um")

    if args.suite in ("quick", "macro", "full"):
        for name, fn in [
            ("high_fanout", lambda: benchmarks.make_high_fanout_design(400, seed=args.seed)),
            ("congested", lambda: benchmarks.make_congested_design(300, seed=args.seed)),
            ("macro_heavy", lambda: benchmarks.make_macro_heavy_design(6, 300, seed=args.seed)),
            ("sta_ref", lambda: benchmarks.make_sta_reference_design()),
        ]:
            t0 = time.perf_counter()
            d = fn()
            gen_ms = (time.perf_counter() - t0) * 1000.0
            hpwl_cpp = float(d.compute_hpwl(False))
            rec = {
                "name": d.name,
                "instances": len(d.instances),
                "nets": len(d.nets),
                "macros": int(d.macro_count()),
                "gen_ms": round(gen_ms, 2),
                "cpp_hpwl_um": round(hpwl_cpp, 3),
            }
            if args.verify:
                hv = benchmarks.independent_verify_hpwl(d, False, hpwl_cpp)
                rec["hpwl_verify_ok"] = hv["ok"]
                if not hv["ok"]:
                    all_ok = False
                if name == "sta_ref":
                    sta_res = core.run_sta(d)
                    sv = benchmarks.independent_verify_sta_chain(d, cpp_sta_result=sta_res)
                    rec["sta_verify_ok"] = sv["ok"]
                    if not sv["ok"]:
                        all_ok = False
            if out_dir:
                d.save_json(str(out_dir / f"{d.name}.json"))
            records.append(rec)
            if not args.json:
                print(f"[BENCH] {d.name:<18} insts={len(d.instances):>8,} macros={int(d.macro_count()):>2} gen={gen_ms:8.1f} ms hpwl={hpwl_cpp:12.2f} um")

    if args.json:
        _print_json({"ok": all_ok, "suite": args.suite, "benchmarks": records})
    return 0 if all_ok else 1


def _cmd_exp(args: argparse.Namespace) -> int:
    from .experiments import ExperimentManager, load_experiment_config

    cfg_path = Path(args.config)
    if not cfg_path.is_file():
        print(f"ERROR: Experiment config not found: {cfg_path}", file=sys.stderr)
        return 2
    spec = load_experiment_config(cfg_path)
    out_dir = args.out_dir or spec.get("output_dir", "experiments_out")
    mgr = ExperimentManager(
        output_dir=out_dir,
        max_retries=args.max_retries if args.max_retries is not None else int(spec.get("max_retries", 1)),
        resume=not args.no_resume,
        oss_cad_dir=args.oss_cad_dir,
    )
    mgr.enqueue(
        designs=spec.get("designs", []),
        algorithms=spec.get("algorithms", []),
        seeds=spec.get("seeds", [42]),
        param_sweep=spec.get("param_sweep"),
    )

    def _cb(ev: Dict[str, Any]) -> None:
        if args.json:
            return
        r = ev["record"]
        print(
            f"[{ev['index'] + 1}/{ev['total']}] {r.get('design')} × {r.get('algorithm')} "
            f"(seed={r.get('seed')}) -> {r.get('exit_status')} "
            f"HPWL={r.get('hpwl_um')} runtime={r.get('runtime_ms')} ms"
        )

    records = mgr.run(callback=_cb)
    csv_p = mgr.export_csv()
    json_p = mgr.export_json()
    charts: List[Path] = []
    if not args.no_charts:
        charts = mgr.generate_charts()
    html_p: Optional[Path] = None
    if not args.no_html:
        html_p = mgr.export_html_report(chart_paths=charts, title=spec.get("title", "EDA STUDIO — Batch Experiment Report"))

    failed = sum(1 for r in records if r.get("exit_status") == "failed")
    if args.json:
        _print_json({
            "ok": failed == 0,
            "total": len(records),
            "failed": failed,
            "csv": str(csv_p),
            "json": str(json_p),
            "charts": [str(c) for c in charts],
            "html_report": str(html_p) if html_p else None,
        })
    else:
        print(f"Exports: CSV={csv_p} | JSON={json_p} | HTML={html_p}")
    return 0 if failed == 0 else 1


def _cmd_verify(args: argparse.Namespace) -> int:
    from . import benchmarks

    core = require_core()
    if args.sta_ref:
        design = benchmarks.make_sta_reference_design()
    elif args.design:
        design = _load_design_arg(args.design, use_nangate45=args.pdk, liberty_path=args.liberty)
    else:
        print("ERROR: Supply --design <path> or --sta-ref.", file=sys.stderr)
        return 2

    requested = {c.strip().lower() for c in args.checks.split(",") if c.strip()}
    report: Dict[str, Any] = {"design": design.name, "instances": len(design.instances), "nets": len(design.nets), "checks": {}}
    all_ok = True

    if "hpwl" in requested:
        cpp_hpwl = float(design.compute_hpwl(False))
        res = benchmarks.independent_verify_hpwl(design, include_clock=False, cpp_hpwl=cpp_hpwl)
        report["checks"]["hpwl"] = res
        all_ok = all_ok and bool(res["ok"])
    if "legality" in requested:
        res = benchmarks.independent_verify_legality(design)
        report["checks"]["legality"] = res
        all_ok = all_ok and bool(res["ok"])
    if "connectivity" in requested:
        res = benchmarks.independent_verify_connectivity(design)
        report["checks"]["connectivity"] = res
        all_ok = all_ok and bool(res["ok"])
    if "sta" in requested:
        sta_res = core.run_sta(design)
        res = benchmarks.independent_verify_sta_chain(design, cpp_sta_result=sta_res)
        report["checks"]["sta"] = res
        all_ok = all_ok and bool(res["ok"])

    report["ok"] = all_ok
    if args.json:
        _print_json(report)
    else:
        print(f"Independent Verification: {design.name} -> {'PASS' if all_ok else 'FAIL'}")
        for cname, cres in report["checks"].items():
            print(f"  - {cname:<14}: {'PASS' if cres.get('ok') else 'FAIL'}  {cres}")
    return 0 if all_ok else 1


def _cmd_export(args: argparse.Namespace) -> int:
    from .reporting import generate_final_report

    core = require_core()
    design = _load_design_arg(args.design, use_nangate45=args.pdk, liberty_path=args.liberty)
    out_dir = ensure_dir(args.out_dir)
    base = design.name or Path(args.design).stem
    fmts = {f.strip().lower() for f in args.formats.split(",") if f.strip()}
    written: Dict[str, str] = {}
    ok = True

    if "def" in fmts:
        p = out_dir / f"{base}.def"
        if core.write_def(str(p), design):
            written["def"] = str(p)
        else:
            ok = False
    if "verilog" in fmts or "v" in fmts:
        p = out_dir / f"{base}.v"
        if core.write_structural_verilog(str(p), design):
            written["verilog"] = str(p)
        else:
            ok = False
    if "sdc" in fmts:
        p = out_dir / f"{base}.sdc"
        if core.write_sdc(str(p), design):
            written["sdc"] = str(p)
        else:
            ok = False
    svg_p: Optional[Path] = None
    if "svg" in fmts or "html" in fmts:
        svg_p = out_dir / f"{base}_layout.svg"
        if core.write_svg(str(svg_p), design, 1600, 1200, False, True, True):
            if "svg" in fmts:
                written["svg"] = str(svg_p)
    if "gds" in fmts or "gdsii" in fmts:
        p = out_dir / f"{base}.gds"
        if core.write_gdsii(str(p), design):
            gs = core.inspect_gdsii(str(p))
            written["gds"] = str(p)
            if not gs.ok:
                ok = False
        else:
            ok = False
    if "csv" in fmts:
        pi = out_dir / f"{base}_instances.csv"
        pn = out_dir / f"{base}_nets.csv"
        if core.write_instances_csv(str(pi), design):
            written["instances_csv"] = str(pi)
        if core.write_nets_csv(str(pn), design):
            written["nets_csv"] = str(pn)
    if "bookshelf" in fmts:
        if core.write_bookshelf(str(out_dir), base, design):
            written["bookshelf"] = str(out_dir / f"{base}.aux")
    if "html" in fmts:
        p = out_dir / f"{base}_report.html"
        generate_final_report(
            out_path=p,
            design_name=base,
            flow_mode="autonomous",
            metrics={
                "instances": len(design.instances),
                "macros": int(design.macro_count()),
                "nets": len(design.nets),
                "utilization": float(design.utilization()),
                "hpwl_um": float(design.compute_hpwl(False)),
                "routed_wl_um": float(design.total_routed_wl_um()),
            },
            svg_path=svg_p,
        )
        written["html"] = str(p)

    if args.json:
        _print_json({"ok": ok, "written": written})
    else:
        for k, v in written.items():
            print(f"  [{k}] {v}")
    return 0 if ok else 1


def _cmd_gui(args: argparse.Namespace) -> int:
    try:
        from . import gui  # type: ignore[attr-defined]
    except ImportError as exc:
        print(f"ERROR: EDA STUDIO GUI module is not available ({exc}).", file=sys.stderr)
        print("Use headless CLI commands (e.g. `edastudio tools`, `edastudio flow`, `edastudio bench`).", file=sys.stderr)
        return 2

    if hasattr(gui, "main"):
        rc = gui.main(args.gui_args or [])
        return int(rc) if isinstance(rc, int) else 0
    if hasattr(gui, "launch_gui"):
        rc = gui.launch_gui()
        return int(rc) if isinstance(rc, int) else 0
    try:
        from .gui.main_window import launch_gui as _launch_gui

        rc = _launch_gui()
        return int(rc) if isinstance(rc, int) else 0
    except Exception as exc:
        print(f"ERROR: Failed to launch GUI ({exc}).", file=sys.stderr)
        return 2


def build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(
        prog="edastudio",
        description="EDA STUDIO — From RTL to Physical Intelligence (Autonomous Headless CLI)",
    )
    parser.add_argument("--version", action="version", version=f"edastudio {VERSION}")
    sub = parser.add_subparsers(dest="command", required=True)

    # tools
    p_tools = sub.add_parser("tools", help="Probe _edastudio_core and external EDA tools")
    p_tools.add_argument("--oss-cad-dir", default=None)
    p_tools.add_argument("--json", action="store_true")
    p_tools.set_defaults(func=_cmd_tools)

    # synth
    p_synth = sub.add_parser("synth", help="Synthesize RTL via [EXTERNAL: Yosys/ABC]")
    p_synth.add_argument("--rtl", nargs="+", required=True, help="Input Verilog RTL file(s)")
    p_synth.add_argument("--top", required=True, help="Top module name")
    p_synth.add_argument("--liberty", default=None, help="Target Liberty (.lib) path")
    p_synth.add_argument("--nangate45", action="store_true", help="Use bundled Nangate45 typical Liberty")
    p_synth.add_argument("--out-dir", default=None)
    p_synth.add_argument("--out-json", default=None)
    p_synth.add_argument("--out-verilog", default=None)
    p_synth.add_argument("--log", default=None)
    p_synth.add_argument("--no-flatten", action="store_true")
    p_synth.add_argument("--lint", action="store_true", help="Also run Verilator lint")
    p_synth.add_argument("--check-iverilog", action="store_true", help="Also run iverilog -g2012 syntax check")
    p_synth.add_argument("--timeout", type=int, default=300)
    p_synth.add_argument("--oss-cad-dir", default=None)
    p_synth.add_argument("--json", action="store_true")
    p_synth.set_defaults(func=_cmd_synth)

    # flow
    p_flow = sub.add_parser("flow", help="Run the 14-stage end-to-end physical design flow")
    p_flow.add_argument("--mode", choices=["autonomous", "reference_yosys"], default="autonomous")
    p_flow.add_argument("--name", default="")
    p_flow.add_argument("--top", default="")
    p_flow.add_argument("--rtl", nargs="*", default=[])
    p_flow.add_argument("--netlist", default="")
    p_flow.add_argument("--def", dest="def_file", default="")
    p_flow.add_argument("--bookshelf", default="")
    p_flow.add_argument("--checkpoint", default="")
    p_flow.add_argument("--resume", default="", help="Resume from saved flow_state.json")
    p_flow.add_argument("--pdk", action="store_true", help="Load bundled Nangate45 PDK")
    p_flow.add_argument("--liberty", default="")
    p_flow.add_argument("--sdc", default="")
    p_flow.add_argument("--work-dir", default="flow_out")
    p_flow.add_argument("--start-stage", default="")
    p_flow.add_argument("--end-stage", default="")
    p_flow.add_argument("--macro-algo", default="BStarTreeSA")
    p_flow.add_argument("--place-algo", default="AnalyticalWA")
    p_flow.add_argument("--place-backend", choices=["cpu", "gpu"], default="cpu")
    p_flow.add_argument("--max-iters", type=int, default=120)
    p_flow.add_argument("--sa-iters", type=int, default=400)
    p_flow.add_argument("--legalize-algo", default="Abacus")
    p_flow.add_argument("--route-algo", default="AStar")
    p_flow.add_argument("--gcell", type=int, default=24)
    p_flow.add_argument("--cts-algo", default="HTree")
    p_flow.add_argument("--clock-period", type=float, default=10.0)
    p_flow.add_argument("--seed", type=int, default=42)
    p_flow.add_argument("--no-report", action="store_true")
    p_flow.add_argument("--oss-cad-dir", default=None)
    p_flow.add_argument("--json", action="store_true")
    p_flow.set_defaults(func=_cmd_flow)

    # bench
    p_bench = sub.add_parser("bench", help="Generate synthetic benchmarks & optionally verify")
    p_bench.add_argument("--suite", choices=["quick", "scaling", "macro", "full"], default="quick")
    p_bench.add_argument("--sizes", default="", help="Comma-separated grid sizes (e.g. 100,1000,10000)")
    p_bench.add_argument("--out-dir", default="")
    p_bench.add_argument("--seed", type=int, default=42)
    p_bench.add_argument("--verify", action="store_true")
    p_bench.add_argument("--json", action="store_true")
    p_bench.set_defaults(func=_cmd_bench)

    # exp
    p_exp = sub.add_parser("exp", help="Run batch experiment sweep from JSON config")
    p_exp.add_argument("--config", required=True)
    p_exp.add_argument("--out-dir", default="")
    p_exp.add_argument("--max-retries", type=int, default=None)
    p_exp.add_argument("--no-resume", action="store_true")
    p_exp.add_argument("--no-charts", action="store_true")
    p_exp.add_argument("--no-html", action="store_true")
    p_exp.add_argument("--oss-cad-dir", default=None)
    p_exp.add_argument("--json", action="store_true")
    p_exp.set_defaults(func=_cmd_exp)

    # verify
    p_ver = sub.add_parser("verify", help="Run independent pure-Python validators on a design")
    p_ver.add_argument("--design", default="")
    p_ver.add_argument("--sta-ref", action="store_true", help="Verify built-in analytic STA reference design")
    p_ver.add_argument("--pdk", action="store_true")
    p_ver.add_argument("--liberty", default="")
    p_ver.add_argument("--checks", default="hpwl,legality,connectivity")
    p_ver.add_argument("--json", action="store_true")
    p_ver.set_defaults(func=_cmd_verify)

    # export
    p_exp2 = sub.add_parser("export", help="Export a design checkpoint to DEF/Verilog/SDC/SVG/GDS/CSV/HTML")
    p_exp2.add_argument("--design", required=True)
    p_exp2.add_argument("--out-dir", default="export_out")
    p_exp2.add_argument("--formats", default="def,verilog,sdc,svg,gds,csv,html")
    p_exp2.add_argument("--pdk", action="store_true")
    p_exp2.add_argument("--liberty", default="")
    p_exp2.add_argument("--json", action="store_true")
    p_exp2.set_defaults(func=_cmd_export)

    # gui
    p_gui = sub.add_parser("gui", help="Launch the PySide6 desktop workbench")
    p_gui.add_argument("gui_args", nargs=argparse.REMAINDER)
    p_gui.set_defaults(func=_cmd_gui)

    return parser


def main(argv: Optional[Sequence[str]] = None) -> int:
    parser = build_parser()
    try:
        args = parser.parse_args(argv)
        return int(args.func(args))
    except SystemExit as exc:
        code = exc.code
        return int(code) if isinstance(code, int) else 1
    except Exception as exc:
        print(f"ERROR: {type(exc).__name__}: {exc}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
