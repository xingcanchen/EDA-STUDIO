"""Interactive 3D Chip Stack Viewer (PyOpenGL 4.0 + Apple-grade software 3D fallback).

Features:
  - Orbit/pan/zoom 3D camera (left-drag orbit, right/middle-drag pan, wheel zoom)
  - Exploded metal stack slider (0.0 -> 1.0) separating Substrate, StdCells, Macros,
    M1..M6 routing layers, Vias (copper pillars), and CTS tree
  - Cross-section slice plane sliders (X and Y clipping) to inspect interior stack
  - Animated critical path pulse traveling across 3D cells, wires, and vias
  - Color modes: Class / Timing Slack / Power
  - Graceful QPainter software 3D isometric renderer when OpenGL context is unavailable
    (e.g., QT_QPA_PLATFORM=offscreen), ensuring crisp screenshots in all environments!
  - render_to_image(path, width, height)
"""
from __future__ import annotations

import math
import os
from typing import Any

import numpy as np
from PySide6.QtCore import QPointF, QRectF, Qt, QTimer, Signal
from PySide6.QtGui import (
    QBrush,
    QColor,
    QImage,
    QLinearGradient,
    QPainter,
    QPainterPath,
    QPen,
    QPolygonF,
)
from PySide6.QtWidgets import (
    QCheckBox,
    QComboBox,
    QHBoxLayout,
    QLabel,
    QPushButton,
    QSlider,
    QVBoxLayout,
    QWidget,
)

from .theme import ThemePalette, get_palette, mono_font


INVALID_ID = 0xFFFFFFFF


def _try_import_gl():
    if os.environ.get("QT_QPA_PLATFORM", "").lower() == "offscreen":
        return None
    try:
        from OpenGL import GL  # type: ignore
        from PySide6.QtOpenGLWidgets import QOpenGLWidget  # type: ignore

        return GL, QOpenGLWidget
    except Exception:
        return None


_GL_PACK = _try_import_gl()


class _Chip3DSoftwareCanvas(QWidget):
    """High-craft depth-sorted 3D perspective/isometric renderer using QPainter.

    Serves both as the offscreen/headless renderer and as a guaranteed fallback
    whenever hardware OpenGL is unavailable.
    """

    def __init__(self, state_provider, parent: QWidget | None = None) -> None:
        super().__init__(parent)
        self._st = state_provider
        self.setMinimumSize(400, 300)
        self._last_pos = QPointF()
        self._mode = ""

    def mousePressEvent(self, event) -> None:
        self._last_pos = event.position()
        if event.button() == Qt.MouseButton.LeftButton:
            self._mode = "orbit"
        else:
            self._mode = "pan"

    def mouseMoveEvent(self, event) -> None:
        if not self._mode:
            return
        d = event.position() - self._last_pos
        self._last_pos = event.position()
        if self._mode == "orbit":
            self._st.yaw = (self._st.yaw + d.x() * 0.45) % 360.0
            self._st.pitch = max(12.0, min(82.0, self._st.pitch + d.y() * 0.35))
        else:
            self._st.pan_x += d.x()
            self._st.pan_y += d.y()
        self.update()

    def mouseReleaseEvent(self, _event) -> None:
        self._mode = ""

    def wheelEvent(self, event) -> None:
        f = 1.12 if event.angleDelta().y() > 0 else (1.0 / 1.12)
        self._st.zoom = max(0.35, min(3.8, self._st.zoom * f))
        self.update()

    def paintEvent(self, _event) -> None:
        p = QPainter(self)
        p.setRenderHint(QPainter.RenderHint.Antialiasing, True)
        self._st.paint_software_3d(p, self.width(), self.height())
        p.end()


