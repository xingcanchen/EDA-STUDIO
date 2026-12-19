"""Embedded Matplotlib-Qt analytical dashboards for Timing (STA), Power/IR, and Convergence."""
from __future__ import annotations

from typing import Any

import matplotlib
matplotlib.use("QtAgg")
from matplotlib.backends.backend_qtagg import FigureCanvasQTAgg
from matplotlib.figure import Figure
import numpy as np
from PySide6.QtCore import Qt, Signal
from PySide6.QtWidgets import (
    QDoubleSpinBox,
    QFrame,
    QGridLayout,
    QHBoxLayout,
    QHeaderView,
    QLabel,
    QSplitter,
    QTableWidget,
    QTableWidgetItem,
    QTabWidget,
    QVBoxLayout,
    QWidget,
)

from .theme import ThemePalette, get_palette, mono_font


def _metric_card(title: str, value: str, sub: str, palette: ThemePalette, accent: str | None = None) -> tuple[QFrame, QLabel, QLabel]:
    card = QFrame()
    card.setProperty("card", True)
    lay = QVBoxLayout(card)
    lay.setContentsMargins(10, 7, 10, 7)
    lay.setSpacing(2)
    t_lbl = QLabel(title.upper())
    t_lbl.setStyleSheet(f"color: {palette.text_muted}; font-size: 9.5px; font-weight: 700; letter-spacing: 0.6px; border: none; background: transparent;")
    v_lbl = QLabel(value)
    v_lbl.setFont(mono_font(14, bold=True))
    v_lbl.setStyleSheet(f"color: {accent or palette.text_primary}; border: none; background: transparent;")
    s_lbl = QLabel(sub)
    s_lbl.setStyleSheet(f"color: {palette.text_secondary}; font-size: 10px; font-family: 'Consolas', monospace; border: none; background: transparent;")
    lay.addWidget(t_lbl)
    lay.addWidget(v_lbl)
    lay.addWidget(s_lbl)
    card._t_lbl = t_lbl  # type: ignore[attr-defined]
    card._v_lbl = v_lbl  # type: ignore[attr-defined]
    card._s_lbl = s_lbl  # type: ignore[attr-defined]
    return card, v_lbl, s_lbl


def _retheme_card(card: QFrame, p: ThemePalette, accent: str | None = None) -> None:
    if hasattr(card, "_t_lbl"):
        card._t_lbl.setStyleSheet(f"color: {p.text_muted}; font-size: 9.5px; font-weight: 700; letter-spacing: 0.6px; border: none; background: transparent;")  # type: ignore[attr-defined]
    if hasattr(card, "_v_lbl"):
        card._v_lbl.setStyleSheet(f"color: {accent or p.text_primary}; border: none; background: transparent;")  # type: ignore[attr-defined]
    if hasattr(card, "_s_lbl"):
        card._s_lbl.setStyleSheet(f"color: {p.text_secondary}; font-size: 10px; font-family: 'Consolas', monospace; border: none; background: transparent;")  # type: ignore[attr-defined]


def _style_ax(ax, p: ThemePalette, title: str = "", xlabel: str = "", ylabel: str = "") -> None:
    ax.set_facecolor(p.mpl_panel)
    ax.tick_params(colors=p.mpl_fg, labelsize=8)
    for sp in ax.spines.values():
        sp.set_color(p.border_strong)
        sp.set_linewidth(0.8)
    ax.grid(True, color=p.mpl_grid, linewidth=0.6, alpha=0.8)
    if title:
        ax.set_title(title, color=p.text_primary, fontsize=9.5, fontweight="bold", pad=6)
    if xlabel:
        ax.set_xlabel(xlabel, color=p.text_secondary, fontsize=8)
    if ylabel:
        ax.set_ylabel(ylabel, color=p.text_secondary, fontsize=8)


