from __future__ import annotations

import json
import os
import subprocess
import sys
from pathlib import Path

import pytest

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
from edastudio.experiments import compute_pareto_frontier  # noqa: E402
from edastudio.external_tools import check_rtl_iverilog, probe_tools, synthesize_rtl_yosys  # noqa: E402
from edastudio.flow import FlowController  # noqa: E402
from edastudio.gpu_placement import compare_cpu_vs_gpu, probe_cuda  # noqa: E402
from edastudio.i18n import tr  # noqa: E402


def test_core_loaded_and_openmp():
    assert core.HAS_CORE is True
    assert core.omp_max_threads() >= 1


def test_nangate45_loading():
    d = core.Design()
    res = core.load_nangate45(d)
    assert res["ok"] is True
    assert len(d.lib.cells) >= 130
    assert len(d.tech.layers) >= 6
    assert d.tech.dbu_per_micron == 2000


def test_i18n_en_zh_parity():
    from edastudio.i18n import TRANSLATIONS
    assert set(TRANSLATIONS["en"].keys()) == set(TRANSLATIONS["zh"].keys())
    assert len(TRANSLATIONS["en"]) >= 200
    assert any(TRANSLATIONS["en"][k] != TRANSLATIONS["zh"][k] for k in TRANSLATIONS["en"])


def test_independent_sta_chain():
    d = make_sta_reference_design()
    res = core.run_sta(d)
    iv = independent_verify_sta_chain(d)
    assert res.ok is True
    assert res.used_liberty_lut is True
    assert iv["ok"] is True, iv


def test_finite_difference_gradients():
    d = make_synthetic_grid_design(60, seed=7)
    core.run_floorplan(d, core.FloorplanParams(), False)
    rp = core.PlacementParams()
    rp.algo = core.PlacementAlgo.Random
    rp.record_frames = False
    core.run_global_placement(d, rp)
    g_lse = core.check_placement_gradients(d, core.PlacementAlgo.AnalyticalLSE, 5.0, 1e-3, 30)
    g_wa = core.check_placement_gradients(d, core.PlacementAlgo.AnalyticalWA, 5.0, 1e-3, 30)
    assert g_lse.ok and g_lse.max_rel_error < 1e-3
    assert g_wa.ok and g_wa.max_rel_error < 1e-3


def test_macro_floorplan_bstar_vs_seqpair():
    for algo in (core.MacroAlgo.BStarTreeSA, core.MacroAlgo.SequencePairSA):
        d = make_macro_heavy_design(n_macros=4, n_stdcells=120, seed=42)
        fp = core.FloorplanParams()
        fp.macro_algo = algo
        fp.sa_iterations = 250
        r = core.run_floorplan(d, fp, True)
        assert r.ok is True
        assert r.overlap_um2 == pytest.approx(0.0, abs=1e-3)
        assert r.num_rows > 0
        assert len(r.frames) > 0


def test_placement_legalization_dp_and_independent_checks():
    d = make_synthetic_grid_design(160, seed=42)
    core.run_floorplan(d, core.FloorplanParams(), False)
    pp = core.PlacementParams()
    pp.algo = core.PlacementAlgo.AnalyticalWA
    pp.max_iters = 60
    pp.record_frames = False
    pr = core.run_global_placement(d, pp)
    assert pr.ok is True

    lr = core.run_legalization(d, core.LegalizeParams())
    assert lr.ok is True
    assert lr.overlap_count == 0
    assert lr.unplaced_cells == 0

    hpwl_before_dp = d.compute_hpwl(False)
    dr = core.run_detailed_placement(d, core.DetailedPlaceParams())
    assert dr.final_legal is True
    assert d.compute_hpwl(False) <= hpwl_before_dp

    iv_hpwl = independent_verify_hpwl(d)
    iv_leg = independent_verify_legality(d)
    iv_conn = independent_verify_connectivity(d)
    assert iv_hpwl["ok"] is True, iv_hpwl
    assert iv_leg["ok"] is True, iv_leg
    assert iv_conn["ok"] is True, iv_conn


def test_routing_drc_power_ir_cts_and_exports(tmp_path: Path):
    d = make_congested_design(n_cells=80, seed=42)
    core.run_floorplan(d, core.FloorplanParams(), False)
    pp = core.PlacementParams()
    pp.max_iters = 40
    pp.record_frames = False
    core.run_global_placement(d, pp)
    core.run_legalization(d, core.LegalizeParams())

    gr = core.run_global_routing(d, core.GlobalRouteParams())
    assert gr.routed_nets > 0

    # CTS requires sequential clock sinks (test on synthetic_grid which contains DFFs + clk)
    d_cts = make_synthetic_grid_design(120, seed=7)
    core.run_floorplan(d_cts, core.FloorplanParams(), False)
    pp_c = core.PlacementParams()
    pp_c.max_iters = 30
    pp_c.record_frames = False
    core.run_global_placement(d_cts, pp_c)
    core.run_legalization(d_cts, core.LegalizeParams())
    cr = core.run_cts(d_cts, core.CTSParams())
    assert cr.ok is True
    assert cr.sink_count > 0

    pw = core.run_power_ir(d, core.PowerParams())
    assert pw.ok is True
    assert pw.ir_solved is True
    assert pw.total_power_mw > 0.0
    assert pw.vdd_min_v <= pw.voltage_v

    drc = core.run_educational_drc(d, True)
    assert drc.is_signoff is False

    gds = tmp_path / "test.gds"
    svg = tmp_path / "test.svg"
    def_p = tmp_path / "test.def"
    bs_dir = tmp_path / "bookshelf"
    bs_dir.mkdir()
    assert core.write_gdsii(str(gds), d) is True
    gs = core.inspect_gdsii(str(gds))
    assert gs.ok is True and gs.structures >= 1
    assert core.write_svg(str(svg), d) is True and svg.stat().st_size > 200
    assert core.write_def(str(def_p), d) is True and def_p.stat().st_size > 100
    assert core.write_bookshelf(str(bs_dir), "demo", d) is True


