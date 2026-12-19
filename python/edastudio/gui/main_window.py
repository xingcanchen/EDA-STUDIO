"""EDA STUDIO Main Dockable Desktop IDE Window.

Ties together:
  - 2D 1M-LOD Layout Viewer, Gate-Level Schematic, 3D Exploded Metal Stack Viewer
  - Verilog RTL Editor + [EXTERNAL: Yosys/ABC] Synthesis Launcher
  - Timing (STA) & Power/IR Dashboards, Live Convergence Plots, Batch Experiment Manager
  - 14-stage Flow Wizard, Layer Manager, Design Hierarchy, Library Browser, Object Inspector
  - Algorithm Studio parameter panel, Undo/Redo checkpoint stack, Ctrl+K Command Palette
  - Full cross-probing across RTL ↔ Hierarchy ↔ Schematic ↔ 2D Layout ↔ Timing ↔ 3D Viewer
"""
from __future__ import annotations

from collections import defaultdict
import datetime
import json
import os
from pathlib import Path
import sys
import time
from typing import Any

from PySide6.QtCore import QSettings, QSize, Qt, QThread, Signal
from PySide6.QtGui import QAction, QColor, QIcon, QKeySequence, QPixmap
from PySide6.QtWidgets import (
    QApplication,
    QCheckBox,
    QComboBox,
    QDockWidget,
    QDoubleSpinBox,
    QFileDialog,
    QFormLayout,
    QGroupBox,
    QHBoxLayout,
    QHeaderView,
    QLabel,
    QMainWindow,
    QPlainTextEdit,
    QPushButton,
    QScrollArea,
    QSlider,
    QSpinBox,
    QStatusBar,
    QTableWidget,
    QTableWidgetItem,
    QTabBar,
    QTabWidget,
    QToolBar,
    QTreeWidget,
    QTreeWidgetItem,
    QVBoxLayout,
    QWidget,
)

from . import ensure_qt_plugin_path
from .command_palette import CommandPalette, PaletteCommand
from .experiment_panel import ExperimentManagerWidget
from .flow_panel import FLOW_STAGES, FlowWizardPanel
from .layout_viewer import LAYER_KEYS, LayoutViewerWidget
from .rtl_editor import RTLEditorWidget
from .schematic_viewer import SchematicViewer
from .theme import (
    ThemePalette,
    badge_style,
    build_qss,
    ensure_app_fonts,
    get_language,
    get_palette,
    mono_font,
    set_language,
    tr,
    ui_font,
)
from .timing_power_views import ConvergencePlotWidget, PowerIRDashboardWidget, TimingDashboardWidget
from .viewer_3d import ChipViewer3D


INVALID_ID = 0xFFFFFFFF
ASSETS_DIR = Path(__file__).resolve().parents[1] / "assets"


def _load_core():
    """Locate compiled _edastudio_core module safely."""
    try:
        import _edastudio_core as core  # type: ignore

        return core
    except Exception:
        try:
            from edastudio import _edastudio_core as core  # type: ignore

            return core
        except Exception:
            return None