class TimingDashboardWidget(QWidget):
    """STA analytical dashboard: KPI cards, Slack Histogram, Top-K Paths table, Delay Waterfall."""

    path_selected = Signal(object)

    def __init__(self, parent: QWidget | None = None, palette: ThemePalette | None = None) -> None:
        super().__init__(parent)
        self._palette = palette or get_palette("obsidian")
        self._sta: Any = None
        self._paths: list[Any] = []

        lay = QVBoxLayout(self)
        lay.setContentsMargins(8, 8, 8, 8)
        lay.setSpacing(8)

        # Summary KPI row
        kpi_row = QHBoxLayout()
        kpi_row.setSpacing(8)
        self._c_swns, self._v_swns, self._s_swns = _metric_card("Setup WNS", "—", "ns", self._palette, self._palette.accent)
        self._c_stns, self._v_stns, self._s_stns = _metric_card("Setup TNS", "—", "ns", self._palette)
        self._c_hwns, self._v_hwns, self._s_hwns = _metric_card("Hold WNS", "—", "ns", self._palette, self._palette.emerald)
        self._c_ep, self._v_ep, self._s_ep = _metric_card("Endpoints", "0", "0 violations", self._palette)
        self._c_clk, self._v_clk, self._s_clk = _metric_card("Clock Period", "—", "model", self._palette, self._palette.indigo)
        for card in (self._c_swns, self._c_stns, self._c_hwns, self._c_ep, self._c_clk):
            kpi_row.addWidget(card, 1)
        lay.addLayout(kpi_row)

        # Main split: plots on top, Top-K critical path table on bottom
        split = QSplitter(Qt.Orientation.Vertical)
        self.fig = Figure(figsize=(9, 3.6), facecolor=self._palette.mpl_bg)
        self.canvas = FigureCanvasQTAgg(self.fig)
        self._ax_hist = self.fig.add_subplot(121)
        self._ax_wf = self.fig.add_subplot(122)
        split.addWidget(self.canvas)

        self._table = QTableWidget(0, 7)
        self._table.setHorizontalHeaderLabels(["#", "Type", "Startpoint", "Endpoint", "Arrival (ns)", "Required (ns)", "Slack (ns)"])
        self._table.horizontalHeader().setSectionResizeMode(QHeaderView.ResizeMode.Stretch)
        self._table.horizontalHeader().setSectionResizeMode(0, QHeaderView.ResizeMode.ResizeToContents)
        self._table.horizontalHeader().setSectionResizeMode(1, QHeaderView.ResizeMode.ResizeToContents)
        self._table.setSelectionBehavior(QTableWidget.SelectionBehavior.SelectRows)
        self._table.setEditTriggers(QTableWidget.EditTrigger.NoEditTriggers)
        self._table.setAlternatingRowColors(True)
        self._table.verticalHeader().setVisible(False)
        self._table.itemSelectionChanged.connect(self._on_path_row)
        split.addWidget(self._table)
        split.setSizes([310, 220])
        lay.addWidget(split, 1)

        self._draw_empty()

    def apply_theme(self, p: ThemePalette) -> None:
        self._palette = p
        self.fig.set_facecolor(p.mpl_bg)
        _retheme_card(self._c_swns, p, p.emerald)
        _retheme_card(self._c_stns, p, p.text_primary)
        _retheme_card(self._c_hwns, p, p.emerald)
        _retheme_card(self._c_ep, p, p.text_primary)
        _retheme_card(self._c_clk, p, p.indigo)
        if self._sta is not None:
            self.set_sta_result(self._sta)
        else:
            self._draw_empty()

    def _draw_empty(self) -> None:
        self._ax_hist.clear()
        self._ax_wf.clear()
        _style_ax(self._ax_hist, self._palette, "Endpoint Slack Histogram", "Slack (ns)", "Count")
        _style_ax(self._ax_wf, self._palette, "Path Delay Waterfall (select a path)", "Stage", "Delay (ns)")
        self._ax_hist.text(0.5, 0.5, "Run STA to populate timing histogram", transform=self._ax_hist.transAxes,
                           ha="center", va="center", color=self._palette.text_muted, fontsize=9)
        self.fig.tight_layout(pad=1.4)
        self.canvas.draw_idle()

    def set_sta_result(self, sta: Any) -> None:
        self._sta = sta
        p = self._palette
        if sta is None:
            self._draw_empty()
            return

        scol = p.rose if sta.setup_wns_ns < 0 else p.emerald
        hcol = p.rose if sta.hold_wns_ns < 0 else p.emerald
        self._v_swns.setText(f"{sta.setup_wns_ns:+.3f} ns")
        self._v_swns.setStyleSheet(f"color: {scol}; border: none; background: transparent;")
        self._s_swns.setText(f"{sta.setup_violations} setup viol.")
        self._v_stns.setText(f"{sta.setup_tns_ns:.3f} ns")
        self._s_stns.setText("total neg. slack")
        self._v_hwns.setText(f"{sta.hold_wns_ns:+.3f} ns")
        self._v_hwns.setStyleSheet(f"color: {hcol}; border: none; background: transparent;")
        self._s_hwns.setText(f"{sta.hold_violations} hold viol.")
        self._v_ep.setText(f"{sta.num_endpoints:,}")
        self._s_ep.setText(f"{sta.num_nodes:,} nodes / {sta.num_edges:,} arcs")
        self._v_clk.setText(f"{sta.clock_period_ns:.2f} ns")
        self._s_clk.setText("NLDM LUT" if sta.used_liberty_lut else "Elmore/Linear")

        # Populate paths table
        self._paths = list(sta.top_setup_paths) + list(sta.top_hold_paths)
        self._table.setRowCount(len(self._paths))
        for r, path in enumerate(self._paths):
            vals = [
                str(r + 1),
                str(path.path_type).upper(),
                path.startpoint,
                path.endpoint,
                f"{path.arrival_ns:.4f}",
                f"{path.required_ns:.4f}",
                f"{path.slack_ns:+.4f}",
            ]
            for c, val in enumerate(vals):
                it = QTableWidgetItem(val)
                it.setFont(mono_font(8))
                if c == 6:
                    it.setForeground(Qt.GlobalColor.red if path.slack_ns < 0 else Qt.GlobalColor.green)
                self._table.setItem(r, c, it)

        # Slack histogram
        self._ax_hist.clear()
        _style_ax(self._ax_hist, p, "Endpoint Slack Histogram", "Slack (ns)", "Endpoints")
        slacks = np.asarray(sta.endpoint_slacks_ns, dtype=np.float64)
        slacks = slacks[np.isfinite(slacks)]
        if slacks.size > 0:
            bins = min(32, max(8, int(np.sqrt(slacks.size) * 2)))
            counts, edges = np.histogram(slacks, bins=bins)
            centers = 0.5 * (edges[:-1] + edges[1:])
            colors = [p.rose if c < 0 else p.accent for c in centers]
            self._ax_hist.bar(centers, counts, width=(edges[1] - edges[0]) * 0.88, color=colors, edgecolor=p.border, linewidth=0.5)
            self._ax_hist.axvline(0.0, color=p.amber, linestyle="--", linewidth=1.2, label="0 ns target")
            self._ax_hist.legend(facecolor=p.mpl_panel, edgecolor=p.border_strong, labelcolor=p.text_primary, fontsize=7.5)
        self.fig.tight_layout(pad=1.5)
        self.canvas.draw_idle()

        if self._paths:
            self._table.selectRow(0)
            self._draw_waterfall(self._paths[0])

    def _draw_waterfall(self, path: Any) -> None:
        p = self._palette
        self._ax_wf.clear()
        _style_ax(self._ax_wf, p, f"Path Delay Waterfall ({path.slack_ns:+.3f} ns)", "Stage", "Cumulative Arrival (ns)")
        pts = list(getattr(path, "points", []))
        if not pts:
            return
        labels = [f"{i}:{(pt.inst_name or pt.node_name)[:8]}" for i, pt in enumerate(pts)]
        bottoms = [max(0.0, pt.arrival_ns - pt.incr_delay_ns) for pt in pts]
        heights = [max(0.002, pt.incr_delay_ns) for pt in pts]
        colors = [p.amber if pt.is_net_arc else p.indigo for pt in pts]
        xs = np.arange(len(pts))
        self._ax_wf.bar(xs, heights, bottom=bottoms, color=colors, width=0.72, edgecolor=p.border, linewidth=0.5)
        self._ax_wf.axhline(path.required_ns, color=p.rose, linestyle="--", linewidth=1.1, label=f"Req {path.required_ns:.2f}ns")
        if len(labels) <= 14:
            self._ax_wf.set_xticks(xs)
            self._ax_wf.set_xticklabels(labels, rotation=32, ha="right", fontsize=6.5, color=p.mpl_fg)
        self._ax_wf.legend(facecolor=p.mpl_panel, edgecolor=p.border_strong, labelcolor=p.text_primary, fontsize=7)
        self.fig.tight_layout(pad=1.5)
        self.canvas.draw_idle()

    def _on_path_row(self) -> None:
        rows = self._table.selectionModel().selectedRows()
        if not rows:
            return
        idx = rows[0].row()
        if 0 <= idx < len(self._paths):
            path = self._paths[idx]
            self._draw_waterfall(path)
            self.path_selected.emit(path)


