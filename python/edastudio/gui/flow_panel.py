"""Intel Quartus Prime–inspired Tasks Pane (14-Stage Physical Design Flow).

Provides authentic industrial EDA flow controls:
  - Clear task status glyphs (○ idle, ◐ running, ✓ done, ▲ warning, ✕ error)
  - Honest provenance tags ([AUTO] autonomous engine vs [EXT] Yosys/ABC)
  - Mode selector (Autonomous vs Yosys+ABC Reference)
  - Start / Pause / Resume / Save Checkpoint / Load Checkpoint
  - Single-stage run triggers and live EN/ZH retranslation
"""
from __future__ import annotations

from dataclasses import dataclass

from PySide6.QtCore import Qt, Signal
from PySide6.QtWidgets import (
    QComboBox,
    QFrame,
    QHBoxLayout,
    QLabel,
    QProgressBar,
    QPushButton,
    QScrollArea,
    QStyle,
    QVBoxLayout,
    QWidget,
)

from .theme import ThemePalette, badge_style, get_language, get_palette, mono_font


@dataclass(frozen=True)
class FlowStageDef:
    stage_id: str
    index: int
    name: str
    name_zh: str
    auto_prov: str  # "AUTO" or "EXT"
    ref_prov: str


FLOW_STAGES: tuple[FlowStageDef, ...] = (
    FlowStageDef("rtl_ingest", 1, "Design Input / Netlist", "设计输入 / 网表导入", "AUTO", "EXT"),
    FlowStageDef("synthesis", 2, "Analysis & Synthesis", "分析与逻辑综合", "AUTO", "EXT"),
    FlowStageDef("netlist_check", 3, "Netlist Integrity Check", "网表一致性检查", "AUTO", "AUTO"),
    FlowStageDef("floorplan", 4, "Floorplan & Macro SA", "芯片规划与宏退火", "AUTO", "AUTO"),
    FlowStageDef("io_place", 5, "I/O & Row Generation", "I/O 与标准单元行", "AUTO", "AUTO"),
    FlowStageDef("global_place", 6, "Global Placement", "全局布局 (GP)", "AUTO", "AUTO"),
    FlowStageDef("legalize", 7, "Legalization (Abacus)", "合法化 (Abacus)", "AUTO", "AUTO"),
    FlowStageDef("detailed_place", 8, "Detailed Placement", "详细布局优化 (DP)", "AUTO", "AUTO"),
    FlowStageDef("cts", 9, "Clock Tree Synthesis", "时钟树综合 (CTS)", "AUTO", "AUTO"),
    FlowStageDef("global_route", 10, "Global Routing (R&R)", "全局布线 (GR)", "AUTO", "AUTO"),
    FlowStageDef("detailed_route", 11, "Detailed Routing", "详细布线 (DR)", "AUTO", "AUTO"),
    FlowStageDef("drc", 12, "Educational DRC", "教学级规则检查", "AUTO", "AUTO"),
    FlowStageDef("sta", 13, "Timing Analyzer (STA)", "静态时序分析 (STA)", "AUTO", "AUTO"),
    FlowStageDef("power_ir", 14, "Power & IR Drop", "功耗与压降分析", "AUTO", "AUTO"),
)


_STATUS_ICONS = {
    "idle": ("○", "text_muted"),
    "running": ("◐", "accent"),
    "done": ("✓", "emerald"),
    "warn": ("▲", "amber"),
    "error": ("✕", "rose"),
    "paused": ("‖", "amber"),
}


