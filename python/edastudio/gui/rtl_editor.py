"""Syntax-highlighted Verilog RTL Editor & Yosys/ABC synthesis launcher.

Honest provenance: labels synthesis results clearly as [EXTERNAL: Yosys/ABC].
"""
from __future__ import annotations

from pathlib import Path
import re
from typing import Any

from PySide6.QtCore import QRect, QSize, Qt, QThread, Signal
from PySide6.QtGui import (
    QColor,
    QFont,
    QPainter,
    QSyntaxHighlighter,
    QTextCharFormat,
    QTextCursor,
)
from PySide6.QtWidgets import (
    QComboBox,
    QFileDialog,
    QHBoxLayout,
    QLabel,
    QLineEdit,
    QPlainTextEdit,
    QPushButton,
    QSplitter,
    QVBoxLayout,
    QWidget,
)

from .theme import ThemePalette, badge_style, get_palette, mono_font


DEFAULT_PRESETS: dict[str, tuple[str, str]] = {
    "alu8_pipeline": (
        "alu8_top",
        """// EDA STUDIO built-in structural/RTL demo: 8-bit pipelined ALU
module alu8_top (
    input  wire       clk,
    input  wire       rst_n,
    input  wire [7:0] a,
    input  wire [7:0] b,
    input  wire [1:0] op,
    output reg  [7:0] y
);
    wire [7:0] sum = a + b;
    wire [7:0] diff = a - b;
    wire [7:0] band = a & b;
    wire [7:0] bxor = a ^ b;
    reg  [7:0] mux_r;

    always @(*) begin
        case (op)
            2'b00: mux_r = sum;
            2'b01: mux_r = diff;
            2'b10: mux_r = band;
            default: mux_r = bxor;
        endcase
    end

    always @(posedge clk or negedge rst_n) begin
        if (!rst_n)
            y <= 8'd0;
        else
            y <= mux_r;
    end
endmodule
""",
    ),
    "counter16": (
        "counter16",
        """// 16-bit synchronous up-counter with enable
module counter16 (
    input  wire        clk,
    input  wire        rst_n,
    input  wire        en,
    output reg  [15:0] count
);
    always @(posedge clk or negedge rst_n) begin
        if (!rst_n)
            count <= 16'd0;
        else if (en)
            count <= count + 16'd1;
    end
endmodule
""",
    ),
}


class VerilogHighlighter(QSyntaxHighlighter):
    """Precision syntax highlighter for Verilog / SystemVerilog RTL."""

    def __init__(self, doc, palette: ThemePalette) -> None:
        super().__init__(doc)
        self._rules: list[tuple[re.Pattern[str], QTextCharFormat]] = []
        self.apply_theme(palette)

    def apply_theme(self, p: ThemePalette) -> None:
        self._rules.clear()

        def fmt(color: str, bold: bool = False, italic: bool = False) -> QTextCharFormat:
            f = QTextCharFormat()
            f.setForeground(QColor(color))
            if bold:
                f.setFontWeight(QFont.Weight.Bold)
            f.setFontItalic(italic)
            return f

        kw_f = fmt(p.indigo, bold=True)
        keywords = (
            "module", "endmodule", "input", "output", "inout", "wire", "reg", "logic",
            "assign", "always", "always_ff", "always_comb", "posedge", "negedge",
            "begin", "end", "if", "else", "case", "endcase", "default", "for",
            "generate", "endgenerate", "parameter", "localparam", "function", "endfunction",
        )
        for kw in keywords:
            self._rules.append((re.compile(rf"\b{kw}\b"), kw_f))

        # Numbers & bit literals
        self._rules.append((re.compile(r"\b\d+'[bdhoBDHO][0-9a-fA-F_xzXZ]+\b"), fmt(p.amber)))
        self._rules.append((re.compile(r"\b\d+\b"), fmt(p.amber)))
        # Directives
        self._rules.append((re.compile(r"`\w+"), fmt(p.cyan, bold=True)))
        # Line comments
        self._rules.append((re.compile(r"//[^\n]*"), fmt(p.text_muted, italic=True)))
        # Strings
        self._rules.append((re.compile(r'"[^"]*"'), fmt(p.emerald)))
        self.rehighlight()

    def highlightBlock(self, text: str) -> None:
        for pat, f in self._rules:
            for m in pat.finditer(text):
                self.setFormat(m.start(), m.end() - m.start(), f)


