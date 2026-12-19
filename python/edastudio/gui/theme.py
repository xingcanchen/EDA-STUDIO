"""Theme system, semantic palettes, QSS stylesheets, and resilient i18n helper.

Inspired by classic industrial EDA workstations:
  - 'obsidian' (Cadence Dark): Neutral gunmetal slate, steel-blue selection,
    and foundry-inspired Virtuoso/Innovus M1–M6 layer palette.
  - 'drafting' (Quartus Light): High-contrast daylight industrial palette
    modeled on Intel Quartus Prime with signature blue (#0068B5) chrome.
"""
from __future__ import annotations

from dataclasses import dataclass
from typing import Any

from PySide6.QtGui import QColor, QFont, QFontDatabase
from pathlib import Path


_FONTS_INITIALIZED = False
_UI_FAMILY = "Segoe UI"
_MONO_FAMILY = "Consolas"


def ensure_app_fonts() -> None:
    """Explicitly register Windows TTF fonts so headless/offscreen Qt renders crisp glyphs."""
    global _FONTS_INITIALIZED, _UI_FAMILY, _MONO_FAMILY
    if _FONTS_INITIALIZED:
        return
    try:
        from PySide6.QtWidgets import QApplication

        if QApplication.instance() is None:
            return
        win_fonts = Path(r"C:\Windows\Fonts")
        for fname in ("segoeui.ttf", "segoeuib.ttf", "seguisb.ttf", "CascadiaMono.ttf", "consola.ttf", "consolab.ttf", "arial.ttf", "msyh.ttc"):
            fpath = win_fonts / fname
            if fpath.exists():
                fid = QFontDatabase.addApplicationFont(str(fpath))
                if fid >= 0:
                    fams = QFontDatabase.applicationFontFamilies(fid)
                    if fams:
                        if fname == "segoeui.ttf":
                            _UI_FAMILY = fams[0]
                        elif fname == "CascadiaMono.ttf":
                            _MONO_FAMILY = fams[0]
                        elif fname == "consola.ttf" and _MONO_FAMILY == "Consolas":
                            _MONO_FAMILY = fams[0]
        _FONTS_INITIALIZED = True
    except Exception:
        pass


# ---------------------------------------------------------------------------
# Resilient EN / ZH translation bridge (uses edastudio.i18n when available)
# ---------------------------------------------------------------------------
_CURRENT_LANG = "en"

_FALLBACK_STRINGS: dict[str, tuple[str, str]] = {
    "app_title": ("EDA STUDIO — Digital Physical Design Studio", "EDA STUDIO — 数字芯片物理设计工作室"),
    "tab_layout": ("Layout", "物理版图"),
    "tab_schematic": ("Schematic", "门级原理图"),
    "tab_3d": ("3D Stack", "3D 堆叠"),
    "tab_rtl": ("RTL & Synth", "RTL 与综合"),
    "tab_timing": ("Timing (STA)", "时序分析"),
    "tab_power": ("Power & IR", "功耗与压降"),
    "tab_experiments": ("Experiments", "实验分析"),
    "dock_project": ("Tasks", "任务"),
    "dock_hierarchy": ("Hier", "层次"),
    "dock_library": ("Lib", "单元库"),
    "dock_layers": ("LSW", "图层"),
    "dock_inspector": ("Insp", "属性"),
    "dock_params": ("Param", "参数"),
    "dock_design_props": ("Metrics", "指标"),
    "dock_console": ("Log", "日志"),
    "dock_conv": ("Plot", "曲线"),
    "dock_diagnostics": ("Issues", "告警"),
    "dock_reports": ("Report", "报告"),
    "dock_exp_results": ("Results", "实验"),
    "run_full_flow": ("Start Compilation", "运行完整流程"),
    "fit_view": ("Zoom Fit", "适应窗口"),
    "command_palette": ("Find Command (Ctrl+K)", "命令面板 (Ctrl+K)"),
    "badge_auto": ("AUTONOMOUS", "自研引擎"),
    "badge_ext": ("EXTERNAL", "外部工具"),
    "mode_auto": ("Autonomous Flow", "自研全流程"),
    "mode_ref": ("Yosys+ABC Ref", "参考: Yosys+ABC"),
}


