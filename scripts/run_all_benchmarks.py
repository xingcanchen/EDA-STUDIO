from __future__ import annotations

import json
import math
import os
import sys
import time
from pathlib import Path
from typing import Any

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "python"))

from edastudio import core  # noqa: E402
from edastudio.benchmarks import (  # noqa: E402
    independent_verify_connectivity,
    independent_verify_hpwl,
    independent_verify_legality,
    independent_verify_sta_chain,
    make_congested_design,
    make_high_fanout_design,
    make_macro_heavy_design,
    make_sta_reference_design,
    make_synthetic_grid_design,
)
from edastudio.experiments import ExperimentManager, compute_pareto_frontier  # noqa: E402
from edastudio.external_tools import (  # noqa: E402
    check_rtl_iverilog,
    lint_rtl_verilator,
    probe_tools,
    synthesize_rtl_yosys,
)
from edastudio.flow import FlowConfig, FlowController  # noqa: E402
from edastudio.gpu_placement import compare_cpu_vs_gpu, probe_cuda, run_gpu_analytical_placement  # noqa: E402
from edastudio.reporting import generate_final_report  # noqa: E402


OUT_DIR = ROOT / "outputs" / "benchmarks"
OUT_DIR.mkdir(parents=True, exist_ok=True)


def drc_summary(drc: Any) -> dict[str, Any]:
    return {
        "ok": drc.ok,
        "is_signoff": drc.is_signoff,
        "min_width": drc.min_width_count,
        "min_spacing": drc.min_spacing_count,
        "short": drc.short_count,
        "open_net": drc.open_net_count,
        "off_grid": drc.off_grid_count,
        "via_enclosure": drc.via_enclosure_count,
        "total": (
            drc.min_width_count
            + drc.min_spacing_count
            + drc.short_count
            + drc.open_net_count
            + drc.off_grid_count
            + drc.via_enclosure_count
        ),
        "sample_msgs": [f"[{v.rule}] {v.message}" for v in list(drc.violations)[:6]],
    }