if _GL_PACK is not None:
    _GL, _QOpenGLWidget = _GL_PACK

    class _Chip3DGLCanvas(_QOpenGLWidget):
        """Hardware-accelerated PyOpenGL 3D stack viewer with software fallback on error."""

        def __init__(self, state_provider, parent: QWidget | None = None) -> None:
            super().__init__(parent)
            self._st = state_provider
            self._gl_ok = False
            self._last_pos = QPointF()
            self._mode = ""
            self.setMinimumSize(400, 300)

        def initializeGL(self) -> None:
            try:
                _GL.glEnable(_GL.GL_DEPTH_TEST)
                _GL.glEnable(_GL.GL_BLEND)
                _GL.glBlendFunc(_GL.GL_SRC_ALPHA, _GL.GL_ONE_MINUS_SRC_ALPHA)
                _GL.glEnable(_GL.GL_LINE_SMOOTH)
                self._gl_ok = True
            except Exception:
                self._gl_ok = False

        def resizeGL(self, w: int, h: int) -> None:
            if not self._gl_ok or h <= 0:
                return
            _GL.glViewport(0, 0, w, h)
            _GL.glMatrixMode(_GL.GL_PROJECTION)
            _GL.glLoadIdentity()
            aspect = w / max(1.0, float(h))
            fov = 38.0
            near, far = 0.1, 200.0
            fh = math.tan(math.radians(fov * 0.5)) * near
            fw = fh * aspect
            _GL.glFrustum(-fw, fw, -fh, fh, near, far)
            _GL.glMatrixMode(_GL.GL_MODELVIEW)

        def paintGL(self) -> None:
            if not self._gl_ok:
                p = QPainter(self)
                p.setRenderHint(QPainter.RenderHint.Antialiasing, True)
                self._st.paint_software_3d(p, self.width(), self.height())
                p.end()
                return
            try:
                self._paint_gl_scene()
            except Exception:
                self._gl_ok = False
                p = QPainter(self)
                p.setRenderHint(QPainter.RenderHint.Antialiasing, True)
                self._st.paint_software_3d(p, self.width(), self.height())
                p.end()

        def _draw_box_gl(self, x0: float, y0: float, z0: float, x1: float, y1: float, z1: float, rgba, edge_rgba=None) -> None:
            _GL.glColor4f(*rgba)
            _GL.glBegin(_GL.GL_QUADS)
            # Top (+Z)
            _GL.glVertex3f(x0, y0, z1); _GL.glVertex3f(x1, y0, z1); _GL.glVertex3f(x1, y1, z1); _GL.glVertex3f(x0, y1, z1)
            # Front (-Y)
            _GL.glColor4f(rgba[0] * 0.72, rgba[1] * 0.72, rgba[2] * 0.72, rgba[3])
            _GL.glVertex3f(x0, y0, z0); _GL.glVertex3f(x1, y0, z0); _GL.glVertex3f(x1, y0, z1); _GL.glVertex3f(x0, y0, z1)
            # Right (+X)
            _GL.glColor4f(rgba[0] * 0.85, rgba[1] * 0.85, rgba[2] * 0.85, rgba[3])
            _GL.glVertex3f(x1, y0, z0); _GL.glVertex3f(x1, y1, z0); _GL.glVertex3f(x1, y1, z1); _GL.glVertex3f(x1, y0, z1)
            # Left (-X)
            _GL.glColor4f(rgba[0] * 0.65, rgba[1] * 0.65, rgba[2] * 0.65, rgba[3])
            _GL.glVertex3f(x0, y1, z0); _GL.glVertex3f(x0, y0, z0); _GL.glVertex3f(x0, y0, z1); _GL.glVertex3f(x0, y1, z1)
            # Back (+Y)
            _GL.glVertex3f(x1, y1, z0); _GL.glVertex3f(x0, y1, z0); _GL.glVertex3f(x0, y1, z1); _GL.glVertex3f(x1, y1, z1)
            _GL.glEnd()
            if edge_rgba is not None:
                _GL.glColor4f(*edge_rgba)
                _GL.glLineWidth(1.0)
                _GL.glBegin(_GL.GL_LINE_LOOP)
                _GL.glVertex3f(x0, y0, z1); _GL.glVertex3f(x1, y0, z1); _GL.glVertex3f(x1, y1, z1); _GL.glVertex3f(x0, y1, z1)
                _GL.glEnd()

        def _paint_gl_scene(self) -> None:
            st = self._st
            pal = st.palette
            bg = QColor(pal.bg_canvas)
            _GL.glClearColor(bg.redF(), bg.greenF(), bg.blueF(), 1.0)
            _GL.glClear(_GL.GL_COLOR_BUFFER_BIT | _GL.GL_DEPTH_BUFFER_BIT)
            _GL.glLoadIdentity()
            dist = 2.65 / st.zoom
            _GL.glTranslatef(st.pan_x * 0.002, -st.pan_y * 0.002, -dist)
            _GL.glRotatef(st.pitch - 90.0, 1.0, 0.0, 0.0)
            _GL.glRotatef(st.yaw, 0.0, 0.0, 1.0)
            _GL.glTranslatef(-0.5, -0.5, -st.stack_mid_z())

            sx_cut = st.slice_x
            sy_cut = st.slice_y
            gap = st.layer_gap()

            # Substrate slab
            self._draw_box_gl(0.0, 0.0, -0.06, sx_cut, sy_cut, 0.0, (0.10, 0.14, 0.22, 1.0), (0.28, 0.35, 0.45, 0.8))

            # Active cells & macros
            for b in st.get_visible_blocks():
                self._draw_box_gl(b[0], b[1], b[2], b[3], b[4], b[5], b[6], b[7])

            # Metal layer translucent planes + wires
            for li in range(6):
                if not st.show_metal[li]:
                    continue
                zl = 0.06 + (li + 1) * gap
                mc = QColor(pal.metal_colors[li])
                _GL.glColor4f(mc.redF(), mc.greenF(), mc.blueF(), 0.08)
                _GL.glBegin(_GL.GL_QUADS)
                _GL.glVertex3f(0.0, 0.0, zl); _GL.glVertex3f(sx_cut, 0.0, zl)
                _GL.glVertex3f(sx_cut, sy_cut, zl); _GL.glVertex3f(0.0, sy_cut, zl)
                _GL.glEnd()
                _GL.glColor4f(mc.redF(), mc.greenF(), mc.blueF(), 0.35)
                _GL.glLineWidth(1.0)
                _GL.glBegin(_GL.GL_LINE_LOOP)
                _GL.glVertex3f(0.0, 0.0, zl); _GL.glVertex3f(sx_cut, 0.0, zl)
                _GL.glVertex3f(sx_cut, sy_cut, zl); _GL.glVertex3f(0.0, sy_cut, zl)
                _GL.glEnd()

            # Wires
            _GL.glLineWidth(1.8)
            _GL.glBegin(_GL.GL_LINES)
            for x0, y0, x1, y1, li in st.get_visible_wires():
                zl = 0.06 + (li + 1) * gap
                mc = QColor(pal.metal_colors[li])
                _GL.glColor4f(mc.redF(), mc.greenF(), mc.blueF(), 0.88)
                _GL.glVertex3f(x0, y0, zl)
                _GL.glVertex3f(x1, y1, zl)
            _GL.glEnd()

            # Vias (vertical copper pillars)
            if st.show_vias:
                _GL.glColor4f(0.95, 0.72, 0.25, 0.92)
                _GL.glLineWidth(2.4)
                _GL.glBegin(_GL.GL_LINES)
                for vx, vy, lo, hi in st.get_visible_vias():
                    z0 = 0.06 + (lo + 1) * gap
                    z1 = 0.06 + (hi + 1) * gap
                    _GL.glVertex3f(vx, vy, z0)
                    _GL.glVertex3f(vx, vy, z1)
                _GL.glEnd()

            # CTS tree
            if st.show_cts:
                _GL.glColor4f(0.18, 0.83, 0.75, 0.92)
                _GL.glLineWidth(2.2)
                zcts = 0.06 + 6.4 * gap
                _GL.glBegin(_GL.GL_LINES)
                for x0, y0, x1, y1 in st.get_visible_cts():
                    _GL.glVertex3f(x0, y0, zcts)
                    _GL.glVertex3f(x1, y1, zcts)
                _GL.glEnd()

            # Critical path glowing polyline
            cpts = st.get_critical_path_3d()
            if len(cpts) >= 2:
                _GL.glColor4f(0.98, 0.44, 0.52, 1.0)
                _GL.glLineWidth(3.5)
                _GL.glBegin(_GL.GL_LINE_STRIP)
                for px, py, pz in cpts:
                    _GL.glVertex3f(px, py, pz)
                _GL.glEnd()

        def mousePressEvent(self, event) -> None:
            self._last_pos = event.position()
            self._mode = "orbit" if event.button() == Qt.MouseButton.LeftButton else "pan"

        def mouseMoveEvent(self, event) -> None:
            if not self._mode:
                return
            d = event.position() - self._last_pos
            self._last_pos = event.position()
            if self._mode == "orbit":
                self._st.yaw = (self._st.yaw + d.x() * 0.45) % 360.0
                self._st.pitch = max(12.0, min(82.0, self._st.pitch + d.y() * 0.35))
            else:
                self._st.pan_x += d.x()
                self._st.pan_y += d.y()
            self.update()

        def mouseReleaseEvent(self, _event) -> None:
            self._mode = ""

        def wheelEvent(self, event) -> None:
            f = 1.12 if event.angleDelta().y() > 0 else (1.0 / 1.12)
            self._st.zoom = max(0.35, min(3.8, self._st.zoom * f))
            self.update()