def set_language(lang: str) -> None:
    global _CURRENT_LANG
    _CURRENT_LANG = "zh" if str(lang).lower().startswith("zh") else "en"
    try:
        from edastudio import i18n as _i18n  # type: ignore

        if hasattr(_i18n, "set_language"):
            _i18n.set_language(_CURRENT_LANG)
        elif hasattr(_i18n, "set_lang"):
            _i18n.set_lang(_CURRENT_LANG)
    except Exception:
        pass


def get_language() -> str:
    try:
        from edastudio import i18n as _i18n  # type: ignore

        if hasattr(_i18n, "get_language"):
            return str(_i18n.get_language())
        if hasattr(_i18n, "get_lang"):
            return str(_i18n.get_lang())
    except Exception:
        pass
    return _CURRENT_LANG


def tr(key: str, default: str | None = None) -> str:
    try:
        from edastudio import i18n as _i18n  # type: ignore

        if hasattr(_i18n, "tr"):
            res = _i18n.tr(key)
            if res and res != key:
                return str(res)
        if hasattr(_i18n, "t"):
            res = _i18n.t(key)
            if res and res != key:
                return str(res)
    except Exception:
        pass
    pair = _FALLBACK_STRINGS.get(key)
    if pair is not None:
        return pair[1] if get_language() == "zh" else pair[0]
    return default if default is not None else key


# ---------------------------------------------------------------------------
# Color palettes & metal stack colors
# ---------------------------------------------------------------------------
@dataclass(frozen=True)
class ThemePalette:
    name: str
    is_dark: bool
    bg_app: str
    bg_canvas: str
    bg_panel: str
    bg_elevated: str
    bg_input: str
    bg_hover: str
    bg_selected: str
    border: str
    border_strong: str
    text_primary: str
    text_secondary: str
    text_muted: str
    accent: str
    accent_soft: str
    indigo: str
    emerald: str
    amber: str
    rose: str
    cyan: str
    # Layout specific
    die_fill: str
    die_edge: str
    core_edge: str
    row_even: str
    row_odd: str
    cell_comb: str
    cell_seq: str
    cell_buf: str
    cell_clk: str
    cell_macro: str
    cell_fixed: str
    blockage_fill: str
    region_edge: str
    cts_color: str
    drc_color: str
    crit_color: str
    # Metal layers M1..M6
    metal_colors: tuple[str, ...]
    via_color: str
    # Matplotlib style tokens
    mpl_bg: str
    mpl_panel: str
    mpl_grid: str
    mpl_fg: str


OBSIDIAN = ThemePalette(
    name="obsidian",
    is_dark=True,
    # Cadence Innovus / Virtuoso neutral gunmetal workstation palette
    bg_app="#14161A",
    bg_canvas="#0E1115",
    bg_panel="#1B1F24",
    bg_elevated="#232830",
    bg_input="#13161A",
    bg_hover="#2B313B",
    bg_selected="#1E3A56",
    border="#2E3540",
    border_strong="#404A59",
    text_primary="#E3E8EE",
    text_secondary="#9DA8B6",
    text_muted="#6E7A89",
    accent="#4A9BE8",       # Cadence steel blue
    accent_soft="#1B324A",
    indigo="#7E8CE0",
    emerald="#2BB673",      # Quartus status green
    amber="#D99B26",        # Foundry amber warning/macro
    rose="#E05263",         # Signoff violation coral
    cyan="#39B8B2",
    die_fill="#12161B",
    die_edge="#5B6675",
    core_edge="#4A9BE8",
    row_even="#171C23",
    row_odd="#14181E",
    cell_comb="#4E9AF1",
    cell_seq="#8E7CE6",
    cell_buf="#34B77B",
    cell_clk="#2BB5B8",
    cell_macro="#313946",
    cell_fixed="#D99B26",
    blockage_fill="#6E232B",
    region_edge="#9C7AD9",
    cts_color="#2BB5B8",
    drc_color="#E05263",
    crit_color="#FF6B6B",
    # Classic Virtuoso/Innovus metal stack colors (M1..M6)
    metal_colors=("#4E9AF1", "#E05D76", "#34B77B", "#E6AD3E", "#9C7AD9", "#2BB5B8"),
    via_color="#DCE2E8",
    mpl_bg="#0E1115",
    mpl_panel="#1B1F24",
    mpl_grid="#2A313C",
    mpl_fg="#CFD6DF",
)

