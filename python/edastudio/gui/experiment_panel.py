"""Batch Experiment Manager & Interactive Pareto Frontier Explorer."""
from __future__ import annotations

import csv
import json
from pathlib import Path
from typing import Any

import matplotlib
matplotlib.use("QtAgg")
from matplotlib.backends.backend_qtagg import FigureCanvasQTAgg
from matplotlib.figure import Figure
import numpy as np
from PySide6.QtCore import Qt, QThread, Signal
from PySide6.QtWidgets import (
    QCheckBox,
    QComboBox,
    QFileDialog,
    QGridLayout,
    QGroupBox,
    QHBoxLayout,
    QHeaderView,
    QLabel,
    QLineEdit,
    QProgressBar,
    QPushButton,
    QSplitter,
    QTableWidget,
    QTableWidgetItem,
    QVBoxLayout,
    QWidget,
)

from .theme import ThemePalette, get_palette, mono_font


def _pareto_front_indices(xs: np.ndarray, ys: np.ndarray, min_x: bool = True, min_y: bool = True) -> list[int]:
    """Return sorted indices of non-dominated Pareto frontier points."""
    n = len(xs)
    if n == 0:
        return []
    vx = xs if min_x else -xs
    vy = ys if min_y else -ys
    front = []
    for i in range(n):
        dominated = False
        for j in range(n):
            if i == j:
                continue
            if vx[j] <= vx[i] and vy[j] <= vy[i] and (vx[j] < vx[i] or vy[j] < vy[i]):
                dominated = True
                break
        if not dominated:
            front.append(i)
    front.sort(key=lambda idx: xs[idx])
    return front


class _BatchWorker(QThread):
    progress = Signal(int, int, str)
    row_ready = Signal(dict)
    finished_all = Signal(list)

    def __init__(self, jobs: list[dict[str, Any]], design_builder=None) -> None:
        super().__init__()
        self._jobs = jobs
        self._builder = design_builder
        self._cancel = False

    def run(self) -> None:
        results: list[dict[str, Any]] = []
        total = len(self._jobs)
        for i, job in enumerate(self._jobs):
            if self._cancel:
                break
            label = f"{job['design']} | {job['algo']} | seed={job['seed']}"
            self.progress.emit(i, total, label)
            rec = self._run_one(job)
            results.append(rec)
            self.row_ready.emit(rec)
        self.progress.emit(total, total, "Done")
        self.finished_all.emit(results)

    def _run_one(self, job: dict[str, Any]) -> dict[str, Any]:
        try:
            import _edastudio_core as core  # type: ignore

            from edastudio import benchmarks  # type: ignore

            name = job["design"].lower()
            if "macro" in name:
                d = benchmarks.make_macro_heavy_design(n_macros=4, n_stdcells=160, seed=job["seed"])
            elif "congest" in name:
                d = benchmarks.make_congested_design(seed=job["seed"])
            elif "sta" in name:
                d = benchmarks.make_sta_reference_design()
            else:
                n_cells = 140 if "alu" in name or "small" in name else 260
                d = benchmarks.make_synthetic_grid_design(n_cells=n_cells, seed=job["seed"])
            fp = core.FloorplanParams()
            fp.seed = job["seed"]
            core.run_floorplan(d, fp, False)

            pp = core.PlacementParams()
            algo_map = {
                "Quadratic": core.PlacementAlgo.Quadratic,
                "AnalyticalLSE": core.PlacementAlgo.AnalyticalLSE,
                "AnalyticalWA": core.PlacementAlgo.AnalyticalWA,
            }
            pp.algo = algo_map.get(job["algo"], core.PlacementAlgo.AnalyticalWA)
            pp.seed = job["seed"]
            pp.max_iters = 60
            pp.record_frames = False
            pr = core.run_global_placement(d, pp)

            lp = core.LegalizeParams()
            lp.algo = core.LegalizeAlgo.Abacus
            lr = core.run_legalization(d, lp)

            sr = core.run_sta(d)
            pwr = core.run_power_ir(d)
            return {
                "design": job["design"],
                "algo": job["algo"],
                "seed": job["seed"],
                "status": "OK" if pr.ok and lr.ok else "WARN",
                "hpwl_um": round(float(lr.hpwl_after_um), 2),
                "runtime_ms": round(float(pr.runtime_ms + lr.runtime_ms), 2),
                "overflow_pct": round(float(pr.overflow_final * 100.0), 2),
                "wns_ns": round(float(sr.setup_wns_ns), 4),
                "power_mw": round(float(pwr.total_power_mw), 4),
                "overlaps": int(lr.overlap_count),
            }
        except Exception as exc:
            return {
                "design": job["design"],
                "algo": job["algo"],
                "seed": job["seed"],
                "status": "ERR",
                "hpwl_um": 0.0,
                "runtime_ms": 0.0,
                "overflow_pct": 0.0,
                "wns_ns": 0.0,
                "power_mw": 0.0,
                "overlaps": -1,
                "error": str(exc),
            }


