"""High-performance 2D Chip Layout Viewer with vectorized NumPy 1M-cell LOD rasterizer.

Supports:
  - Smooth cursor-anchored wheel zoom, middle/right-drag pan, rubber-band box-select, multi-select
  - Multi-level LOD: NumPy bincount/indexed rasterizer for 100K–1M instances, full vector CAD zoomed in
  - Layer visibility & opacity controls (Substrate, Die/Core, Rows, Blockages, Regions,
    StdCells, Macros, IO Ports, M1..M6, Vias, CTS, Nets/Ratsnest, DRC Markers)
  - Smooth scientific heatmaps with colorbar legend: None, Density, Congestion,
    Timing Slack, Power, IR Drop
  - Critical path overlay & animated signal pulse, highlighted net / cone, DRC markers, move traces
  - Playback animator for Floorplan SA frames, Global Placement iteration frames, and CTS tree
  - export_png(path, width, height), export_svg(path), and benchmark_render_1m()
"""
from __future__ import annotations

import math
import time
from typing import Any

import numpy as np
from PySide6.QtCore import QPointF, QRectF, Qt, QTimer, Signal
from PySide6.QtGui import (
    QBrush,
    QColor,
    QFont,
    QImage,
    QLinearGradient,
    QPainter,
    QPainterPath,
    QPen,
    QPolygonF,
)
from PySide6.QtWidgets import (
    QComboBox,
    QHBoxLayout,
    QLabel,
    QPushButton,
    QSlider,
    QToolTip,
    QVBoxLayout,
    QWidget,
)

from .theme import ThemePalette, get_palette, metal_qcolor, mono_font


INVALID_ID = 0xFFFFFFFF

LAYER_KEYS = (
    "Substrate",
    "Die/Core",
    "Rows",
    "Blockages",
    "Regions",
    "StdCells",
    "Macros",
    "IO Ports",
    "M1",
    "M2",
    "M3",
    "M4",
    "M5",
    "M6",
    "Vias",
    "CTS",
    "Nets",
    "DRC Markers",
)

HEATMAP_MODES = (
    "None",
    "Density",
    "Congestion",
    "Timing Slack",
    "Power",
    "IR Drop",
)


def _colormap_lut(name: str) -> np.ndarray:
    """Build smooth 256x3 uint8 scientific colormap LUT without external matplotlib calls."""
    t = np.linspace(0.0, 1.0, 256, dtype=np.float32)
    if name == "slack":
        # Red (negative/violating) -> Amber -> Cyan/Emerald (positive slack)
        stops = np.array([
            [0.00, 244, 63, 94],
            [0.35, 251, 146, 60],
            [0.50, 250, 204, 21],
            [0.68, 52, 211, 153],
            [1.00, 14, 165, 233],
        ], dtype=np.float32)
    elif name == "ir":
        # Deep indigo -> Cyan -> Amber -> Crimson hot drop
        stops = np.array([
            [0.00, 15, 23, 42],
            [0.25, 30, 64, 175],
            [0.50, 16, 185, 129],
            [0.75, 251, 191, 36],
            [1.00, 239, 68, 68],
        ], dtype=np.float32)
    elif name == "power":
        # Obsidian plasma: dark navy -> violet -> magenta -> amber -> white-hot
        stops = np.array([
            [0.00, 13, 18, 36],
            [0.28, 79, 70, 229],
            [0.55, 219, 39, 119],
            [0.82, 245, 158, 11],
            [1.00, 254, 243, 199],
        ], dtype=np.float32)
    elif name == "congestion":
        # Cool slate -> teal -> gold -> crimson overflow
        stops = np.array([
            [0.00, 15, 23, 42],
            [0.30, 14, 165, 233],
            [0.60, 52, 211, 153],
            [0.80, 245, 158, 11],
            [1.00, 244, 63, 94],
        ], dtype=np.float32)
    else:
        # Density viridis-inspired modern cyan-emerald-amber
        stops = np.array([
            [0.00, 11, 17, 30],
            [0.25, 29, 78, 137],
            [0.52, 20, 184, 166],
            [0.78, 163, 230, 53],
            [1.00, 250, 204, 21],
        ], dtype=np.float32)

    xp = stops[:, 0]
    lut = np.empty((256, 3), dtype=np.uint8)
    for c in range(3):
        lut[:, c] = np.clip(np.interp(t, xp, stops[:, c + 1]), 0, 255).astype(np.uint8)
    return lut


def _cmap_key(mode: str) -> str:
    m = mode.lower()
    if "slack" in m:
        return "slack"
    if "ir" in m:
        return "ir"
    if "power" in m:
        return "power"
    if "cong" in m:
        return "congestion"
    return "density"