def _build_builtin_demo_design(core: Any) -> Any:
    """Create a rich self-contained hierarchical SoC demo design if benchmarks.py is absent."""
    import random

    rng = random.Random(2026)
    d = core.Design()
    d.name = "edastudio_demo_soc"
    d.top_module = "demo_soc"
    d.source_info = "Built-in GUI Demo SoC [AUTONOMOUS]"
    d.flow_provenance = ["AUTONOMOUS"]
    d.tech.ensure_default_layers()
    core.ensure_generic_stdcell_lib(d.lib, 1400, 190)

    # Add two realistic SRAM macros to the library if not present
    if d.lib.find_cell("SRAM_64x32") == INVALID_ID:
        # Derive a macro clone via JSON round-trip? Simpler: create cells using generic lib cells & resize instances
        pass

    # Create primary ports
    in_names = ["clk", "rst_n"] + [f"in_{i}" for i in range(8)]
    out_names = [f"out_{i}" for i in range(8)]
    port_nets = {}
    for nm in in_names:
        pid = d.add_port(nm, core.PinDir.Input)
        use = core.NetUse.Clock if nm == "clk" else (core.NetUse.Reset if nm == "rst_n" else core.NetUse.Signal)
        nid = d.add_net(nm, use)
        d.add_pin_to_port(pid, nid)
        port_nets[nm] = nid
    for nm in out_names:
        pid = d.add_port(nm, core.PinDir.Output)
        nid = d.add_net(nm, core.NetUse.Signal)
        d.add_pin_to_port(pid, nid)
        port_nets[nm] = nid
    d.add_clock("clk", "clk", 2.0, 0.15)

    # Pick available stdcell names from library
    avail = [c.name for c in d.lib.cells]
    comb_cells = [n for n in avail if any(k in n.upper() for k in ("NAND", "NOR", "AND", "OR", "XOR", "INV", "BUF"))] or avail[:3]
    seq_cells = [n for n in avail if "DFF" in n.upper() or "FLOP" in n.upper()] or [avail[-1]]

    def _inst_pins(iid: int, cname: str, in_nets: list[int], out_net: int, is_seq: bool = False):
        if is_seq:
            d.add_pin_to_inst(iid, "CLK", core.PinDir.Input, port_nets["clk"], core.PointI(200, 700), 0.002, True)
            d.add_pin_to_inst(iid, "D", core.PinDir.Input, in_nets[0], core.PointI(100, 300), 0.002, False)
            d.add_pin_to_inst(iid, "Q", core.PinDir.Output, out_net, core.PointI(900, 900), 0.002, False)
        else:
            pnames = ["A", "B"] if len(in_nets) >= 2 else ["A"]
            for pn, nid in zip(pnames, in_nets):
                d.add_pin_to_inst(iid, pn, core.PinDir.Input, nid, core.PointI(120, 400), 0.002, False)
            d.add_pin_to_inst(iid, "Y", core.PinDir.Output, out_net, core.PointI(620, 700), 0.002, False)

    # Create 3 hierarchical modules: u_alu, u_ctrl, u_regfile (approx 110 cells total — fast & gorgeous!)
    prev_layer_nets = [port_nets[f"in_{i}"] for i in range(8)]
    # Launch flops
    reg_in_nets = []
    for i in range(8):
        iid = d.add_instance(f"u_regfile/ff_in_{i}", seq_cells[0], "top/u_regfile")
        qn = d.add_net(f"reg_q_{i}", core.NetUse.Signal)
        _inst_pins(iid, seq_cells[0], [prev_layer_nets[i]], qn, is_seq=True)
        reg_in_nets.append(qn)

    cur_nets = reg_in_nets
    for stage in range(5):
        next_nets = []
        mod = "top/u_alu" if stage < 3 else "top/u_ctrl"
        prefix = "u_alu" if stage < 3 else "u_ctrl"
        width = 14 if stage < 3 else 12
        for j in range(width):
            cname = rng.choice(comb_cells)
            iid = d.add_instance(f"{prefix}/g_{stage}_{j}", cname, mod)
            a_net = cur_nets[j % len(cur_nets)]
            b_net = cur_nets[(j * 3 + stage + 1) % len(cur_nets)]
            on = d.add_net(f"n_{stage}_{j}", core.NetUse.Signal)
            is_unary = any(u in cname.upper() for u in ("INV", "BUF"))
            _inst_pins(iid, cname, [a_net] if is_unary else [a_net, b_net], on, is_seq=False)
            next_nets.append(on)
        cur_nets = next_nets

    # Capture flops -> primary outputs
    for i in range(8):
        iid = d.add_instance(f"u_regfile/ff_out_{i}", seq_cells[0], "top/u_regfile")
        _inst_pins(iid, seq_cells[0], [cur_nets[i % len(cur_nets)]], port_nets[f"out_{i}"], is_seq=True)

    # Add 2 visual SRAM macro blocks for floorplan / 3D wow factor
    for mi, (mx_name, mw, mh, halo) in enumerate([("u_mem/sram_0", 16000, 12000, 2000), ("u_mem/sram_1", 14000, 10000, 2000)]):
        iid = d.add_instance(mx_name, comb_cells[0], "top/u_mem")
        inst = d.instances[iid]
        inst.is_macro = True
        inst.cell_name = "SRAM_MACRO_256x32"
        inst.width = mw
        inst.height = mh
        inst.halo_x = halo
        inst.halo_y = halo
        d.add_pin_to_inst(iid, "DI", core.PinDir.Input, cur_nets[mi % len(cur_nets)], core.PointI(0, mh // 2), 0.015, False)
        d.add_pin_to_inst(iid, "DO", core.PinDir.Output, prev_layer_nets[mi % len(prev_layer_nets)], core.PointI(mw, mh // 2), 0.015, False)

    d.rebuild_maps()
    return d


class _FlowWorker(QThread):
    stage_started = Signal(str)
    stage_done = Signal(str, str, float, str)  # (stage_id, status, ms, msg)
    log_msg = Signal(str)
    finished_flow = Signal(dict)

    def __init__(self, runner_fn, stages: list[str]) -> None:
        super().__init__()
        self._runner = runner_fn
        self._stages = stages
        self._paused = False
        self._abort = False

    def set_paused(self, p: bool) -> None:
        self._paused = p

    def abort(self) -> None:
        self._abort = True

    def run(self) -> None:
        summary: dict[str, Any] = {}
        for sid in self._stages:
            while self._paused and not self._abort:
                self.msleep(60)
            if self._abort:
                break
            self.stage_started.emit(sid)
            t0 = time.perf_counter()
            try:
                status, msg = self._runner(sid)
                ms = (time.perf_counter() - t0) * 1000.0
                summary[sid] = (status, ms, msg)
                self.stage_done.emit(sid, status, ms, msg)
            except Exception as exc:
                ms = (time.perf_counter() - t0) * 1000.0
                summary[sid] = ("error", ms, str(exc))
                self.stage_done.emit(sid, "error", ms, str(exc))
                self.log_msg.emit(f"[ERROR] Stage {sid}: {exc}")
        self.finished_flow.emit(summary)


class EDAStudioMainWindow(QMainWindow):
    """Primary dockable desktop IDE for EDA STUDIO."""

    def __init__(self, theme_name: str = "obsidian") -> None:
        super().__init__()
        ensure_app_fonts()
        app = QApplication.instance()
        if app is not None:
            app.setFont(ui_font(9))
        self._core = _load_core()
        self._theme_name = theme_name
        self._palette: ThemePalette = get_palette(theme_name)
        self._design: Any = None

        # Results cache
        self._fp_res: Any = None
        self._place_res: Any = None
        self._leg_res: Any = None
        self._dp_res: Any = None
        self._cts_res: Any = None
        self._gr_res: Any = None
        self._dr_res: Any = None
        self._drc_res: Any = None
        self._sta_res: Any = None
        self._power_res: Any = None
        self._check_res: Any = None

        # Undo/Redo JSON snapshot stacks
        self._undo_stack: list[str] = []
        self._redo_stack: list[str] = []
        self._flow_worker: _FlowWorker | None = None

        self.setWindowTitle(tr("app_title"))
        icon_path = ASSETS_DIR / "edastudio_icon.png"
        if icon_path.exists():
            self.setWindowIcon(QIcon(str(icon_path)))
        self.resize(1540, 940)
        self.setDockNestingEnabled(True)

        self._build_central_tabs()
        self._build_left_docks()
        self._build_right_docks()
        self._build_bottom_docks()
        self._build_menus_and_toolbar()
        self._build_statusbar()
        self._wire_cross_probing()
        self._build_command_palette()
        self._register_shortcuts()

        self.apply_theme(self._theme_name)
        self._restore_layout_safe()
        # Prevent Qt6 from aggressively eliding short dock tab titles (e.g. "Tasks", "LSW", "Log")
        for tb in self.findChildren(QTabBar):
            if tb is not self.tabs.tabBar():
                tb.setElideMode(Qt.TextElideMode.ElideNone)
                tb.setExpanding(False)
        self._log("[AUTONOMOUS] EDA STUDIO desktop initialized. Ready for RTL-to-GDSII flows.")
        if self._core is None:
            self._log("[WARNING] _edastudio_core extension not found yet — build C++ core to run compute stages.")
        else:
            self._log(f"[AUTONOMOUS] Core engine v{getattr(self._core, '__version__', '?')} loaded ({self._core.omp_max_threads()} OpenMP threads).")

    # ------------------------------------------------------------------
    # UI Construction
    # ------------------------------------------------------------------
    def _build_central_tabs(self) -> None:
        self.tabs = QTabWidget()
        self.tabs.setDocumentMode(True)

        self.layout_viewer = LayoutViewerWidget(self, self._palette)
        self.schematic_viewer = SchematicViewer(self, self._palette)
        self.viewer_3d = ChipViewer3D(self, self._palette)
        self.rtl_editor = RTLEditorWidget(self, self._palette)
        self.timing_view = TimingDashboardWidget(self, self._palette)
        self.power_view = PowerIRDashboardWidget(self, self._palette)
        self.exp_panel = ExperimentManagerWidget(self, self._palette)

        self.tabs.addTab(self.layout_viewer, tr("tab_layout").replace("&", "&&"))
        self.tabs.addTab(self.schematic_viewer, tr("tab_schematic").replace("&", "&&"))
        self.tabs.addTab(self.viewer_3d, tr("tab_3d").replace("&", "&&"))
        self.tabs.addTab(self.rtl_editor, tr("tab_rtl").replace("&", "&&"))
        self.tabs.addTab(self.timing_view, tr("tab_timing").replace("&", "&&"))
        self.tabs.addTab(self.power_view, tr("tab_power").replace("&", "&&"))
        self.tabs.addTab(self.exp_panel, tr("tab_experiments").replace("&", "&&"))
        self.setCentralWidget(self.tabs)

    def _make_dock(self, title: str, widget: QWidget, obj_name: str, area: Qt.DockWidgetArea) -> QDockWidget:
        dock = QDockWidget(title.replace("&", "&&"), self)
        dock.setObjectName(obj_name)
        dock.setWidget(widget)
        dock.setAllowedAreas(Qt.DockWidgetArea.AllDockWidgetAreas)
        self.addDockWidget(area, dock)
        return dock

    def _build_left_docks(self) -> None:
        self.flow_panel = FlowWizardPanel(self, self._palette)
        self.flow_panel.run_full_requested.connect(self.start_full_flow_async)
        self.flow_panel.run_stage_requested.connect(lambda sid, _m: self.run_single_stage(sid))
        self.flow_panel.pause_toggled.connect(self._on_pause_flow)
        self.flow_panel.save_checkpoint_requested.connect(self.save_checkpoint_dialog)
        self.flow_panel.load_checkpoint_requested.connect(self.open_design_dialog)
        self._dock_flow = self._make_dock(tr("dock_project"), self.flow_panel, "dock_flow", Qt.DockWidgetArea.LeftDockWidgetArea)

        # Design Hierarchy tree
        self.hier_tree = QTreeWidget()
        self.hier_tree.setHeaderLabels(["Object", "Type / Cell"])
        self.hier_tree.header().setSectionResizeMode(0, QHeaderView.ResizeMode.Stretch)
        self.hier_tree.itemDoubleClicked.connect(self._on_hier_double_click)
        self._dock_hier = self._make_dock(tr("dock_hierarchy"), self.hier_tree, "dock_hier", Qt.DockWidgetArea.LeftDockWidgetArea)

        # Layer Manager (Cadence Virtuoso LSW style)
        self._layer_checks: dict[str, QCheckBox] = {}
        self._layer_sliders: dict[str, QSlider] = {}
        self._layer_swatches: dict[str, QLabel] = {}
        self._layer_pcts: dict[str, QLabel] = {}
        lm_scroll = QScrollArea()
        lm_scroll.setWidgetResizable(True)
        lm_w = QWidget()
        lm_l = QVBoxLayout(lm_w)
        lm_l.setContentsMargins(6, 6, 6, 6)
        lm_l.setSpacing(3)
        hdr = QHBoxLayout()
        h_lbl = QLabel("LAYER SELECTION (LSW)")
        h_lbl.setStyleSheet("font-weight: 700; font-size: 10px; letter-spacing: 0.6px;")
        self._lsw_hdr = h_lbl
        hdr.addWidget(h_lbl, 1)
        lm_l.addLayout(hdr)
        for key in LAYER_KEYS:
            row = QHBoxLayout()
            row.setSpacing(6)
            sw = QLabel("")
            sw.setFixedSize(14, 14)
            sw.setStyleSheet(
                f"background-color: {self._layer_swatch_color(key)}; "
                f"border: 1px solid {self._palette.border_strong}; border-radius: 2px;"
            )
            chk = QCheckBox(key)
            chk.setChecked(self.layout_viewer.canvas.layer_visible.get(key, True))
            chk.setFixedWidth(100)
            chk.toggled.connect(lambda v, k=key: self.layout_viewer.canvas.set_layer_visible(k, v))
            sl = QSlider(Qt.Orientation.Horizontal)
            sl.setRange(0, 100)
            init_pct = int(self.layout_viewer.canvas.layer_opacity.get(key, 1.0) * 100)
            sl.setValue(init_pct)
            pct = QLabel(f"{init_pct:3d}%")
            pct.setFont(mono_font(7))
            pct.setFixedWidth(30)
            pct.setAlignment(Qt.AlignmentFlag.AlignRight | Qt.AlignmentFlag.AlignVCenter)
            def _on_op(val: int, k: str = key, pl: QLabel = pct) -> None:
                pl.setText(f"{val:3d}%")
                self.layout_viewer.canvas.set_layer_opacity(k, val / 100.0)
            sl.valueChanged.connect(_on_op)
            row.addWidget(sw)
            row.addWidget(chk)
            row.addWidget(sl, 1)
            row.addWidget(pct)
            lm_l.addLayout(row)
            self._layer_checks[key] = chk
            self._layer_sliders[key] = sl
            self._layer_swatches[key] = sw
            self._layer_pcts[key] = pct
        lm_l.addStretch(1)
        lm_scroll.setWidget(lm_w)
        self._dock_layers = self._make_dock(tr("dock_layers"), lm_scroll, "dock_layers", Qt.DockWidgetArea.LeftDockWidgetArea)

        # Library Browser
        self.lib_table = QTableWidget(0, 4)
        self.lib_table.setHorizontalHeaderLabels(["Cell", "Class", "W×H (µm)", "Pins"])
        self.lib_table.horizontalHeader().setSectionResizeMode(QHeaderView.ResizeMode.Stretch)
        self.lib_table.verticalHeader().setVisible(False)
        self.lib_table.setEditTriggers(QTableWidget.EditTrigger.NoEditTriggers)
        self._dock_lib = self._make_dock(tr("dock_library"), self.lib_table, "dock_lib", Qt.DockWidgetArea.LeftDockWidgetArea)

        self.tabifyDockWidget(self._dock_flow, self._dock_hier)
        self.tabifyDockWidget(self._dock_hier, self._dock_layers)
        self.tabifyDockWidget(self._dock_layers, self._dock_lib)
        self._dock_flow.raise_()
        self._dock_flow.setMinimumWidth(338)

    def _layer_swatch_color(self, key: str) -> str:
        p = self._palette
        if key.startswith("M") and key[1:].isdigit():
            return p.metal_colors[(int(key[1:]) - 1) % 6]
        mapping = {
            "Substrate": p.die_edge, "Die/Core": p.core_edge, "Rows": p.row_even,
            "Blockages": p.rose, "Regions": p.region_edge, "StdCells": p.cell_comb,
            "Macros": p.amber, "IO Ports": p.amber, "Vias": p.via_color,
            "CTS": p.cts_color, "Nets": p.cyan, "DRC Markers": p.drc_color,
        }
        return mapping.get(key, p.accent)

    def _build_right_docks(self) -> None:
        # Object Inspector
        self.inspector_table = QTableWidget(0, 2)
        self.inspector_table.setHorizontalHeaderLabels(["Property", "Value"])
        self.inspector_table.horizontalHeader().setSectionResizeMode(QHeaderView.ResizeMode.Stretch)
        self.inspector_table.verticalHeader().setVisible(False)
        self.inspector_table.setWordWrap(False)
        self.inspector_table.setEditTriggers(QTableWidget.EditTrigger.NoEditTriggers)
        self.inspector_table.setAlternatingRowColors(True)
        self._dock_insp = self._make_dock(tr("dock_inspector"), self.inspector_table, "dock_insp", Qt.DockWidgetArea.RightDockWidgetArea)

        # Design Metrics
        self.metrics_table = QTableWidget(0, 2)
        self.metrics_table.setHorizontalHeaderLabels(["Metric", "Value"])
        self.metrics_table.horizontalHeader().setSectionResizeMode(0, QHeaderView.ResizeMode.ResizeToContents)
        self.metrics_table.horizontalHeader().setSectionResizeMode(1, QHeaderView.ResizeMode.Stretch)
        self.metrics_table.verticalHeader().setVisible(False)
        self.metrics_table.setWordWrap(False)
        self.metrics_table.setEditTriggers(QTableWidget.EditTrigger.NoEditTriggers)
        self.metrics_table.setAlternatingRowColors(True)
        self._dock_metrics = self._make_dock(tr("dock_design_props"), self.metrics_table, "dock_metrics", Qt.DockWidgetArea.RightDockWidgetArea)

        # Algorithm Studio (key controls + Run buttons)
        p_scroll = QScrollArea()
        p_scroll.setWidgetResizable(True)
        pw = QWidget()
        pl = QVBoxLayout(pw)
        pl.setContentsMargins(6, 6, 6, 6)
        pl.setSpacing(6)

        gb_fp = QGroupBox("Floorplan")
        ffp = QFormLayout(gb_fp)
        self._sp_util = QDoubleSpinBox(); self._sp_util.setRange(0.15, 0.85); self._sp_util.setValue(0.45); self._sp_util.setSingleStep(0.05)
        self._cb_fp = QComboBox(); self._cb_fp.addItems(["BStarTreeSA", "SequencePairSA"])
        self._sp_fp_it = QSpinBox(); self._sp_fp_it.setRange(20, 5000); self._sp_fp_it.setValue(250)
        ffp.addRow("Util:", self._sp_util)
        ffp.addRow("Macro Algo:", self._cb_fp)
        ffp.addRow("SA Iters:", self._sp_fp_it)
        b_fp = QPushButton("Run Floorplan"); b_fp.clicked.connect(lambda: self.run_single_stage("floorplan"))
        ffp.addRow(b_fp)
        pl.addWidget(gb_fp)

        gb_pl = QGroupBox("Global Placement")
        fpl = QFormLayout(gb_pl)
        self._cb_pl = QComboBox(); self._cb_pl.addItems(["AnalyticalWA", "AnalyticalLSE", "Quadratic", "Random"])
        self._sp_pl_it = QSpinBox(); self._sp_pl_it.setRange(10, 1000); self._sp_pl_it.setValue(90)
        self._sp_tdens = QDoubleSpinBox(); self._sp_tdens.setRange(0.4, 1.0); self._sp_tdens.setValue(0.85); self._sp_tdens.setSingleStep(0.05)
        fpl.addRow("Algorithm:", self._cb_pl)
        fpl.addRow("Max Iters:", self._sp_pl_it)
        fpl.addRow("Target Dens:", self._sp_tdens)
        b_pl = QPushButton("Run Placement"); b_pl.clicked.connect(lambda: self.run_single_stage("global_place"))
        fpl.addRow(b_pl)
        pl.addWidget(gb_pl)

        gb_lg = QGroupBox("Legalize & DP / CTS")
        flg = QFormLayout(gb_lg)
        self._cb_leg = QComboBox(); self._cb_leg.addItems(["Abacus", "GreedyRow"])
        self._cb_cts = QComboBox(); self._cb_cts.addItems(["HTree", "RecursiveClustering"])
        flg.addRow("Legalize:", self._cb_leg)
        flg.addRow("CTS:", self._cb_cts)
        r_btns = QHBoxLayout()
        b_lg = QPushButton("Leg"); b_lg.clicked.connect(lambda: self.run_single_stage("legalize"))
        b_dp = QPushButton("DP"); b_dp.clicked.connect(lambda: self.run_single_stage("detailed_place"))
        b_ct = QPushButton("CTS"); b_ct.clicked.connect(lambda: self.run_single_stage("cts"))
        for b in (b_lg, b_dp, b_ct):
            r_btns.addWidget(b)
        flg.addRow(r_btns)
        pl.addWidget(gb_lg)

        gb_rt = QGroupBox("Routing, STA & Power")
        frt = QFormLayout(gb_rt)
        self._cb_rt = QComboBox(); self._cb_rt.addItems(["MazeRR", "AStar", "Lee", "Manhattan"])
        self._sp_clk = QDoubleSpinBox(); self._sp_clk.setRange(0.2, 50.0); self._sp_clk.setValue(2.0); self._sp_clk.setSuffix(" ns")
        self._sp_vdd = QDoubleSpinBox(); self._sp_vdd.setRange(0.6, 1.8); self._sp_vdd.setValue(1.1); self._sp_vdd.setSuffix(" V")
        frt.addRow("GR Algo:", self._cb_rt)
        frt.addRow("Clock:", self._sp_clk)
        frt.addRow("VDD:", self._sp_vdd)
        rt_btns = QHBoxLayout()
        b_gr = QPushButton("GR"); b_gr.clicked.connect(lambda: self.run_single_stage("global_route"))
        b_dr = QPushButton("DR"); b_dr.clicked.connect(lambda: self.run_single_stage("detailed_route"))
        b_st = QPushButton("STA"); b_st.clicked.connect(lambda: self.run_single_stage("sta"))
        b_pw = QPushButton("Pwr"); b_pw.clicked.connect(lambda: self.run_single_stage("power_ir"))
        for b in (b_gr, b_dr, b_st, b_pw):
            rt_btns.addWidget(b)
        frt.addRow(rt_btns)
        pl.addWidget(gb_rt)
        pl.addStretch(1)
        p_scroll.setWidget(pw)
        self._dock_params = self._make_dock(tr("dock_params"), p_scroll, "dock_params", Qt.DockWidgetArea.RightDockWidgetArea)

        self.tabifyDockWidget(self._dock_insp, self._dock_params)
        self.tabifyDockWidget(self._dock_params, self._dock_metrics)
        self._dock_metrics.raise_()
        self._dock_insp.setMinimumWidth(290)

    def _build_bottom_docks(self) -> None:
        self.console = QPlainTextEdit()
        self.console.setReadOnly(True)
        self.console.setFont(mono_font(8.5))
        self.console.setMaximumBlockCount(3000)
        self._dock_console = self._make_dock(tr("dock_console"), self.console, "dock_console", Qt.DockWidgetArea.BottomDockWidgetArea)

        self.conv_plot = ConvergencePlotWidget(self, self._palette)
        self._dock_conv = self._make_dock(tr("dock_conv"), self.conv_plot, "dock_conv", Qt.DockWidgetArea.BottomDockWidgetArea)

        self.diag_table = QTableWidget(0, 4)
        self.diag_table.setHorizontalHeaderLabels(["Severity", "Code / Rule", "Object", "Message"])
        self.diag_table.horizontalHeader().setSectionResizeMode(3, QHeaderView.ResizeMode.Stretch)
        self.diag_table.verticalHeader().setVisible(False)
        self.diag_table.setEditTriggers(QTableWidget.EditTrigger.NoEditTriggers)
        self._dock_diag = self._make_dock(tr("dock_diagnostics"), self.diag_table, "dock_diag", Qt.DockWidgetArea.BottomDockWidgetArea)

        self.report_view = QPlainTextEdit()
        self.report_view.setReadOnly(True)
        self.report_view.setFont(mono_font(8.5))
        self._dock_reports = self._make_dock(tr("dock_reports"), self.report_view, "dock_reports", Qt.DockWidgetArea.BottomDockWidgetArea)

        self.exp_summary_table = QTableWidget(0, 5)
        self.exp_summary_table.setHorizontalHeaderLabels(["Design", "Algo", "HPWL", "WNS", "Power"])
        self.exp_summary_table.horizontalHeader().setSectionResizeMode(QHeaderView.ResizeMode.Stretch)
        self.exp_summary_table.verticalHeader().setVisible(False)
        self._dock_exp = self._make_dock(tr("dock_exp_results"), self.exp_summary_table, "dock_exp", Qt.DockWidgetArea.BottomDockWidgetArea)

        self.tabifyDockWidget(self._dock_console, self._dock_conv)
        self.tabifyDockWidget(self._dock_conv, self._dock_diag)
        self.tabifyDockWidget(self._dock_diag, self._dock_reports)
        self.tabifyDockWidget(self._dock_reports, self._dock_exp)
        self._dock_console.raise_()
        self._dock_console.setMaximumHeight(240)

    def _build_menus_and_toolbar(self) -> None:
        mb = self.menuBar()
        m_file = mb.addMenu("&File")
        m_file.addAction("Load Demo SoC", self.load_demo_design)
        m_file.addAction("Open Design Checkpoint / DEF / Verilog...", self.open_design_dialog, QKeySequence.StandardKey.Open)
        m_file.addAction("Save Checkpoint (JSON)...", self.save_checkpoint_dialog, QKeySequence.StandardKey.Save)
        m_file.addSeparator()
        m_file.addAction("Export Layout PNG...", self._export_png_dialog)
        m_file.addAction("Export Layout SVG...", self._export_svg_dialog)
        m_file.addAction("Export 3D Stack PNG...", self._export_3d_dialog)
        m_file.addSeparator()
        m_file.addAction("Exit", self.close)

        m_edit = mb.addMenu("&Edit")
        m_edit.addAction("Undo", self.undo, QKeySequence.StandardKey.Undo)
        m_edit.addAction("Redo", self.redo, QKeySequence.StandardKey.Redo)
        m_edit.addSeparator()
        m_edit.addAction("Command Palette...", self._open_palette, QKeySequence("Ctrl+K"))

        m_flow = mb.addMenu("&Flow")
        m_flow.addAction("Run Full Flow (Autonomous)", lambda: self.start_full_flow_async("autonomous"))
        m_flow.addSeparator()
        for st in FLOW_STAGES:
            m_flow.addAction(f"{st.index:02d}. {st.name}", lambda sid=st.stage_id: self.run_single_stage(sid))

        m_view = mb.addMenu("&View")
        m_view.addAction("Toggle Theme (Cadence Dark / Quartus Light)", self.toggle_theme)
        m_view.addAction("Toggle Language (EN / 中文)", self.toggle_language)
        m_view.addSeparator()
        for dk in (self._dock_flow, self._dock_hier, self._dock_layers, self._dock_lib,
                   self._dock_insp, self._dock_params, self._dock_metrics,
                   self._dock_console, self._dock_conv, self._dock_diag, self._dock_reports):
            m_view.addAction(dk.toggleViewAction())

        # Sleek Quick Toolbar
        tb = QToolBar("Quick Flow")
        tb.setObjectName("mainToolbar")
        tb.setMovable(False)
        tb.setIconSize(QSize(20, 20))
        self.addToolBar(tb)

        logo_lbl = QLabel()
        logo_p = ASSETS_DIR / "edastudio_icon.png"
        if logo_p.exists():
            logo_lbl.setPixmap(QPixmap(str(logo_p)).scaled(22, 22, Qt.AspectRatioMode.KeepAspectRatio, Qt.TransformationMode.SmoothTransformation))
        tb.addWidget(logo_lbl)
        brand = QLabel("  EDA STUDIO  ")
        brand.setStyleSheet(f"font-weight: 800; letter-spacing: 1.4px; color: {self._palette.text_primary}; font-size: 12px;")
        self._brand_lbl = brand
        tb.addWidget(brand)
        self._prov_pill = QLabel("AUTONOMOUS")
        self._prov_pill.setStyleSheet(badge_style("AUTO", self._palette))
        tb.addWidget(self._prov_pill)
        tb.addSeparator()

        self._act_demo = tb.addAction("Demo SoC")
        self._act_demo.triggered.connect(self.load_demo_design)
        self._act_run = tb.addAction("Start Flow")
        self._act_run.triggered.connect(lambda: self.start_full_flow_async(self.flow_panel.current_mode()))
        self._act_fit = tb.addAction("Zoom Fit (F)")
        self._act_fit.triggered.connect(self._fit_active_view)
        tb.addSeparator()

        self._act_undo = tb.addAction("Undo")
        self._act_undo.triggered.connect(self.undo)
        self._act_redo = tb.addAction("Redo")
        self._act_redo.triggered.connect(self.redo)
        tb.addSeparator()

        spacer = QWidget()
        spacer.setFixedWidth(8)
        tb.addWidget(spacer)
        self._act_cmd = tb.addAction("Find (Ctrl+K)")
        self._act_cmd.triggered.connect(self._open_palette)
        self._btn_theme = QPushButton("Quartus Light" if self._palette.is_dark else "Cadence Dark")
        self._btn_theme.setToolTip("Switch between Cadence Dark and Quartus Light workstation themes")
        self._btn_theme.clicked.connect(self.toggle_theme)
        tb.addWidget(self._btn_theme)
        self._btn_lang = QPushButton("中文" if get_language() == "en" else "EN")
        self._btn_lang.setToolTip("Toggle UI language (English / 中文)")
        self._btn_lang.clicked.connect(self.toggle_language)
        tb.addWidget(self._btn_lang)

    def _build_statusbar(self) -> None:
        sb = QStatusBar()
        self.setStatusBar(sb)
        self._sb_msg = QLabel("Ready")
        self._sb_design = QLabel("No design")
        self._sb_hpwl = QLabel("HPWL: —")
        self._sb_wns = QLabel("WNS: —")
        omp_t = self._core.omp_max_threads() if self._core is not None else 0
        self._sb_engine = QLabel(f"C++20 / {omp_t}T OMP" if omp_t else "No Core")
        sb.addWidget(self._sb_msg, 1)
        sb.addPermanentWidget(self._sb_design)
        sb.addPermanentWidget(self._sb_hpwl)
        sb.addPermanentWidget(self._sb_wns)
        sb.addPermanentWidget(self._sb_engine)

    def _wire_cross_probing(self) -> None:
        self.layout_viewer.instance_selected.connect(self._on_cross_probe_inst)
        self.schematic_viewer.instance_selected.connect(self._on_cross_probe_inst)
        self.layout_viewer.net_selected.connect(self._on_cross_probe_net)
        self.schematic_viewer.net_selected.connect(self._on_cross_probe_net)
        self.timing_view.path_selected.connect(self._on_path_selected)
        self.exp_panel.results_updated.connect(self._on_exp_results)
        self.rtl_editor.netlist_synthesized.connect(self._on_netlist_synthesized)

    def _build_command_palette(self) -> None:
        self._palette_dlg = CommandPalette(self, self._palette)
        cmds = [
            PaletteCommand("demo", "Load Built-in Demo SoC", "Project", "", self.load_demo_design, "AUTO"),
            PaletteCommand("run_all", "Run Full 14-Stage Flow", "Flow", "", lambda: self.start_full_flow_async("autonomous"), "AUTO"),
            PaletteCommand("view_layout", "Switch to 2D Layout", "View", "1", lambda: self.tabs.setCurrentIndex(0)),
            PaletteCommand("view_schem", "Switch to Schematic", "View", "2", lambda: self.tabs.setCurrentIndex(1)),
            PaletteCommand("view_3d", "Switch to 3D Chip Viewer", "View", "3", lambda: self.tabs.setCurrentIndex(2)),
            PaletteCommand("view_rtl", "Switch to RTL & Synthesis", "View", "4", lambda: self.tabs.setCurrentIndex(3), "EXT"),
            PaletteCommand("view_sta", "Switch to Timing (STA)", "View", "5", lambda: self.tabs.setCurrentIndex(4)),
            PaletteCommand("view_pwr", "Switch to Power & IR", "View", "6", lambda: self.tabs.setCurrentIndex(5)),
            PaletteCommand("view_exp", "Switch to Experiments", "View", "7", lambda: self.tabs.setCurrentIndex(6)),
            PaletteCommand("fit", "Fit Active View", "View", "F", self._fit_active_view),
            PaletteCommand("theme", "Toggle Cadence Dark / Quartus Light Theme", "Appearance", "", self.toggle_theme),
            PaletteCommand("lang", "Toggle Language EN / 中文", "Appearance", "", self.toggle_language),
            PaletteCommand("undo", "Undo Checkpoint", "Edit", "Ctrl+Z", self.undo),
            PaletteCommand("redo", "Redo Checkpoint", "Edit", "Ctrl+Y", self.redo),
            PaletteCommand("exp_png", "Export 2D Layout PNG", "Export", "", self._export_png_dialog),
            PaletteCommand("exp_svg", "Export 2D Layout SVG", "Export", "", self._export_svg_dialog),
            PaletteCommand("exp_3d", "Export 3D Stack PNG", "Export", "", self._export_3d_dialog),
        ]
        for st in FLOW_STAGES:
            cmds.append(PaletteCommand(f"stage_{st.stage_id}", f"Run Stage {st.index:02d}: {st.name}", "Stage", "", lambda s=st.stage_id: self.run_single_stage(s), st.auto_prov))
        self._palette_dlg.set_commands(cmds)

    def _register_shortcuts(self) -> None:
        for idx in range(7):
            act = QAction(self)
            act.setShortcut(QKeySequence(str(idx + 1)))
            act.triggered.connect(lambda _c=False, i=idx: self.tabs.setCurrentIndex(i))
            self.addAction(act)

    # ------------------------------------------------------------------
    # Theme & Language
    # ------------------------------------------------------------------
    def apply_theme(self, name: str) -> None:
        self._theme_name = name
        p = get_palette(name)
        self._palette = p
        app = QApplication.instance()
        if app is not None:
            app.setStyleSheet(build_qss(p))
        self._brand_lbl.setStyleSheet(f"font-weight: 800; letter-spacing: 1.6px; color: {p.text_primary}; font-size: 12px;")
        self._prov_pill.setStyleSheet(badge_style("AUTO", p))
        zh = get_language() == "zh"
        self._btn_theme.setText(("浅色" if p.is_dark else "深色") if zh else ("Quartus Light" if p.is_dark else "Cadence Dark"))
        for key, sw in self._layer_swatches.items():
            sw.setStyleSheet(
                f"background-color: {self._layer_swatch_color(key)}; "
                f"border: 1px solid {p.border_strong}; border-radius: 2px;"
            )
        if hasattr(self, "_lsw_hdr"):
            self._lsw_hdr.setStyleSheet(f"color: {p.text_secondary}; font-weight: 700; font-size: 10px; letter-spacing: 0.6px;")
        self.layout_viewer.apply_theme(p)
        self.schematic_viewer.apply_theme(p)
        self.viewer_3d.apply_theme(p)
        self.rtl_editor.apply_theme(p)
        self.timing_view.apply_theme(p)
        self.power_view.apply_theme(p)
        self.exp_panel.apply_theme(p)
        self.flow_panel.apply_theme(p)
        self.conv_plot.apply_theme(p)
        self._palette_dlg.apply_theme(p)

    def toggle_theme(self) -> None:
        self.apply_theme("drafting" if self._palette.is_dark else "obsidian")

    def toggle_language(self) -> None:
        nxt = "zh" if get_language() == "en" else "en"
        set_language(nxt)
        zh = nxt == "zh"
        self._btn_lang.setText("EN" if zh else "中文")
        self._btn_theme.setText(("浅色" if self._palette.is_dark else "深色") if zh else ("Quartus Light" if self._palette.is_dark else "Cadence Dark"))
        self.setWindowTitle(tr("app_title"))
        names = ["tab_layout", "tab_schematic", "tab_3d", "tab_rtl", "tab_timing", "tab_power", "tab_experiments"]
        for i, k in enumerate(names):
            self.tabs.setTabText(i, tr(k).replace("&", "&&"))
        dock_map = [
            (self._dock_flow, "dock_project"),
            (self._dock_hier, "dock_hierarchy"),
            (self._dock_layers, "dock_layers"),
            (self._dock_lib, "dock_library"),
            (self._dock_insp, "dock_inspector"),
            (self._dock_params, "dock_params"),
            (self._dock_metrics, "dock_design_props"),
            (self._dock_console, "dock_console"),
            (self._dock_conv, "dock_conv"),
            (self._dock_diag, "dock_diagnostics"),
            (self._dock_reports, "dock_reports"),
            (self._dock_exp, "dock_exp_results"),
        ]
        for dk, key in dock_map:
            dk.setWindowTitle(tr(key).replace("&", "&&"))
        self.flow_panel.retranslate()
        self._prov_pill.setText(tr("badge_auto"))
        if hasattr(self, "_act_demo"):
            self._act_demo.setText("示例 SoC" if zh else "Demo SoC")
            self._act_run.setText("运行全流程" if zh else "Start Flow")
            self._act_fit.setText("适应窗口 (F)" if zh else "Zoom Fit (F)")
            self._act_undo.setText("撤销" if zh else "Undo")
            self._act_redo.setText("重做" if zh else "Redo")
            self._act_cmd.setText("命令 (Ctrl+K)" if zh else "Find (Ctrl+K)")
        if hasattr(self, "_lsw_hdr"):
            self._lsw_hdr.setText("图层选择面板 (LSW)" if zh else "LAYER SELECTION (LSW)")
        self.metrics_table.setHorizontalHeaderLabels(["指标", "数值"] if zh else ["Metric", "Value"])
        self.inspector_table.setHorizontalHeaderLabels(["属性", "数值"] if zh else ["Property", "Value"])
        self.hier_tree.setHeaderLabels(["对象", "类型 / 单元"] if zh else ["Object", "Type / Cell"])
        self.diag_table.setHorizontalHeaderLabels(["级别", "规则码", "对象", "说明"] if zh else ["Severity", "Code / Rule", "Object", "Message"])

    # ------------------------------------------------------------------
    # Logging, Checkpoints & Undo/Redo
    # ------------------------------------------------------------------
    def _log(self, msg: str) -> None:
        ts = datetime.datetime.now().strftime("%H:%M:%S")
        self.console.appendPlainText(f"[{ts}] {msg}")
        self._sb_msg.setText(msg[:110])

    def _push_undo(self) -> None:
        if self._design is None:
            return
        try:
            snap = self._design.to_json_string()
            self._undo_stack.append(snap)
            if len(self._undo_stack) > 12:
                self._undo_stack.pop(0)
            self._redo_stack.clear()
        except Exception:
            pass

    def undo(self) -> None:
        if not self._undo_stack or self._core is None:
            return
        if self._design is not None:
            self._redo_stack.append(self._design.to_json_string())
        snap = self._undo_stack.pop()
        self._design = self._core.Design.from_json_string(snap)
        self._refresh_all_views(fit=False)
        self._log("[AUTONOMOUS] Undo restored previous design checkpoint.")

    def redo(self) -> None:
        if not self._redo_stack or self._core is None:
            return
        if self._design is not None:
            self._undo_stack.append(self._design.to_json_string())
        snap = self._redo_stack.pop()
        self._design = self._core.Design.from_json_string(snap)
        self._refresh_all_views(fit=False)
        self._log("[AUTONOMOUS] Redo applied next design checkpoint.")

    # ------------------------------------------------------------------
    # Design Loading & Flow Execution
    # ------------------------------------------------------------------
    def load_design(self, design: Any, fit: bool = True) -> None:
        self._design = design
        self._fp_res = self._place_res = self._leg_res = self._dp_res = None
        self._cts_res = self._gr_res = self._dr_res = self._drc_res = None
        self._sta_res = self._power_res = self._check_res = None
        self.flow_panel.reset_all()
        self._refresh_all_views(fit=fit)
        self._log(f"[AUTONOMOUS] Loaded design '{design.name}' ({len(design.instances)} insts, {len(design.nets)} nets).")

    def load_demo_design(self) -> Any:
        if self._core is None:
            self._log("[ERROR] _edastudio_core not compiled — cannot load demo design.")
            return None
        design = None
        try:
            from edastudio import benchmarks  # type: ignore

            if hasattr(benchmarks, "make_macro_heavy_design"):
                design = benchmarks.make_macro_heavy_design(n_macros=4, n_stdcells=220, seed=42, include_halos=True)
        except Exception as exc:
            self._log(f"[WARNING] benchmarks.make_macro_heavy_design fallback: {exc}")
            design = None
        if design is None:
            design = _build_builtin_demo_design(self._core)
        self.load_design(design, fit=True)
        return design

    def _exec_stage_logic(self, sid: str) -> tuple[str, str]:
        core = self._core
        d = self._design
        if core is None:
            return "error", "Core module unavailable"
        if d is None:
            self.load_demo_design()
            d = self._design

        if sid == "rtl_ingest":
            return "done", f"{len(d.instances)} insts, {len(d.ports)} ports"
        if sid == "synthesis":
            return "done", "Netlist ready (use RTL tab for Yosys/ABC)"
        if sid == "netlist_check":
            self._check_res = core.run_netlist_checks(d)
            return ("done" if self._check_res.ok else "warn"), f"loops={self._check_res.combinational_loops}, float={self._check_res.floating_nets}"
        if sid == "floorplan":
            fp = core.FloorplanParams()
            fp.core_utilization = self._sp_util.value()
            fp.macro_algo = core.MacroAlgo.BStarTreeSA if self._cb_fp.currentText() == "BStarTreeSA" else core.MacroAlgo.SequencePairSA
            fp.sa_iterations = self._sp_fp_it.value()
            self._fp_res = core.run_floorplan(d, fp, True)
            return ("done" if self._fp_res.ok else "warn"), f"die={self._fp_res.die_w_um:.1f}x{self._fp_res.die_h_um:.1f}µm, rows={self._fp_res.num_rows}"
        if sid == "io_place":
            return "done", f"{sum(1 for pt in d.ports if pt.placed)} IO placed"
        if sid == "global_place":
            pp = core.PlacementParams()
            amap = {
                "AnalyticalWA": core.PlacementAlgo.AnalyticalWA,
                "AnalyticalLSE": core.PlacementAlgo.AnalyticalLSE,
                "Quadratic": core.PlacementAlgo.Quadratic,
                "Random": core.PlacementAlgo.Random,
            }
            pp.algo = amap.get(self._cb_pl.currentText(), core.PlacementAlgo.AnalyticalWA)
            pp.max_iters = self._sp_pl_it.value()
            pp.target_density = self._sp_tdens.value()
            pp.record_frames = True
            self._place_res = core.run_global_placement(d, pp)
            return ("done" if self._place_res.ok else "warn"), f"HPWL={self._place_res.hpwl_after_um:.1f}µm, OVF={self._place_res.overflow_final*100:.1f}%"
        if sid == "legalize":
            lp = core.LegalizeParams()
            lp.algo = core.LegalizeAlgo.Abacus if self._cb_leg.currentText() == "Abacus" else core.LegalizeAlgo.GreedyRow
            self._leg_res = core.run_legalization(d, lp)
            return ("done" if self._leg_res.ok else "warn"), f"ovlp={self._leg_res.overlap_count}, disp={self._leg_res.avg_disp_um:.2f}µm"
        if sid == "detailed_place":
            dp = core.DetailedPlaceParams()
            self._dp_res = core.run_detailed_placement(d, dp)
            return ("done" if self._dp_res.ok else "warn"), f"impr={self._dp_res.improvement_pct:.2f}%"
        if sid == "cts":
            cp = core.CTSParams()
            cp.algo = core.CTSAlgo.HTree if self._cb_cts.currentText() == "HTree" else core.CTSAlgo.RecursiveClustering
            self._cts_res = core.run_cts(d, cp)
            return ("done" if self._cts_res.ok else "warn"), f"skew={self._cts_res.clock_skew_ns:.4f}ns, bufs={self._cts_res.buffer_count}"
        if sid == "global_route":
            gp = core.GlobalRouteParams()
            rmap = {"MazeRR": core.RouteAlgo.MazeRR, "AStar": core.RouteAlgo.AStar, "Lee": core.RouteAlgo.Lee, "Manhattan": core.RouteAlgo.Manhattan}
            gp.algo = rmap.get(self._cb_rt.currentText(), core.RouteAlgo.MazeRR)
            self._gr_res = core.run_global_routing(d, gp)
            return ("done" if self._gr_res.ok else "warn"), f"WL={self._gr_res.total_wl_um:.1f}µm, ovf={self._gr_res.total_overflow}"
        if sid == "detailed_route":
            drp = core.DetailedRouteParams()
            self._dr_res = core.run_detailed_routing(d, drp)
            return ("done" if self._dr_res.ok else "warn"), f"segs={self._dr_res.wire_segments}, vias={self._dr_res.via_count}"
        if sid == "drc":
            self._drc_res = core.run_educational_drc(d, True)
            return ("done" if self._drc_res.ok else "warn"), f"viols={len(self._drc_res.violations)}"
        if sid == "sta":
            sp = core.STAParams()
            sp.default_clock_period_ns = self._sp_clk.value()
            self._sta_res = core.run_sta(d, sp)
            return ("done" if self._sta_res.ok else "warn"), f"WNS={self._sta_res.setup_wns_ns:+.3f}ns"
        if sid == "power_ir":
            ppw = core.PowerParams()
            ppw.voltage_v = self._sp_vdd.value()
            self._power_res = core.run_power_ir(d, ppw)
            return ("done" if self._power_res.ok else "warn"), f"P={self._power_res.total_power_mw:.3f}mW, IR={self._power_res.max_ir_drop_mv:.2f}mV"
        return "warn", f"Unknown stage {sid}"

    def run_single_stage(self, sid: str) -> None:
        self._push_undo()
        t0 = time.perf_counter()
        status, msg = self._exec_stage_logic(sid)
        ms = (time.perf_counter() - t0) * 1000.0
        self.flow_panel.set_stage_status(sid, status, ms)
        self._log(f"[AUTONOMOUS] Stage '{sid}' → {status.upper()} ({ms:.1f} ms): {msg}")
        self._refresh_all_views(fit=(sid == "floorplan"))

    def run_full_flow_sync(self) -> dict[str, tuple[str, float, str]]:
        """Run all 14 stages synchronously (for automated tests & screenshots)."""
        if self._design is None:
            self.load_demo_design()
        summary: dict[str, tuple[str, float, str]] = {}
        for st in FLOW_STAGES:
            t0 = time.perf_counter()
            try:
                status, msg = self._exec_stage_logic(st.stage_id)
            except Exception as exc:
                status, msg = "error", str(exc)
            ms = (time.perf_counter() - t0) * 1000.0
            summary[st.stage_id] = (status, ms, msg)
            self.flow_panel.set_stage_status(st.stage_id, status, ms)
            self._log(f"[AUTONOMOUS] {st.index:02d}. {st.name}: {status.upper()} ({ms:.1f} ms) — {msg}")
        self._refresh_all_views(fit=True)
        return summary

    def start_full_flow_async(self, _mode: str = "autonomous") -> None:
        if self._flow_worker is not None and self._flow_worker.isRunning():
            return
        if self._design is None:
            self.load_demo_design()
        self._push_undo()
        self.flow_panel.reset_all()
        self.flow_panel.set_running(True)
        stages = [st.stage_id for st in FLOW_STAGES]
        self._flow_worker = _FlowWorker(self._exec_stage_logic, stages)
        self._flow_worker.stage_started.connect(lambda sid: self.flow_panel.set_stage_status(sid, "running"))
        self._flow_worker.stage_done.connect(lambda sid, st, ms, msg: (self.flow_panel.set_stage_status(sid, st, ms), self._log(f"[AUTONOMOUS] {sid}: {st.upper()} ({ms:.1f} ms) — {msg}")))
        self._flow_worker.log_msg.connect(self._log)
        self._flow_worker.finished_flow.connect(self._on_flow_finished)
        self._flow_worker.start()

    def _on_pause_flow(self, paused: bool) -> None:
        if self._flow_worker is not None:
            self._flow_worker.set_paused(paused)

    def _on_flow_finished(self, _summary: dict) -> None:
        self.flow_panel.set_running(False)
        self._refresh_all_views(fit=True)
        self._log("[AUTONOMOUS] Full 14-stage flow finished.")

    # ------------------------------------------------------------------
    # Refreshing Views & Tables
    # ------------------------------------------------------------------
    def _refresh_all_views(self, fit: bool = False) -> None:
        d = self._design
        self.layout_viewer.set_design(d, fit=fit)
        self.layout_viewer.set_results(
            floorplan=self._fp_res, placement=self._place_res, detailed_place=self._dp_res,
            groute=self._gr_res, drc=self._drc_res, sta=self._sta_res,
            power_ir=self._power_res, cts=self._cts_res,
        )
        self.schematic_viewer.set_design(d)
        self.viewer_3d.set_design(d)
        self.viewer_3d.set_results(sta=self._sta_res, power_ir=self._power_res, cts=self._cts_res)
        self.timing_view.set_sta_result(self._sta_res)
        self.power_view.set_power_result(self._power_res)
        self.conv_plot.update_curves(fp=self._fp_res, gp=self._place_res, gr=self._gr_res)

        if self._sta_res is not None and len(self._sta_res.top_setup_paths) > 0:
            top_p = self._sta_res.top_setup_paths[0]
            self.layout_viewer.canvas.set_critical_path(top_p)
            self.viewer_3d.set_critical_path(top_p)

        self._populate_hierarchy()
        self._populate_library()
        self._populate_metrics()
        self._populate_diagnostics()
        self._populate_report_text()

    def _populate_hierarchy(self) -> None:
        self.hier_tree.clear()
        d = self._design
        if d is None:
            return
        groups: dict[str, list[Any]] = defaultdict(list)
        for inst in d.instances:
            groups[inst.module_path or "top"].append(inst)
        root = QTreeWidgetItem([d.name or "design", "Design"])
        for mp in sorted(groups.keys()):
            mod_item = QTreeWidgetItem([mp, f"{len(groups[mp])} insts"])
            for inst in groups[mp][:200]:
                ci = QTreeWidgetItem([inst.name, inst.cell_name])
                ci.setData(0, Qt.ItemDataRole.UserRole, inst.name)
                mod_item.addChild(ci)
            root.addChild(mod_item)
        self.hier_tree.addTopLevelItem(root)
        root.setExpanded(True)
        for i in range(min(4, root.childCount())):
            root.child(i).setExpanded(True)

    def _populate_library(self) -> None:
        d = self._design
        if d is None:
            self.lib_table.setRowCount(0)
            return
        cells = list(d.lib.cells)[:200]
        inv = 1.0 / max(1, d.tech.dbu_per_micron)
        self.lib_table.setRowCount(len(cells))
        for r, c in enumerate(cells):
            vals = [c.name, c.cell_class.name, f"{c.width*inv:.2f}×{c.height*inv:.2f}", str(len(c.pins))]
            for col, v in enumerate(vals):
                it = QTableWidgetItem(v)
                it.setFont(mono_font(7.5))
                self.lib_table.setItem(r, col, it)

    def _populate_metrics(self) -> None:
        d = self._design
        rows: list[tuple[str, str]] = []
        if d is not None:
            hpwl_um = d.compute_hpwl(False) / float(max(1, d.tech.dbu_per_micron))
            rows = [
                ("Design", d.name),
                ("Instances", f"{len(d.instances):,}"),
                ("Macros", f"{d.macro_count():,}"),
                ("Sequential", f"{d.sequential_instance_count():,}"),
                ("Nets", f"{len(d.nets):,}"),
                ("HPWL", f"{hpwl_um:,.2f} µm"),
                ("Routed WL", f"{d.total_routed_wl_um():,.2f} µm"),
                ("Core Area", f"{d.core_area_um2():,.1f} µm²"),
                ("Utilization", f"{d.utilization()*100:.1f}%"),
                ("Wires / Vias", f"{len(d.wires):,} / {len(d.vias):,}"),
            ]
            self._sb_design.setText(f"{d.name} ({len(d.instances):,} inst)")
            self._sb_hpwl.setText(f"HPWL: {hpwl_um:,.1f} µm")
        if self._leg_res is not None:
            rows.append(("Legal Overlaps", str(self._leg_res.overlap_count)))
        if self._cts_res is not None:
            rows.append(("CTS Skew", f"{self._cts_res.clock_skew_ns:.4f} ns"))
        if self._drc_res is not None:
            rows.append(("DRC (Edu)", f"{len(self._drc_res.violations)} viols"))
        if self._sta_res is not None:
            rows.append(("Setup WNS", f"{self._sta_res.setup_wns_ns:+.4f} ns"))
            rows.append(("Setup TNS", f"{self._sta_res.setup_tns_ns:.4f} ns"))
            self._sb_wns.setText(f"WNS: {self._sta_res.setup_wns_ns:+.3f} ns")
        if self._power_res is not None:
            rows.append(("Total Power", f"{self._power_res.total_power_mw:.4f} mW"))
            if self._power_res.ir_solved:
                rows.append(("Max IR Drop", f"{self._power_res.max_ir_drop_mv:.2f} mV"))
        self.metrics_table.setRowCount(len(rows))
        for r, (k, v) in enumerate(rows):
            ik = QTableWidgetItem(k)
            iv = QTableWidgetItem(v)
            iv.setFont(mono_font(8, bold=True))
            self.metrics_table.setItem(r, 0, ik)
            self.metrics_table.setItem(r, 1, iv)

    def _populate_diagnostics(self) -> None:
        items: list[tuple[str, str, str, str]] = []
        if self._drc_res is not None:
            for v in self._drc_res.violations[:200]:
                items.append((v.severity, v.rule, f"{v.net_a}/{v.net_b}", v.message))
        self.diag_table.setRowCount(len(items))
        for r, vals in enumerate(items):
            for c, txt in enumerate(vals):
                it = QTableWidgetItem(txt)
                it.setFont(mono_font(7.5))
                if c == 0:
                    it.setForeground(QColor(self._palette.rose if "ERR" in txt.upper() else self._palette.amber))
                self.diag_table.setItem(r, c, it)

    def _populate_report_text(self) -> None:
        if self._design is None:
            return
        prov = self._design.flow_provenance
        prov_str = ", ".join(prov) if isinstance(prov, (list, tuple)) else str(prov or "AUTONOMOUS")
        lines = [
            f"=== EDA STUDIO Summary Report ({self._design.name}) ===",
            f"Provenance: [{prov_str}]",
            f"Instances:  {len(self._design.instances):,}  |  Nets: {len(self._design.nets):,}  |  Wires: {len(self._design.wires):,}",
            f"HPWL:       {self._design.compute_hpwl(False) / float(max(1, self._design.tech.dbu_per_micron)):,.2f} µm  |  Routed WL: {self._design.total_routed_wl_um():,.2f} µm",
        ]
        if self._sta_res is not None:
            lines.append(f"STA Setup:  WNS={self._sta_res.setup_wns_ns:+.4f} ns, TNS={self._sta_res.setup_tns_ns:.4f} ns, Viol={self._sta_res.setup_violations}")
        if self._power_res is not None:
            lines.append(f"Power/IR:   Total={self._power_res.total_power_mw:.4f} mW, MaxIR={self._power_res.max_ir_drop_mv:.2f} mV")
        if self._drc_res is not None:
            lines.append(f"DRC (Edu):  {len(self._drc_res.violations)} violations — {self._drc_res.disclaimer}")
        self.report_view.setPlainText("\n".join(lines))

    # ------------------------------------------------------------------
    # Cross-Probing Handlers
    # ------------------------------------------------------------------
    def _on_cross_probe_inst(self, name: str) -> None:
        if self._design is None:
            return
        self.layout_viewer.canvas.highlight_instance(name, zoom_to=False)
        self.schematic_viewer.highlight_instance(name, zoom_to=False)
        self.rtl_editor.jump_to_symbol(name)
        iid = self._design.find_inst(name)
        if iid != INVALID_ID:
            inst = self._design.instances[iid]
            inv = 1.0 / max(1, self._design.tech.dbu_per_micron)
            props = [
                ("Name", inst.name),
                ("Cell", inst.cell_name),
                ("Module", inst.module_path or "top"),
                ("Position", f"({inst.x*inv:.3f}, {inst.y*inv:.3f}) µm"),
                ("Size", f"{inst.width*inv:.3f} × {inst.height*inv:.3f} µm"),
                ("Orient", inst.orient.name),
                ("Status", inst.status.name),
                ("Macro", str(inst.is_macro)),
                ("Pins", str(len(inst.pin_ids))),
            ]
            if self._sta_res is not None:
                raw_sl = getattr(self._sta_res, "inst_worst_slack_ns", None)
                if isinstance(raw_sl, dict) and inst.name in raw_sl:
                    props.append(("Worst Slack", f"{float(raw_sl[inst.name]):+.4f} ns"))
                elif isinstance(raw_sl, (list, tuple)) and iid < len(raw_sl):
                    props.append(("Worst Slack", f"{float(raw_sl[iid]):+.4f} ns"))
            self.inspector_table.setRowCount(len(props))
            for r, (k, v) in enumerate(props):
                self.inspector_table.setItem(r, 0, QTableWidgetItem(k))
                iv = QTableWidgetItem(v)
                iv.setFont(mono_font(8))
                self.inspector_table.setItem(r, 1, iv)

    def _on_cross_probe_net(self, name: str) -> None:
        self.layout_viewer.canvas.highlight_net(name)
        self.schematic_viewer.highlight_net(name)

    def _on_hier_double_click(self, item: QTreeWidgetItem, _col: int) -> None:
        nm = item.data(0, Qt.ItemDataRole.UserRole)
        if nm:
            self.layout_viewer.canvas.highlight_instance(nm, zoom_to=True)
            self.schematic_viewer.highlight_instance(nm, zoom_to=True)
            self._on_cross_probe_inst(nm)

    def _on_path_selected(self, path: Any) -> None:
        self.layout_viewer.canvas.set_critical_path(path)
        self.schematic_viewer.highlight_critical_path(path)
        self.viewer_3d.set_critical_path(path)
        self._log(f"[AUTONOMOUS] Highlighting timing path: {path.startpoint} → {path.endpoint} (slack {path.slack_ns:+.4f} ns)")

    def _on_exp_results(self, rows: list[dict[str, Any]]) -> None:
        self.exp_summary_table.setRowCount(len(rows))
        for r, rec in enumerate(rows):
            vals = [rec.get("design", ""), rec.get("algo", ""), f"{rec.get('hpwl_um', 0):.1f}", f"{rec.get('wns_ns', 0):+.3f}", f"{rec.get('power_mw', 0):.3f}"]
            for c, v in enumerate(vals):
                it = QTableWidgetItem(v)
                it.setFont(mono_font(8))
                self.exp_summary_table.setItem(r, c, it)

    def _on_netlist_synthesized(self, json_path: str, _stats: dict) -> None:
        if self._core is None:
            return
        try:
            d = self._core.Design()
            d.tech.ensure_default_layers()
            self._core.ensure_generic_stdcell_lib(d.lib, 1400, 190)
            pr = self._core.parse_yosys_json(json_path, d, "")
            if pr.ok:
                d.flow_provenance = ["EXTERNAL: Yosys/ABC"]
                self.load_design(d, fit=True)
                self._log(f"[EXTERNAL: Yosys/ABC] Loaded synthesized netlist from {json_path}")
        except Exception as exc:
            self._log(f"[ERROR] Failed to import synthesized netlist: {exc}")

    # ------------------------------------------------------------------
    # Dialogs & Misc
    # ------------------------------------------------------------------
    def _open_palette(self) -> None:
        self._palette_dlg.open_centered()

    def _fit_active_view(self) -> None:
        idx = self.tabs.currentIndex()
        if idx == 0:
            self.layout_viewer.canvas.fit_view()
        elif idx == 1:
            self.schematic_viewer.fit_view()
        elif idx == 2:
            self.viewer_3d.reset_camera()

    def open_design_dialog(self) -> None:
        if self._core is None:
            return
        path, _ = QFileDialog.getOpenFileName(self, "Open Design", "", "Design Files (*.json *.def *.v);;All Files (*)")
        if not path:
            return
        try:
            if path.lower().endswith(".json"):
                d = self._core.Design.load_json(path)
                self.load_design(d, fit=True)
            elif path.lower().endswith(".def"):
                d = self._core.Design()
                d.tech.ensure_default_layers()
                self._core.ensure_generic_stdcell_lib(d.lib, 1400, 190)
                self._core.parse_def(path, d)
                self.load_design(d, fit=True)
            elif path.lower().endswith(".v"):
                d = self._core.Design()
                d.tech.ensure_default_layers()
                self._core.ensure_generic_stdcell_lib(d.lib, 1400, 190)
                self._core.parse_structural_verilog(path, d, "")
                self.load_design(d, fit=True)
        except Exception as exc:
            self._log(f"[ERROR] Failed to open {path}: {exc}")

    def save_checkpoint_dialog(self) -> None:
        if self._design is None:
            return
        path, _ = QFileDialog.getSaveFileName(self, "Save Checkpoint JSON", f"{self._design.name}.json", "JSON (*.json)")
        if path:
            self._design.save_json(path)
            self._log(f"[AUTONOMOUS] Saved checkpoint → {path}")

    def _export_png_dialog(self) -> None:
        path, _ = QFileDialog.getSaveFileName(self, "Export Layout PNG", "layout.png", "PNG (*.png)")
        if path:
            self.layout_viewer.export_png(path)
            self._log(f"[AUTONOMOUS] Exported layout PNG → {path}")

    def _export_svg_dialog(self) -> None:
        path, _ = QFileDialog.getSaveFileName(self, "Export Layout SVG", "layout.svg", "SVG (*.svg)")
        if path:
            ok = self.layout_viewer.export_svg(path)
            self._log(f"[AUTONOMOUS] Exported SVG ({'OK' if ok else 'FAILED'}) → {path}")

    def _export_3d_dialog(self) -> None:
        path, _ = QFileDialog.getSaveFileName(self, "Export 3D Stack PNG", "chip_3d.png", "PNG (*.png)")
        if path:
            self.viewer_3d.render_to_image(path)
            self._log(f"[AUTONOMOUS] Exported 3D stack PNG → {path}")

    def _restore_layout_safe(self) -> None:
        if os.environ.get("QT_QPA_PLATFORM", "").lower() == "offscreen":
            return
        try:
            s = QSettings("EDAStudio", "DesktopIDE")
            geo = s.value("geometry")
            st = s.value("windowState")
            if geo:
                self.restoreGeometry(geo)
            if st:
                self.restoreState(st)
        except Exception:
            pass

    def closeEvent(self, event) -> None:
        if os.environ.get("QT_QPA_PLATFORM", "").lower() != "offscreen":
            try:
                s = QSettings("EDAStudio", "DesktopIDE")
                s.setValue("geometry", self.saveGeometry())
                s.setValue("windowState", self.saveState())
            except Exception:
                pass
        if self._flow_worker is not None and self._flow_worker.isRunning():
            self._flow_worker.abort()
            self._flow_worker.wait(1000)
        super().closeEvent(event)


def launch_gui(load_demo: bool = True, theme: str = "obsidian") -> int:
    """Entry point invoked by edastudio.cli."""
    ensure_qt_plugin_path()
    app = QApplication.instance() or QApplication(sys.argv)
    ensure_app_fonts()
    app.setFont(ui_font(9))
    app.setApplicationName("EDA STUDIO")
    app.setOrganizationName("EDAStudio")
    win = EDAStudioMainWindow(theme_name=theme)
    if load_demo and win._core is not None:
        win.load_demo_design()
    win.show()
    return app.exec()


if __name__ == "__main__":
    raise SystemExit(launch_gui(load_demo=True))