DRAFTING = ThemePalette(
    name="drafting",
    is_dark=False,
    # Intel Quartus Prime classic light workstation palette
    bg_app="#E6EAF0",
    bg_canvas="#F7F9FC",
    bg_panel="#FFFFFF",
    bg_elevated="#EFF2F6",
    bg_input="#FFFFFF",
    bg_hover="#E1E7EF",
    bg_selected="#D5E6F5",
    border="#C7D0DC",
    border_strong="#97A4B5",
    text_primary="#1B2430",
    text_secondary="#455365",
    text_muted="#69788A",
    accent="#0068B5",       # Intel Quartus Blue
    accent_soft="#DCEBF7",
    indigo="#4B56C0",
    emerald="#1A8F59",
    amber="#C27D0E",
    rose="#C93B4B",
    cyan="#0D8A8A",
    die_fill="#FBFDFF",
    die_edge="#5B6777",
    core_edge="#0068B5",
    row_even="#EEF2F7",
    row_odd="#F8FAFD",
    cell_comb="#1E73BE",
    cell_seq="#5A52C4",
    cell_buf="#1A8F59",
    cell_clk="#0E8C88",
    cell_macro="#3D4858",
    cell_fixed="#C27D0E",
    blockage_fill="#F2B8BE",
    region_edge="#7B52AB",
    cts_color="#0E8C88",
    drc_color="#C93B4B",
    crit_color="#D9303E",
    metal_colors=("#1E73BE", "#C93B58", "#1A8F59", "#C27D0E", "#7B52AB", "#0E8C88"),
    via_color="#222B38",
    mpl_bg="#F7F9FC",
    mpl_panel="#FFFFFF",
    mpl_grid="#DCE2EA",
    mpl_fg="#233040",
)

THEMES: dict[str, ThemePalette] = {
    "obsidian": OBSIDIAN,
    "drafting": DRAFTING,
    "dark": OBSIDIAN,
    "light": DRAFTING,
}


def get_palette(name: str = "obsidian") -> ThemePalette:
    return THEMES.get(name.lower(), OBSIDIAN)


def metal_qcolor(palette: ThemePalette, layer_idx: int, alpha: int = 230) -> QColor:
    c = QColor(palette.metal_colors[layer_idx % len(palette.metal_colors)])
    c.setAlpha(alpha)
    return c


def ui_font(size: int = 9, bold: bool = False) -> QFont:
    ensure_app_fonts()
    f = QFont(_UI_FAMILY)
    f.setPointSize(size)
    f.setBold(bold)
    return f


def mono_font(size: int = 9, bold: bool = False) -> QFont:
    ensure_app_fonts()
    f = QFont(_MONO_FAMILY)
    f.setPointSize(size)
    f.setBold(bold)
    f.setStyleHint(QFont.StyleHint.Monospace)
    return f


def badge_style(kind: str, palette: ThemePalette) -> str:
    """Return crisp industrial inline pill CSS for semantic provenance/severity badges."""
    k = kind.upper()
    if k in ("AUTO", "AUTONOMOUS", "OK", "PASS", "DONE"):
        fg, bg, bd = palette.emerald, ("rgba(43,182,115,0.14)" if palette.is_dark else "rgba(26,143,89,0.11)"), palette.emerald
    elif k in ("EXT", "EXTERNAL", "WARN", "WARNING"):
        fg, bg, bd = palette.amber, ("rgba(217,155,38,0.15)" if palette.is_dark else "rgba(194,125,14,0.11)"), palette.amber
    elif k in ("ERR", "ERROR", "FAIL", "VIOL"):
        fg, bg, bd = palette.rose, ("rgba(224,82,99,0.16)" if palette.is_dark else "rgba(201,59,75,0.11)"), palette.rose
    elif k in ("RUNNING", "ACTIVE", "GPU"):
        fg, bg, bd = palette.accent, ("rgba(74,155,232,0.16)" if palette.is_dark else "rgba(0,104,181,0.11)"), palette.accent
    else:
        fg, bg, bd = palette.text_secondary, palette.bg_elevated, palette.border_strong
    return (
        f"QLabel {{ color: {fg}; background-color: {bg}; border: 1px solid {bd}; "
        f"border-radius: 2px; padding: 1px 5px; font-family: '{_MONO_FAMILY}', 'Consolas', monospace; "
        f"font-size: 9.5px; font-weight: 700; letter-spacing: 0.3px; }}"
    )


