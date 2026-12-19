from __future__ import annotations

import os
import sys
from pathlib import Path

os.environ["QT_QPA_PLATFORM"] = "offscreen"
os.environ.setdefault("PYTHONIOENCODING", "utf-8")

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "python"))

from edastudio.gui import ensure_qt_plugin_path  # noqa: E402

ensure_qt_plugin_path()

from PySide6.QtWidgets import QApplication  # noqa: E402

from edastudio import core  # noqa: E402
from edastudio.gui.main_window import EDAStudioMainWindow  # noqa: E402

OUT = ROOT / "outputs" / "screenshots"
OUT.mkdir(parents=True, exist_ok=True)


def pump(app: QApplication, ticks: int = 10) -> None:
    for _ in range(ticks):
        app.processEvents()


def save_win(win: EDAStudioMainWindow, app: QApplication, fname: str) -> None:
    pump(app, 14)
    pix = win.grab()
    path = OUT / fname
    ok = pix.save(str(path), "PNG")
    sz = path.stat().st_size if path.exists() else 0
    print(f"  [{'OK' if ok else 'FAIL'}] {fname} ({pix.width()}x{pix.height()}, {sz:,} B)")


def main() -> int:
    app = QApplication.instance() or QApplication([])
    win = EDAStudioMainWindow()
    win.resize(1600, 960)
    win.show()
    pump(app, 10)

    win.load_demo_design()
    win.run_full_flow_sync()
    pump(app, 14)

    cv = win.layout_viewer.canvas
    hm_combo = getattr(win.layout_viewer, "_hm_combo", None)

    def set_hm(label: str) -> None:
        cv.set_heatmap_mode(label)
        if hm_combo is not None:
            idx = hm_combo.findText(label)
            if idx >= 0:
                hm_combo.blockSignals(True)
                hm_combo.setCurrentIndex(idx)
                hm_combo.blockSignals(False)
        cv.update()

    # 01: Main Obsidian IDE + 2D Layout
    win.tabs.setCurrentIndex(0)
    cv.fit_view()
    save_win(win, app, "01_main_obsidian_2d_layout.png")

    # 02-06: Heatmaps
    for mode, fname in [
        ("Density", "02_layout_heatmap_density.png"),
        ("Congestion", "03_layout_heatmap_congestion.png"),
        ("Timing Slack", "04_layout_heatmap_timing.png"),
        ("Power", "05_layout_heatmap_power.png"),
        ("IR Drop", "06_layout_heatmap_ir_drop.png"),
    ]:
        set_hm(mode)
        save_win(win, app, fname)

    set_hm("None")

    # 07: Standalone 1920x1080 2D Layout PNG export
    win.layout_viewer.export_png(str(OUT / "07_layout_export_hi_res.png"), 1920, 1080)
    print(f"  [OK] 07_layout_export_hi_res.png ({(OUT / '07_layout_export_hi_res.png').stat().st_size:,} B)")

    # 08: Interactive Gate-Level Schematic Viewer
    win.tabs.setCurrentIndex(1)
    pump(app, 12)
    win.schematic_viewer.fit_view()
    save_win(win, app, "08_schematic_viewer_gates.png")

    # 09: 3D Chip Viewer — Exploded Metal Stack
    win.tabs.setCurrentIndex(2)
    pump(app, 12)
    save_win(win, app, "09_3d_chip_exploded_stack.png")

    # 10: 3D Chip Viewer — Standalone 1600x1000 Cross-Section Slice
    win.viewer_3d.set_explode(0.86)
    win.viewer_3d.set_slice(0.72, 1.0)
    win.viewer_3d.render_to_image(str(OUT / "10_3d_chip_cross_section.png"), 1600, 1000)
    print(f"  [OK] 10_3d_chip_cross_section.png ({(OUT / '10_3d_chip_cross_section.png').stat().st_size:,} B)")
    win.viewer_3d.set_slice(1.0, 1.0)
    win.viewer_3d.set_explode(0.68)

    # 11: RTL Editor & Yosys Synthesis
    win.tabs.setCurrentIndex(3)
    rtl_sample = ROOT / "examples" / "rtl" / "small_cpu.v"
    if rtl_sample.exists():
        if hasattr(win.rtl_editor, "load_file"):
            win.rtl_editor.load_file(str(rtl_sample))
        elif hasattr(win.rtl_editor, "editor"):
            win.rtl_editor.editor.setPlainText(rtl_sample.read_text(encoding="utf-8"))
    save_win(win, app, "11_rtl_editor_yosys_synth.png")

    # 12: Timing (STA) Dashboard
    win.tabs.setCurrentIndex(4)
    save_win(win, app, "12_sta_timing_dashboard.png")

    # 13: Power & IR Drop Dashboard
    win.tabs.setCurrentIndex(5)
    save_win(win, app, "13_power_ir_dashboard.png")

    # 14: Experiments & Pareto Frontier
    win.tabs.setCurrentIndex(6)
    save_win(win, app, "14_experiments_pareto.png")

    # 15: Convergence Curves dock
    win.tabs.setCurrentIndex(0)
    if hasattr(win, "_bottom_tabs"):
        win._bottom_tabs.setCurrentIndex(1)
    save_win(win, app, "15_convergence_curves.png")

    # 16: Real Yosys+Nangate45 small_cpu Physical Layout
    cpu_dir = ROOT / "outputs" / "flagship_small_cpu"
    cands = sorted(cpu_dir.glob("design_stage_*.json"))
    if cands:
        d_cpu = core.Design.load_json(str(cands[-1]))
        win.load_design(d_cpu, fit=True)
        win.tabs.setCurrentIndex(0)
        cv.fit_view()
        save_win(win, app, "16_flagship_small_cpu_nangate45.png")

    # 17: Real PicoRV32 (10,098 Nangate45 cells!) Legalized Layout
    rv_json = ROOT / "outputs" / "flagship_picorv32" / "picorv32_placed.json"
    if rv_json.exists():
        d_rv = core.Design.load_json(str(rv_json))
        win.load_design(d_rv, fit=True)
        win.tabs.setCurrentIndex(0)
        cv.fit_view()
        save_win(win, app, "17_picorv32_10k_cells_layout.png")

    # 18: Light ("Drafting") Theme + Chinese UI
    win.load_demo_design()
    win.run_full_flow_sync()
    win.toggle_theme()
    win.toggle_language()
    win.tabs.setCurrentIndex(0)
    cv.fit_view()
    save_win(win, app, "18_light_drafting_zh_ui.png")

    # 19: Light Theme + 3D Chip Viewer
    win.tabs.setCurrentIndex(2)
    save_win(win, app, "19_light_3d_chip_viewer.png")

    # 20: Light Theme + Schematic Viewer (ZH)
    win.tabs.setCurrentIndex(1)
    win.schematic_viewer.fit_view()
    save_win(win, app, "20_light_schematic_zh.png")

    print(f"\nDone! Saved 20 screenshots to {OUT}")
    win.close()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
