"""Interactive Gate-Level Schematic Viewer with ANSI/IEEE logic symbols.

Features:
  - Custom vector logic gate QGraphicsItems: AND, NAND, OR, NOR, XOR, XNOR, INV, BUF, MUX, DFF, Macro, IO Port
  - Automatic Sugiyama-lite topological layered graph layout with barycenter crossing reduction
  - Module fold / expand cluster boxes (double-click cluster header to collapse/expand)
  - Net highlighting, Input Cone tracing, Output Cone tracing, fan-in/fan-out counts
  - Critical path overlay, signal/instance search & zoom-to, box-select, multi-select
  - Crisp corner Minimap navigator widget
  - Cross-probing signals: instance_selected(str), net_selected(str)
"""
from __future__ import annotations

from collections import defaultdict, deque
import math
from typing import Any

from PySide6.QtCore import QPointF, QRectF, Qt, Signal
from PySide6.QtGui import (
    QBrush,
    QColor,
    QPainter,
    QPainterPath,
    QPen,
    QPolygonF,
    QTransform,
)
from PySide6.QtWidgets import (
    QGraphicsItem,
    QGraphicsPathItem,
    QGraphicsRectItem,
    QGraphicsScene,
    QGraphicsView,
    QHBoxLayout,
    QLabel,
    QLineEdit,
    QPushButton,
    QVBoxLayout,
    QWidget,
)

from .theme import ThemePalette, get_palette, mono_font


INVALID_ID = 0xFFFFFFFF


def _classify_gate(cell_name: str, is_macro: bool = False, is_seq: bool = False) -> str:
    if is_macro:
        return "MACRO"
    u = cell_name.upper()
    if is_seq or any(k in u for k in ("DFF", "SDFF", "LATCH", "FLOP", "REG")):
        return "DFF"
    if "MUX" in u:
        return "MUX"
    if "XNOR" in u:
        return "XNOR"
    if "XOR" in u:
        return "XOR"
    if "NAND" in u:
        return "NAND"
    if "NOR" in u:
        return "NOR"
    if "AND" in u or "AOI" in u or "OAI" in u:
        return "AND"
    if "OR" in u:
        return "OR"
    if "INV" in u or "NOT" in u:
        return "INV"
    if "BUF" in u or "CLKBUF" in u:
        return "BUF"
    return "BOX"