class ChipViewer3D(QWidget):
    """Show-stopping 3D Silicon Metal-Stack Viewer with exploded view & slice plane."""

    def __init__(self, parent: QWidget | None = None, palette: ThemePalette | None = None) -> None:
        super().__init__(parent)
        self.palette = palette or get_palette("obsidian")
        self._design: Any = None
        self._cts_result: Any = None
        self._sta_result: Any = None
        self._power_result: Any = None
        self._critical_path: Any = None

        # Cached normalized [0..1] geometry
        self._norm_blocks: list[tuple] = []
        self._norm_wires: list[tuple] = []
        self._norm_vias: list[tuple] = []
        self._norm_cts: list[tuple] = []
        self._die_dims: tuple[float, float] = (100.0, 100.0)
        self._inv_bounds: tuple[float, float, float, float] = (0.0, 0.0, 1.0, 1.0)

        # Interactive camera & stack params
        self.yaw: float = -38.0
        self.pitch: float = 30.0
        self.zoom: float = 1.0
        self.pan_x: float = 0.0
        self.pan_y: float = 0.0
        self.explode: float = 0.68
        self.slice_x: float = 1.0
        self.slice_y: float = 1.0
        self.color_mode: str = "Class"
        self.show_vias: bool = True
        self.show_cts: bool = True
        self.show_metal: list[bool] = [True] * 6
        self._pulse_t: float = 0.0

        lay = QVBoxLayout(self)
        lay.setContentsMargins(0, 0, 0, 0)
        lay.setSpacing(0)

        bar = QWidget()
        bar.setObjectName("view3dToolbar")
        bl = QHBoxLayout(bar)
        bl.setContentsMargins(8, 4, 8, 4)
        bl.setSpacing(8)

        bl.addWidget(QLabel("Explode:"))
        self._sl_explode = QSlider(Qt.Orientation.Horizontal)
        self._sl_explode.setRange(0, 100)
        self._sl_explode.setValue(int(self.explode * 100))
        self._sl_explode.setFixedWidth(100)
        self._sl_explode.valueChanged.connect(self._on_explode)
        bl.addWidget(self._sl_explode)

        bl.addWidget(QLabel("Slice X:"))
        self._sl_sx = QSlider(Qt.Orientation.Horizontal)
        self._sl_sx.setRange(15, 100)
        self._sl_sx.setValue(100)
        self._sl_sx.setFixedWidth(80)
        self._sl_sx.valueChanged.connect(self._on_slice)
        bl.addWidget(self._sl_sx)

        bl.addWidget(QLabel("Slice Y:"))
        self._sl_sy = QSlider(Qt.Orientation.Horizontal)
        self._sl_sy.setRange(15, 100)
        self._sl_sy.setValue(100)
        self._sl_sy.setFixedWidth(80)
        self._sl_sy.valueChanged.connect(self._on_slice)
        bl.addWidget(self._sl_sy)

        bl.addWidget(QLabel("Color:"))
        self._cb_color = QComboBox()
        self._cb_color.addItems(["Class", "Timing Slack", "Power"])
        self._cb_color.currentTextChanged.connect(self._on_color_mode)
        bl.addWidget(self._cb_color)

        self._chk_vias = QCheckBox("Vias")
        self._chk_vias.setChecked(True)
        self._chk_vias.toggled.connect(lambda v: (setattr(self, "show_vias", v), self.canvas.update()))
        bl.addWidget(self._chk_vias)

        self._chk_cts = QCheckBox("CTS")
        self._chk_cts.setChecked(True)
        self._chk_cts.toggled.connect(lambda v: (setattr(self, "show_cts", v), self.canvas.update()))
        bl.addWidget(self._chk_cts)

        bl.addStretch(1)
        self._backend_lbl = QLabel("SW-ISO 3D" if _GL_PACK is None else "OpenGL 3D")
        self._backend_lbl.setFont(mono_font(7, bold=True))
        bl.addWidget(self._backend_lbl)

        btn_reset = QPushButton("Reset Cam")
        btn_reset.clicked.connect(self.reset_camera)
        bl.addWidget(btn_reset)

        self._bar = bar
        lay.addWidget(bar)

        if _GL_PACK is not None:
            self.canvas: QWidget = _Chip3DGLCanvas(self, self)
        else:
            self.canvas = _Chip3DSoftwareCanvas(self, self)
        lay.addWidget(self.canvas, 1)

        self._timer = QTimer(self)
        self._timer.setInterval(45)
        self._timer.timeout.connect(self._tick_pulse)
        self.apply_theme(self.palette)

    def apply_theme(self, p: ThemePalette) -> None:
        self.palette = p
        self._bar.setStyleSheet(f"#view3dToolbar {{ background: {p.bg_panel}; border-bottom: 1px solid {p.border}; }}")
        self._backend_lbl.setStyleSheet(
            f"color: {p.accent}; background: {p.accent_soft}; border: 1px solid {p.accent}; "
            f"border-radius: 3px; padding: 1px 5px;"
        )
        self.canvas.update()

    def reset_camera(self) -> None:
        self.yaw = -38.0
        self.pitch = 30.0
        self.zoom = 1.0
        self.pan_x = 0.0
        self.pan_y = 0.0
        self.canvas.update()

    def set_explode(self, val: float) -> None:
        self.explode = float(np.clip(val, 0.0, 1.0))
        self._sl_explode.blockSignals(True)
        self._sl_explode.setValue(int(self.explode * 100))
        self._sl_explode.blockSignals(False)
        self.canvas.update()

    def set_slice(self, sx: float = 1.0, sy: float = 1.0) -> None:
        self.slice_x = float(np.clip(sx, 0.1, 1.0))
        self.slice_y = float(np.clip(sy, 0.1, 1.0))
        self._sl_sx.blockSignals(True)
        self._sl_sx.setValue(int(self.slice_x * 100))
        self._sl_sx.blockSignals(False)
        self._sl_sy.blockSignals(True)
        self._sl_sy.setValue(int(self.slice_y * 100))
        self._sl_sy.blockSignals(False)
        self.canvas.update()

    def set_design(self, design: Any) -> None:
        self._design = design
        self._rebuild_cache()
        self.canvas.update()

    def set_results(self, *, sta: Any = None, power_ir: Any = None, cts: Any = None) -> None:
        if sta is not None:
            self._sta_result = sta
        if power_ir is not None:
            self._power_result = power_ir
        if cts is not None:
            self._cts_result = cts
        self._rebuild_cache()
        self.canvas.update()

    def set_critical_path(self, path: Any) -> None:
        self._critical_path = path
        if path is not None:
            if not self._timer.isActive():
                self._timer.start()
        else:
            self._timer.stop()
        self.canvas.update()

    def layer_gap(self) -> float:
        return 0.022 + self.explode * 0.095

    def stack_mid_z(self) -> float:
        return 0.06 + 3.2 * self.layer_gap()

    def _on_explode(self, v: int) -> None:
        self.explode = v / 100.0
        self.canvas.update()

    def _on_slice(self, _v: int) -> None:
        self.slice_x = self._sl_sx.value() / 100.0
        self.slice_y = self._sl_sy.value() / 100.0
        self.canvas.update()

    def _on_color_mode(self, txt: str) -> None:
        self.color_mode = txt
        self._rebuild_cache()
        self.canvas.update()

    def _tick_pulse(self) -> None:
        self._pulse_t = (self._pulse_t + 0.025) % 1.0
        self.canvas.update()

    def _rebuild_cache(self) -> None:
        self._norm_blocks.clear()
        self._norm_wires.clear()
        self._norm_vias.clear()
        self._norm_cts.clear()
        d = self._design
        if d is None:
            return
        inv_dbu = 1.0 / float(max(1, d.tech.dbu_per_micron))
        da = d.die_area
        x0 = da.x0 * inv_dbu
        y0 = da.y0 * inv_dbu
        dw = max(1.0, (da.x1 - da.x0) * inv_dbu)
        dh = max(1.0, (da.y1 - da.y0) * inv_dbu)
        self._die_dims = (dw, dh)
        self._inv_bounds = (x0, y0, dw, dh)

        def nx(v_dbu: float) -> float:
            return float(np.clip((v_dbu * inv_dbu - x0) / dw, 0.0, 1.0))

        def ny(v_dbu: float) -> float:
            return float(np.clip((v_dbu * inv_dbu - y0) / dh, 0.0, 1.0))

        # Power / Slack lookup
        raw_slacks = getattr(self._sta_result, "inst_worst_slack_ns", None) if self._sta_result else None
        slack_by_name: dict[str, float] = {}
        slack_list: list[float] = []
        if isinstance(raw_slacks, dict):
            slack_by_name = {str(k): float(v) for k, v in raw_slacks.items() if isinstance(v, (int, float))}
            s_valid = [v for v in slack_by_name.values() if math.isfinite(v) and abs(v) < 1e4]
        elif isinstance(raw_slacks, (list, tuple)):
            slack_list = [float(v) for v in raw_slacks]
            s_valid = [v for v in slack_list if math.isfinite(v) and abs(v) < 1e4]
        else:
            s_valid = []
        smin = min(s_valid) if s_valid else -1.0
        smax = max(s_valid) if s_valid else 1.0
        if abs(smax - smin) < 1e-4:
            smax = smin + 0.5

        pw_map: dict[int, float] = {}
        if self._power_result is not None:
            for ip in self._power_result.top_instances:
                pw_map[ip.inst_id] = ip.total_uw
        pmax = max(pw_map.values()) if pw_map else 1.0

        pal = self.palette
        inst_step = max(1, len(d.instances) // 750)
        for i in range(0, len(d.instances), inst_step):
            inst = d.instances[i]
            b = inst.bbox()
            bx0, by0, bx1, by1 = nx(b.x0), ny(b.y0), nx(b.x1), ny(b.y1)
            if inst.is_macro:
                z1 = 0.088
                col = QColor("#334155")
                edge = QColor(pal.amber)
                kind = "macro"
            else:
                z1 = 0.036
                kind = "std"
                sv = slack_by_name.get(inst.name, slack_list[i] if i < len(slack_list) else float("nan"))
                if self.color_mode == "Timing Slack" and math.isfinite(sv) and abs(sv) < 1e4:
                    t = (sv - smin) / max(1e-6, smax - smin)
                    col = QColor.fromRgbF(float(np.clip(1.0 - t, 0.1, 0.95)), float(np.clip(t * 0.9, 0.15, 0.85)), float(np.clip(t * 0.65 + 0.18, 0.1, 0.9)))
                elif self.color_mode == "Power":
                    tp = pw_map.get(inst.id, 0.08 * pmax) / max(1e-6, pmax)
                    col = QColor.fromRgbF(float(np.clip(0.25 + 0.72 * tp, 0, 1)), float(np.clip(0.2 + 0.45 * (1 - abs(tp - 0.5)), 0, 1)), float(np.clip(0.75 * (1 - tp), 0.1, 0.9)))
                elif inst.is_clock_buffer:
                    col = QColor(pal.cell_clk)
                elif inst.cell_id != INVALID_ID and inst.cell_id < len(d.lib.cells) and d.lib.cells[inst.cell_id].is_sequential():
                    col = QColor(pal.cell_seq)
                else:
                    col = QColor(pal.cell_comb)
                edge = col.lighter(130)
            self._norm_blocks.append((bx0, by0, 0.0, max(bx1, bx0 + 0.008), max(by1, by0 + 0.008), z1, col, edge, kind))

        # Wires (balanced per layer, up to 1600 segments for ultra-crisp rendering)
        if len(d.wires) > 0:
            wstep = max(1, len(d.wires) // 1600)
            for i in range(0, len(d.wires), wstep):
                ws = d.wires[i]
                self._norm_wires.append((nx(ws.p0.x), ny(ws.p0.y), nx(ws.p1.x), ny(ws.p1.y), ws.layer_idx % 6))
        elif len(d.nets) > 0:
            # Synthesize illustrative layer-assigned Manhattan preview when unrouted
            nstep = max(1, len(d.nets) // 180)
            for k in range(0, len(d.nets), nstep):
                net = d.nets[k]
                if len(net.pin_ids) < 2:
                    continue
                p0 = d.pin_location(net.pin_ids[0])
                p1 = d.pin_location(net.pin_ids[1])
                x_a, y_a = nx(p0.x), ny(p0.y)
                x_b, y_b = nx(p1.x), ny(p1.y)
                li = k % 4
                self._norm_wires.append((x_a, y_a, x_b, y_a, li))
                self._norm_wires.append((x_b, y_a, x_b, y_b, (li + 1) % 6))

        # Vias
        if len(d.vias) > 0:
            vstep = max(1, len(d.vias) // 600)
            for i in range(0, len(d.vias), vstep):
                v = d.vias[i]
                self._norm_vias.append((nx(v.pos.x), ny(v.pos.y), v.lower_layer_idx % 6, v.upper_layer_idx % 6))

        # CTS
        if self._cts_result is not None and len(self._cts_result.tree_nodes) > 0:
            nodes = self._cts_result.tree_nodes
            for nd in nodes:
                if nd.parent_id != INVALID_ID and nd.parent_id < len(nodes):
                    par = nodes[nd.parent_id]
                    xa, ya = nx(par.pos.x), ny(par.pos.y)
                    xb, yb = nx(nd.pos.x), ny(nd.pos.y)
                    self._norm_cts.append((xa, ya, xb, ya))
                    self._norm_cts.append((xb, ya, xb, yb))

    def get_visible_blocks(self) -> list[tuple]:
        out = []
        sx, sy = self.slice_x, self.slice_y
        for bx0, by0, z0, bx1, by1, z1, col, edge, _kind in self._norm_blocks:
            if bx0 >= sx or by0 >= sy:
                continue
            out.append((
                bx0, by0, z0, min(bx1, sx), min(by1, sy), z1,
                (col.redF(), col.greenF(), col.blueF(), 0.92),
                (edge.redF(), edge.greenF(), edge.blueF(), 0.85),
            ))
        return out

    def get_visible_wires(self) -> list[tuple]:
        sx, sy = self.slice_x, self.slice_y
        return [
            (min(x0, sx), min(y0, sy), min(x1, sx), min(y1, sy), li)
            for x0, y0, x1, y1, li in self._norm_wires
            if (x0 <= sx or x1 <= sx) and (y0 <= sy or y1 <= sy)
        ]

    def get_visible_vias(self) -> list[tuple]:
        sx, sy = self.slice_x, self.slice_y
        return [(vx, vy, lo, hi) for vx, vy, lo, hi in self._norm_vias if vx <= sx and vy <= sy]

    def get_visible_cts(self) -> list[tuple]:
        sx, sy = self.slice_x, self.slice_y
        return [
            (min(x0, sx), min(y0, sy), min(x1, sx), min(y1, sy))
            for x0, y0, x1, y1 in self._norm_cts
            if (x0 <= sx or x1 <= sx) and (y0 <= sy or y1 <= sy)
        ]

    def get_critical_path_3d(self) -> list[tuple[float, float, float]]:
        pts = getattr(self._critical_path, "points", None)
        if not pts or len(pts) < 2 or self._design is None:
            return []
        inv_dbu = 1.0 / float(max(1, self._design.tech.dbu_per_micron))
        x0, y0, dw, dh = self._inv_bounds
        gap = self.layer_gap()
        out = []
        for idx, pt in enumerate(pts):
            px = float(np.clip((pt.loc.x * inv_dbu - x0) / dw, 0.0, self.slice_x))
            py = float(np.clip((pt.loc.y * inv_dbu - y0) / dh, 0.0, self.slice_y))
            pz = 0.06 + (1 + (idx % 3)) * gap
            out.append((px, py, pz))
        return out

    # ------------------------------------------------------------------
    # Apple-Keynote-grade software 3D isometric/perspective renderer
    # ------------------------------------------------------------------
    def _project_fn(self, w: int, h: int):
        yaw = math.radians(self.yaw)
        pitch = math.radians(self.pitch)
        cy, sy = math.cos(yaw), math.sin(yaw)
        cp, sp = math.cos(pitch), math.sin(pitch)
        mid_z = self.stack_mid_z()
        scale = min(w * 0.62, h * 0.72) * self.zoom
        cx_s = w * 0.45 + self.pan_x
        cy_s = h * 0.56 + self.pan_y

        def proj(x: float, y: float, z: float) -> tuple[float, float, float]:
            xr = x - 0.5
            yr = y - 0.5
            zr = z - mid_z
            rx = xr * cy - yr * sy
            ry = xr * sy + yr * cy
            py = ry * sp - zr * cp
            depth = ry * cp + zr * sp
            persp = 1.0 / (1.0 + depth * 0.24)
            return cx_s + rx * scale * persp, cy_s + py * scale * persp, depth

        return proj

    def paint_software_3d(self, painter: QPainter, w: int, h: int) -> None:
        pal = self.palette
        # Studio radial-linear backdrop gradient
        bg = QLinearGradient(0, 0, w, h)
        if pal.is_dark:
            bg.setColorAt(0.0, QColor("#0B111C"))
            bg.setColorAt(0.55, QColor("#0D1524"))
            bg.setColorAt(1.0, QColor("#080B12"))
        else:
            bg.setColorAt(0.0, QColor("#F8FAFC"))
            bg.setColorAt(1.0, QColor("#E2E8F0"))
        painter.fillRect(0, 0, w, h, bg)

        proj = self._project_fn(w, h)
        sx, sy = self.slice_x, self.slice_y
        gap = self.layer_gap()

        # Subtle floating floor shadow under substrate
        sh_pts = [QPointF(*proj(x, y, -0.10)[:2]) for x, y in ((0, 0), (1, 0), (1, 1), (0, 1))]
        painter.setPen(Qt.PenStyle.NoPen)
        painter.setBrush(QColor(0, 0, 0, 72 if pal.is_dark else 26))
        painter.drawPolygon(QPolygonF(sh_pts))

        def draw_prism(x0, y0, z0, x1, y1, z1, top_c: QColor, edge_c: QColor | None = None, alpha: int = 235):
            # Project 8 corners
            c = [
                proj(x0, y0, z0), proj(x1, y0, z0), proj(x1, y1, z0), proj(x0, y1, z0),
                proj(x0, y0, z1), proj(x1, y0, z1), proj(x1, y1, z1), proj(x0, y1, z1),
            ]
            faces = [
                ([0, 1, 5, 4], 0.68),  # front -Y
                ([1, 2, 6, 5], 0.84),  # right +X
                ([2, 3, 7, 6], 0.62),  # back +Y
                ([3, 0, 4, 7], 0.74),  # left -X
                ([4, 5, 6, 7], 1.00),  # top +Z
            ]
            # Sort faces back-to-front by average depth
            faces.sort(key=lambda f: -sum(c[i][2] for i in f[0]) / 4.0)
            for idxs, shade in faces:
                fc = QColor(
                    min(255, int(top_c.red() * shade)),
                    min(255, int(top_c.green() * shade)),
                    min(255, int(top_c.blue() * shade)),
                    alpha,
                )
                painter.setBrush(fc)
                if edge_c is not None and shade == 1.00:
                    painter.setPen(QPen(edge_c, 0.9))
                elif edge_c is not None:
                    ec = QColor(edge_c)
                    ec.setAlpha(int(alpha * 0.45))
                    painter.setPen(QPen(ec, 0.6))
                else:
                    painter.setPen(Qt.PenStyle.NoPen)
                painter.drawPolygon(QPolygonF([QPointF(c[i][0], c[i][1]) for i in idxs]))

        # 1. Substrate silicon die slab
        draw_prism(0.0, 0.0, -0.065, sx, sy, 0.0, QColor("#1E293B" if pal.is_dark else "#94A3B8"), QColor("#475569"), 248)
        # Active well grid lines on silicon surface
        gc = QColor("#334155" if pal.is_dark else "#CBD5E1")
        gc.setAlpha(95)
        painter.setPen(QPen(gc, 0.6))
        for k in range(1, 10):
            u = k / 10.0
            if u <= sx:
                p0, p1 = proj(u, 0.0, 0.001), proj(u, sy, 0.001)
                painter.drawLine(QPointF(p0[0], p0[1]), QPointF(p1[0], p1[1]))
            if u <= sy:
                p0, p1 = proj(0.0, u, 0.001), proj(sx, u, 0.001)
                painter.drawLine(QPointF(p0[0], p0[1]), QPointF(p1[0], p1[1]))

        # 2. Extruded StdCells & Macros sorted back-to-front
        visible_blocks = []
        for bx0, by0, z0, bx1, by1, z1, col, edge, kind in self._norm_blocks:
            if bx0 >= sx or by0 >= sy:
                continue
            cx_b, cy_b = 0.5 * (bx0 + min(bx1, sx)), 0.5 * (by0 + min(by1, sy))
            depth = proj(cx_b, cy_b, z0)[2]
            visible_blocks.append((depth, bx0, by0, z0, min(bx1, sx), min(by1, sy), z1, col, edge, kind))
        visible_blocks.sort(key=lambda t: -t[0])
        for _, bx0, by0, z0, bx1, by1, z1, col, edge, kind in visible_blocks:
            draw_prism(bx0, by0, z0, bx1, by1, z1, col, edge, 245 if kind == "macro" else 225)

        # 3. Vertical copper vias rising through stack (draw lower-to-upper)
        if self.show_vias and self._norm_vias:
            vc = QColor("#FBBF24")
            vc.setAlpha(205)
            painter.setPen(QPen(vc, 1.3))
            for vx, vy, lo, hi in self._norm_vias:
                if vx > sx or vy > sy:
                    continue
                p0 = proj(vx, vy, 0.06 + (lo + 1) * gap)
                p1 = proj(vx, vy, 0.06 + (hi + 1) * gap)
                painter.drawLine(QPointF(p0[0], p0[1]), QPointF(p1[0], p1[1]))

        # 4. Exploded M1..M6 Glass Planes + Routed Metal Tracks
        layer_labels = []
        for li in range(6):
            if not self.show_metal[li]:
                continue
            zl = 0.06 + (li + 1) * gap
            mc = QColor(pal.metal_colors[li])
            # Translucent glass deck
            deck = QPolygonF([QPointF(*proj(x, y, zl)[:2]) for x, y in ((0, 0), (sx, 0), (sx, sy), (0, sy))])
            fill = QColor(mc)
            fill.setAlpha(20 if pal.is_dark else 26)
            bd = QColor(mc)
            bd.setAlpha(135)
            painter.setBrush(fill)
            painter.setPen(QPen(bd, 1.1))
            painter.drawPolygon(deck)

            # Wires on this metal layer
            wc = QColor(mc)
            wc.setAlpha(235)
            painter.setPen(QPen(wc, 1.55))
            for x0, y0, x1, y1, wli in self._norm_wires:
                if wli != li:
                    continue
                if (x0 > sx and x1 > sx) or (y0 > sy and y1 > sy):
                    continue
                p0 = proj(min(x0, sx), min(y0, sy), zl)
                p1 = proj(min(x1, sx), min(y1, sy), zl)
                painter.drawLine(QPointF(p0[0], p0[1]), QPointF(p1[0], p1[1]))

            # Save right-edge anchor for crisp architectural callout legend
            anchor = proj(sx, 0.0, zl)
            layer_labels.append((f"M{li + 1} ({'H' if li % 2 == 0 else 'V'})", anchor, mc))

        # 5. CTS H-tree hovering above M6
        if self.show_cts and self._norm_cts:
            zcts = 0.06 + 6.45 * gap
            cc = QColor(pal.cts_color)
            deck = QPolygonF([QPointF(*proj(x, y, zcts)[:2]) for x, y in ((0, 0), (sx, 0), (sx, sy), (0, sy))])
            cf = QColor(cc)
            cf.setAlpha(16)
            painter.setBrush(cf)
            painter.setPen(QPen(cc, 0.9, Qt.PenStyle.DashLine))
            painter.drawPolygon(deck)

            painter.setPen(QPen(cc, 2.0))
            for x0, y0, x1, y1 in self._norm_cts:
                if (x0 > sx and x1 > sx) or (y0 > sy and y1 > sy):
                    continue
                p0 = proj(min(x0, sx), min(y0, sy), zcts)
                p1 = proj(min(x1, sx), min(y1, sy), zcts)
                painter.drawLine(QPointF(p0[0], p0[1]), QPointF(p1[0], p1[1]))
            layer_labels.append(("CTS Tree", proj(sx, 0.0, zcts), cc))

        # 6. Critical Path 3D glowing pulse trace
        cpts = self.get_critical_path_3d()
        if len(cpts) >= 2:
            spts = [proj(*pt)[:2] for pt in cpts]
            glow = QColor(pal.crit_color)
            glow.setAlpha(105)
            painter.setPen(QPen(glow, 6.0, Qt.PenStyle.SolidLine, Qt.PenCapStyle.RoundCap, Qt.PenJoinStyle.RoundJoin))
            path = QPainterPath(QPointF(*spts[0]))
            for px, py in spts[1:]:
                path.lineTo(px, py)
            painter.drawPath(path)
            painter.setPen(QPen(QColor("#FFF1F2"), 2.0))
            painter.drawPath(path)
            # Pulse bead
            pos = self._pulse_t * (len(spts) - 1)
            si = min(len(spts) - 2, int(pos))
            fr = pos - si
            bx = spts[si][0] + (spts[si + 1][0] - spts[si][0]) * fr
            by = spts[si][1] + (spts[si + 1][1] - spts[si][1]) * fr
            painter.setBrush(QColor("#FDE047"))
            painter.setPen(QPen(QColor("#FFFFFF"), 1.5))
            painter.drawEllipse(QPointF(bx, by), 5.8, 5.8)

        # 7. Crisp architectural layer callout labels along right margin
        painter.setFont(mono_font(8, bold=True))
        rx_lbl = w - 118
        for name, anc, col in layer_labels:
            lc = QColor(col)
            lc.setAlpha(180)
            painter.setPen(QPen(lc, 1.0, Qt.PenStyle.DotLine))
            painter.drawLine(QPointF(anc[0], anc[1]), QPointF(rx_lbl - 6, anc[1]))
            painter.setBrush(col)
            painter.setPen(Qt.PenStyle.NoPen)
            painter.drawEllipse(QPointF(rx_lbl - 6, anc[1]), 2.6, 2.6)
            painter.setPen(col)
            painter.drawText(QRectF(rx_lbl, anc[1] - 8, 108, 16), Qt.AlignmentFlag.AlignVCenter | Qt.AlignmentFlag.AlignLeft, name)

        # 8. Minimal corner title badge
        painter.setFont(mono_font(8, bold=True))
        badge_txt = (
            f"3D METAL STACK   |   EXPLODE {int(self.explode * 100)}%   |   "
            f"SLICE ({int(self.slice_x * 100)}%, {int(self.slice_y * 100)}%)   |   "
            f"{self._die_dims[0]:.0f}×{self._die_dims[1]:.0f} µm"
        )
        tw = painter.fontMetrics().horizontalAdvance(badge_txt) + 18
        br = QRectF(14, 12, min(tw, w - 28), 24)
        bgc = QColor(pal.bg_elevated)
        bgc.setAlpha(210)
        painter.setBrush(bgc)
        painter.setPen(QPen(QColor(pal.border_strong), 1.0))
        painter.drawRoundedRect(br, 5, 5)
        painter.setPen(QColor(pal.accent))
        painter.drawText(br.adjusted(9, 0, -9, 0), Qt.AlignmentFlag.AlignVCenter, badge_txt)

    def render_to_image(self, path: str, width: int = 1600, height: int = 1000) -> bool:
        """Render high-res 3D exploded chip stack image (OpenGL framebuffer or crisp software 3D)."""
        if _GL_PACK is not None and isinstance(self.canvas, _Chip3DGLCanvas) and getattr(self.canvas, "_gl_ok", False):
            try:
                fb = self.canvas.grabFramebuffer()
                if not fb.isNull():
                    return fb.scaled(width, height, Qt.AspectRatioMode.KeepAspectRatioByExpanding, Qt.TransformationMode.SmoothTransformation).save(path, "PNG")
            except Exception:
                pass
        img = QImage(width, height, QImage.Format.Format_RGBA8888)
        painter = QPainter(img)
        painter.setRenderHint(QPainter.RenderHint.Antialiasing, True)
        self.paint_software_3d(painter, width, height)
        painter.end()
        return img.save(path, "PNG")