def run_rtl_flagship_suite() -> dict[str, Any]:
    print("\n=== 1. RTL CHECKS & FLAGSHIP YOSYS+NANGATE45 FLOWS ===")
    rtl_dir = ROOT / "examples" / "rtl"
    designs = [
        ("adder8", [str(rtl_dir / "adder8.v")], True),
        ("alu32", [str(rtl_dir / "alu32.v")], True),
        ("counter", [str(rtl_dir / "counter.v")], True),
        ("fifo", [str(rtl_dir / "fifo.v")], True),
        ("uart", [str(rtl_dir / "uart.v")], True),
        ("small_cpu", [str(rtl_dir / "small_cpu.v")], True),
        ("picorv32", [str(rtl_dir / "picorv32" / "picorv32.v")], False),
    ]
    lib_path = str(ROOT / "pdks" / "nangate45" / "lib" / "NangateOpenCellLibrary_typical.lib")
    results: dict[str, Any] = {}
    for name, files, run_full in designs:
        iv = check_rtl_iverilog(files, top_module=name)
        vl = lint_rtl_verilator(files, top_module=name)
        entry: dict[str, Any] = {
            "iverilog_ok": iv.get("ok"),
            "verilator_ok": vl.get("ok"),
            "verilator_warnings": vl.get("warnings", 0),
        }
        if run_full:
            wdir = ROOT / "outputs" / f"flagship_{name}"
            cfg = FlowConfig(
                mode="reference_yosys",
                design_name=name,
                top_module=name,
                rtl_files=files,
                use_nangate45=True,
                liberty_path=lib_path,
                work_dir=str(wdir),
                place_max_iters=120,
                record_frames=False,
            )
            fc = FlowController(core.Design(), cfg)
            stage_results = fc.run_all()
            d = fc.design
            drc_res = fc.last_results.get("drc")
            if drc_res is None and d.wires:
                drc_res = core.run_educational_drc(d, True)
            gds_candidates = list(wdir.glob("*.gds"))
            gds_path = str(gds_candidates[0]) if gds_candidates else ""
            gds_stats = core.inspect_gdsii(gds_path) if gds_path else None
            entry.update(
                {
                    "flow_ok": all(s.status in ("ok", "warn", "skipped") for s in stage_results),
                    "instances": len(d.instances),
                    "nets": len(d.nets),
                    "sequential": d.sequential_instance_count(),
                    "hpwl_um": round(d.compute_hpwl(False) / d.tech.dbu_per_micron, 3),
                    "routed_wl_um": round(d.total_routed_wl_um(), 3),
                    "utilization": round(d.utilization(), 4),
                    "wires": len(d.wires),
                    "vias": len(d.vias),
                    "stages": [
                        {
                            "stage": s.stage,
                            "status": s.status,
                            "provenance": s.provenance,
                            "runtime_ms": round(s.runtime_ms, 2),
                            "summary": s.message,
                        }
                        for s in stage_results
                    ],
                    "drc": drc_summary(drc_res) if drc_res is not None else None,
                    "indep_hpwl": independent_verify_hpwl(d),
                    "indep_legality": independent_verify_legality(d),
                    "indep_conn": independent_verify_connectivity(d),
                    "gds_roundtrip_ok": bool(gds_stats and gds_stats.ok),
                    "gds_boundaries": gds_stats.boundaries if gds_stats else 0,
                    "gds_paths": gds_stats.paths if gds_stats else 0,
                    "total_runtime_ms": round(sum(s.runtime_ms for s in stage_results), 2),
                    "metrics": fc.collect_summary_metrics(),
                }
            )
            sta_res = core.run_sta(d) if d.instances else None
            pwr_res = core.run_power_ir(d) if d.instances else None
            if sta_res is not None:
                entry["used_liberty_sta"] = bool(sta_res.used_liberty_lut)
                entry["setup_wns_ns"] = round(sta_res.setup_wns_ns, 4)
                entry["setup_tns_ns"] = round(sta_res.setup_tns_ns, 4)
                entry["hold_wns_ns"] = round(sta_res.hold_wns_ns, 4)
            if pwr_res is not None:
                entry["total_power_mw"] = round(pwr_res.total_power_mw, 4)
                entry["max_ir_drop_mv"] = round(pwr_res.max_ir_drop_mv, 4)
            print(
                f"  {name:10s} | inst={entry['instances']:5d} | nets={entry['nets']:5d} | "
                f"HPWL={entry['hpwl_um']:8.2f}um | DRC={entry['drc']['total'] if entry['drc'] else 'N/A'} | "
                f"ovlp={entry['indep_legality'].get('overlap_count', entry['indep_legality'].get('overlaps'))} | "
                f"GDS={entry['gds_roundtrip_ok']} | time={entry['total_runtime_ms']:7.1f}ms"
            )
            if entry["drc"] and entry["drc"]["total"] > 0:
                print(f"    DRC breakdown: { {k:v for k,v in entry['drc'].items() if k!='sample_msgs'} }")
                for sm in entry["drc"]["sample_msgs"][:4]:
                    print(f"      {sm}")
        else:
            # PicoRV32: real Yosys+Nangate45 synthesis + parse + floorplan + placement + legalize + STA + power
            synth_dir = ROOT / "outputs" / "flagship_picorv32"
            synth_dir.mkdir(parents=True, exist_ok=True)
            out_json = str(synth_dir / "picorv32.json")
            out_v = str(synth_dir / "picorv32_netlist.v")
            sy = synthesize_rtl_yosys(files, name, lib_path, out_json, out_v, str(synth_dir / "yosys.log"))
            entry["yosys_ok"] = sy.get("ok")
            entry["yosys_runtime_ms"] = round(sy.get("runtime_ms", 0.0), 1)
            entry["yosys_cells"] = sy.get("cell_count", 0)
            entry["yosys_area_um2"] = round(sy.get("area_um2", 0.0), 2)
            if sy.get("ok"):
                d = core.Design()
                core.load_nangate45(d)
                pr = core.parse_yosys_json(out_json, d, name)
                d.sync_instance_sizes_from_lib()
                fp = core.FloorplanParams()
                fp.core_utilization = 0.55
                fp.generate_tracks = False
                fpr = core.run_floorplan(d, fp, False)
                pp = core.PlacementParams()
                pp.algo = core.PlacementAlgo.AnalyticalWA
                pp.max_iters = 60
                pp.record_frames = False
                ppr = core.run_global_placement(d, pp)
                lp = core.LegalizeParams()
                lp.algo = core.LegalizeAlgo.Abacus
                lr = core.run_legalization(d, lp)
                st = core.run_sta(d)
                pw = core.run_power_ir(d)
                d.save_json(str(synth_dir / "picorv32_placed.json"))
                core.write_svg(str(synth_dir / "picorv32_layout.svg"), d, 1600, 1200, False, False, False)
                entry.update(
                    {
                        "parse_ok": pr.ok,
                        "instances": len(d.instances),
                        "nets": len(d.nets),
                        "die_um": f"{fpr.die_w_um:.1f}x{fpr.die_h_um:.1f}",
                        "hpwl_before_um": round(ppr.hpwl_before_um, 2),
                        "hpwl_placed_um": round(ppr.hpwl_after_um, 2),
                        "gp_ms": round(ppr.runtime_ms, 1),
                        "gp_ovf": round(ppr.overflow_final, 4),
                        "leg_ok": lr.ok,
                        "leg_ovlp": lr.overlap_count,
                        "leg_unplaced": lr.unplaced_cells,
                        "leg_ms": round(lr.runtime_ms, 1),
                        "hpwl_legal_um": round(lr.hpwl_after_um, 2),
                        "sta_wns_ns": round(st.setup_wns_ns, 4),
                        "sta_ms": round(st.runtime_ms, 1),
                        "power_mw": round(pw.total_power_mw, 4),
                        "ir_drop_mv": round(pw.max_ir_drop_mv, 4),
                        "indep_legality": independent_verify_legality(d),
                    }
                )
                print(
                    f"  {name:10s} | Yosys={sy['cell_count']} cells ({sy['runtime_ms']:.0f}ms) | "
                    f"die={entry['die_um']} | GP={entry['gp_ms']}ms HPWL={entry['hpwl_placed_um']}um | "
                    f"Abacus={entry['leg_ms']}ms ovlp={lr.overlap_count}"
                )
            else:
                entry["yosys_err"] = sy.get("error", "")[:200]
                print(f"  {name:10s} | Yosys FAIL: {entry['yosys_err']}")
        results[name] = entry
    return results