def test_pareto_frontier():
    recs = [
        {"hpwl": 100, "rt": 10},
        {"hpwl": 120, "rt": 5},
        {"hpwl": 150, "rt": 12},  # dominated
        {"hpwl": 90, "rt": 20},
    ]
    front = compute_pareto_frontier(recs, "hpwl", "rt", minimize_x=True, minimize_y=True)
    assert len(front) == 3
    assert all(not (r["hpwl"] == 150 and r["rt"] == 12) for r in front)


def test_external_yosys_and_iverilog(tmp_path: Path):
    tools = probe_tools()
    if not tools["yosys"]["installed"]:
        pytest.skip("Yosys not installed")
    rtl = str(ROOT / "examples" / "rtl" / "adder8.v")
    lib = str(ROOT / "pdks" / "nangate45" / "lib" / "NangateOpenCellLibrary_typical.lib")
    iv = check_rtl_iverilog([rtl], top_module="adder8")
    assert iv["ok"] is True
    sy = synthesize_rtl_yosys(
        [rtl], "adder8", lib, str(tmp_path / "a.json"), str(tmp_path / "a.v"), str(tmp_path / "y.log")
    )
    assert sy["ok"] is True
    assert sy["cell_count"] > 0


def test_gpu_parity_small():
    cuda = probe_cuda()
    d = make_synthetic_grid_design(200, seed=42)
    core.run_floorplan(d, core.FloorplanParams(), False)
    rp = core.PlacementParams()
    rp.algo = core.PlacementAlgo.Random
    rp.record_frames = False
    core.run_global_placement(d, rp)
    cmp = compare_cpu_vs_gpu(d, max_iters=25, seed=42)
    assert cmp["cpu_hpwl_um"] > 0.0
    assert cmp["gpu_hpwl_um"] > 0.0
    if cuda["available"]:
        assert "cuda" in cmp["gpu_device_used"] or cmp.get("fallback_reason")


def test_cli_tools_and_flow(tmp_path: Path):
    env = os.environ.copy()
    env["PYTHONPATH"] = str(ROOT / "python")
    env["PYTHONIOENCODING"] = "utf-8"
    r1 = subprocess.run(
        [sys.executable, "-m", "edastudio.cli", "tools", "--json"],
        cwd=str(ROOT),
        env=env,
        capture_output=True,
        text=True,
        timeout=30,
    )
    assert r1.returncode == 0
    data = json.loads(r1.stdout)
    assert "external_tools" in data and "yosys" in data["external_tools"]

    r2 = subprocess.run(
        [
            sys.executable,
            "-m",
            "edastudio.cli",
            "flow",
            "--mode",
            "reference_yosys",
            "--rtl",
            str(ROOT / "examples" / "rtl" / "counter.v"),
            "--top",
            "counter",
            "--work-dir",
            str(tmp_path / "cli_counter"),
        ],
        cwd=str(ROOT),
        env=env,
        capture_output=True,
        text=True,
        timeout=120,
    )
    assert r2.returncode == 0, r2.stderr


def test_gui_smoke_offscreen():
    env = os.environ.copy()
    env["PYTHONPATH"] = str(ROOT / "python")
    env["QT_QPA_PLATFORM"] = "offscreen"
    env["PYTHONIOENCODING"] = "utf-8"
    code = (
        "from PySide6.QtWidgets import QApplication;"
        "from edastudio.gui.main_window import EDAStudioMainWindow;"
        "app = QApplication([]);"
        "w = EDAStudioMainWindow();"
        "w.load_demo_design();"
        "res = w.run_full_flow_sync();"
        "assert res and len(w.layout_viewer.canvas._design.instances) > 0;"
        "perf = w.layout_viewer.canvas.benchmark_render_1m(1000000);"
        "assert perf['render_ms'] < 2000 and perf['image_ok'] == 1.0;"
        "print('GUI_SMOKE_OK', len(w.layout_viewer.canvas._design.instances), round(perf['render_ms'], 1), round(perf['fps_equiv'], 2))"
    )
    r = subprocess.run(
        [sys.executable, "-c", code],
        cwd=str(ROOT),
        env=env,
        capture_output=True,
        text=True,
        timeout=120,
    )
    assert r.returncode == 0, r.stderr + r.stdout
    assert "GUI_SMOKE_OK" in r.stdout