class GateSymbolItem(QGraphicsItem):
    """Crisp ANSI/IEEE vector logic gate symbol with pin stubs and fan-in/fan-out badges."""

    def __init__(
        self,
        inst_name: str,
        cell_name: str,
        gate_kind: str,
        module_path: str,
        fanin: int,
        fanout: int,
        palette: ThemePalette,
        in_ports: list[str] | None = None,
        out_ports: list[str] | None = None,
    ) -> None:
        super().__init__()
        self.inst_name = inst_name
        self.cell_name = cell_name
        self.gate_kind = gate_kind
        self.module_path = module_path
        self.fanin = fanin
        self.fanout = fanout
        self.palette = palette
        self.in_ports = in_ports or ["A"]
        self.out_ports = out_ports or ["Y"]
        self.highlighted = False
        self.in_cone = ""  # "", "in", "out", "crit"

        if gate_kind == "MACRO":
            self.gw, self.gh = 112.0, 74.0
        elif gate_kind in ("DFF", "MUX"):
            self.gw, self.gh = 82.0, 58.0
        elif gate_kind == "IO":
            self.gw, self.gh = 68.0, 26.0
        elif gate_kind in ("INV", "BUF"):
            self.gw, self.gh = 58.0, 38.0
        else:
            self.gw, self.gh = 74.0, 44.0

        self.setFlag(QGraphicsItem.GraphicsItemFlag.ItemIsSelectable, True)
        self.setAcceptHoverEvents(True)
        self.setToolTip(
            f"{inst_name}\nCell: {cell_name} [{gate_kind}]\nModule: {module_path or 'top'}\nFan-in: {fanin}  |  Fan-out: {fanout}"
        )

    def boundingRect(self) -> QRectF:
        return QRectF(-12, -16, self.gw + 24, self.gh + 36)

    def input_anchor(self, idx: int = 0) -> QPointF:
        n = max(1, len(self.in_ports))
        y = self.gh * ((idx + 1) / (n + 1))
        return self.pos() + QPointF(0.0, y)

    def output_anchor(self, idx: int = 0) -> QPointF:
        n = max(1, len(self.out_ports))
        y = self.gh * ((idx + 1) / (n + 1))
        return self.pos() + QPointF(self.gw, y)

    def _accent_color(self) -> QColor:
        p = self.palette
        if self.in_cone == "crit":
            return QColor(p.crit_color)
        if self.in_cone == "in":
            return QColor(p.amber)
        if self.in_cone == "out":
            return QColor(p.emerald)
        if self.highlighted or self.isSelected():
            return QColor(p.accent)
        if self.gate_kind == "DFF":
            return QColor(p.indigo)
        if self.gate_kind == "MACRO":
            return QColor(p.amber)
        if self.gate_kind == "IO":
            return QColor(p.emerald)
        if self.gate_kind in ("BUF", "INV"):
            return QColor(p.cyan)
        return QColor(p.border_strong)

    def paint(self, painter: QPainter, _option, _widget=None) -> None:
        p = self.palette
        w, h = self.gw, self.gh
        edge = self._accent_color()
        fill = QColor(p.bg_elevated)
        if self.isSelected() or self.highlighted:
            fill = QColor(p.bg_selected)
        elif self.gate_kind == "MACRO":
            fill = QColor(p.cell_macro)

        lw = 2.4 if (self.isSelected() or self.highlighted or self.in_cone) else 1.5
        painter.setPen(QPen(edge, lw))
        painter.setBrush(QBrush(fill))

        k = self.gate_kind
        if k in ("AND", "NAND"):
            path = QPainterPath()
            path.moveTo(8, 2)
            path.lineTo(w * 0.48, 2)
            path.arcTo(QRectF(w * 0.16, 2, w * 0.68, h - 4), 90, -180)
            path.lineTo(8, h - 2)
            path.closeSubpath()
            painter.drawPath(path)
            if k == "NAND":
                painter.drawEllipse(QPointF(w - 8, h * 0.5), 4.2, 4.2)
        elif k in ("OR", "NOR", "XOR", "XNOR"):
            if k in ("XOR", "XNOR"):
                xp = QPainterPath()
                xp.moveTo(3, 2)
                xp.quadTo(15, h * 0.5, 3, h - 2)
                painter.drawPath(xp)
            path = QPainterPath()
            path.moveTo(10, 2)
            path.quadTo(w * 0.58, 2, w - 12, h * 0.5)
            path.quadTo(w * 0.58, h - 2, 10, h - 2)
            path.quadTo(22, h * 0.5, 10, 2)
            path.closeSubpath()
            painter.drawPath(path)
            if k in ("NOR", "XNOR"):
                painter.drawEllipse(QPointF(w - 8, h * 0.5), 4.2, 4.2)
        elif k in ("INV", "BUF"):
            poly = QPolygonF([QPointF(8, 2), QPointF(w - (14 if k == "INV" else 6), h * 0.5), QPointF(8, h - 2)])
            painter.drawPolygon(poly)
            if k == "INV":
                painter.drawEllipse(QPointF(w - 9.5, h * 0.5), 4.2, 4.2)
        elif k == "MUX":
            poly = QPolygonF([QPointF(8, 2), QPointF(w - 8, 12), QPointF(w - 8, h - 12), QPointF(8, h - 2)])
            painter.drawPolygon(poly)
        elif k == "DFF":
            painter.drawRoundedRect(QRectF(6, 2, w - 12, h - 4), 4, 4)
            # Clock chevron triangle
            painter.drawPolyline(QPolygonF([QPointF(6, h - 17), QPointF(16, h - 12), QPointF(6, h - 7)]))
            painter.setFont(mono_font(7, bold=True))
            painter.setPen(QColor(p.text_primary))
            painter.drawText(QRectF(10, 6, 16, 14), Qt.AlignmentFlag.AlignLeft, "D")
            painter.drawText(QRectF(w - 26, 6, 16, 14), Qt.AlignmentFlag.AlignRight, "Q")
        elif k == "IO":
            poly = QPolygonF([QPointF(2, h * 0.5), QPointF(12, 2), QPointF(w - 12, 2), QPointF(w - 2, h * 0.5), QPointF(w - 12, h - 2), QPointF(12, h - 2)])
            painter.drawPolygon(poly)
        else:
            painter.drawRoundedRect(QRectF(4, 2, w - 8, h - 4), 5, 5)
            if k == "MACRO":
                painter.setPen(QPen(QColor(p.amber), 1.0))
                painter.drawLine(QPointF(10, 18), QPointF(w - 10, 18))

        # Pin lead stubs
        painter.setPen(QPen(edge, 1.3))
        if k != "IO":
            for i in range(max(1, len(self.in_ports))):
                py = h * ((i + 1) / (max(1, len(self.in_ports)) + 1))
                painter.drawLine(QPointF(0, py), QPointF(9, py))
            for i in range(max(1, len(self.out_ports))):
                py = h * ((i + 1) / (max(1, len(self.out_ports)) + 1))
                painter.drawLine(QPointF(w - 6, py), QPointF(w, py))

        # Labels
        painter.setFont(mono_font(7, bold=True))
        painter.setPen(QColor(p.text_primary))
        if k == "IO":
            painter.drawText(QRectF(4, 0, w - 8, h), Qt.AlignmentFlag.AlignCenter, self.inst_name)
        else:
            painter.drawText(QRectF(-10, -15, w + 20, 14), Qt.AlignmentFlag.AlignCenter, self.inst_name[:18])
            painter.setFont(mono_font(6))
            painter.setPen(QColor(p.text_secondary))
            label = k if k in ("MACRO", "DFF", "MUX") else self.cell_name[:14]
            painter.drawText(QRectF(4, h * 0.5 - 7, w - 8, 14), Qt.AlignmentFlag.AlignCenter, label)
            # Fan-in / fan-out badge
            painter.setPen(QColor(p.text_muted))
            painter.drawText(QRectF(-10, h + 1, w + 20, 13), Qt.AlignmentFlag.AlignCenter, f"in:{self.fanin} out:{self.fanout}")