class ExperimentManagerWidget(QWidget):
    """Batch sweep configurator + sortable results table + Pareto Frontier plot."""

    results_updated = Signal(list)

    def __init__(self, parent: QWidget | None = None, palette: ThemePalette | None = None) -> None:
        super().__init__(parent)
        self._palette = palette or get_palette("obsidian")
        self._rows: list[dict[str, Any]] = []
        self._worker: _BatchWorker | None = None

        lay = QVBoxLayout(self)
        lay.setContentsMargins(8, 8, 8, 8)
        lay.setSpacing(8)

        # Config card
        cfg = QGroupBox("Batch Experiment Sweep  [AUTONOMOUS]")
        gl = QGridLayout(cfg)
        gl.setSpacing(6)

        gl.addWidget(QLabel("Designs (comma-sep):"), 0, 0)
        self._designs_edit = QLineEdit("alu8, simple_cpu, macro_soc")
        gl.addWidget(self._designs_edit, 0, 1, 1, 3)

        gl.addWidget(QLabel("Algorithms:"), 1, 0)
        self._chk_quad = QCheckBox("Quadratic")
        self._chk_lse = QCheckBox("AnalyticalLSE")
        self._chk_wa = QCheckBox("AnalyticalWA")
        self._chk_quad.setChecked(True)
        self._chk_lse.setChecked(True)
        self._chk_wa.setChecked(True)
        gl.addWidget(self._chk_quad, 1, 1)
        gl.addWidget(self._chk_lse, 1, 2)
        gl.addWidget(self._chk_wa, 1, 3)

        gl.addWidget(QLabel("Seeds:"), 2, 0)
        self._seeds_edit = QLineEdit("1, 2")
        self._seeds_edit.setFixedWidth(120)
        gl.addWidget(self._seeds_edit, 2, 1)

        gl.addWidget(QLabel("Pareto Axes:"), 2, 2)
        self._axis_cb = QComboBox()
        self._axis_cb.addItems(["HPWL vs Runtime", "Power vs WNS", "HPWL vs Overflow"])
        self._axis_cb.currentTextChanged.connect(lambda _t: self._plot_pareto())
        gl.addWidget(self._axis_cb, 2, 3)

        btn_row = QHBoxLayout()
        self._btn_launch = QPushButton("Launch Sweep")
        self._btn_launch.setProperty("accent", True)
        self._btn_launch.clicked.connect(self._launch)
        btn_row.addWidget(self._btn_launch)
        btn_csv = QPushButton("Export CSV")
        btn_csv.clicked.connect(self._export_csv)
        btn_row.addWidget(btn_csv)
        btn_json = QPushButton("Export JSON")
        btn_json.clicked.connect(self._export_json)
        btn_row.addWidget(btn_json)
        self._prog = QProgressBar()
        self._prog.setValue(0)
        btn_row.addWidget(self._prog, 1)
        gl.addLayout(btn_row, 3, 0, 1, 4)
        lay.addWidget(cfg)

        # Table + Pareto split
        split = QSplitter(Qt.Orientation.Horizontal)
        self._table = QTableWidget(0, 9)
        self._table.setHorizontalHeaderLabels(["Design", "Algorithm", "Seed", "Status", "HPWL (µm)", "Runtime (ms)", "OVF%", "WNS (ns)", "Power (mW)"])
        self._table.horizontalHeader().setSectionResizeMode(QHeaderView.ResizeMode.Stretch)
        self._table.setSortingEnabled(True)
        self._table.setAlternatingRowColors(True)
        self._table.setEditTriggers(QTableWidget.EditTrigger.NoEditTriggers)
        self._table.verticalHeader().setVisible(False)
        split.addWidget(self._table)

        self.fig = Figure(figsize=(4.6, 3.6), facecolor=self._palette.mpl_bg)
        self.canvas = FigureCanvasQTAgg(self.fig)
        self._ax = self.fig.add_subplot(111)
        split.addWidget(self.canvas)
        split.setSizes([600, 420])
        lay.addWidget(split, 1)

        self._plot_pareto()

    def apply_theme(self, p: ThemePalette) -> None:
        self._palette = p
        self.fig.set_facecolor(p.mpl_bg)
        self._plot_pareto()

    def set_results(self, rows: list[dict[str, Any]]) -> None:
        self._rows = list(rows)
        self._refresh_table()
        self._plot_pareto()

    def _launch(self) -> None:
        if self._worker is not None and self._worker.isRunning():
            return
        designs = [x.strip() for x in self._designs_edit.text().split(",") if x.strip()]
        algos = [a for a, chk in (("Quadratic", self._chk_quad), ("AnalyticalLSE", self._chk_lse), ("AnalyticalWA", self._chk_wa)) if chk.isChecked()]
        seeds = []
        for s in self._seeds_edit.text().split(","):
            s = s.strip()
            if s.isdigit():
                seeds.append(int(s))
        if not designs or not algos or not seeds:
            return
        jobs = [{"design": d, "algo": a, "seed": sd} for d in designs for a in algos for sd in seeds]
        self._rows.clear()
        self._table.setRowCount(0)
        self._btn_launch.setEnabled(False)
        self._prog.setRange(0, len(jobs))
        self._prog.setValue(0)
        self._worker = _BatchWorker(jobs)
        self._worker.progress.connect(lambda i, t, txt: (self._prog.setValue(i), self._prog.setFormat(f"{i}/{t} — {txt}")))
        self._worker.row_ready.connect(self._on_row)
        self._worker.finished_all.connect(self._on_done)
        self._worker.start()

    def _on_row(self, rec: dict[str, Any]) -> None:
        self._rows.append(rec)
        self._append_table_row(rec)
        self._plot_pareto()

    def _on_done(self, results: list[dict[str, Any]]) -> None:
        self._btn_launch.setEnabled(True)
        self.results_updated.emit(results)

    def _append_table_row(self, rec: dict[str, Any]) -> None:
        self._table.setSortingEnabled(False)
        r = self._table.rowCount()
        self._table.insertRow(r)
        vals = [
            rec.get("design", ""), rec.get("algo", ""), str(rec.get("seed", "")),
            rec.get("status", ""), f"{rec.get('hpwl_um', 0):.2f}", f"{rec.get('runtime_ms', 0):.2f}",
            f"{rec.get('overflow_pct', 0):.2f}", f"{rec.get('wns_ns', 0):+.4f}", f"{rec.get('power_mw', 0):.4f}",
        ]
        for c, v in enumerate(vals):
            it = QTableWidgetItem(v)
            it.setFont(mono_font(8))
            self._table.setItem(r, c, it)
        self._table.setSortingEnabled(True)

    def _refresh_table(self) -> None:
        self._table.setRowCount(0)
        for rec in self._rows:
            self._append_table_row(rec)

    def _plot_pareto(self) -> None:
        p = self._palette
        ax = self._ax
        ax.clear()
        ax.set_facecolor(p.mpl_panel)
        ax.tick_params(colors=p.mpl_fg, labelsize=8)
        for sp in ax.spines.values():
            sp.set_color(p.border_strong)
        ax.grid(True, color=p.mpl_grid, linewidth=0.6)

        mode = self._axis_cb.currentText()
        if mode == "Power vs WNS":
            xk, yk, xl, yl, min_x, min_y = "power_mw", "wns_ns", "Power (mW) ↓", "Setup WNS (ns) ↑", True, False
        elif mode == "HPWL vs Overflow":
            xk, yk, xl, yl, min_x, min_y = "hpwl_um", "overflow_pct", "HPWL (µm) ↓", "Overflow % ↓", True, True
        else:
            xk, yk, xl, yl, min_x, min_y = "runtime_ms", "hpwl_um", "Runtime (ms) ↓", "HPWL (µm) ↓", True, True

        ax.set_title(f"Pareto Frontier — {mode}", color=p.text_primary, fontsize=9.5, fontweight="bold")
        ax.set_xlabel(xl, color=p.text_secondary, fontsize=8)
        ax.set_ylabel(yl, color=p.text_secondary, fontsize=8)

        valid = [r for r in self._rows if r.get("status") != "ERR"]
        if not valid:
            ax.text(0.5, 0.5, "Launch sweep or load results", transform=ax.transAxes, ha="center", va="center", color=p.text_muted, fontsize=8.5)
            self.fig.subplots_adjust(left=0.16, right=0.95, top=0.88, bottom=0.18)
            self.canvas.draw_idle()
            return

        xs = np.array([float(r.get(xk, 0.0)) for r in valid])
        ys = np.array([float(r.get(yk, 0.0)) for r in valid])
        algo_colors = {"Quadratic": p.amber, "AnalyticalLSE": p.indigo, "AnalyticalWA": p.accent}
        for algo in sorted({r.get("algo", "") for r in valid}):
            idx = [i for i, r in enumerate(valid) if r.get("algo", "") == algo]
            ax.scatter(xs[idx], ys[idx], c=algo_colors.get(algo, p.emerald), s=44, alpha=0.88, label=algo, edgecolors=p.bg_app, linewidths=0.7)

        fi = _pareto_front_indices(xs, ys, min_x=min_x, min_y=min_y)
        if len(fi) >= 1:
            ax.plot(xs[fi], ys[fi], color=p.emerald, linewidth=1.8, linestyle="--", label="Pareto front")
        ax.legend(facecolor=p.mpl_panel, edgecolor=p.border_strong, labelcolor=p.text_primary, fontsize=7)
        self.fig.subplots_adjust(left=0.16, right=0.95, top=0.88, bottom=0.18)
        self.canvas.draw_idle()

    def _export_csv(self) -> None:
        if not self._rows:
            return
        path, _ = QFileDialog.getSaveFileName(self, "Export Experiments CSV", "experiments.csv", "CSV (*.csv)")
        if not path:
            return
        keys = list(self._rows[0].keys())
        with open(path, "w", newline="", encoding="utf-8") as f:
            w = csv.DictWriter(f, fieldnames=keys)
            w.writeheader()
            w.writerows(self._rows)

    def _export_json(self) -> None:
        if not self._rows:
            return
        path, _ = QFileDialog.getSaveFileName(self, "Export Experiments JSON", "experiments.json", "JSON (*.json)")
        if not path:
            return
        Path(path).write_text(json.dumps(self._rows, indent=2), encoding="utf-8")