def run_algorithm_comparisons() -> dict[str, Any]:
    print("\n=== 2. ALGORITHM COMPARISON MATRICES ===")
    comp: dict[str, Any] = {}

    # 2a. Floorplan: B*-Tree SA vs Sequence Pair SA
    fp_rows = []
    for algo_name, algo_enum in [("BStarTreeSA", core.MacroAlgo.BStarTreeSA), ("SequencePairSA", core.MacroAlgo.SequencePairSA)]:
        for seed in [42, 7, 123]:
            d = make_macro_heavy_design(n_macros=8, n_stdcells=400, seed=seed)
            fp = core.FloorplanParams()
            fp.macro_algo = algo_enum
            fp.sa_iterations = 800
            fp.seed = seed
            r = core.run_floorplan(d, fp, False)
            fp_rows.append(
                {
                    "algo": algo_name,
                    "seed": seed,
                    "die_area_um2": round(r.die_w_um * r.die_h_um, 2),
                    "hpwl_um": round(r.hpwl_um, 2),
                    "overlap_um2": round(r.overlap_um2, 4),
                    "boundary_viol_um2": round(r.boundary_viol_um2, 4),
                    "runtime_ms": round(r.runtime_ms, 2),
                }
            )
    comp["floorplan"] = fp_rows
    print(f"  Floorplan runs: {len(fp_rows)}")

    # 2b. Global Placement: Random vs Quadratic vs AnalyticalLSE vs AnalyticalWA
    pl_rows = []
    for n_cells in [500, 2000]:
        base = make_synthetic_grid_design(n_cells, seed=42)
        fp = core.FloorplanParams()
        fp.generate_tracks = False
        core.run_floorplan(base, fp, False)
        rp = core.PlacementParams()
        rp.algo = core.PlacementAlgo.Random
        rp.seed = 42
        rp.record_frames = False
        core.run_global_placement(base, rp)
        base_json = base.to_json_string()
        for algo_name, algo_enum in [
            ("Random", core.PlacementAlgo.Random),
            ("Quadratic", core.PlacementAlgo.Quadratic),
            ("AnalyticalLSE", core.PlacementAlgo.AnalyticalLSE),
            ("AnalyticalWA", core.PlacementAlgo.AnalyticalWA),
        ]:
            d = core.Design.from_json_string(base_json)
            pp = core.PlacementParams()
            pp.algo = algo_enum
            pp.max_iters = 120
            pp.record_frames = False
            pp.seed = 42
            pr = core.run_global_placement(d, pp)
            lr = core.run_legalization(d, core.LegalizeParams())
            pl_rows.append(
                {
                    "design": f"grid_{n_cells}",
                    "algo": algo_name,
                    "hpwl_before_um": round(pr.hpwl_before_um, 2),
                    "hpwl_gp_um": round(pr.hpwl_after_um, 2),
                    "overflow": round(pr.overflow_final, 4),
                    "gp_ms": round(pr.runtime_ms, 2),
                    "hpwl_legal_um": round(lr.hpwl_after_um, 2),
                    "leg_ovlp": lr.overlap_count,
                    "leg_disp_um": round(lr.avg_disp_um, 3),
                    "backend": pr.backend,
                }
            )
    comp["global_placement"] = pl_rows
    for r in pl_rows:
        print(f"  GP {r['design']:9s} {r['algo']:14s} | HPWL={r['hpwl_gp_um']:10.1f} -> leg={r['hpwl_legal_um']:10.1f} | OVF={r['overflow']:.3f} | {r['gp_ms']:6.1f}ms")

    # 2c. Legalization: GreedyRow vs Abacus
    leg_rows = []
    for n_cells in [500, 2000]:
        d0 = make_synthetic_grid_design(n_cells, seed=99)
        fp = core.FloorplanParams()
        fp.generate_tracks = False
        core.run_floorplan(d0, fp, False)
        pp = core.PlacementParams()
        pp.algo = core.PlacementAlgo.AnalyticalWA
        pp.max_iters = 80
        pp.record_frames = False
        core.run_global_placement(d0, pp)
        snap = d0.to_json_string()
        for lname, lenum in [("GreedyRow", core.LegalizeAlgo.GreedyRow), ("Abacus", core.LegalizeAlgo.Abacus)]:
            d = core.Design.from_json_string(snap)
            lp = core.LegalizeParams()
            lp.algo = lenum
            lr = core.run_legalization(d, lp)
            leg_rows.append(
                {
                    "design": f"grid_{n_cells}",
                    "algo": lname,
                    "ok": lr.ok,
                    "total_disp_um": round(lr.total_disp_um, 2),
                    "avg_disp_um": round(lr.avg_disp_um, 3),
                    "max_disp_um": round(lr.max_disp_um, 3),
                    "hpwl_before_um": round(lr.hpwl_before_um, 2),
                    "hpwl_after_um": round(lr.hpwl_after_um, 2),
                    "overlaps": lr.overlap_count,
                    "unplaced": lr.unplaced_cells,
                    "runtime_ms": round(lr.runtime_ms, 2),
                }
            )
    comp["legalization"] = leg_rows

    # 2d. Global Routing: Manhattan vs Lee vs A* vs MazeRR + MST vs Steiner
    gr_rows = []
    d_cong = make_congested_design(n_cells=180, seed=42)
    fp = core.FloorplanParams()
    core.run_floorplan(d_cong, fp, False)
    pp = core.PlacementParams()
    pp.max_iters = 80
    pp.record_frames = False
    core.run_global_placement(d_cong, pp)
    core.run_legalization(d_cong, core.LegalizeParams())
    gr_snap = d_cong.to_json_string()
    for rname, renum in [
        ("Manhattan", core.RouteAlgo.Manhattan),
        ("Lee", core.RouteAlgo.Lee),
        ("AStar", core.RouteAlgo.AStar),
        ("MazeRR", core.RouteAlgo.MazeRR),
    ]:
        for dname, denum in [("MST", core.NetDecompAlgo.MST), ("SteinerApprox", core.NetDecompAlgo.SteinerApprox)]:
            d = core.Design.from_json_string(gr_snap)
            gp = core.GlobalRouteParams()
            gp.algo = renum
            gp.decomp = denum
            gp.gcell_nx = 16
            gp.gcell_ny = 16
            gp.h_capacity = 8
            gp.v_capacity = 8
            gp.record_frames = False
            gr = core.run_global_routing(d, gp)
            gr_rows.append(
                {
                    "algo": rname,
                    "decomp": dname,
                    "total_wl_um": round(gr.total_wl_um, 2),
                    "total_overflow": gr.total_overflow,
                    "max_overflow": gr.max_overflow,
                    "via_count": gr.via_count,
                    "routed": gr.routed_nets,
                    "unrouted": gr.unrouted_nets,
                    "runtime_ms": round(gr.runtime_ms, 2),
                }
            )
    comp["global_routing"] = gr_rows
    for r in gr_rows:
        print(f"  GR {r['algo']:10s} {r['decomp']:13s} | WL={r['total_wl_um']:8.1f} | ovf={r['total_overflow']:3d} (max {r['max_overflow']}) | vias={r['via_count']:4d} | {r['runtime_ms']:6.1f}ms")

    # 2e. CTS: H-Tree vs Recursive Clustering
    cts_rows = []
    d_cts = make_synthetic_grid_design(500, seed=42)
    core.run_floorplan(d_cts, core.FloorplanParams(), False)
    pp = core.PlacementParams()
    pp.max_iters = 60
    pp.record_frames = False
    core.run_global_placement(d_cts, pp)
    core.run_legalization(d_cts, core.LegalizeParams())
    cts_snap = d_cts.to_json_string()
    for cname, cenum in [("HTree", core.CTSAlgo.HTree), ("RecursiveClustering", core.CTSAlgo.RecursiveClustering)]:
        d = core.Design.from_json_string(cts_snap)
        cp = core.CTSParams()
        cp.algo = cenum
        cr = core.run_cts(d, cp)
        cts_rows.append(
            {
                "algo": cname,
                "sinks": cr.sink_count,
                "buffers": cr.buffer_count,
                "clock_wl_um": round(cr.clock_wl_um, 2),
                "max_latency_ns": round(cr.max_latency_ns, 4),
                "min_latency_ns": round(cr.min_latency_ns, 4),
                "skew_ns": round(cr.clock_skew_ns, 4),
                "clock_power_mw": round(cr.estimated_clock_power_mw, 4),
                "runtime_ms": round(cr.runtime_ms, 2),
            }
        )
    comp["cts"] = cts_rows
    return comp