class ClusterBoxItem(QGraphicsRectItem):
    """Collapsible hierarchy module cluster box (double-click to fold/expand)."""

    def __init__(self, module_path: str, rect: QRectF, count: int, collapsed: bool, palette: ThemePalette, on_toggle):
        super().__init__(rect)
        self.module_path = module_path
        self.count = count
        self.collapsed = collapsed
        self.palette = palette
        self._on_toggle = on_toggle
        self.setZValue(-10)
        self.setCursor(Qt.CursorShape.PointingHandCursor)

    def paint(self, painter: QPainter, _option, _widget=None) -> None:
        p = self.palette
        r = self.rect()
        bg = QColor(p.indigo)
        bg.setAlpha(28 if self.collapsed else 14)
        bd = QColor(p.indigo)
        bd.setAlpha(180 if self.collapsed else 95)
        painter.setBrush(bg)
        painter.setPen(QPen(bd, 1.3, Qt.PenStyle.DashLine if not self.collapsed else Qt.PenStyle.SolidLine))
        painter.drawRoundedRect(r, 8, 8)
        painter.setFont(mono_font(7, bold=True))
        painter.setPen(QColor(p.indigo))
        tag = f"▸ {self.module_path} ({self.count} gates — folded)" if self.collapsed else f"▾ {self.module_path} ({self.count})"
        painter.drawText(QRectF(r.left() + 8, r.top() + 3, r.width() - 16, 16), Qt.AlignmentFlag.AlignLeft, tag)

    def mouseDoubleClickEvent(self, event) -> None:
        self._on_toggle(self.module_path)
        event.accept()