class PowerIRDashboardWidget(QWidget):
    """Power breakdown, V/F sweep curves, Module Power table, and IR Drop 2D heatmap."""

    def __init__(self, parent: QWidget | None = None, palette: ThemePalette | None = None) -> None:
        super().__init__(parent)
        self._palette = palette or get_palette("obsidian")
        self._res: Any = None

        lay = QVBoxLayout(self)
        lay.setContentsMargins(8, 8, 8, 8)
        lay.setSpacing(8)

        kpi_row = QHBoxLayout()
        kpi_row.setSpacing(8)
        self._c_tot, self._v_tot, self._s_tot = _metric_card("Total Power", "—", "mW", self._palette, self._palette.accent)
        self._c_dyn, self._v_dyn, self._s_dyn = _metric_card("Dynamic", "—", "switch+internal", self._palette, self._palette.indigo)
        self._c_clk, self._v_clk, self._s_clk = _metric_card("Clock + Leak", "—", "mW", self._palette, self._palette.emerald)
        self._c_ir, self._v_ir, self._s_ir = _metric_card("Max IR Drop", "—", "Vdd min", self._palette, self._palette.amber)
        self._c_cur, self._v_cur, self._s_cur = _metric_card("Peak Current", "—", "mA", self._palette, self._palette.rose)
        for card in (self._c_tot, self._c_dyn, self._c_clk, self._c_ir, self._c_cur):
            kpi_row.addWidget(card, 1)
        lay.addLayout(kpi_row)

        split = QSplitter(Qt.Orientation.Vertical)
        self.fig = Figure(figsize=(10, 3.8), facecolor=self._palette.mpl_bg)
        self.canvas = FigureCanvasQTAgg(self.fig)
        self._ax_pie = self.fig.add_subplot(131)
        self._ax_sweep = self.fig.add_subplot(132)
        self._ax_ir = self.fig.add_subplot(133)
        split.addWidget(self.canvas)

        self._table = QTableWidget(0, 6)
        self._table.setHorizontalHeaderLabels(["Module", "Instances", "Dynamic (mW)", "Clock (mW)", "Leakage (mW)", "Total (mW)"])
        self._table.horizontalHeader().setSectionResizeMode(QHeaderView.ResizeMode.Stretch)
        self._table.setEditTriggers(QTableWidget.EditTrigger.NoEditTriggers)
        self._table.setAlternatingRowColors(True)
        self._table.verticalHeader().setVisible(False)
        split.addWidget(self._table)
        split.setSizes([330, 190])
        lay.addWidget(split, 1)

        self._draw_empty()

    def apply_theme(self, p: ThemePalette) -> None:
        self._palette = p
        self.fig.set_facecolor(p.mpl_bg)
        for attr, acc in (("_c_tot", p.accent), ("_c_dyn", p.indigo), ("_c_clk", p.emerald), ("_c_ir", p.amber), ("_c_cur", p.rose)):
            c = getattr(self, attr, None)
            if c is not None:
                _retheme_card(c, p, acc)
        if self._res is not None:
            self.set_power_result(self._res)
        else:
            self._draw_empty()

    def _draw_empty(self) -> None:
        for ax, t in (
            (self._ax_pie, "Power Breakdown"),
            (self._ax_sweep, "Voltage / Freq Sweep"),
            (self._ax_ir, "IR Drop Map (mV)"),
        ):
            ax.clear()
            _style_ax(ax, self._palette, t)
            ax.text(0.5, 0.5, "Run Power / IR", transform=ax.transAxes, ha="center", va="center", color=self._palette.text_muted, fontsize=8.5)
        self.fig.tight_layout(pad=1.4)
        self.canvas.draw_idle()

    def set_power_result(self, res: Any) -> None:
        self._res = res
        p = self._palette
        if res is None:
            self._draw_empty()
            return

        self._v_tot.setText(f"{res.total_power_mw:.3f} mW")
        self._s_tot.setText(f"{res.voltage_v:.2f} V @ {res.frequency_ghz:.2f} GHz")
        self._v_dyn.setText(f"{res.dynamic_power_mw:.3f} mW")
        self._s_dyn.setText(f"sw {res.switching_power_mw:.2f} / int {res.internal_power_mw:.2f}")
        self._v_clk.setText(f"{(res.clock_power_mw + res.leakage_power_mw):.3f} mW")
        self._s_clk.setText(f"clk {res.clock_power_mw:.2f} / lk {res.leakage_power_mw:.3f}")
        if res.ir_solved:
            self._v_ir.setText(f"{res.max_ir_drop_mv:.2f} mV")
            self._s_ir.setText(f"Vmin {res.vdd_min_v:.4f} V | avg {res.avg_ir_drop_mv:.2f} mV")
            self._v_cur.setText(f"{res.peak_current_ma:.2f} mA")
            self._s_cur.setText(f"mesh {res.grid_nx}×{res.grid_ny}")
        else:
            self._v_ir.setText("N/A")
            self._s_ir.setText("IR disabled")
            self._v_cur.setText("—")

        # 1. Power donut
        self._ax_pie.clear()
        self._ax_pie.set_facecolor(p.mpl_panel)
        vals = [max(0.0, res.switching_power_mw), max(0.0, res.internal_power_mw), max(0.0, res.clock_power_mw), max(0.0, res.leakage_power_mw)]
        lbls = ["Switch", "Internal", "Clock", "Leak"]
        cols = [p.accent, p.indigo, p.emerald, p.amber]
        if sum(vals) > 0:
            def _pct(v: float) -> str:
                return f"{v:.0f}%" if v >= 4.0 else ""

            wedges, _texts, autotexts = self._ax_pie.pie(
                vals, labels=lbls, colors=cols, autopct=_pct, pctdistance=0.75, startangle=140,
                wedgeprops=dict(width=0.44, edgecolor=p.mpl_panel, linewidth=1.4),
                textprops=dict(color=p.text_primary, fontsize=7.5),
            )
            for at in autotexts:
                at.set_fontsize(7)
                at.set_color("#0B0F17")
                at.set_fontweight("bold")
        self._ax_pie.set_title("Power Breakdown", color=p.text_primary, fontsize=9.5, fontweight="bold", pad=6)

        # 2. Analytical V/F scaling curves (P_dyn ∝ V²·f, P_leak ∝ V^1.5)
        self._ax_sweep.clear()
        _style_ax(self._ax_sweep, p, "Voltage & Freq Scaling", "Supply Voltage (V)", "Total Power (mW)")
        vs = np.linspace(max(0.5, res.voltage_v * 0.7), res.voltage_v * 1.25, 24)
        base_dyn = res.dynamic_power_mw + res.clock_power_mw
        base_lk = res.leakage_power_mw
        v0 = max(0.1, res.voltage_v)
        for f_mult, col in ((0.75, p.emerald), (1.0, p.accent), (1.35, p.amber)):
            ptot = base_dyn * ((vs / v0) ** 2) * f_mult + base_lk * ((vs / v0) ** 1.5)
            self._ax_sweep.plot(vs, ptot, color=col, linewidth=1.8, label=f"{res.frequency_ghz * f_mult:.2f} GHz")
        self._ax_sweep.scatter([res.voltage_v], [res.total_power_mw], color=p.rose, zorder=5, s=36)
        self._ax_sweep.legend(facecolor=p.mpl_panel, edgecolor=p.border_strong, labelcolor=p.text_primary, fontsize=7)

        # 3. 2D IR Drop or Power Heatmap
        self._ax_ir.clear()
        if res.ir_solved and res.grid_nx > 0 and res.grid_ny > 0 and len(res.ir_drop_map_mv) == res.grid_nx * res.grid_ny:
            grid = np.asarray(res.ir_drop_map_mv, dtype=np.float32).reshape(res.grid_ny, res.grid_nx)
            im = self._ax_ir.imshow(grid, origin="lower", cmap="inferno", aspect="auto")
            _style_ax(self._ax_ir, p, "IR Drop Map (mV)", "Grid X", "Grid Y")
            cb = self.fig.colorbar(im, ax=self._ax_ir, fraction=0.046, pad=0.04)
            cb.ax.tick_params(colors=p.mpl_fg, labelsize=7)
        elif res.heatmap_nx > 0 and res.heatmap_ny > 0 and len(res.power_heatmap_mw) == res.heatmap_nx * res.heatmap_ny:
            grid = np.asarray(res.power_heatmap_mw, dtype=np.float32).reshape(res.heatmap_ny, res.heatmap_nx)
            im = self._ax_ir.imshow(grid, origin="lower", cmap="plasma", aspect="auto")
            _style_ax(self._ax_ir, p, "Power Density (mW)", "Grid X", "Grid Y")
            cb = self.fig.colorbar(im, ax=self._ax_ir, fraction=0.046, pad=0.04)
            cb.ax.tick_params(colors=p.mpl_fg, labelsize=7)
        else:
            _style_ax(self._ax_ir, p, "IR Drop Map")

        self.fig.tight_layout(pad=1.4)
        self.canvas.draw_idle()

        # Module breakdown table
        mods = list(res.module_breakdown)
        self._table.setRowCount(len(mods))
        for r, m in enumerate(mods):
            vals_t = [
                m.module_path or "top",
                f"{m.inst_count:,}",
                f"{m.dynamic_mw:.4f}",
                f"{m.clock_mw:.4f}",
                f"{m.leakage_mw:.4f}",
                f"{m.total_mw:.4f}",
            ]
            for c, txt in enumerate(vals_t):
                it = QTableWidgetItem(txt)
                it.setFont(mono_font(8))
                self._table.setItem(r, c, it)