def run_gpu_parity_benchmarks() -> dict[str, Any]:
    print("\n=== 3. CPU vs RTX 4090 GPU ANALYTICAL PLACEMENT ===")
    cuda_info = probe_cuda()
    print(f"  CUDA probe: {cuda_info}")
    rows = []
    for n in [1000, 10000, 50000]:
        d = make_synthetic_grid_design(n, seed=42)
        fp = core.FloorplanParams()
        fp.generate_tracks = False
        core.run_floorplan(d, fp, False)
        rp = core.PlacementParams()
        rp.algo = core.PlacementAlgo.Random
        rp.seed = 42
        rp.record_frames = False
        core.run_global_placement(d, rp)
        cmp = compare_cpu_vs_gpu(d, max_iters=60, seed=42)
        compact = {k: v for k, v in cmp.items() if k not in ("cpu_history", "gpu_history")}
        rows.append({"n_cells": n, **compact})
        print(
            f"  N={n:6d} | dev={compact.get('gpu_device_used')} | "
            f"CPU={compact.get('cpu_runtime_ms',0):.1f}ms (HPWL {compact.get('cpu_hpwl_after_um',0):.0f}) | "
            f"GPU={compact.get('gpu_runtime_ms',0):.1f}ms (HPWL {compact.get('gpu_hpwl_after_um',0):.0f}) | "
            f"speedup={compact.get('speedup_cpu_over_gpu',0):.2f}x"
        )
    return {"cuda_info": cuda_info, "comparisons": rows}