class MinimapView(QWidget):
    """Compact corner overview minimap synced to SchematicView."""

    def __init__(self, target_view: QGraphicsView, palette: ThemePalette) -> None:
        super().__init__(target_view)
        self._view = target_view
        self._palette = palette
        self.setFixedSize(168, 108)
        self.setAttribute(Qt.WidgetAttribute.WA_TransparentForMouseEvents, False)

    def apply_theme(self, p: ThemePalette) -> None:
        self._palette = p
        self.update()

    def paintEvent(self, _event) -> None:
        scene = self._view.scene()
        p = self._palette
        painter = QPainter(self)
        painter.setRenderHint(QPainter.RenderHint.Antialiasing, True)
        bg = QColor(p.bg_elevated)
        bg.setAlpha(220)
        painter.setBrush(bg)
        painter.setPen(QPen(QColor(p.border_strong), 1.0))
        painter.drawRoundedRect(self.rect().adjusted(0, 0, -1, -1), 6, 6)
        if scene is None:
            return
        sr = scene.sceneRect()
        if sr.isEmpty():
            return
        pad = 6.0
        scale = min((self.width() - pad * 2) / sr.width(), (self.height() - pad * 2) / sr.height())
        ox = (self.width() - sr.width() * scale) * 0.5 - sr.left() * scale
        oy = (self.height() - sr.height() * scale) * 0.5 - sr.top() * scale

        # Mini gate blocks
        painter.setPen(Qt.PenStyle.NoPen)
        painter.setBrush(QColor(p.cyan))
        for item in scene.items():
            if isinstance(item, GateSymbolItem):
                pos = item.pos()
                painter.drawRect(QRectF(ox + pos.x() * scale, oy + pos.y() * scale, max(2.2, item.gw * scale), max(1.8, item.gh * scale)))

        # Current viewport rectangle
        vp = self._view.mapToScene(self._view.viewport().rect()).boundingRect()
        vr = QRectF(ox + vp.left() * scale, oy + vp.top() * scale, vp.width() * scale, vp.height() * scale)
        painter.setPen(QPen(QColor(p.accent), 1.4))
        painter.setBrush(QColor(QColor(p.accent).red(), QColor(p.accent).green(), QColor(p.accent).blue(), 32))
        painter.drawRect(vr.intersected(QRectF(2, 2, self.width() - 4, self.height() - 4)))


class _SchematicGraphicsView(QGraphicsView):
    def __init__(self, scene: QGraphicsScene, parent=None) -> None:
        super().__init__(scene, parent)
        self.setRenderHint(QPainter.RenderHint.Antialiasing, True)
        self.setDragMode(QGraphicsView.DragMode.RubberBandDrag)
        self.setTransformationAnchor(QGraphicsView.ViewportAnchor.AnchorUnderMouse)
        self.setViewportUpdateMode(QGraphicsView.ViewportUpdateMode.FullViewportUpdate)
        self._panning = False
        self._pan_start = QPointF()
        self.minimap: MinimapView | None = None

    def wheelEvent(self, event) -> None:
        f = 1.16 if event.angleDelta().y() > 0 else (1.0 / 1.16)
        self.scale(f, f)
        if self.minimap:
            self.minimap.update()

    def mousePressEvent(self, event) -> None:
        if event.button() in (Qt.MouseButton.MiddleButton, Qt.MouseButton.RightButton):
            self._panning = True
            self._pan_start = event.position()
            self.setCursor(Qt.CursorShape.ClosedHandCursor)
            event.accept()
            return
        super().mousePressEvent(event)

    def mouseMoveEvent(self, event) -> None:
        if self._panning:
            d = event.position() - self._pan_start
            self._pan_start = event.position()
            self.horizontalScrollBar().setValue(self.horizontalScrollBar().value() - int(d.x()))
            self.verticalScrollBar().setValue(self.verticalScrollBar().value() - int(d.y()))
            if self.minimap:
                self.minimap.update()
            event.accept()
            return
        super().mouseMoveEvent(event)

    def mouseReleaseEvent(self, event) -> None:
        if self._panning and event.button() in (Qt.MouseButton.MiddleButton, Qt.MouseButton.RightButton):
            self._panning = False
            self.setCursor(Qt.CursorShape.ArrowCursor)
            event.accept()
            return
        super().mouseReleaseEvent(event)

    def resizeEvent(self, event) -> None:
        super().resizeEvent(event)
        if self.minimap:
            self.minimap.move(self.width() - self.minimap.width() - 12, self.height() - self.minimap.height() - 12)