class _LineNumberArea(QWidget):
    def __init__(self, editor: "CodeEditor") -> None:
        super().__init__(editor)
        self._editor = editor

    def sizeHint(self) -> QSize:
        return QSize(self._editor.line_number_width(), 0)

    def paintEvent(self, event) -> None:
        self._editor.paint_line_numbers(event)


class CodeEditor(QPlainTextEdit):
    """Monospace code editor with crisp line number gutter."""

    def __init__(self, palette: ThemePalette, parent: QWidget | None = None) -> None:
        super().__init__(parent)
        self._palette = palette
        self.setFont(mono_font(10))
        self.setTabStopDistance(self.fontMetrics().horizontalAdvance(" ") * 4)
        self.setLineWrapMode(QPlainTextEdit.LineWrapMode.NoWrap)
        self._gutter = _LineNumberArea(self)
        self.blockCountChanged.connect(self._update_gutter_width)
        self.updateRequest.connect(self._update_gutter)
        self._update_gutter_width(0)

    def apply_theme(self, p: ThemePalette) -> None:
        self._palette = p
        self._gutter.update()

    def line_number_width(self) -> int:
        digits = max(3, len(str(max(1, self.blockCount()))))
        return 12 + self.fontMetrics().horizontalAdvance("9") * digits

    def _update_gutter_width(self, _count: int) -> None:
        self.setViewportMargins(self.line_number_width(), 0, 0, 0)

    def _update_gutter(self, rect: QRect, dy: int) -> None:
        if dy:
            self._gutter.scroll(0, dy)
        else:
            self._gutter.update(0, rect.y(), self._gutter.width(), rect.height())
        if rect.contains(self.viewport().rect()):
            self._update_gutter_width(0)

    def resizeEvent(self, event) -> None:
        super().resizeEvent(event)
        cr = self.contentsRect()
        self._gutter.setGeometry(QRect(cr.left(), cr.top(), self.line_number_width(), cr.height()))

    def paint_line_numbers(self, event) -> None:
        p = self._palette
        painter = QPainter(self._gutter)
        painter.fillRect(event.rect(), QColor(p.bg_elevated))
        painter.setPen(QColor(p.border))
        painter.drawLine(self._gutter.width() - 1, event.rect().top(), self._gutter.width() - 1, event.rect().bottom())

        block = self.firstVisibleBlock()
        block_num = block.blockNumber()
        top = round(self.blockBoundingGeometry(block).translated(self.contentOffset()).top())
        bottom = top + round(self.blockBoundingRect(block).height())
        cur_num = self.textCursor().blockNumber()
        painter.setFont(mono_font(9))
        while block.isValid() and top <= event.rect().bottom():
            if block.isVisible() and bottom >= event.rect().top():
                painter.setPen(QColor(p.accent if block_num == cur_num else p.text_muted))
                painter.drawText(0, top, self._gutter.width() - 6, self.fontMetrics().height(),
                                 Qt.AlignmentFlag.AlignRight, str(block_num + 1))
            block = block.next()
            top = bottom
            bottom = top + round(self.blockBoundingRect(block).height())
            block_num += 1