def run_scale_benchmarks() -> list[dict[str, Any]]:
    print("\n=== 4. SCALE BENCHMARKS (100 -> 1,000,000 CELLS) ===")
    scale_rows = []
    for n in [100, 1000, 10000, 100000, 1000000]:
        t0 = time.perf_counter()
        d = make_synthetic_grid_design(n, seed=42)
        gen_ms = (time.perf_counter() - t0) * 1000.0
        t1 = time.perf_counter()
        hpwl_um = d.compute_hpwl(False) / d.tech.dbu_per_micron
        hpwl_ms = (time.perf_counter() - t1) * 1000.0
        row: dict[str, Any] = {
            "n_cells": n,
            "n_nets": len(d.nets),
            "db_build_ms": round(gen_ms, 1),
            "hpwl_ms": round(hpwl_ms, 2),
            "hpwl_um": round(hpwl_um, 1),
            "peak_rss_mb": round(core.get_peak_rss_mb(), 1),
        }
        if n <= 100000:
            fp = core.FloorplanParams()
            fp.generate_tracks = False
            fpr = core.run_floorplan(d, fp, False)
            row["fp_ms"] = round(fpr.runtime_ms, 1)
            pp = core.PlacementParams()
            pp.algo = core.PlacementAlgo.AnalyticalWA
            pp.max_iters = 40 if n <= 10000 else 15
            pp.grid_nx = 16 if n <= 10000 else 32
            pp.grid_ny = 16 if n <= 10000 else 32
            pp.record_frames = False
            ppr = core.run_global_placement(d, pp)
            row["gp_wa_ms"] = round(ppr.runtime_ms, 1)
            row["gp_ovf"] = round(ppr.overflow_final, 4)
            row["gp_hpwl_um"] = round(ppr.hpwl_after_um, 1)
            lr = core.run_legalization(d, core.LegalizeParams())
            row["abacus_ms"] = round(lr.runtime_ms, 1)
            row["abacus_ovlp"] = lr.overlap_count
            row["abacus_ok"] = lr.ok
        else:
            # 1M cells: verify C++ SpatialGrid overlap validator + GPU/CPU placement? Test validate(overlap=True, loops=False)!
            t2 = time.perf_counter()
            rep = d.validate(check_overlap=True, check_loops=False)
            row["validate_1m_ms"] = round((time.perf_counter() - t2) * 1000.0, 1)
            row["validate_1m_overlaps"] = rep.overlapping_pairs
            row["peak_rss_mb"] = round(core.get_peak_rss_mb(), 1)
        scale_rows.append(row)
        print(f"  N={n:7d} | build={row['db_build_ms']:7.1f}ms | hpwl={row['hpwl_ms']:6.2f}ms | rss={row['peak_rss_mb']:6.1f}MB | { {k:v for k,v in row.items() if k not in ('n_cells','n_nets','db_build_ms','hpwl_ms','hpwl_um','peak_rss_mb')} }")
    return scale_rows