class FlowStageRow(QFrame):
    run_clicked = Signal(str)

    def __init__(self, st: FlowStageDef, palette: ThemePalette, parent: QWidget | None = None) -> None:
        super().__init__(parent)
        self.st = st
        self._palette = palette
        self._status = "idle"
        self._mode = "autonomous"
        self.setFrameShape(QFrame.Shape.NoFrame)

        lay = QHBoxLayout(self)
        lay.setContentsMargins(6, 3, 4, 3)
        lay.setSpacing(5)

        self._icon = QLabel("○")
        self._icon.setFixedWidth(14)
        self._icon.setAlignment(Qt.AlignmentFlag.AlignCenter)
        lay.addWidget(self._icon)

        self._idx = QLabel(f"{st.index:02d}")
        self._idx.setFont(mono_font(7, bold=True))
        self._idx.setFixedWidth(18)
        lay.addWidget(self._idx)

        self._name = QLabel(self._label_for_lang())
        self._name.setStyleSheet("font-weight: 500; font-size: 11px;")
        lay.addWidget(self._name, 1)

        self._prov = QLabel("AUTO")
        lay.addWidget(self._prov)

        self._rt = QLabel("—")
        self._rt.setFont(mono_font(7))
        self._rt.setFixedWidth(44)
        self._rt.setAlignment(Qt.AlignmentFlag.AlignRight | Qt.AlignmentFlag.AlignVCenter)
        lay.addWidget(self._rt)

        self._run_btn = QPushButton("▸")
        self._run_btn.setFixedSize(22, 20)
        self._run_btn.setStyleSheet("padding: 0px; min-height: 0px; font-size: 11px;")
        self._run_btn.setToolTip(f"Run stage: {st.name}")
        self._run_btn.clicked.connect(lambda: self.run_clicked.emit(st.stage_id))
        lay.addWidget(self._run_btn)

        self.apply_theme(palette)

    def _label_for_lang(self) -> str:
        return self.st.name_zh if get_language() == "zh" else self.st.name

    def retranslate(self) -> None:
        lbl = self._label_for_lang()
        self._name.setText(lbl)
        self._run_btn.setToolTip(f"运行: {lbl}" if get_language() == "zh" else f"Run stage: {lbl}")
        self.set_mode(self._mode)

    def set_mode(self, mode: str) -> None:
        self._mode = mode
        p = self.st.auto_prov if mode == "autonomous" else self.st.ref_prov
        if get_language() == "zh":
            self._prov.setText("自研" if p == "AUTO" else "外部")
        else:
            self._prov.setText("AUTO" if p == "AUTO" else "EXT")
        self._prov.setStyleSheet(badge_style(p, self._palette))

    def set_status(self, status: str, runtime_ms: float | None = None) -> None:
        self._status = status
        sym, col_attr = _STATUS_ICONS.get(status, ("○", "text_muted"))
        col = getattr(self._palette, col_attr, self._palette.text_muted)
        self._icon.setText(sym)
        self._icon.setStyleSheet(f"color: {col}; font-size: 12px; font-weight: 800; background: transparent;")
        if runtime_ms is not None:
            self._rt.setText(f"{runtime_ms:.1f}ms" if runtime_ms < 1000 else f"{runtime_ms / 1000:.2f}s")
        elif status == "idle":
            self._rt.setText("—")

    def apply_theme(self, p: ThemePalette) -> None:
        self._palette = p
        alt = p.bg_elevated if (self.st.index % 2 == 0) else p.bg_panel
        self.setStyleSheet(f"FlowStageRow {{ background-color: {alt}; border-bottom: 1px solid {p.border}; }}")
        self._idx.setStyleSheet(f"color: {p.text_muted}; background: transparent;")
        self._name.setStyleSheet(f"color: {p.text_primary}; font-weight: 500; font-size: 11px; background: transparent;")
        self._rt.setStyleSheet(f"color: {p.text_secondary}; background: transparent;")
        self.set_mode(self._mode)
        self.set_status(self._status)