class _YosysWorker(QThread):
    finished_synth = Signal(bool, str, dict)

    def __init__(self, verilog_text: str, top_module: str, liberty_path: str, work_dir: Path) -> None:
        super().__init__()
        self._verilog = verilog_text
        self._top = top_module
        self._lib = liberty_path
        self._work = work_dir

    def run(self) -> None:
        try:
            self._work.mkdir(parents=True, exist_ok=True)
            v_file = self._work / f"{self._top or 'top'}.v"
            v_file.write_text(self._verilog, encoding="utf-8")
            out_json = self._work / f"{self._top or 'top'}_synth.json"
            out_v = self._work / f"{self._top or 'top'}_gate.v"

            from edastudio import external_tools as ext  # type: ignore

            res = ext.synthesize_rtl_yosys(
                rtl_files=[str(v_file)],
                top_module=self._top,
                liberty_path=self._lib or None,
                out_json=str(out_json),
                out_verilog=str(out_v),
            )
            if isinstance(res, dict):
                stats = {
                    "json": str(res.get("out_json") or res.get("netlist_json") or out_json),
                    "verilog": str(res.get("out_verilog") or res.get("netlist_verilog") or out_v),
                    "gates": res.get("gate_count", res.get("num_cells", res.get("cell_count", 0))),
                    "area": float(res.get("area_um2", res.get("area", 0.0)) or 0.0),
                    "runtime_s": float(res.get("runtime_s", 0.0) or 0.0),
                }
                log = str(res.get("log") or res.get("stdout") or res.get("stderr") or "Synthesis completed.")
                ok = bool(res.get("ok", True))
            else:
                stats = {
                    "json": str(getattr(res, "netlist_json", out_json)),
                    "verilog": str(getattr(res, "netlist_verilog", out_v)),
                    "gates": getattr(res, "gate_count", getattr(res, "num_cells", 0)),
                    "area": getattr(res, "area_um2", 0.0),
                    "runtime_s": getattr(res, "runtime_s", 0.0),
                }
                log = str(getattr(res, "log", "") or getattr(res, "stdout", "") or "Synthesis completed.")
                ok = bool(getattr(res, "ok", True))
            self.finished_synth.emit(ok, log, stats)
        except Exception as exc:
            self.finished_synth.emit(False, f"[EXTERNAL: Yosys/ABC] Not completed: {exc}", {})