class LayoutCanvas(QWidget):
    """Core interactive 2D layout rendering canvas (Cartesian Y-up in microns)."""

    instance_selected = Signal(str)
    net_selected = Signal(str)
    rect_selected = Signal(list)
    cursor_moved = Signal(float, float)

    def __init__(self, parent: QWidget | None = None, palette: ThemePalette | None = None) -> None:
        super().__init__(parent)
        self._palette = palette or get_palette("obsidian")
        self.setMouseTracking(True)
        self.setFocusPolicy(Qt.FocusPolicy.StrongFocus)
        self.setMinimumSize(360, 260)

        # Design & result references
        self._design: Any = None
        self._dbu_per_um: float = 1000.0
        self._die_um: tuple[float, float, float, float] = (0.0, 0.0, 100.0, 100.0)
        self._core_um: tuple[float, float, float, float] = (5.0, 5.0, 95.0, 95.0)

        # Vectorized NumPy caches for 100K-1M rendering
        self._rects_um: np.ndarray = np.zeros((0, 4), dtype=np.float32)
        self._flags: np.ndarray = np.zeros((0,), dtype=np.uint8)
        self._inst_class: np.ndarray = np.zeros((0,), dtype=np.uint8)  # 0=comb,1=seq,2=buf,3=clk,4=macro,5=fixed
        self._inst_slacks: np.ndarray | None = None

        # Cached auxiliary results
        self._fp_result: Any = None
        self._place_result: Any = None
        self._dp_result: Any = None
        self._gr_result: Any = None
        self._drc_report: Any = None
        self._sta_result: Any = None
        self._power_result: Any = None
        self._cts_result: Any = None

        # Layer state
        self.layer_visible: dict[str, bool] = {k: True for k in LAYER_KEYS}
        self.layer_visible["Nets"] = False
        self.layer_opacity: dict[str, float] = {k: 1.0 for k in LAYER_KEYS}
        self.layer_opacity["Rows"] = 0.7
        self.layer_opacity["Regions"] = 0.7
        self.layer_opacity["CTS"] = 0.92
        self.layer_opacity["Nets"] = 0.45

        # Heatmap state
        self._heatmap_mode: str = "None"
        self._heatmap_grid: np.ndarray | None = None
        self._heatmap_vmin: float = 0.0
        self._heatmap_vmax: float = 1.0
        self._heatmap_unit: str = ""

        # Highlight & selection state
        self._selected_insts: set[int] = set()
        self._highlighted_nets: set[int] = set()
        self._critical_path: Any = None
        self._show_move_traces: bool = True
        self._show_labels: bool = True
        self._show_pins: bool = True

        # Camera transform (world center in um, scale in px/um)
        self._cam_cx: float = 50.0
        self._cam_cy: float = 50.0
        self._scale: float = 4.0

        # Interaction state
        self._panning = False
        self._rubber_band = False
        self._drag_start = QPointF()
        self._drag_cur = QPointF()
        self._cam_start = (50.0, 50.0)

        # Playback / animation state
        self._active_frame_kind: str = ""  # "", "fp", "gp"
        self._active_frame_idx: int = -1
        self._override_rects_um: np.ndarray | None = None
        self._hud_text: str = ""
        self._pulse_phase: float = 0.0
        self._anim_timer = QTimer(self)
        self._anim_timer.setInterval(45)
        self._anim_timer.timeout.connect(self._on_pulse_tick)

        # LOD image cache for static background? Kept super fast directly via numpy bincount
        self._last_render_ms: float = 0.0
        self._luts = {k: _colormap_lut(k) for k in ("density", "congestion", "slack", "power", "ir")}

    # ------------------------------------------------------------------
    # Public API
    # ------------------------------------------------------------------
    def apply_theme(self, p: ThemePalette) -> None:
        self._palette = p
        self.update()

    def set_design(self, design: Any, fit: bool = True) -> None:
        self._design = design
        self._selected_insts.clear()
        self._highlighted_nets.clear()
        self._override_rects_um = None
        self._active_frame_kind = ""
        self._hud_text = ""

        if design is None:
            self._rects_um = np.zeros((0, 4), dtype=np.float32)
            self._flags = np.zeros((0,), dtype=np.uint8)
            self._inst_class = np.zeros((0,), dtype=np.uint8)
            self.update()
            return

        self._dbu_per_um = float(max(1, design.tech.dbu_per_micron))
        inv = 1.0 / self._dbu_per_um
        da = design.die_area
        ca = design.core_area
        if da.width() > 0 and da.height() > 0:
            self._die_um = (da.x0 * inv, da.y0 * inv, da.x1 * inv, da.y1 * inv)
        else:
            self._die_um = (0.0, 0.0, 100.0, 100.0)
        if ca.width() > 0 and ca.height() > 0:
            self._core_um = (ca.x0 * inv, ca.y0 * inv, ca.x1 * inv, ca.y1 * inv)
        else:
            self._core_um = self._die_um

        self.refresh_geometry_cache()
        if fit:
            self.fit_view()
        else:
            self.update()

    def refresh_geometry_cache(self) -> None:
        d = self._design
        if d is None:
            return
        try:
            self._rects_um = np.asarray(d.export_instance_rects_um(), dtype=np.float32)
            self._flags = np.asarray(d.export_instance_flags(), dtype=np.uint8)
        except Exception:
            n = len(d.instances)
            arr = np.zeros((n, 4), dtype=np.float32)
            flg = np.zeros((n,), dtype=np.uint8)
            inv = 1.0 / self._dbu_per_um
            for i, inst in enumerate(d.instances):
                b = inst.bbox()
                arr[i] = (b.x0 * inv, b.y0 * inv, (b.x1 - b.x0) * inv, (b.y1 - b.y0) * inv)
                f = 0
                if inst.is_macro:
                    f |= 1
                if inst.is_fixed():
                    f |= 2
                if inst.is_clock_buffer:
                    f |= 4
                flg[i] = f
            self._rects_um = arr
            self._flags = flg

        n = self._rects_um.shape[0]
        cls = np.zeros((n,), dtype=np.uint8)
        if n > 0:
            # 0=comb, 1=seq, 2=buf, 3=clk, 4=macro, 5=fixed
            cls[(self._flags & 8) != 0] = 1
            cls[(self._flags & 4) != 0] = 3
            cls[(self._flags & 1) != 0] = 4
            cls[((self._flags & 2) != 0) & ((self._flags & 1) == 0)] = 5
            if n <= 40000:
                # Refine buffers/inverters cheaply for moderate sizes
                for i, inst in enumerate(d.instances):
                    if cls[i] == 0:
                        cn = inst.cell_name.upper()
                        if "BUF" in cn or "INV" in cn or "CLKBUF" in cn:
                            cls[i] = 2
        self._inst_class = cls

        if self._rects_um.shape[0] > 0 and (self._die_um[2] - self._die_um[0]) <= 1.0:
            x0 = float(np.min(self._rects_um[:, 0]))
            y0 = float(np.min(self._rects_um[:, 1]))
            x1 = float(np.max(self._rects_um[:, 0] + self._rects_um[:, 2]))
            y1 = float(np.max(self._rects_um[:, 1] + self._rects_um[:, 3]))
            self._die_um = (x0, y0, max(x1, x0 + 10.0), max(y1, y0 + 10.0))
            self._core_um = self._die_um

        self._rebuild_heatmap_grid()

    def set_results(
        self,
        *,
        floorplan: Any = None,
        placement: Any = None,
        detailed_place: Any = None,
        groute: Any = None,
        drc: Any = None,
        sta: Any = None,
        power_ir: Any = None,
        cts: Any = None,
    ) -> None:
        if floorplan is not None:
            self._fp_result = floorplan
        if placement is not None:
            self._place_result = placement
        if detailed_place is not None:
            self._dp_result = detailed_place
        if groute is not None:
            self._gr_result = groute
        if drc is not None:
            self._drc_report = drc
        if sta is not None:
            self._sta_result = sta
            self._inst_slacks = None
            raw = getattr(sta, "inst_worst_slack_ns", None)
            if self._design is not None and raw:
                n = len(self._design.instances)
                if isinstance(raw, dict):
                    arr = np.full((n,), np.nan, dtype=np.float32)
                    for i, inst in enumerate(self._design.instances):
                        if inst.name in raw:
                            arr[i] = float(raw[inst.name])
                    self._inst_slacks = arr
                elif len(raw) == n:
                    self._inst_slacks = np.asarray(raw, dtype=np.float32)
        if power_ir is not None:
            self._power_result = power_ir
        if cts is not None:
            self._cts_result = cts
        self._rebuild_heatmap_grid()
        self.update()

    def set_layer_visible(self, key: str, visible: bool) -> None:
        self.layer_visible[key] = bool(visible)
        self.update()

    def set_layer_opacity(self, key: str, opacity: float) -> None:
        self.layer_opacity[key] = float(np.clip(opacity, 0.0, 1.0))
        self.update()

    def set_heatmap_mode(self, mode: str) -> None:
        self._heatmap_mode = mode
        self._rebuild_heatmap_grid()
        self.update()

    def set_critical_path(self, path: Any) -> None:
        self._critical_path = path
        if path is not None:
            if not self._anim_timer.isActive():
                self._anim_timer.start()
        elif self._active_frame_kind == "":
            self._anim_timer.stop()
        self.update()

    def highlight_instance(self, name: str, zoom_to: bool = False) -> None:
        if self._design is None:
            return
        iid = self._design.find_inst(name)
        if iid == INVALID_ID:
            return
        self._selected_insts = {int(iid)}
        if zoom_to and iid < self._rects_um.shape[0]:
            x, y, w, h = self._rects_um[iid]
            self._cam_cx = float(x + w * 0.5)
            self._cam_cy = float(y + h * 0.5)
            target_scale = min(60.0, max(self._scale, 28.0 / max(w, h, 0.5)))
            self._scale = target_scale
        self.update()

    def highlight_net(self, name: str) -> None:
        if self._design is None:
            return
        nid = self._design.find_net(name)
        if nid == INVALID_ID:
            self._highlighted_nets.clear()
        else:
            self._highlighted_nets = {int(nid)}
        self.update()

    def clear_highlights(self) -> None:
        self._selected_insts.clear()
        self._highlighted_nets.clear()
        self._critical_path = None
        if self._anim_timer.isActive():
            self._anim_timer.stop()
        self.update()

    def show_playback_frame(self, kind: str, idx: int) -> None:
        """Render a Floorplan SA MacroFrame ('fp') or PlacementFrame ('gp') snapshot."""
        self._active_frame_kind = kind
        self._active_frame_idx = idx
        if kind == "" or idx < 0:
            self._override_rects_um = None
            self._hud_text = ""
            self._rebuild_heatmap_grid()
            self.update()
            return

        if kind == "fp" and self._fp_result is not None and 0 <= idx < len(self._fp_result.frames):
            fr = self._fp_result.frames[idx]
            rects = self._rects_um.copy()
            inv = 1.0 / self._dbu_per_um
            for iid, x, y in zip(fr.inst_ids, fr.xs, fr.ys):
                if 0 <= iid < rects.shape[0]:
                    rects[iid, 0] = x * inv
                    rects[iid, 1] = y * inv
            self._override_rects_um = rects
            self._hud_text = f"FLOORPLAN SA  |  Frame {idx + 1}/{len(self._fp_result.frames)}  |  Iter {fr.iter}"
            self.update()
            return

        if kind == "gp" and self._place_result is not None and 0 <= idx < len(self._place_result.frames):
            fr = self._place_result.frames[idx]
            rects = self._rects_um.copy()
            n = min(rects.shape[0], len(fr.xs_um), len(fr.ys_um))
            if n > 0:
                rects[:n, 0] = np.asarray(fr.xs_um[:n], dtype=np.float32)
                rects[:n, 1] = np.asarray(fr.ys_um[:n], dtype=np.float32)
            self._override_rects_um = rects
            if len(fr.density_grid) > 0 and fr.grid_nx > 0 and fr.grid_ny > 0:
                self._heatmap_grid = np.asarray(fr.density_grid, dtype=np.float32).reshape(fr.grid_ny, fr.grid_nx)
                self._heatmap_vmin = 0.0
                self._heatmap_vmax = max(1.0, float(np.max(self._heatmap_grid)))
                self._heatmap_unit = "dens"
            self._hud_text = (
                f"GLOBAL PLACE  |  Frame {idx + 1}/{len(self._place_result.frames)}  |  "
                f"Iter {fr.iter}  |  HPWL {fr.hpwl_um:,.1f} um  |  OVF {fr.overflow * 100:.2f}%"
            )
            self.update()

    def fit_view(self, pad_ratio: float = 0.06) -> None:
        x0, y0, x1, y1 = self._die_um
        dw = max(1.0, x1 - x0)
        dh = max(1.0, y1 - y0)
        self._cam_cx = 0.5 * (x0 + x1)
        self._cam_cy = 0.5 * (y0 + y1)
        vw = max(100, self.width() - 40)
        vh = max(100, self.height() - 40)
        self._scale = min(vw / (dw * (1.0 + pad_ratio * 2)), vh / (dh * (1.0 + pad_ratio * 2)))
        self.update()

    def export_png(self, path: str, width: int = 1920, height: int = 1200) -> bool:
        img = QImage(width, height, QImage.Format.Format_RGBA8888)
        img.fill(QColor(self._palette.bg_canvas))
        old_cx, old_cy, old_s = self._cam_cx, self._cam_cy, self._scale
        # Fit nicely to export canvas
        x0, y0, x1, y1 = self._die_um
        dw, dh = max(1.0, x1 - x0), max(1.0, y1 - y0)
        self._cam_cx = 0.5 * (x0 + x1)
        self._cam_cy = 0.5 * (y0 + y1)
        self._scale = min((width - 80) / dw, (height - 80) / dh)
        painter = QPainter(img)
        painter.setRenderHint(QPainter.RenderHint.Antialiasing, True)
        self._render_scene(painter, width, height)
        painter.end()
        self._cam_cx, self._cam_cy, self._scale = old_cx, old_cy, old_s
        return img.save(path, "PNG")

    def export_svg(self, path: str, width: int = 1600, height: int = 1200) -> bool:
        if self._design is None:
            return False
        try:
            import _edastudio_core as core  # type: ignore

            return bool(core.write_svg(path, self._design, width, height, False, True, True))
        except Exception:
            try:
                from edastudio import _edastudio_core as core  # type: ignore

                return bool(core.write_svg(path, self._design, width, height, False, True, True))
            except Exception:
                return False

    def benchmark_render_1m(self, n_instances: int = 1_000_000, width: int = 1280, height: int = 800) -> dict[str, float]:
        """Synthetic 1M-geometry LOD rasterization benchmark for automated QA tests."""
        rng = np.random.default_rng(42)
        rects = np.empty((n_instances, 4), dtype=np.float32)
        rects[:, 0] = rng.uniform(5.0, 995.0, size=n_instances)
        rects[:, 1] = rng.uniform(5.0, 995.0, size=n_instances)
        rects[:, 2] = rng.uniform(0.38, 1.52, size=n_instances)
        rects[:, 3] = 1.4
        cls = rng.choice(np.array([0, 0, 0, 0, 1, 2, 3], dtype=np.uint8), size=n_instances)

        old = (self._rects_um, self._inst_class, self._die_um, self._cam_cx, self._cam_cy, self._scale)
        self._rects_um = rects
        self._inst_class = cls
        self._die_um = (0.0, 0.0, 1000.0, 1000.0)
        self._cam_cx, self._cam_cy = 500.0, 500.0
        self._scale = min((width - 40) / 1000.0, (height - 40) / 1000.0)

        t0 = time.perf_counter()
        img = self._rasterize_instances_numpy(width, height, rects, cls)
        t1 = time.perf_counter()

        self._rects_um, self._inst_class, self._die_um, self._cam_cx, self._cam_cy, self._scale = old
        ms = (t1 - t0) * 1000.0
        return {
            "instances": float(n_instances),
            "render_ms": ms,
            "fps_equiv": 1000.0 / max(ms, 1e-3),
            "image_ok": 1.0 if (img is not None and not img.isNull()) else 0.0,
        }

    # ------------------------------------------------------------------
    # Heatmap construction
    # ------------------------------------------------------------------
    def _rebuild_heatmap_grid(self) -> None:
        mode = self._heatmap_mode
        if mode == "None" or self._design is None and self._rects_um.shape[0] == 0:
            self._heatmap_grid = None
            return

        if mode == "Density":
            if self._place_result is not None and len(self._place_result.final_density_grid) > 0:
                nx, ny = self._place_result.grid_nx, self._place_result.grid_ny
                if nx > 0 and ny > 0:
                    g = np.asarray(self._place_result.final_density_grid, dtype=np.float32).reshape(ny, nx)
                    self._heatmap_grid = g
                    self._heatmap_vmin, self._heatmap_vmax, self._heatmap_unit = 0.0, max(1.0, float(g.max())), "util"
                    return
            # Fast live density binning from rects
            nx, ny = 32, 32
            rects = self._override_rects_um if self._override_rects_um is not None else self._rects_um
            if rects.shape[0] > 0:
                x0, y0, x1, y1 = self._die_um
                cx = rects[:, 0] + rects[:, 2] * 0.5
                cy = rects[:, 1] + rects[:, 3] * 0.5
                areas = rects[:, 2] * rects[:, 3]
                ix = np.clip(((cx - x0) / max(1e-3, x1 - x0) * nx).astype(np.int32), 0, nx - 1)
                iy = np.clip(((cy - y0) / max(1e-3, y1 - y0) * ny).astype(np.int32), 0, ny - 1)
                bins = np.bincount(iy * nx + ix, weights=areas, minlength=nx * ny).astype(np.float32).reshape(ny, nx)
                bin_area = max(1e-3, ((x1 - x0) / nx) * ((y1 - y0) / ny))
                g = bins / bin_area
                self._heatmap_grid = g
                self._heatmap_vmin, self._heatmap_vmax, self._heatmap_unit = 0.0, max(0.5, float(np.percentile(g, 99)) if g.max() > 0 else 1.0), "util"
                return

        elif mode == "Congestion" and self._gr_result is not None:
            nx, ny = self._gr_result.gcell_nx, self._gr_result.gcell_ny
            if nx > 0 and ny > 0 and len(self._gr_result.congestion_map) == nx * ny:
                g = np.asarray(self._gr_result.congestion_map, dtype=np.float32).reshape(ny, nx)
                self._heatmap_grid = g
                self._heatmap_vmin, self._heatmap_vmax, self._heatmap_unit = 0.0, max(1.0, float(g.max())), "dem/cap"
                return

        elif mode == "Power" and self._power_result is not None:
            nx, ny = self._power_result.heatmap_nx, self._power_result.heatmap_ny
            if nx > 0 and ny > 0 and len(self._power_result.power_heatmap_mw) == nx * ny:
                g = np.asarray(self._power_result.power_heatmap_mw, dtype=np.float32).reshape(ny, nx)
                self._heatmap_grid = g
                self._heatmap_vmin, self._heatmap_vmax, self._heatmap_unit = 0.0, max(1e-4, float(g.max())), "mW"
                return

        elif mode == "IR Drop" and self._power_result is not None and self._power_result.ir_solved:
            nx, ny = self._power_result.grid_nx, self._power_result.grid_ny
            if nx > 0 and ny > 0 and len(self._power_result.ir_drop_map_mv) == nx * ny:
                g = np.asarray(self._power_result.ir_drop_map_mv, dtype=np.float32).reshape(ny, nx)
                self._heatmap_grid = g
                self._heatmap_vmin, self._heatmap_vmax, self._heatmap_unit = 0.0, max(0.5, float(g.max())), "mV"
                return

        elif mode == "Timing Slack" and self._inst_slacks is not None and self._rects_um.shape[0] > 0:
            nx, ny = 28, 28
            x0, y0, x1, y1 = self._die_um
            rects = self._rects_um
            n = min(rects.shape[0], self._inst_slacks.shape[0])
            cx = rects[:n, 0] + rects[:n, 2] * 0.5
            cy = rects[:n, 1] + rects[:n, 3] * 0.5
            sl = self._inst_slacks[:n]
            valid = np.isfinite(sl) & (np.abs(sl) < 1e4)
            if np.any(valid):
                ix = np.clip(((cx[valid] - x0) / max(1e-3, x1 - x0) * nx).astype(np.int32), 0, nx - 1)
                iy = np.clip(((cy[valid] - y0) / max(1e-3, y1 - y0) * ny).astype(np.int32), 0, ny - 1)
                flat = iy * nx + ix
                # Worst (minimum) slack per bin
                g = np.full(nx * ny, np.nan, dtype=np.float32)
                np.fmin.at(g, flat, sl[valid])
                vals = g[np.isfinite(g)]
                vmin = float(np.min(vals))
                vmax = float(np.max(vals))
                if abs(vmax - vmin) < 1e-4:
                    vmax = vmin + 0.1
                g = np.where(np.isfinite(g), g, vmax).reshape(ny, nx)
                self._heatmap_grid = g
                self._heatmap_vmin, self._heatmap_vmax, self._heatmap_unit = vmin, vmax, "ns"
                return

        self._heatmap_grid = None

    # ------------------------------------------------------------------
    # Coordinate transforms
    # ------------------------------------------------------------------
    def _world_to_screen(self, wx: float, wy: float, w: int, h: int) -> tuple[float, float]:
        sx = w * 0.5 + (wx - self._cam_cx) * self._scale
        sy = h * 0.5 - (wy - self._cam_cy) * self._scale
        return sx, sy

    def _screen_to_world(self, sx: float, sy: float, w: int, h: int) -> tuple[float, float]:
        wx = self._cam_cx + (sx - w * 0.5) / self._scale
        wy = self._cam_cy - (sy - h * 0.5) / self._scale
        return wx, wy

    def _world_rect_to_screen(self, x0: float, y0: float, x1: float, y1: float, w: int, h: int) -> QRectF:
        sx0, sy1 = self._world_to_screen(x0, y0, w, h)
        sx1, sy0 = self._world_to_screen(x1, y1, w, h)
        return QRectF(sx0, sy0, sx1 - sx0, sy1 - sy0)

    # ------------------------------------------------------------------
    # Painting
    # ------------------------------------------------------------------
    def paintEvent(self, _event) -> None:
        t0 = time.perf_counter()
        p = QPainter(self)
        p.setRenderHint(QPainter.RenderHint.Antialiasing, True)
        self._render_scene(p, self.width(), self.height())
        p.end()
        self._last_render_ms = (time.perf_counter() - t0) * 1000.0

    def _render_scene(self, painter: QPainter, w: int, h: int) -> None:
        pal = self._palette
        painter.fillRect(0, 0, w, h, QColor(pal.bg_canvas))

        # Subtle background engineering dot/line grid
        self._draw_bg_grid(painter, w, h)

        # Die & Core area
        if self.layer_visible["Substrate"] or self.layer_visible["Die/Core"]:
            die_r = self._world_rect_to_screen(*self._die_um, w, h)
            if self.layer_visible["Substrate"]:
                painter.fillRect(die_r, QColor(pal.die_fill))
            if self.layer_visible["Die/Core"]:
                painter.setPen(QPen(QColor(pal.die_edge), 1.6))
                painter.setBrush(Qt.BrushStyle.NoBrush)
                painter.drawRect(die_r)
                core_r = self._world_rect_to_screen(*self._core_um, w, h)
                cp = QPen(QColor(pal.core_edge), 1.2, Qt.PenStyle.DashLine)
                painter.setPen(cp)
                painter.drawRect(core_r)

        # Placement Rows
        if self.layer_visible["Rows"] and self._design is not None and len(self._design.rows) <= 600:
            inv = 1.0 / self._dbu_per_um
            op = int(self.layer_opacity["Rows"] * (95 if pal.is_dark else 110))
            c0 = QColor(pal.row_even)
            c1 = QColor(pal.row_odd)
            c0.setAlpha(op)
            c1.setAlpha(op)
            painter.setPen(Qt.PenStyle.NoPen)
            for idx, row in enumerate(self._design.rows):
                b = row.bbox()
                rr = self._world_rect_to_screen(b.x0 * inv, b.y0 * inv, b.x1 * inv, b.y1 * inv, w, h)
                if rr.height() >= 1.2:
                    painter.fillRect(rr, c0 if idx % 2 == 0 else c1)

        # Heatmap underlayer (if active)
        if self._heatmap_mode != "None" and self._heatmap_grid is not None:
            self._draw_heatmap(painter, w, h)

        # Regions
        if self.layer_visible["Regions"] and self._design is not None:
            inv = 1.0 / self._dbu_per_um
            rc = QColor(pal.region_edge)
            rc.setAlpha(int(self.layer_opacity["Regions"] * 220))
            rf = QColor(pal.region_edge)
            rf.setAlpha(int(self.layer_opacity["Regions"] * 32))
            painter.setPen(QPen(rc, 1.4, Qt.PenStyle.DashDotLine))
            painter.setBrush(QBrush(rf))
            for reg in self._design.regions:
                for bx in reg.boxes:
                    painter.drawRect(self._world_rect_to_screen(bx.x0 * inv, bx.y0 * inv, bx.x1 * inv, bx.y1 * inv, w, h))

        # Blockages
        if self.layer_visible["Blockages"] and self._design is not None:
            inv = 1.0 / self._dbu_per_um
            bc = QColor(pal.blockage_fill)
            bc.setAlpha(int(self.layer_opacity["Blockages"] * 95))
            be = QColor(pal.rose)
            be.setAlpha(int(self.layer_opacity["Blockages"] * 190))
            painter.setBrush(QBrush(bc, Qt.BrushStyle.BDiagPattern))
            painter.setPen(QPen(be, 1.0))
            for blk in self._design.blockages:
                br = blk.rect
                painter.drawRect(self._world_rect_to_screen(br.x0 * inv, br.y0 * inv, br.x1 * inv, br.y1 * inv, w, h))

        # Instances (multi-level LOD!)
        rects = self._override_rects_um if self._override_rects_um is not None else self._rects_um
        if rects.shape[0] > 0 and (self.layer_visible["StdCells"] or self.layer_visible["Macros"]):
            self._draw_instances(painter, w, h, rects)

        # Ratsnest / highlighted nets
        if self._design is not None:
            if self.layer_visible["Nets"] or self._highlighted_nets:
                self._draw_nets(painter, w, h)

        # Routed Wires (M1..M6) & Vias
        if self._design is not None:
            self._draw_wires_and_vias(painter, w, h)

        # CTS Tree Overlay
        if self.layer_visible["CTS"] and self._cts_result is not None and len(self._cts_result.tree_nodes) > 0:
            self._draw_cts_tree(painter, w, h)

        # IO Ports
        if self.layer_visible["IO Ports"] and self._design is not None:
            self._draw_ports(painter, w, h)

        # Detailed placement move trace arrows
        if self._show_move_traces and self._dp_result is not None and len(self._dp_result.sample_traces) > 0:
            self._draw_move_traces(painter, w, h)

        # DRC violation markers
        if self.layer_visible["DRC Markers"] and self._drc_report is not None and len(self._drc_report.violations) > 0:
            self._draw_drc_markers(painter, w, h)

        # Critical Path overlay + traveling pulse bead
        if self._critical_path is not None:
            self._draw_critical_path(painter, w, h)

        # Rubber-band selection box
        if self._rubber_band:
            rb = QRectF(self._drag_start, self._drag_cur).normalized()
            accent = QColor(pal.accent)
            fill = QColor(pal.accent)
            fill.setAlpha(40)
            painter.setPen(QPen(accent, 1.3, Qt.PenStyle.DashLine))
            painter.setBrush(QBrush(fill))
            painter.drawRect(rb)

        # Overlays: Colorbar legend, scale bar, HUD status pill
        if self._heatmap_mode != "None" and self._heatmap_grid is not None:
            self._draw_colorbar(painter, w, h)
        self._draw_scale_bar(painter, w, h)
        self._draw_hud(painter, w, h)

    def _draw_bg_grid(self, painter: QPainter, w: int, h: int) -> None:
        pal = self._palette
        # Adaptive power-of-10 grid spacing in um
        raw_step = 70.0 / max(self._scale, 1e-4)
        exp = math.floor(math.log10(max(raw_step, 1e-6)))
        base = 10.0 ** exp
        for m in (1.0, 2.0, 5.0, 10.0):
            step = base * m
            if step * self._scale >= 48.0:
                break
        wx0, wy1 = self._screen_to_world(0, 0, w, h)
        wx1, wy0 = self._screen_to_world(w, h, w, h)
        gc = QColor(pal.border)
        gc.setAlpha(90 if pal.is_dark else 130)
        painter.setPen(QPen(gc, 0.8))

        gx = math.floor(wx0 / step) * step
        while gx <= wx1:
            sx, _ = self._world_to_screen(gx, 0, w, h)
            painter.drawLine(QPointF(sx, 0), QPointF(sx, h))
            gx += step
        gy = math.floor(wy0 / step) * step
        while gy <= wy1:
            _, sy = self._world_to_screen(0, gy, w, h)
            painter.drawLine(QPointF(0, sy), QPointF(w, sy))
            gy += step

    def _draw_heatmap(self, painter: QPainter, w: int, h: int) -> None:
        grid = self._heatmap_grid
        if grid is None or grid.size == 0:
            return
        ny, nx = grid.shape
        vmin, vmax = self._heatmap_vmin, max(self._heatmap_vmax, self._heatmap_vmin + 1e-6)
        norm = np.clip((grid - vmin) / (vmax - vmin), 0.0, 1.0)
        idx = (norm * 255.0).astype(np.uint8)
        # Flip Y so row 0 (bottom of chip) maps to bottom of image
        idx = idx[::-1, :]
        lut = self._luts[_cmap_key(self._heatmap_mode)]
        rgb = lut[idx]  # (ny, nx, 3)
        alpha = np.full((ny, nx, 1), 168 if self._heatmap_mode != "Density" else 148, dtype=np.uint8)
        rgba = np.ascontiguousarray(np.concatenate([rgb, alpha], axis=-1))
        img = QImage(rgba.data, nx, ny, nx * 4, QImage.Format.Format_RGBA8888).copy()
        dest = self._world_rect_to_screen(*self._die_um, w, h)
        painter.save()
        painter.setRenderHint(QPainter.RenderHint.SmoothPixmapTransform, True)
        painter.drawImage(dest, img)
        painter.restore()

    def _rasterize_instances_numpy(
        self,
        w: int,
        h: int,
        rects: np.ndarray,
        cls: np.ndarray,
    ) -> QImage:
        """Ultra-fast vectorized NumPy framebuffer rasterizer for 100K–1M instances."""
        if w <= 0 or h <= 0:
            return QImage()
        wx0, wy1 = self._screen_to_world(0, 0, w, h)
        wx1, wy0 = self._screen_to_world(w, h, w, h)

        x = rects[:, 0]
        y = rects[:, 1]
        rw = rects[:, 2]
        rh = rects[:, 3]
        # Viewport frustum cull in pure vectorized NumPy
        vis = (x + rw >= wx0) & (x <= wx1) & (y + rh >= wy0) & (y <= wy1)
        if not self.layer_visible["StdCells"]:
            vis &= (cls == 4)
        if not self.layer_visible["Macros"]:
            vis &= (cls != 4)

        vx = x[vis]
        vy = y[vis]
        vw = rw[vis]
        vh = rh[vis]
        vc = cls[vis]

        buf = np.zeros((h, w, 4), dtype=np.uint8)
        if vx.size == 0:
            return QImage(buf.data, w, h, w * 4, QImage.Format.Format_RGBA8888).copy()

        # Screen pixel coordinates of cell centers
        sx = ((vx + vw * 0.5 - self._cam_cx) * self._scale + w * 0.5).astype(np.int32)
        sy = (h * 0.5 - (vy + vh * 0.5 - self._cam_cy) * self._scale).astype(np.int32)
        inb = (sx >= 0) & (sx < w) & (sy >= 0) & (sy < h)
        sx, sy, vc = sx[inb], sy[inb], vc[inb]

        flat = sy * w + sx
        counts = np.bincount(flat, minlength=w * h).reshape(h, w)
        occupied = counts > 0

        # Class color map RGBA (dark & light theme friendly)
        pal = self._palette
        cmap = np.array([
            [QColor(pal.cell_comb).red(), QColor(pal.cell_comb).green(), QColor(pal.cell_comb).blue(), 220],
            [QColor(pal.cell_seq).red(), QColor(pal.cell_seq).green(), QColor(pal.cell_seq).blue(), 235],
            [QColor(pal.cell_buf).red(), QColor(pal.cell_buf).green(), QColor(pal.cell_buf).blue(), 230],
            [QColor(pal.cell_clk).red(), QColor(pal.cell_clk).green(), QColor(pal.cell_clk).blue(), 245],
            [QColor(pal.cell_macro).red(), QColor(pal.cell_macro).green(), QColor(pal.cell_macro).blue(), 245],
            [QColor(pal.cell_fixed).red(), QColor(pal.cell_fixed).green(), QColor(pal.cell_fixed).blue(), 245],
        ], dtype=np.uint8)

        # Write colors in priority order so rare seq/clk/macro pixels stay visible over comb sea
        flat_buf = buf.reshape(-1, 4)
        for c_id in (0, 2, 1, 3, 5, 4):
            sel = vc == c_id
            if np.any(sel):
                flat_buf[flat[sel]] = cmap[c_id]

        # Subtle density alpha boost where multiple instances collide into one pixel
        if np.any(occupied):
            boost = np.clip(115.0 + 42.0 * np.log2(np.maximum(counts, 1)), 0, 245).astype(np.uint8)
            op = self.layer_opacity["StdCells"]
            buf[..., 3] = np.where(occupied, (boost * op).astype(np.uint8), 0)

        return QImage(buf.data, w, h, w * 4, QImage.Format.Format_RGBA8888).copy()

    def _draw_instances(self, painter: QPainter, w: int, h: int, rects: np.ndarray) -> None:
        pal = self._palette
        n = rects.shape[0]
        wx0, wy1 = self._screen_to_world(0, 0, w, h)
        wx1, wy0 = self._screen_to_world(w, h, w, h)
        x = rects[:, 0]
        y = rects[:, 1]
        rw = rects[:, 2]
        rh = rects[:, 3]
        vis = (x + rw >= wx0) & (x <= wx1) & (y + rh >= wy0) & (y <= wy1)
        vis_idx = np.nonzero(vis)[0]
        if vis_idx.size == 0:
            return

        # Decide LOD threshold cleanly
        avg_cell_px = float(np.median(rw[vis_idx[:min(512, vis_idx.size)]]) * self._scale) if vis_idx.size > 0 else 1.0
        use_raster = (vis_idx.size > 5000) or (avg_cell_px < 2.6 and vis_idx.size > 800)

        if use_raster:
            img = self._rasterize_instances_numpy(w, h, rects, self._inst_class)
            painter.drawImage(0, 0, img)
            # Still draw macros crisp as vector blocks on top!
            if self.layer_visible["Macros"]:
                macro_ids = np.nonzero(vis & (self._inst_class == 4))[0]
                if macro_ids.size <= 500:
                    self._draw_vector_macros(painter, w, h, rects, macro_ids)
        else:
            op_std = self.layer_opacity["StdCells"]
            op_mac = self.layer_opacity["Macros"]
            c_comb = QColor(pal.cell_comb)
            c_seq = QColor(pal.cell_seq)
            c_buf = QColor(pal.cell_buf)
            c_clk = QColor(pal.cell_clk)
            c_fix = QColor(pal.cell_fixed)
            palette_cls = (c_comb, c_seq, c_buf, c_clk, QColor(pal.cell_macro), c_fix)

            draw_outline = avg_cell_px >= 5.0
            draw_orient = avg_cell_px >= 14.0
            draw_text = self._show_labels and avg_cell_px >= 34.0
            draw_pins = self._show_pins and avg_cell_px >= 28.0 and self._design is not None

            if draw_text:
                painter.setFont(mono_font(7))

            use_slack_color = self._heatmap_mode == "Timing Slack" and self._inst_slacks is not None
            sl_lut = self._luts["slack"]

            macro_list = []
            for iid in vis_idx.tolist():
                c_id = int(self._inst_class[iid])
                if c_id == 4:
                    if self.layer_visible["Macros"]:
                        macro_list.append(iid)
                    continue
                if not self.layer_visible["StdCells"]:
                    continue

                rx, ry, rwidth, rheight = float(x[iid]), float(y[iid]), float(rw[iid]), float(rh[iid])
                sr = self._world_rect_to_screen(rx, ry, rx + rwidth, ry + rheight, w, h)
                if sr.width() < 0.7 and sr.height() < 0.7:
                    continue

                if use_slack_color and iid < self._inst_slacks.shape[0]:
                    sv = float(self._inst_slacks[iid])
                    if math.isfinite(sv) and abs(sv) < 1e4:
                        t = (sv - self._heatmap_vmin) / max(1e-6, self._heatmap_vmax - self._heatmap_vmin)
                        rgb = sl_lut[int(np.clip(t, 0.0, 1.0) * 255)]
                        fill = QColor(int(rgb[0]), int(rgb[1]), int(rgb[2]), int(205 * op_std))
                    else:
                        fill = QColor(palette_cls[c_id])
                        fill.setAlpha(int(120 * op_std))
                else:
                    fill = QColor(palette_cls[c_id])
                    fill.setAlpha(int((185 if self._heatmap_mode == "None" else 135) * op_std))

                is_sel = iid in self._selected_insts
                if is_sel:
                    painter.setPen(QPen(QColor(pal.accent), 2.2))
                    sel_fill = QColor(pal.accent)
                    sel_fill.setAlpha(200)
                    painter.setBrush(sel_fill)
                elif draw_outline:
                    edge = QColor(fill).lighter(135 if pal.is_dark else 75)
                    edge.setAlpha(int(215 * op_std))
                    painter.setPen(QPen(edge, 0.8))
                    painter.setBrush(fill)
                else:
                    painter.setPen(Qt.PenStyle.NoPen)
                    painter.setBrush(fill)
                painter.drawRect(sr)

                # Orientation pin-1 corner notch
                if draw_orient:
                    notch = min(sr.width(), sr.height()) * 0.24
                    painter.setPen(Qt.PenStyle.NoPen)
                    painter.setBrush(QColor(pal.text_primary) if pal.is_dark else QColor("#0F172A"))
                    tri = QPolygonF([
                        QPointF(sr.left() + 1, sr.bottom() - 1),
                        QPointF(sr.left() + 1 + notch, sr.bottom() - 1),
                        QPointF(sr.left() + 1, sr.bottom() - 1 - notch),
                    ])
                    painter.drawPolygon(tri)

                if draw_text and self._design is not None and iid < len(self._design.instances):
                    inst = self._design.instances[iid]
                    painter.setPen(QColor("#0B0F17") if pal.is_dark else QColor("#FFFFFF"))
                    painter.drawText(sr.adjusted(2, 1, -2, -1), Qt.AlignmentFlag.AlignCenter, inst.name)

                if draw_pins and iid < len(self._design.instances):
                    inst = self._design.instances[iid]
                    inv = 1.0 / self._dbu_per_um
                    painter.setPen(Qt.PenStyle.NoPen)
                    painter.setBrush(QColor("#FDE047"))
                    for pid in inst.pin_ids:
                        if pid < len(self._design.pins):
                            loc = self._design.pin_location(pid)
                            px, py = self._world_to_screen(loc.x * inv, loc.y * inv, w, h)
                            painter.drawRect(QRectF(px - 1.8, py - 1.8, 3.6, 3.6))

            if macro_list:
                self._draw_vector_macros(painter, w, h, rects, np.asarray(macro_list, dtype=np.int32))

        # Highlighted selection markers even in raster LOD mode
        if self._selected_insts:
            painter.setPen(QPen(QColor(pal.accent), 2.4))
            painter.setBrush(Qt.BrushStyle.NoBrush)
            for iid in self._selected_insts:
                if 0 <= iid < n:
                    rx, ry, rwidth, rheight = float(x[iid]), float(y[iid]), float(rw[iid]), float(rh[iid])
                    sr = self._world_rect_to_screen(rx, ry, rx + rwidth, ry + rheight, w, h)
                    painter.drawRect(sr.adjusted(-2, -2, 2, 2))

    def _draw_vector_macros(self, painter: QPainter, w: int, h: int, rects: np.ndarray, ids: np.ndarray) -> None:
        pal = self._palette
        op = self.layer_opacity["Macros"]
        inv = 1.0 / self._dbu_per_um
        for iid in ids.tolist():
            rx, ry, rw, rh = float(rects[iid, 0]), float(rects[iid, 1]), float(rects[iid, 2]), float(rects[iid, 3])
            sr = self._world_rect_to_screen(rx, ry, rx + rw, ry + rh, w, h)

            # Halo box
            if self._design is not None and iid < len(self._design.instances):
                inst = self._design.instances[iid]
                if inst.halo_x > 0 or inst.halo_y > 0:
                    hb = inst.bbox_with_halo()
                    hr = self._world_rect_to_screen(hb.x0 * inv, hb.y0 * inv, hb.x1 * inv, hb.y1 * inv, w, h)
                    hc = QColor(pal.amber)
                    hc.setAlpha(int(115 * op))
                    painter.setPen(QPen(hc, 1.0, Qt.PenStyle.DotLine))
                    painter.setBrush(Qt.BrushStyle.NoBrush)
                    painter.drawRect(hr)

            # Metallic beveled macro block
            mf = QColor(pal.cell_macro)
            mf.setAlpha(int(235 * op))
            me = QColor(pal.accent if iid in self._selected_insts else pal.amber)
            me.setAlpha(int(235 * op))
            painter.setBrush(mf)
            painter.setPen(QPen(me, 2.0 if iid in self._selected_insts else 1.4))
            painter.drawRect(sr)

            # Corner bevel stripe (SRAM / macro signature)
            if sr.width() >= 18 and sr.height() >= 18:
                sc = QColor(pal.indigo)
                sc.setAlpha(int(120 * op))
                painter.setPen(QPen(sc, 1.0))
                painter.drawLine(QPointF(sr.left() + 4, sr.bottom() - 4), QPointF(sr.right() - 4, sr.top() + 4))
                painter.setFont(mono_font(8, bold=True))
                label = self._design.instances[iid].name if (self._design and iid < len(self._design.instances)) else f"M{iid}"
                painter.setPen(QColor(pal.text_primary) if pal.is_dark else QColor("#F8FAFC"))
                painter.drawText(sr.adjusted(4, 4, -4, -4), Qt.AlignmentFlag.AlignCenter | Qt.TextFlag.TextWordWrap, label)

    def _draw_nets(self, painter: QPainter, w: int, h: int) -> None:
        d = self._design
        inv = 1.0 / self._dbu_per_um
        op = self.layer_opacity["Nets"]
        max_bg_nets = 600 if self.layer_visible["Nets"] else 0

        if max_bg_nets > 0:
            nc = QColor(self._palette.cyan)
            nc.setAlpha(int(72 * op))
            painter.setPen(QPen(nc, 0.7))
            drawn = 0
            for net in d.nets:
                if net.id in self._highlighted_nets or len(net.pin_ids) < 2 or len(net.pin_ids) > 40:
                    continue
                pts = [d.pin_location(pid) for pid in net.pin_ids]
                p0 = self._world_to_screen(pts[0].x * inv, pts[0].y * inv, w, h)
                for pt in pts[1:]:
                    p1 = self._world_to_screen(pt.x * inv, pt.y * inv, w, h)
                    painter.drawLine(QPointF(*p0), QPointF(*p1))
                drawn += 1
                if drawn >= max_bg_nets:
                    break

        # Highlighted nets drawn crisp with glowing nodes
        if self._highlighted_nets:
            hc = QColor(self._palette.amber)
            hc.setAlpha(245)
            painter.setPen(QPen(hc, 2.2))
            for nid in self._highlighted_nets:
                if nid >= len(d.nets):
                    continue
                net = d.nets[nid]
                if len(net.pin_ids) < 2:
                    continue
                pts = [d.pin_location(pid) for pid in net.pin_ids]
                spts = [self._world_to_screen(pt.x * inv, pt.y * inv, w, h) for pt in pts]
                p0 = spts[0]
                for p1 in spts[1:]:
                    painter.drawLine(QPointF(*p0), QPointF(*p1))
                painter.setBrush(hc)
                for sx, sy in spts:
                    painter.drawEllipse(QPointF(sx, sy), 3.4, 3.4)

    def _draw_wires_and_vias(self, painter: QPainter, w: int, h: int) -> None:
        d = self._design
        inv = 1.0 / self._dbu_per_um
        wires = d.wires
        if len(wires) > 0:
            cap = 45000 if len(wires) > 45000 else len(wires)
            step = max(1, len(wires) // cap)
            layer_pens: dict[int, QPen] = {}
            for li in range(6):
                key = f"M{li + 1}"
                if not self.layer_visible.get(key, True):
                    continue
                alpha = int(self.layer_opacity.get(key, 1.0) * (205 if self._palette.is_dark else 215))
                col = metal_qcolor(self._palette, li, alpha)
                layer_pens[li] = QPen(col, max(1.0, min(3.5, 0.08 * self._scale)))

            for i in range(0, len(wires), step):
                ws = wires[i]
                li = ws.layer_idx % 6
                pen = layer_pens.get(li)
                if pen is None:
                    continue
                if ws.net_id in self._highlighted_nets:
                    painter.setPen(QPen(QColor("#FDE047"), max(2.4, pen.widthF() * 1.8)))
                else:
                    painter.setPen(pen)
                x0, y0 = self._world_to_screen(ws.p0.x * inv, ws.p0.y * inv, w, h)
                x1, y1 = self._world_to_screen(ws.p1.x * inv, ws.p1.y * inv, w, h)
                if max(x0, x1) < 0 or min(x0, x1) > w or max(y0, y1) < 0 or min(y0, y1) > h:
                    continue
                painter.drawLine(QPointF(x0, y0), QPointF(x1, y1))

        if self.layer_visible["Vias"] and len(d.vias) > 0:
            op = self.layer_opacity["Vias"]
            vc = QColor(self._palette.via_color)
            vc.setAlpha(int(215 * op))
            painter.setPen(Qt.PenStyle.NoPen)
            painter.setBrush(vc)
            vstep = max(1, len(d.vias) // 12000)
            sz = max(1.8, min(5.5, 0.12 * self._scale))
            hs = sz * 0.5
            for i in range(0, len(d.vias), vstep):
                v = d.vias[i]
                vx, vy = self._world_to_screen(v.pos.x * inv, v.pos.y * inv, w, h)
                if 0 <= vx <= w and 0 <= vy <= h:
                    painter.drawRect(QRectF(vx - hs, vy - hs, sz, sz))

    def _draw_cts_tree(self, painter: QPainter, w: int, h: int) -> None:
        inv = 1.0 / self._dbu_per_um
        nodes = self._cts_result.tree_nodes
        op = self.layer_opacity["CTS"]
        col = QColor(self._palette.cts_color)
        col.setAlpha(int(225 * op))
        painter.setPen(QPen(col, 1.8))
        for nd in nodes:
            if nd.parent_id != INVALID_ID and nd.parent_id < len(nodes):
                par = nodes[nd.parent_id]
                x0, y0 = self._world_to_screen(par.pos.x * inv, par.pos.y * inv, w, h)
                x1, y1 = self._world_to_screen(nd.pos.x * inv, nd.pos.y * inv, w, h)
                # Manhattan L-shape trunk
                painter.drawLine(QPointF(x0, y0), QPointF(x1, y0))
                painter.drawLine(QPointF(x1, y0), QPointF(x1, y1))

        painter.setPen(Qt.PenStyle.NoPen)
        for nd in nodes:
            sx, sy = self._world_to_screen(nd.pos.x * inv, nd.pos.y * inv, w, h)
            if nd.is_source:
                painter.setBrush(QColor("#FBBF24"))
                painter.drawEllipse(QPointF(sx, sy), 5.5, 5.5)
            elif nd.is_buffer:
                painter.setBrush(col)
                painter.drawPolygon(QPolygonF([QPointF(sx, sy - 4), QPointF(sx + 4, sy + 3), QPointF(sx - 4, sy + 3)]))
            elif nd.is_sink:
                sc = QColor(self._palette.cts_color)
                sc.setAlpha(int(175 * op))
                painter.setBrush(sc)
                painter.drawEllipse(QPointF(sx, sy), 2.3, 2.3)

    def _draw_ports(self, painter: QPainter, w: int, h: int) -> None:
        inv = 1.0 / self._dbu_per_um
        pc = QColor(self._palette.amber)
        painter.setBrush(pc)
        painter.setPen(QPen(QColor("#0B0F17"), 1.0))
        for port in self._design.ports:
            if not port.placed:
                continue
            sx, sy = self._world_to_screen(port.x * inv, port.y * inv, w, h)
            painter.drawRect(QRectF(sx - 3.2, sy - 3.2, 6.4, 6.4))

    def _draw_move_traces(self, painter: QPainter, w: int, h: int) -> None:
        inv = 1.0 / self._dbu_per_um
        c = QColor(self._palette.indigo)
        c.setAlpha(155)
        painter.setPen(QPen(c, 1.2))
        for tr in self._dp_result.sample_traces[:200]:
            x0, y0 = self._world_to_screen(tr.from_pt.x * inv, tr.from_pt.y * inv, w, h)
            x1, y1 = self._world_to_screen(tr.to_pt.x * inv, tr.to_pt.y * inv, w, h)
            if math.hypot(x1 - x0, y1 - y0) > 2.0:
                painter.drawLine(QPointF(x0, y0), QPointF(x1, y1))
                painter.drawEllipse(QPointF(x1, y1), 2.0, 2.0)

    def _draw_drc_markers(self, painter: QPainter, w: int, h: int) -> None:
        inv = 1.0 / self._dbu_per_um
        dc = QColor(self._palette.drc_color)
        dc.setAlpha(180)
        painter.setPen(QPen(dc, 1.1, Qt.PenStyle.DashLine))
        painter.setBrush(QColor(dc.red(), dc.green(), dc.blue(), 22))
        for v in self._drc_report.violations[:180]:
            b = v.bbox
            r = self._world_rect_to_screen(b.x0 * inv, b.y0 * inv, b.x1 * inv, b.y1 * inv, w, h)
            r = r.adjusted(-2, -2, 2, 2)
            painter.drawRect(r)

    def _draw_critical_path(self, painter: QPainter, w: int, h: int) -> None:
        pts = getattr(self._critical_path, "points", None)
        if not pts or len(pts) < 2:
            return
        inv = 1.0 / self._dbu_per_um
        spts = [self._world_to_screen(pt.loc.x * inv, pt.loc.y * inv, w, h) for pt in pts]
        # Soft outer glow
        glow = QColor(self._palette.crit_color)
        glow.setAlpha(95)
        painter.setPen(QPen(glow, 6.5, Qt.PenStyle.SolidLine, Qt.PenCapStyle.RoundCap, Qt.PenJoinStyle.RoundJoin))
        path = QPainterPath(QPointF(*spts[0]))
        for sx, sy in spts[1:]:
            path.lineTo(sx, sy)
        painter.drawPath(path)
        # Core razor trace
        core = QColor("#FFF1F2") if self._palette.is_dark else QColor("#B91C1C")
        painter.setPen(QPen(core, 2.2))
        painter.drawPath(path)
        # Endpoint dots
        painter.setBrush(QColor(self._palette.crit_color))
        painter.setPen(QPen(core, 1.2))
        for sx, sy in spts:
            painter.drawEllipse(QPointF(sx, sy), 3.6, 3.6)

        # Animated traveling timing pulse bead
        total_segs = len(spts) - 1
        if total_segs > 0:
            pos = self._pulse_phase * total_segs
            si = min(total_segs - 1, int(pos))
            frac = pos - si
            px = spts[si][0] + (spts[si + 1][0] - spts[si][0]) * frac
            py = spts[si][1] + (spts[si + 1][1] - spts[si][1]) * frac
            painter.setBrush(QColor("#FDE047"))
            painter.setPen(QPen(QColor("#FFFFFF"), 1.5))
            painter.drawEllipse(QPointF(px, py), 6.2, 6.2)

    def _draw_colorbar(self, painter: QPainter, w: int, h: int) -> None:
        pal = self._palette
        bw, bh = 16, 150
        bx, by = w - 34, 48
        # Card backdrop
        card = QRectF(bx - 52, by - 26, 76, bh + 48)
        bg = QColor(pal.bg_elevated)
        bg.setAlpha(220)
        painter.setBrush(bg)
        painter.setPen(QPen(QColor(pal.border_strong), 1.0))
        painter.drawRoundedRect(card, 6, 6)

        lut = self._luts[_cmap_key(self._heatmap_mode)]
        grad = QLinearGradient(bx, by + bh, bx, by)
        for stop in (0.0, 0.25, 0.5, 0.75, 1.0):
            r, g, b = lut[int(stop * 255)]
            grad.setColorAt(stop, QColor(int(r), int(g), int(b)))
        painter.setBrush(grad)
        painter.setPen(QPen(QColor(pal.border_strong), 0.8))
        painter.drawRect(QRectF(bx, by, bw, bh))

        painter.setFont(mono_font(7, bold=True))
        painter.setPen(QColor(pal.text_primary))
        painter.drawText(QRectF(bx - 48, by - 20, 68, 16), Qt.AlignmentFlag.AlignCenter, self._heatmap_mode)
        painter.setFont(mono_font(7))
        painter.setPen(QColor(pal.text_secondary))
        painter.drawText(QRectF(bx - 48, by - 4, 44, 14), Qt.AlignmentFlag.AlignRight, f"{self._heatmap_vmax:.2f}")
        painter.drawText(QRectF(bx - 48, by + bh - 10, 44, 14), Qt.AlignmentFlag.AlignRight, f"{self._heatmap_vmin:.2f}")
        painter.drawText(QRectF(bx - 48, by + bh + 4, 68, 14), Qt.AlignmentFlag.AlignCenter, self._heatmap_unit)

    def _draw_scale_bar(self, painter: QPainter, w: int, h: int) -> None:
        pal = self._palette
        raw_um = 100.0 / max(self._scale, 1e-4)
        exp = math.floor(math.log10(max(raw_um, 1e-6)))
        um_len = 10.0 ** exp
        for m in (1.0, 2.0, 5.0, 10.0):
            if 10.0 ** exp * m * self._scale >= 60.0:
                um_len = 10.0 ** exp * m
                break
        px_len = um_len * self._scale
        x0, y0 = 16, h - 18
        painter.setPen(QPen(QColor(pal.text_secondary), 1.8))
        painter.drawLine(QPointF(x0, y0), QPointF(x0 + px_len, y0))
        painter.drawLine(QPointF(x0, y0 - 4), QPointF(x0, y0 + 2))
        painter.drawLine(QPointF(x0 + px_len, y0 - 4), QPointF(x0 + px_len, y0 + 2))
        painter.setFont(mono_font(7))
        painter.setPen(QColor(pal.text_primary))
        painter.drawText(QPointF(x0 + 4, y0 - 6), f"{um_len:g} µm")

    def _draw_hud(self, painter: QPainter, w: int, h: int) -> None:
        pal = self._palette
        n_inst = self._rects_um.shape[0]
        parts = [f"INST {n_inst:,}"]
        if self._design is not None:
            parts.append(f"NETS {len(self._design.nets):,}")
            parts.append(f"WIRES {len(self._design.wires):,}")
        parts.append(f"{self._last_render_ms:.1f} ms")
        if self._hud_text:
            parts.append(self._hud_text)
        text = "   |   ".join(parts)
        painter.setFont(mono_font(8))
        tw = painter.fontMetrics().horizontalAdvance(text) + 18
        rect = QRectF(12, 10, min(tw, w - 24), 24)
        bg = QColor(pal.bg_elevated)
        bg.setAlpha(218)
        painter.setBrush(bg)
        painter.setPen(QPen(QColor(pal.border_strong), 1.0))
        painter.drawRoundedRect(rect, 5, 5)
        painter.setPen(QColor(pal.accent if self._hud_text else pal.text_secondary))
        painter.drawText(rect.adjusted(9, 0, -9, 0), Qt.AlignmentFlag.AlignVCenter | Qt.AlignmentFlag.AlignLeft, text)

    # ------------------------------------------------------------------
    # Mouse & Keyboard Interaction
    # ------------------------------------------------------------------
    def _on_pulse_tick(self) -> None:
        self._pulse_phase = (self._pulse_phase + 0.03) % 1.0
        self.update()

    def wheelEvent(self, event) -> None:
        delta = event.angleDelta().y()
        if delta == 0:
            return
        factor = 1.18 if delta > 0 else (1.0 / 1.18)
        pos = event.position()
        wx, wy = self._screen_to_world(pos.x(), pos.y(), self.width(), self.height())
        self._scale = float(np.clip(self._scale * factor, 0.05, 450.0))
        # Cursor-anchored zoom
        self._cam_cx = wx - (pos.x() - self.width() * 0.5) / self._scale
        self._cam_cy = wy + (pos.y() - self.height() * 0.5) / self._scale
        self.update()

    def mousePressEvent(self, event) -> None:
        if event.button() in (Qt.MouseButton.MiddleButton, Qt.MouseButton.RightButton):
            self._panning = True
            self._drag_start = event.position()
            self._cam_start = (self._cam_cx, self._cam_cy)
            self.setCursor(Qt.CursorShape.ClosedHandCursor)
            return
        if event.button() == Qt.MouseButton.LeftButton:
            self._drag_start = event.position()
            self._drag_cur = event.position()
            self._rubber_band = True

    def mouseMoveEvent(self, event) -> None:
        pos = event.position()
        wx, wy = self._screen_to_world(pos.x(), pos.y(), self.width(), self.height())
        self.cursor_moved.emit(wx, wy)
        if self._panning:
            dx = pos.x() - self._drag_start.x()
            dy = pos.y() - self._drag_start.y()
            self._cam_cx = self._cam_start[0] - dx / self._scale
            self._cam_cy = self._cam_start[1] + dy / self._scale
            self.update()
            return
        if self._rubber_band:
            self._drag_cur = pos
            self.update()

    def mouseReleaseEvent(self, event) -> None:
        if self._panning and event.button() in (Qt.MouseButton.MiddleButton, Qt.MouseButton.RightButton):
            self._panning = False
            self.setCursor(Qt.CursorShape.ArrowCursor)
            return
        if self._rubber_band and event.button() == Qt.MouseButton.LeftButton:
            self._rubber_band = False
            moved = math.hypot(event.position().x() - self._drag_start.x(), event.position().y() - self._drag_start.y())
            if moved < 5.0:
                self._pick_at(event.position(), multi=bool(event.modifiers() & Qt.KeyboardModifier.ControlModifier))
            else:
                self._select_box(self._drag_start, event.position())
            self.update()

    def _pick_at(self, pos: QPointF, multi: bool = False) -> None:
        if self._design is None or self._rects_um.shape[0] == 0:
            return
        wx, wy = self._screen_to_world(pos.x(), pos.y(), self.width(), self.height())
        rects = self._override_rects_um if self._override_rects_um is not None else self._rects_um
        hits = np.nonzero(
            (wx >= rects[:, 0]) & (wx <= rects[:, 0] + rects[:, 2])
            & (wy >= rects[:, 1]) & (wy <= rects[:, 1] + rects[:, 3])
        )[0]
        if hits.size > 0:
            iid = int(hits[-1])
            if multi:
                if iid in self._selected_insts:
                    self._selected_insts.remove(iid)
                else:
                    self._selected_insts.add(iid)
            else:
                self._selected_insts = {iid}
            if iid < len(self._design.instances):
                inst = self._design.instances[iid]
                self.instance_selected.emit(inst.name)
                QToolTip.showText(
                    self.mapToGlobal(pos.toPoint()),
                    f"{inst.name} ({inst.cell_name})\n({wx:.2f}, {wy:.2f}) µm  |  {inst.module_path or 'top'}",
                )
        elif not multi:
            self._selected_insts.clear()

    def _select_box(self, p0: QPointF, p1: QPointF) -> None:
        if self._design is None or self._rects_um.shape[0] == 0:
            return
        wx0, wy1 = self._screen_to_world(min(p0.x(), p1.x()), min(p0.y(), p1.y()), self.width(), self.height())
        wx1, wy0 = self._screen_to_world(max(p0.x(), p1.x()), max(p0.y(), p1.y()), self.width(), self.height())
        rects = self._override_rects_um if self._override_rects_um is not None else self._rects_um
        hits = np.nonzero(
            (rects[:, 0] + rects[:, 2] >= wx0) & (rects[:, 0] <= wx1)
            & (rects[:, 1] + rects[:, 3] >= wy0) & (rects[:, 1] <= wy1)
        )[0]
        self._selected_insts = set(int(i) for i in hits[:2000].tolist())
        names = [self._design.instances[i].name for i in hits[:200].tolist() if i < len(self._design.instances)]
        self.rect_selected.emit(names)

    def keyPressEvent(self, event) -> None:
        if event.key() == Qt.Key.Key_F:
            self.fit_view()
        elif event.key() == Qt.Key.Key_Escape:
            self.clear_highlights()
        else:
            super().keyPressEvent(event)


class LayoutViewerWidget(QWidget):
    """Composite 2D Layout Viewer with toolbar, heatmaps, playback animator, and canvas."""

    instance_selected = Signal(str)
    net_selected = Signal(str)
    rect_selected = Signal(list)

    def __init__(self, parent: QWidget | None = None, palette: ThemePalette | None = None) -> None:
        super().__init__(parent)
        self._palette = palette or get_palette("obsidian")
        self.canvas = LayoutCanvas(self, palette=self._palette)
        self.canvas.instance_selected.connect(self.instance_selected)
        self.canvas.net_selected.connect(self.net_selected)
        self.canvas.rect_selected.connect(self.rect_selected)

        lay = QVBoxLayout(self)
        lay.setContentsMargins(0, 0, 0, 0)
        lay.setSpacing(0)

        bar = QWidget()
        bar.setObjectName("layoutToolbar")
        bl = QHBoxLayout(bar)
        bl.setContentsMargins(8, 4, 8, 4)
        bl.setSpacing(6)

        bl.addWidget(QLabel("Heatmap:"))
        self._hm_combo = QComboBox()
        self._hm_combo.addItems(list(HEATMAP_MODES))
        self._hm_combo.currentTextChanged.connect(self.canvas.set_heatmap_mode)
        bl.addWidget(self._hm_combo)

        self._btn_nets = QPushButton("Nets")
        self._btn_nets.setCheckable(True)
        self._btn_nets.setProperty("flatChip", True)
        self._btn_nets.toggled.connect(lambda v: self.canvas.set_layer_visible("Nets", v))
        bl.addWidget(self._btn_nets)

        self._btn_cts = QPushButton("CTS")
        self._btn_cts.setCheckable(True)
        self._btn_cts.setChecked(True)
        self._btn_cts.setProperty("flatChip", True)
        self._btn_cts.toggled.connect(lambda v: self.canvas.set_layer_visible("CTS", v))
        bl.addWidget(self._btn_cts)

        self._btn_drc = QPushButton("DRC")
        self._btn_drc.setCheckable(True)
        self._btn_drc.setChecked(True)
        self._btn_drc.setProperty("flatChip", True)
        self._btn_drc.toggled.connect(lambda v: self.canvas.set_layer_visible("DRC Markers", v))
        bl.addWidget(self._btn_drc)

        bl.addSpacing(8)
        bl.addWidget(QLabel("Playback:"))
        self._pb_mode = QComboBox()
        self._pb_mode.addItems(["Live", "Floorplan SA", "Global Place"])
        self._pb_mode.currentTextChanged.connect(self._on_pb_mode)
        bl.addWidget(self._pb_mode)

        self._btn_play = QPushButton("▶")
        self._btn_play.setFixedWidth(30)
        self._btn_play.setCheckable(True)
        self._btn_play.toggled.connect(self._on_play_toggled)
        bl.addWidget(self._btn_play)

        self._pb_slider = QSlider(Qt.Orientation.Horizontal)
        self._pb_slider.setRange(0, 0)
        self._pb_slider.setFixedWidth(130)
        self._pb_slider.valueChanged.connect(self._on_pb_slider)
        bl.addWidget(self._pb_slider)

        bl.addStretch(1)
        btn_fit = QPushButton("Fit (F)")
        btn_fit.clicked.connect(self.canvas.fit_view)
        bl.addWidget(btn_fit)

        self._coord_lbl = QLabel("0.00, 0.00 µm")
        self._coord_lbl.setFont(mono_font(8))
        self._coord_lbl.setFixedWidth(128)
        self._coord_lbl.setAlignment(Qt.AlignmentFlag.AlignRight | Qt.AlignmentFlag.AlignVCenter)
        self.canvas.cursor_moved.connect(lambda x, y: self._coord_lbl.setText(f"{x:.2f}, {y:.2f} µm"))
        bl.addWidget(self._coord_lbl)

        self._bar = bar
        lay.addWidget(bar)
        lay.addWidget(self.canvas, 1)

        self._pb_timer = QTimer(self)
        self._pb_timer.setInterval(90)
        self._pb_timer.timeout.connect(self._advance_pb)

        self.apply_theme(self._palette)

    def apply_theme(self, p: ThemePalette) -> None:
        self._palette = p
        self._bar.setStyleSheet(
            f"#layoutToolbar {{ background-color: {p.bg_panel}; border-bottom: 1px solid {p.border}; }}"
        )
        self._coord_lbl.setStyleSheet(f"color: {p.text_secondary};")
        self.canvas.apply_theme(p)

    def set_design(self, design: Any, fit: bool = True) -> None:
        self.canvas.set_design(design, fit=fit)
        self._sync_pb_range()

    def set_results(self, **kwargs) -> None:
        self.canvas.set_results(**kwargs)
        self._sync_pb_range()

    def _active_kind(self) -> str:
        t = self._pb_mode.currentText()
        if t == "Floorplan SA":
            return "fp"
        if t == "Global Place":
            return "gp"
        return ""

    def _sync_pb_range(self) -> None:
        kind = self._active_kind()
        count = 0
        if kind == "fp" and self.canvas._fp_result is not None:
            count = len(self.canvas._fp_result.frames)
        elif kind == "gp" and self.canvas._place_result is not None:
            count = len(self.canvas._place_result.frames)
        self._pb_slider.blockSignals(True)
        self._pb_slider.setRange(0, max(0, count - 1))
        self._pb_slider.setValue(0)
        self._pb_slider.blockSignals(False)
        if kind and count > 0:
            self.canvas.show_playback_frame(kind, 0)
        else:
            self.canvas.show_playback_frame("", -1)

    def _on_pb_mode(self, _text: str) -> None:
        self._btn_play.setChecked(False)
        self._sync_pb_range()

    def _on_pb_slider(self, idx: int) -> None:
        kind = self._active_kind()
        if kind:
            self.canvas.show_playback_frame(kind, idx)

    def _on_play_toggled(self, playing: bool) -> None:
        if playing and self._pb_slider.maximum() > 0:
            self._pb_timer.start()
            self._btn_play.setText("❚❚")
        else:
            self._pb_timer.stop()
            self._btn_play.setText("▶")

    def _advance_pb(self) -> None:
        mx = self._pb_slider.maximum()
        if mx <= 0:
            self._btn_play.setChecked(False)
            return
        nxt = (self._pb_slider.value() + 1) % (mx + 1)
        self._pb_slider.setValue(nxt)

    # Convenience passthroughs
    def export_png(self, path: str, width: int = 1920, height: int = 1200) -> bool:
        return self.canvas.export_png(path, width, height)

    def export_svg(self, path: str) -> bool:
        return self.canvas.export_svg(path)

    def benchmark_render_1m(self, n_instances: int = 1_000_000) -> dict[str, float]:
        return self.canvas.benchmark_render_1m(n_instances=n_instances)