def build_qss(p: ThemePalette) -> str:
    """Build cohesive precision CAD desktop QSS stylesheet."""
    return f"""
/* ==== Global Window & Typography ==== */
QWidget {{
    background-color: {p.bg_panel};
    color: {p.text_primary};
    font-family: "{_UI_FAMILY}", "Segoe UI", "Microsoft YaHei UI", sans-serif;
    font-size: 12px;
    selection-background-color: {p.bg_selected};
    selection-color: {p.text_primary};
}}
QMainWindow {{
    background-color: {p.bg_app};
}}
QMainWindow::separator {{
    background-color: {p.border};
    width: 1px;
    height: 1px;
}}
QMainWindow::separator:hover {{
    background-color: {p.accent};
}}

/* ==== Menu & Toolbars ==== */
QMenuBar {{
    background-color: {p.bg_app};
    color: {p.text_primary};
    border-bottom: 1px solid {p.border};
    padding: 2px 6px;
    spacing: 2px;
}}
QMenuBar::item {{
    background: transparent;
    padding: 4px 10px;
    border-radius: 4px;
}}
QMenuBar::item:selected {{
    background-color: {p.bg_hover};
    color: {p.accent};
}}
QMenu {{
    background-color: {p.bg_elevated};
    border: 1px solid {p.border_strong};
    border-radius: 6px;
    padding: 4px;
}}
QMenu::item {{
    padding: 5px 24px 5px 12px;
    border-radius: 4px;
}}
QMenu::item:selected {{
    background-color: {p.bg_selected};
    color: {p.accent};
}}
QMenu::separator {{
    height: 1px;
    background: {p.border};
    margin: 4px 8px;
}}
QToolBar {{
    background-color: {p.bg_panel};
    border: none;
    border-bottom: 1px solid {p.border};
    padding: 3px 8px;
    spacing: 4px;
}}
QToolBar::separator {{
    background-color: {p.border};
    width: 1px;
    margin: 4px 6px;
}}
QToolButton {{
    background-color: transparent;
    color: {p.text_primary};
    border: 1px solid transparent;
    border-radius: 4px;
    padding: 4px 8px;
    font-weight: 500;
}}
QToolButton:hover {{
    background-color: {p.bg_hover};
    border-color: {p.border_strong};
}}
QToolButton:pressed, QToolButton:checked {{
    background-color: {p.accent_soft};
    border-color: {p.accent};
    color: {p.accent};
}}

/* ==== Dock Widgets (Quartus / Innovus Chrome) ==== */
QDockWidget {{
    titlebar-close-icon: none;
    font-weight: 600;
    color: {p.text_primary};
    border: 1px solid {p.border};
}}
QDockWidget::title {{
    background-color: {p.bg_elevated};
    border-top: 1px solid {p.border_strong};
    border-bottom: 1px solid {p.border};
    padding: 5px 10px;
    text-align: left;
    font-size: 11px;
    font-weight: 700;
    letter-spacing: 0.4px;
    color: {p.text_primary};
}}
QDockWidget::close-button, QDockWidget::float-button {{
    border: none;
    background: transparent;
    padding: 2px;
    border-radius: 2px;
}}
QDockWidget::close-button:hover, QDockWidget::float-button:hover {{
    background: {p.bg_hover};
}}

/* ==== Tab Widgets (Compact, Zero-Truncation) ==== */
QTabWidget::pane {{
    border: 1px solid {p.border};
    background-color: {p.bg_canvas};
    top: -1px;
}}
QTabBar::tab {{
    background-color: {p.bg_panel};
    color: {p.text_secondary};
    border: 1px solid transparent;
    border-top: 2px solid transparent;
    padding: 6px 12px;
    margin-right: 1px;
    font-weight: 600;
    font-size: 11px;
}}
QTabBar::tab:bottom {{
    padding: 5px 8px;
    font-size: 11px;
    min-width: 0px;
    border-top: none;
    border-bottom: 2px solid transparent;
}}
QTabBar::tab:hover {{
    background-color: {p.bg_hover};
    color: {p.text_primary};
}}
QTabBar::tab:selected {{
    background-color: {p.bg_canvas};
    color: {p.text_primary};
    border-color: {p.border};
    border-top: 2px solid {p.accent};
    border-bottom: 1px solid {p.bg_canvas};
}}
QTabBar::tab:bottom:selected {{
    background-color: {p.bg_panel};
    color: {p.accent};
    border-color: {p.border};
    border-top: 1px solid {p.bg_panel};
    border-bottom: 2px solid {p.accent};
}}

/* ==== Push Buttons ==== */
QPushButton {{
    background-color: {p.bg_elevated};
    color: {p.text_primary};
    border: 1px solid {p.border_strong};
    border-radius: 4px;
    padding: 5px 12px;
    font-weight: 600;
    min-height: 20px;
}}
QPushButton:hover {{
    background-color: {p.bg_hover};
    border-color: {p.accent};
    color: {p.accent};
}}
QPushButton:pressed {{
    background-color: {p.accent_soft};
}}
QPushButton:disabled {{
    color: {p.text_muted};
    border-color: {p.border};
    background-color: {p.bg_panel};
}}
QPushButton[accent="true"] {{
    background-color: {"#2F7AC9" if p.is_dark else "#0068B5"};
    color: #FFFFFF;
    border: 1px solid {"#4A9BE8" if p.is_dark else "#005596"};
    border-radius: 3px;
    font-weight: 700;
}}
QPushButton[accent="true"]:hover {{
    background-color: {"#3D8CE0" if p.is_dark else "#005596"};
    color: #FFFFFF;
    border-color: {"#6EB4F5" if p.is_dark else "#004478"};
}}
QPushButton[danger="true"] {{
    border-color: {p.rose};
    color: {p.rose};
}}
QPushButton[danger="true"]:hover {{
    background-color: {p.rose};
    color: #FFFFFF;
}}
QPushButton[flatChip="true"] {{
    background-color: transparent;
    border: 1px solid {p.border};
    border-radius: 3px;
    padding: 2px 7px;
    font-size: 11px;
    font-weight: 600;
}}
QPushButton[flatChip="true"]:checked {{
    background-color: {p.accent_soft};
    border-color: {p.accent};
    color: {p.accent};
}}

/* ==== Inputs & Controls ==== */
QLineEdit, QTextEdit, QPlainTextEdit, QSpinBox, QDoubleSpinBox, QComboBox {{
    background-color: {p.bg_input};
    color: {p.text_primary};
    border: 1px solid {p.border_strong};
    border-radius: 4px;
    padding: 4px 7px;
    min-height: 18px;
}}
QLineEdit:focus, QTextEdit:focus, QPlainTextEdit:focus,
QSpinBox:focus, QDoubleSpinBox:focus, QComboBox:focus {{
    border-color: {p.accent};
}}
QComboBox::drop-down {{
    border: none;
    width: 18px;
}}
QComboBox QAbstractItemView {{
    background-color: {p.bg_elevated};
    border: 1px solid {p.border_strong};
    selection-background-color: {p.bg_selected};
    selection-color: {p.accent};
}}
QCheckBox {{
    spacing: 6px;
}}
QCheckBox::indicator {{
    width: 14px;
    height: 14px;
    border-radius: 3px;
    border: 1px solid {p.border_strong};
    background-color: {p.bg_input};
}}
QCheckBox::indicator:checked {{
    background-color: {p.accent};
    border-color: {p.accent};
}}

/* ==== Sliders ==== */
QSlider::groove:horizontal {{
    border: none;
    height: 4px;
    background: {p.border_strong};
    border-radius: 2px;
}}
QSlider::sub-page:horizontal {{
    background: {p.accent};
    border-radius: 2px;
}}
QSlider::handle:horizontal {{
    background: {p.text_primary};
    border: 2px solid {p.accent};
    width: 12px;
    height: 12px;
    margin: -5px 0;
    border-radius: 7px;
}}

/* ==== Tables, Trees & Lists ==== */
QTableWidget, QTreeWidget, QListWidget, QTableView, QTreeView {{
    background-color: {p.bg_input};
    alternate-background-color: {p.bg_panel};
    color: {p.text_primary};
    border: 1px solid {p.border};
    border-radius: 4px;
    gridline-color: {p.border};
    outline: none;
}}
QHeaderView::section {{
    background-color: {p.bg_elevated};
    color: {p.text_secondary};
    border: none;
    border-right: 1px solid {p.border};
    border-bottom: 1px solid {p.border_strong};
    padding: 5px 8px;
    font-size: 11px;
    font-weight: 700;
}}
QTreeWidget::item, QListWidget::item, QTableWidget::item {{
    padding: 2px 4px;
}}
QTreeWidget::item:selected, QListWidget::item:selected, QTableWidget::item:selected {{
    background-color: {p.bg_selected};
    color: {p.accent};
}}
QTreeWidget::item:hover, QListWidget::item:hover {{
    background-color: {p.bg_hover};
}}

/* ==== Progress Bars ==== */
QProgressBar {{
    background-color: {p.bg_input};
    border: 1px solid {p.border_strong};
    border-radius: 2px;
    height: 15px;
    text-align: center;
    font-family: "{_MONO_FAMILY}", "Consolas", monospace;
    font-size: 10px;
    font-weight: 600;
    color: {p.text_primary};
}}
QProgressBar::chunk {{
    background-color: {"#2F7AC9" if p.is_dark else "#0068B5"};
    border-radius: 1px;
}}

/* ==== Group Boxes & Frames ==== */
QGroupBox {{
    border: 1px solid {p.border};
    border-radius: 5px;
    margin-top: 10px;
    padding: 8px 6px 6px 6px;
    font-weight: 700;
    color: {p.text_secondary};
    font-size: 11px;
}}
QGroupBox::title {{
    subcontrol-origin: margin;
    subcontrol-position: top left;
    left: 8px;
    padding: 0 5px;
    background-color: {p.bg_panel};
}}
QFrame[card="true"] {{
    background-color: {p.bg_elevated};
    border: 1px solid {p.border};
    border-radius: 6px;
}}

/* ==== Scrollbars ==== */
QScrollBar:vertical {{
    background: transparent;
    width: 8px;
    margin: 0;
}}
QScrollBar::handle:vertical {{
    background: {p.border_strong};
    border-radius: 4px;
    min-height: 24px;
}}
QScrollBar::handle:vertical:hover {{
    background: {p.accent};
}}
QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical {{
    height: 0;
}}
QScrollBar:horizontal {{
    background: transparent;
    height: 8px;
    margin: 0;
}}
QScrollBar::handle:horizontal {{
    background: {p.border_strong};
    border-radius: 4px;
    min-width: 24px;
}}
QScrollBar::handle:horizontal:hover {{
    background: {p.accent};
}}
QScrollBar::add-line:horizontal, QScrollBar::sub-line:horizontal {{
    width: 0;
}}

/* ==== Status Bar (Cadence Innovus Segmented Style) ==== */
QStatusBar {{
    background-color: {p.bg_elevated};
    border-top: 1px solid {p.border_strong};
    color: {p.text_secondary};
    font-family: "{_MONO_FAMILY}", "Consolas", monospace;
    font-size: 10.5px;
    min-height: 22px;
}}
QStatusBar::item {{
    border: none;
    border-right: 1px solid {p.border};
    padding: 0 4px;
}}
QSplitter::handle {{
    background-color: {p.border};
}}
QSplitter::handle:hover {{
    background-color: {p.accent};
}}
QToolTip {{
    background-color: {p.bg_elevated};
    color: {p.text_primary};
    border: 1px solid {p.accent};
    border-radius: 4px;
    padding: 4px 8px;
    font-size: 11px;
}}
"""