class RTLEditorWidget(QWidget):
    """Verilog RTL editor with preset selector, Liberty picker, and Yosys synthesis runner."""

    netlist_synthesized = Signal(str, dict)  # (json_path, stats)

    def __init__(self, parent: QWidget | None = None, palette: ThemePalette | None = None) -> None:
        super().__init__(parent)
        self._palette = palette or get_palette("obsidian")
        self._worker: _YosysWorker | None = None
        self._current_file: str = ""

        lay = QVBoxLayout(self)
        lay.setContentsMargins(6, 6, 6, 6)
        lay.setSpacing(6)

        # Toolbar
        top = QHBoxLayout()
        top.setSpacing(6)
        self._badge = QLabel("[EXTERNAL: Yosys/ABC]")
        self._badge.setStyleSheet(badge_style("EXT", self._palette))
        top.addWidget(self._badge)

        self._preset = QComboBox()
        self._preset.addItems(list(DEFAULT_PRESETS.keys()))
        self._preset.currentTextChanged.connect(self._load_preset)
        top.addWidget(self._preset)

        btn_open = QPushButton("Open RTL...")
        btn_open.clicked.connect(self._open_file)
        top.addWidget(btn_open)

        top.addWidget(QLabel("Top:"))
        self._top_edit = QLineEdit("alu8_top")
        self._top_edit.setFixedWidth(120)
        top.addWidget(self._top_edit)

        self._lib_edit = QLineEdit()
        self._lib_edit.setPlaceholderText("Nangate45 .lib path (optional)")
        default_lib = Path(__file__).resolve().parents[3] / "pdks" / "nangate45" / "lib" / "NangateOpenCellLibrary_typical.lib"
        if default_lib.exists():
            self._lib_edit.setText(str(default_lib))
        top.addWidget(self._lib_edit, 1)

        btn_lib = QPushButton("...")
        btn_lib.setFixedWidth(34)
        btn_lib.setStyleSheet("padding: 2px 4px;")
        btn_lib.clicked.connect(self._pick_lib)
        top.addWidget(btn_lib)

        self._btn_synth = QPushButton("Run Yosys Synthesis")
        self._btn_synth.setProperty("accent", True)
        self._btn_synth.clicked.connect(self._run_synthesis)
        top.addWidget(self._btn_synth)
        lay.addLayout(top)

        # Split editor & log/stats
        split = QSplitter(Qt.Orientation.Vertical)
        self.editor = CodeEditor(self._palette, self)
        self._highlighter = VerilogHighlighter(self.editor.document(), self._palette)
        split.addWidget(self.editor)

        bot = QWidget()
        bl = QVBoxLayout(bot)
        bl.setContentsMargins(0, 0, 0, 0)
        bl.setSpacing(4)
        self._stats_lbl = QLabel("Gate count: —   |   Area: —   |   Provenance: [EXTERNAL: Yosys/ABC]")
        self._stats_lbl.setFont(mono_font(8, bold=True))
        bl.addWidget(self._stats_lbl)
        self._log = QPlainTextEdit()
        self._log.setReadOnly(True)
        self._log.setFont(mono_font(8.5))
        self._log.setPlaceholderText("Yosys / ABC synthesis log will appear here...")
        bl.addWidget(self._log, 1)
        split.addWidget(bot)
        split.setSizes([420, 170])
        lay.addWidget(split, 1)

        self._load_preset("alu8_pipeline")
        self.apply_theme(self._palette)

    def apply_theme(self, p: ThemePalette) -> None:
        self._palette = p
        self._badge.setStyleSheet(badge_style("EXT", p))
        self.editor.apply_theme(p)
        self._highlighter.apply_theme(p)
        self._stats_lbl.setStyleSheet(f"color: {p.amber};")

    def _load_preset(self, key: str) -> None:
        if key in DEFAULT_PRESETS:
            top, code = DEFAULT_PRESETS[key]
            self._top_edit.setText(top)
            self.editor.setPlainText(code)

    def _open_file(self) -> None:
        path, _ = QFileDialog.getOpenFileName(self, "Open Verilog RTL", "", "Verilog (*.v *.sv);;All Files (*)")
        if path:
            self._current_file = path
            self.editor.setPlainText(Path(path).read_text(encoding="utf-8", errors="replace"))
            # Guess top module name from file
            m = re.search(r"\bmodule\s+(\w+)", self.editor.toPlainText())
            if m:
                self._top_edit.setText(m.group(1))

    def _pick_lib(self) -> None:
        path, _ = QFileDialog.getOpenFileName(self, "Select Liberty (.lib)", "", "Liberty (*.lib);;All Files (*)")
        if path:
            self._lib_edit.setText(path)

    def jump_to_symbol(self, symbol: str) -> bool:
        """Cross-probe jump to the first occurrence of an instance/signal/module name."""
        text = self.editor.toPlainText()
        idx = text.find(symbol)
        if idx < 0:
            # Try leaf after '/'
            leaf = symbol.split("/")[-1]
            idx = text.find(leaf)
        if idx < 0:
            return False
        cur = self.editor.textCursor()
        cur.setPosition(idx)
        cur.movePosition(QTextCursor.MoveOperation.EndOfWord, QTextCursor.MoveMode.KeepAnchor)
        self.editor.setTextCursor(cur)
        self.editor.centerCursor()
        return True

    def _run_synthesis(self) -> None:
        if self._worker is not None and self._worker.isRunning():
            return
        self._btn_synth.setEnabled(False)
        self._log.setPlainText("[EXTERNAL: Yosys/ABC] Starting synthesis job...")
        work = Path(__file__).resolve().parents[3] / "outputs" / "gui_synth"
        self._worker = _YosysWorker(self.editor.toPlainText(), self._top_edit.text().strip(), self._lib_edit.text().strip(), work)
        self._worker.finished_synth.connect(self._on_synth_done)
        self._worker.start()

    def _on_synth_done(self, ok: bool, log: str, stats: dict) -> None:
        self._btn_synth.setEnabled(True)
        self._log.setPlainText(log)
        if ok:
            gates = stats.get("gates", "—")
            area = stats.get("area", 0.0)
            self._stats_lbl.setText(f"[EXTERNAL: Yosys/ABC] Gates: {gates}   |   Area: {area:.2f} µm²   |   Netlist: {stats.get('json', '')}")
            self._stats_lbl.setStyleSheet(f"color: {self._palette.emerald};")
            if stats.get("json"):
                self.netlist_synthesized.emit(stats["json"], stats)
        else:
            self._stats_lbl.setText("[EXTERNAL: Yosys/ABC] Synthesis failed or tool unavailable — check log.")
            self._stats_lbl.setStyleSheet(f"color: {self._palette.rose};")