class FlowWizardPanel(QWidget):
    """Left-dock Quartus-style Compilation & Physical Design Tasks Pane."""

    run_full_requested = Signal(str)       # mode
    run_stage_requested = Signal(str, str) # (stage_id, mode)
    pause_toggled = Signal(bool)
    save_checkpoint_requested = Signal()
    load_checkpoint_requested = Signal()
    mode_changed = Signal(str)

    def __init__(self, parent: QWidget | None = None, palette: ThemePalette | None = None) -> None:
        super().__init__(parent)
        self._palette = palette or get_palette("obsidian")
        self._paused = False
        self._rows: dict[str, FlowStageRow] = {}

        lay = QVBoxLayout(self)
        lay.setContentsMargins(6, 6, 6, 6)
        lay.setSpacing(6)

        self._hdr_lbl = QLabel()
        self._hdr_lbl.setStyleSheet("font-weight: 700; font-size: 11px; letter-spacing: 0.3px;")
        lay.addWidget(self._hdr_lbl)

        mrow = QHBoxLayout()
        self._mode_lbl = QLabel()
        mrow.addWidget(self._mode_lbl)
        self._mode_cb = QComboBox()
        self._mode_cb.addItems(["Autonomous Flow", "Yosys+ABC Ref"])
        self._mode_cb.currentIndexChanged.connect(self._on_mode_change)
        mrow.addWidget(self._mode_cb, 1)
        lay.addLayout(mrow)

        b1 = QHBoxLayout()
        b1.setSpacing(5)
        self._btn_run = QPushButton()
        self._btn_run.setProperty("accent", True)
        self._btn_run.setMinimumHeight(26)
        self._btn_run.setIcon(self.style().standardIcon(QStyle.StandardPixmap.SP_MediaPlay))
        self._btn_run.clicked.connect(lambda: self.run_full_requested.emit(self.current_mode()))
        b1.addWidget(self._btn_run, 1)

        self._btn_pause = QPushButton()
        self._btn_pause.setCheckable(True)
        self._btn_pause.setMinimumHeight(26)
        self._btn_pause.toggled.connect(self._on_pause)
        b1.addWidget(self._btn_pause)
        lay.addLayout(b1)

        b2 = QHBoxLayout()
        b2.setSpacing(5)
        self._btn_save = QPushButton()
        self._btn_save.clicked.connect(self.save_checkpoint_requested)
        self._btn_load = QPushButton()
        self._btn_load.clicked.connect(self.load_checkpoint_requested)
        b2.addWidget(self._btn_save, 1)
        b2.addWidget(self._btn_load, 1)
        lay.addLayout(b2)

        self._progress = QProgressBar()
        self._progress.setRange(0, len(FLOW_STAGES))
        self._progress.setValue(0)
        lay.addWidget(self._progress)

        scroll = QScrollArea()
        scroll.setWidgetResizable(True)
        scroll.setFrameShape(QScrollArea.Shape.StyledPanel)
        inner = QWidget()
        il = QVBoxLayout(inner)
        il.setContentsMargins(0, 0, 0, 0)
        il.setSpacing(0)
        for st in FLOW_STAGES:
            row = FlowStageRow(st, self._palette)
            row.run_clicked.connect(lambda sid: self.run_stage_requested.emit(sid, self.current_mode()))
            self._rows[st.stage_id] = row
            il.addWidget(row)
        il.addStretch(1)
        scroll.setWidget(inner)
        lay.addWidget(scroll, 1)

        self.retranslate()

    def retranslate(self) -> None:
        zh = get_language() == "zh"
        self._hdr_lbl.setText("编译与物理实现任务" if zh else "Compilation & Physical Flow")
        self._mode_lbl.setText("流程模式:" if zh else "Flow:")
        idx = self._mode_cb.currentIndex()
        self._mode_cb.blockSignals(True)
        self._mode_cb.clear()
        self._mode_cb.addItems(["自研全流程", "参考: Yosys+ABC"] if zh else ["Autonomous Flow", "Yosys+ABC Ref"])
        self._mode_cb.setCurrentIndex(max(0, idx))
        self._mode_cb.blockSignals(False)
        self._btn_run.setText("运行全流程" if zh else "Start Full Flow")
        self._btn_pause.setText(("继续" if self._paused else "暂停") if zh else ("Resume" if self._paused else "Pause"))
        self._btn_save.setText("保存快照" if zh else "Save Ckpt")
        self._btn_load.setText("加载快照" if zh else "Load Ckpt")
        self._progress.setFormat("%v / %m 阶段" if zh else "%v / %m stages")
        for row in self._rows.values():
            row.retranslate()

    def current_mode(self) -> str:
        return "autonomous" if self._mode_cb.currentIndex() == 0 else "reference"

    def _on_mode_change(self, _idx: int) -> None:
        mode = self.current_mode()
        for row in self._rows.values():
            row.set_mode(mode)
        self.mode_changed.emit(mode)

    def _on_pause(self, paused: bool) -> None:
        self._paused = paused
        zh = get_language() == "zh"
        self._btn_pause.setText(("继续" if paused else "暂停") if zh else ("Resume" if paused else "Pause"))
        self.pause_toggled.emit(paused)

    def set_stage_status(self, stage_id: str, status: str, runtime_ms: float | None = None) -> None:
        if stage_id in self._rows:
            self._rows[stage_id].set_status(status, runtime_ms)
        done = sum(1 for r in self._rows.values() if r._status in ("done", "warn"))
        self._progress.setValue(done)

    def reset_all(self) -> None:
        for row in self._rows.values():
            row.set_status("idle", None)
        self._progress.setValue(0)

    def set_running(self, running: bool) -> None:
        self._btn_run.setEnabled(not running)

    def apply_theme(self, p: ThemePalette) -> None:
        self._palette = p
        self._hdr_lbl.setStyleSheet(f"color: {p.text_secondary}; font-weight: 700; font-size: 11px; letter-spacing: 0.3px;")
        for row in self._rows.values():
            row.apply_theme(p)