class SchematicViewer(QWidget):
    """Interactive gate-level schematic viewer with cones, fold/expand, and minimap."""

    instance_selected = Signal(str)
    net_selected = Signal(str)

    def __init__(self, parent: QWidget | None = None, palette: ThemePalette | None = None) -> None:
        super().__init__(parent)
        self._palette = palette or get_palette("obsidian")
        self._design: Any = None
        self._collapsed_modules: set[str] = set()
        self._gate_items: dict[str, GateSymbolItem] = {}
        self._wire_items: list[tuple[str, QGraphicsPathItem]] = []
        self._adj_in: dict[str, list[str]] = defaultdict(list)
        self._adj_out: dict[str, list[str]] = defaultdict(list)
        self._max_gates = 160

        lay = QVBoxLayout(self)
        lay.setContentsMargins(0, 0, 0, 0)
        lay.setSpacing(0)

        bar = QWidget()
        bar.setObjectName("schemToolbar")
        bl = QHBoxLayout(bar)
        bl.setContentsMargins(8, 4, 8, 4)
        bl.setSpacing(6)

        self._search = QLineEdit()
        self._search.setPlaceholderText("Search gate / net...")
        self._search.setFixedWidth(190)
        self._search.returnPressed.connect(self._on_search)
        bl.addWidget(self._search)

        btn_find = QPushButton("Find")
        btn_find.clicked.connect(self._on_search)
        bl.addWidget(btn_find)

        btn_in_cone = QPushButton("Input Cone")
        btn_in_cone.clicked.connect(lambda: self._trace_cone("in"))
        bl.addWidget(btn_in_cone)

        btn_out_cone = QPushButton("Output Cone")
        btn_out_cone.clicked.connect(lambda: self._trace_cone("out"))
        bl.addWidget(btn_out_cone)

        btn_clear = QPushButton("Clear")
        btn_clear.clicked.connect(self.clear_highlights)
        bl.addWidget(btn_clear)

        btn_expand = QPushButton("Expand All")
        btn_expand.clicked.connect(self._expand_all)
        bl.addWidget(btn_expand)

        bl.addStretch(1)
        self._info_lbl = QLabel("0 gates")
        self._info_lbl.setFont(mono_font(8))
        bl.addWidget(self._info_lbl)

        btn_fit = QPushButton("Fit")
        btn_fit.clicked.connect(self.fit_view)
        bl.addWidget(btn_fit)

        self._bar = bar
        lay.addWidget(bar)

        self.scene = QGraphicsScene(self)
        self.scene.selectionChanged.connect(self._on_selection_changed)
        self.view = _SchematicGraphicsView(self.scene, self)
        self.minimap = MinimapView(self.view, self._palette)
        self.view.minimap = self.minimap
        lay.addWidget(self.view, 1)

        self.apply_theme(self._palette)

    def apply_theme(self, p: ThemePalette) -> None:
        self._palette = p
        self._bar.setStyleSheet(f"#schemToolbar {{ background: {p.bg_panel}; border-bottom: 1px solid {p.border}; }}")
        self.scene.setBackgroundBrush(QBrush(QColor(p.bg_canvas)))
        self._info_lbl.setStyleSheet(f"color: {p.text_secondary};")
        self.minimap.apply_theme(p)
        for item in self._gate_items.values():
            item.palette = p
            item.update()
        self.scene.update()

    def set_design(self, design: Any) -> None:
        self._design = design
        self._collapsed_modules.clear()
        self.rebuild()

    def rebuild(self) -> None:
        self.scene.clear()
        self._gate_items.clear()
        self._wire_items.clear()
        self._adj_in.clear()
        self._adj_out.clear()

        d = self._design
        if d is None or len(d.instances) == 0:
            self._info_lbl.setText("0 gates")
            return

        # Keep schematic legible & balanced: prefer connected multi-stage nodes (up to 48)
        total_insts = len(d.instances)
        conn_counts = [(len(inst.pin_ids), idx, inst) for idx, inst in enumerate(d.instances)]
        conn_counts.sort(key=lambda t: (-t[0], t[1]))
        cap_gates = min(48, self._max_gates)
        inst_list = [t[2] for t in sorted(conn_counts[:cap_gates], key=lambda t: t[1])]
        inst_id_set = {inst.id for inst in inst_list}

        # Group by module_path to support folding
        mod_groups: dict[str, list[Any]] = defaultdict(list)
        for inst in inst_list:
            mp = inst.module_path or "top"
            mod_groups[mp].append(inst)

        # Build directed graph between visible instances (via nets)
        edges: list[tuple[str, str, str]] = []  # (src_name, dst_name, net_name)
        fanin_cnt: dict[str, int] = defaultdict(int)
        fanout_cnt: dict[str, int] = defaultdict(int)
        in_ports_map: dict[str, list[str]] = defaultdict(list)
        out_ports_map: dict[str, list[str]] = defaultdict(list)

        for net in d.nets:
            if net.use.name == "Clock":
                continue
            drivers: list[tuple[str, str]] = []
            sinks: list[tuple[str, str]] = []
            for pid in net.pin_ids:
                if pid >= len(d.pins):
                    continue
                pin = d.pins[pid]
                if pin.inst_id != INVALID_ID and pin.inst_id in inst_id_set:
                    nm = d.instances[pin.inst_id].name
                    if pin.dir.name == "Output":
                        drivers.append((nm, pin.name))
                    else:
                        sinks.append((nm, pin.name))
            for dn, dp in drivers:
                if dp not in out_ports_map[dn]:
                    out_ports_map[dn].append(dp)
                for sn, sp in sinks:
                    if dn == sn:
                        continue
                    if sp not in in_ports_map[sn]:
                        in_ports_map[sn].append(sp)
                    fanout_cnt[dn] += 1
                    fanin_cnt[sn] += 1
                    edges.append((dn, sn, net.name))
                    self._adj_out[dn].append(sn)
                    self._adj_in[sn].append(dn)

        # Representative node list (collapsed modules become one MACRO box)
        def node_rep(inst) -> str:
            mp = inst.module_path or "top"
            if mp in self._collapsed_modules:
                return f"[{mp}]"
            return inst.name

        rep_nodes: dict[str, dict[str, Any]] = {}
        for inst in inst_list:
            mp = inst.module_path or "top"
            rn = node_rep(inst)
            if rn not in rep_nodes:
                if mp in self._collapsed_modules:
                    rep_nodes[rn] = {
                        "name": rn, "cell": f"{len(mod_groups[mp])} gates", "kind": "MACRO",
                        "mod": mp, "fanin": 0, "fanout": 0, "in_ports": ["IN"], "out_ports": ["OUT"],
                    }
                else:
                    cell = d.lib.cells[inst.cell_id] if (inst.cell_id != INVALID_ID and inst.cell_id < len(d.lib.cells)) else None
                    is_seq = bool(cell.is_sequential()) if cell else False
                    kind = _classify_gate(inst.cell_name, inst.is_macro, is_seq)
                    rep_nodes[rn] = {
                        "name": rn, "cell": inst.cell_name, "kind": kind, "mod": mp,
                        "fanin": fanin_cnt[rn], "fanout": fanout_cnt[rn],
                        "in_ports": in_ports_map[rn] or ["A"], "out_ports": out_ports_map[rn] or ["Y"],
                    }

        # Map edges onto representative nodes
        rep_adj_out: dict[str, list[str]] = defaultdict(list)
        rep_adj_in: dict[str, list[str]] = defaultdict(list)
        rep_edges: list[tuple[str, str, str]] = []
        inst_name_to_mod = {inst.name: (inst.module_path or "top") for inst in inst_list}
        for u, v, nn in edges:
            mu = inst_name_to_mod.get(u, "top")
            mv = inst_name_to_mod.get(v, "top")
            ru = f"[{mu}]" if mu in self._collapsed_modules else u
            rv = f"[{mv}]" if mv in self._collapsed_modules else v
            if ru != rv:
                rep_adj_out[ru].append(rv)
                rep_adj_in[rv].append(ru)
                rep_edges.append((ru, rv, nn))
                if mu in self._collapsed_modules:
                    rep_nodes[ru]["fanout"] += 1
                if mv in self._collapsed_modules:
                    rep_nodes[rv]["fanin"] += 1

        # Sugiyama-lite topological depth assignment (break cycles cleanly with bounded passes)
        depth: dict[str, int] = {n: 0 for n in rep_nodes}
        for n, meta in rep_nodes.items():
            if meta["kind"] == "DFF" and len(rep_adj_in[n]) > 0:
                depth[n] = 0
        for _ in range(min(12, len(rep_nodes))):
            changed = False
            for u, v, _ in rep_edges:
                if rep_nodes[v]["kind"] == "DFF":
                    continue
                if depth[u] + 1 > depth[v] and depth[u] + 1 < 14:
                    depth[v] = depth[u] + 1
                    changed = True
            if not changed:
                break

        layers: dict[int, list[str]] = defaultdict(list)
        for n, lv in depth.items():
            layers[lv].append(n)

        # Barycenter crossing reduction (2 sweeps)
        for _ in range(2):
            for lv in sorted(layers.keys()):
                if lv == 0:
                    continue
                prev_pos = {n: i for i, n in enumerate(layers.get(lv - 1, []))}
                cur_pos = {n: i for i, n in enumerate(layers[lv])}
                def bkey(n: str) -> float:
                    preds = [prev_pos[p] for p in rep_adj_in[n] if p in prev_pos]
                    return sum(preds) / len(preds) if preds else float(cur_pos[n])
                layers[lv].sort(key=bkey)

        # Wrap overly tall layers into balanced sub-columns so the schematic fits landscape cleanly
        expanded_layers: list[tuple[int, list[str]]] = []
        max_per_col = 7
        for lv in sorted(layers.keys()):
            nodes = layers[lv]
            for start in range(0, len(nodes), max_per_col):
                expanded_layers.append((lv, nodes[start:start + max_per_col]))

        # Create gate symbol items at clean spaced positions
        col_gap = 165.0
        row_gap = 92.0
        mod_rects: dict[str, QRectF] = {}

        for col_idx, (_lv, nodes) in enumerate(expanded_layers):
            y_cursor = 0.0
            for nm in nodes:
                meta = rep_nodes[nm]
                item = GateSymbolItem(
                    inst_name=meta["name"],
                    cell_name=meta["cell"],
                    gate_kind=meta["kind"],
                    module_path=meta["mod"],
                    fanin=meta["fanin"],
                    fanout=meta["fanout"],
                    palette=self._palette,
                    in_ports=meta["in_ports"][:4],
                    out_ports=meta["out_ports"][:2],
                )
                item.setPos(col_idx * col_gap + 40.0, y_cursor + 40.0)
                self.scene.addItem(item)
                self._gate_items[nm] = item
                y_cursor += max(row_gap, item.gh + 48.0)

                mp = meta["mod"]
                ir = QRectF(item.pos(), item.pos() + QPointF(item.gw, item.gh)).adjusted(-18, -28, 18, 22)
                if mp not in mod_rects:
                    mod_rects[mp] = ir
                else:
                    mod_rects[mp] = mod_rects[mp].united(ir)

        # Module cluster boxes (when > 1 module or collapsed)
        if len(mod_rects) > 1 or self._collapsed_modules:
            for mp, r in mod_rects.items():
                box = ClusterBoxItem(
                    mp, r, len(mod_groups.get(mp, [])), mp in self._collapsed_modules,
                    self._palette, self._toggle_module_fold,
                )
                self.scene.addItem(box)

        # Orthogonal Manhattan net wires
        wire_pen = QPen(QColor(self._palette.cyan), 1.2)
        wire_pen_col = QColor(self._palette.cyan)
        wire_pen_col.setAlpha(155)
        wire_pen.setColor(wire_pen_col)
        seen_edges: set[tuple[str, str, str]] = set()
        for u, v, nn in rep_edges:
            key = (u, v, nn)
            if key in seen_edges:
                continue
            seen_edges.add(key)
            iu = self._gate_items.get(u)
            iv = self._gate_items.get(v)
            if iu is None or iv is None:
                continue
            p0 = iu.output_anchor(0)
            p1 = iv.input_anchor(0)
            mid_x = 0.5 * (p0.x() + p1.x())
            path = QPainterPath(p0)
            if p1.x() >= p0.x() + 14:
                path.lineTo(mid_x, p0.y())
                path.lineTo(mid_x, p1.y())
                path.lineTo(p1)
            else:
                # Feedback arc routed cleanly underneath
                by = max(p0.y(), p1.y()) + 34.0
                path.lineTo(p0.x() + 14, p0.y())
                path.lineTo(p0.x() + 14, by)
                path.lineTo(p1.x() - 14, by)
                path.lineTo(p1.x() - 14, p1.y())
                path.lineTo(p1)
            wi = self.scene.addPath(path, wire_pen)
            wi.setZValue(-1)
            wi.setToolTip(f"Net: {nn}")
            self._wire_items.append((nn, wi))

        sr = self.scene.itemsBoundingRect().adjusted(-40, -40, 40, 40)
        self.scene.setSceneRect(sr)
        cap_note = f" (showing {len(inst_list)}/{total_insts})" if total_insts > self._max_gates else ""
        self._info_lbl.setText(f"{len(self._gate_items)} symbols  •  {len(self._wire_items)} nets{cap_note}")
        self.fit_view()

    def _toggle_module_fold(self, mod_path: str) -> None:
        if mod_path in self._collapsed_modules:
            self._collapsed_modules.remove(mod_path)
        else:
            self._collapsed_modules.add(mod_path)
        self.rebuild()

    def _expand_all(self) -> None:
        if self._collapsed_modules:
            self._collapsed_modules.clear()
            self.rebuild()

    def showEvent(self, event) -> None:
        super().showEvent(event)
        self.fit_view()

    def fit_view(self) -> None:
        sr = self.scene.sceneRect()
        if not sr.isEmpty():
            self.view.fitInView(sr, Qt.AspectRatioMode.KeepAspectRatio)
            self.minimap.update()

    def highlight_instance(self, name: str, zoom_to: bool = True) -> None:
        item = self._gate_items.get(name)
        for it in self._gate_items.values():
            it.highlighted = False
        if item is not None:
            item.highlighted = True
            item.update()
            if zoom_to:
                self.view.centerOn(item)
                self.minimap.update()
        self.scene.update()

    def highlight_net(self, net_name: str) -> None:
        base = QColor(self._palette.cyan)
        base.setAlpha(140)
        hi = QColor(self._palette.amber)
        for nn, wi in self._wire_items:
            if nn == net_name:
                wi.setPen(QPen(hi, 2.8))
                wi.setZValue(2)
            else:
                wi.setPen(QPen(base, 1.0))
                wi.setZValue(-1)
        self.scene.update()

    def highlight_critical_path(self, path: Any) -> None:
        self.clear_highlights()
        if path is None:
            return
        inst_names = {pt.inst_name for pt in getattr(path, "points", []) if pt.inst_name}
        net_names = {pt.net_name for pt in getattr(path, "points", []) if pt.net_name}
        for nm, it in self._gate_items.items():
            if nm in inst_names:
                it.in_cone = "crit"
                it.update()
        crit_pen = QPen(QColor(self._palette.crit_color), 3.0)
        for nn, wi in self._wire_items:
            if nn in net_names:
                wi.setPen(crit_pen)
                wi.setZValue(3)
        self.scene.update()

    def clear_highlights(self) -> None:
        for it in self._gate_items.values():
            it.highlighted = False
            it.in_cone = ""
            it.update()
        base = QColor(self._palette.cyan)
        base.setAlpha(155)
        for _, wi in self._wire_items:
            wi.setPen(QPen(base, 1.2))
            wi.setZValue(-1)
        self.scene.update()

    def _trace_cone(self, direction: str) -> None:
        selected = [it.inst_name for it in self.scene.selectedItems() if isinstance(it, GateSymbolItem)]
        if not selected:
            return
        self.clear_highlights()
        adj = self._adj_in if direction == "in" else self._adj_out
        visited: set[str] = set()
        q = deque(selected)
        while q and len(visited) < 80:
            cur = q.popleft()
            if cur in visited:
                continue
            visited.add(cur)
            if cur in self._gate_items:
                self._gate_items[cur].in_cone = direction
                self._gate_items[cur].update()
            for nxt in adj.get(cur, []):
                if nxt not in visited:
                    q.append(nxt)
        self.scene.update()

    def _on_search(self) -> None:
        q = self._search.text().strip().lower()
        if not q:
            return
        for nm, it in self._gate_items.items():
            if q in nm.lower() or q in it.cell_name.lower():
                self.scene.clearSelection()
                it.setSelected(True)
                self.highlight_instance(nm, zoom_to=True)
                self.instance_selected.emit(nm)
                return
        for nn, _ in self._wire_items:
            if q in nn.lower():
                self.highlight_net(nn)
                self.net_selected.emit(nn)
                return

    def _on_selection_changed(self) -> None:
        sel = [it for it in self.scene.selectedItems() if isinstance(it, GateSymbolItem)]
        if sel:
            self.instance_selected.emit(sel[0].inst_name)