def main() -> int:
    t_start = time.perf_counter()
    tools = probe_tools()
    sta_d = make_sta_reference_design()
    sta_r = core.run_sta(sta_d)
    sta_iv = independent_verify_sta_chain(sta_d)
    print(f"Independent STA reference check: {sta_iv}")

    # Gradient finite-diff checks
    d_grad = make_synthetic_grid_design(80, seed=42)
    core.run_floorplan(d_grad, core.FloorplanParams(), False)
    rp = core.PlacementParams()
    rp.algo = core.PlacementAlgo.Random
    rp.record_frames = False
    core.run_global_placement(d_grad, rp)
    g_lse = core.check_placement_gradients(d_grad, core.PlacementAlgo.AnalyticalLSE, 5.0, 1e-3, 40)
    g_wa = core.check_placement_gradients(d_grad, core.PlacementAlgo.AnalyticalWA, 5.0, 1e-3, 40)
    print(f"Grad check LSE: ok={g_lse.ok} max_rel={g_lse.max_rel_error:.3e} | WA: ok={g_wa.ok} max_rel={g_wa.max_rel_error:.3e}")

    rtl_res = run_rtl_flagship_suite()
    comp = run_algorithm_comparisons()
    gpu_res = run_gpu_parity_benchmarks()
    scale_res = run_scale_benchmarks()

    # Save master JSON
    master = {
        "timestamp": time.strftime("%Y-%m-%d %H:%M:%S"),
        "omp_threads": core.omp_max_threads(),
        "tools": {k: {"installed": v.get("installed"), "version": v.get("version"), "license": v.get("license")} for k, v in tools.items()},
        "independent_sta_ref": sta_iv,
        "grad_check": {
            "LSE": {"ok": g_lse.ok, "max_rel_error": g_lse.max_rel_error, "max_abs_error": g_lse.max_abs_error, "num_checked": g_lse.num_checked},
            "WA": {"ok": g_wa.ok, "max_rel_error": g_wa.max_rel_error, "max_abs_error": g_wa.max_abs_error, "num_checked": g_wa.num_checked},
        },
        "rtl_flagship": rtl_res,
        "comparisons": comp,
        "gpu_parity": gpu_res,
        "scale_benchmarks": scale_res,
        "total_wall_s": round(time.perf_counter() - t_start, 2),
    }
    out_json = OUT_DIR / "master_benchmark_results.json"
    out_json.write_text(json.dumps(master, indent=2, ensure_ascii=False), encoding="utf-8")
    print(f"\nSaved {out_json} in {master['total_wall_s']:.2f}s")

    # Run ExperimentManager report for Global Placement Pareto Frontier
    em = ExperimentManager(str(OUT_DIR / "exp_placement_pareto"))
    em.records = []
    for r in comp["global_placement"]:
        em.records.append(
            {
                "job_key": f"{r['design']}_{r['algo']}",
                "status": "ok",
                "design": r["design"],
                "algorithm": r["algo"],
                "seed": 42,
                "hpwl_um": r["hpwl_gp_um"],
                "overflow": r["overflow"],
                "runtime_ms": r["gp_ms"],
                "peak_rss_mb": round(core.get_peak_rss_mb(), 1),
                "provenance": "[AUTONOMOUS]",
            }
        )
    em.export_csv()
    em.export_json()
    em.generate_charts()
    em.export_html_report()

    return 0


if __name__ == "__main__":
    raise SystemExit(main())