class ConvergencePlotWidget(QWidget):
    """Live algorithm convergence curves (Floorplan SA, Global Placement, Global Route)."""

    def __init__(self, parent: QWidget | None = None, palette: ThemePalette | None = None) -> None:
        super().__init__(parent)
        self._palette = palette or get_palette("obsidian")
        self._fp: Any = None
        self._gp: Any = None
        self._gr: Any = None
        lay = QVBoxLayout(self)
        lay.setContentsMargins(4, 4, 4, 4)
        self.fig = Figure(figsize=(9, 2.5), facecolor=self._palette.mpl_bg)
        self.canvas = FigureCanvasQTAgg(self.fig)
        self._ax_fp = self.fig.add_subplot(131)
        self._ax_gp = self.fig.add_subplot(132)
        self._ax_gr = self.fig.add_subplot(133)
        lay.addWidget(self.canvas)
        self.update_curves()

    def apply_theme(self, p: ThemePalette) -> None:
        self._palette = p
        self.fig.set_facecolor(p.mpl_bg)
        self.update_curves()

    def update_curves(self, *, fp: Any = None, gp: Any = None, gr: Any = None) -> None:
        if fp is not None:
            self._fp = fp
        if gp is not None:
            self._gp = gp
        if gr is not None:
            self._gr = gr
        p = self._palette

        # Floorplan SA
        self._ax_fp.clear()
        _style_ax(self._ax_fp, p, "Floorplan SA Cost / HPWL", "Iter", "Cost")
        if self._fp is not None and len(self._fp.history) > 0:
            xs = [h.iter for h in self._fp.history]
            self._ax_fp.plot(xs, [h.cost for h in self._fp.history], color=p.amber, alpha=0.55, lw=1.0, label="Cost")
            self._ax_fp.plot(xs, [h.best_cost for h in self._fp.history], color=p.accent, lw=1.8, label="Best")
            self._ax_fp.legend(facecolor=p.mpl_panel, edgecolor=p.border_strong, labelcolor=p.text_primary, fontsize=7)

        # Global Placement
        self._ax_gp.clear()
        _style_ax(self._ax_gp, p, "Global Placement HPWL / OVF", "Iter", "HPWL (µm)")
        if self._gp is not None and len(self._gp.history) > 0:
            xs = [h.iter for h in self._gp.history]
            self._ax_gp.plot(xs, [h.hpwl_um for h in self._gp.history], color=p.accent, lw=1.8, label="HPWL")
            ax2 = self._ax_gp.twinx()
            ax2.plot(xs, [h.overflow * 100.0 for h in self._gp.history], color=p.rose, lw=1.4, linestyle="--", label="OVF%")
            ax2.tick_params(colors=p.rose, labelsize=7)
            ax2.spines["right"].set_color(p.rose)
            self._ax_gp.legend(loc="upper left", facecolor=p.mpl_panel, edgecolor=p.border_strong, labelcolor=p.text_primary, fontsize=7)

        # Global Route R&R
        self._ax_gr.clear()
        _style_ax(self._ax_gr, p, "Global Route Overflow / WL", "R&R Iter", "Overflow")
        if self._gr is not None and len(self._gr.history) > 0:
            xs = [h.iter for h in self._gr.history]
            self._ax_gr.bar(xs, [h.total_overflow for h in self._gr.history], color=p.indigo, alpha=0.82, width=0.55, label="Overflow")
            self._ax_gr.legend(facecolor=p.mpl_panel, edgecolor=p.border_strong, labelcolor=p.text_primary, fontsize=7)

        self.fig.tight_layout(pad=1.2)
        self.canvas.draw_idle()
