"""EDA STUDIO Desktop GUI package (PySide6 + PyOpenGL + Matplotlib).

Handles Qt6 plugin discovery explicitly on paths containing commas
(such as `C:\\GPT_6,3\\...`) before any QtWidgets / QApplication import.
"""
from __future__ import annotations

import os
from pathlib import Path


def ensure_qt_plugin_path() -> str | None:
    """Explicitly register PySide6 plugin directories before QApplication init.

    Qt6 fails to auto-discover plugins when the venv directory path contains a comma.
    """
    try:
        import PySide6  # type: ignore

        pyside_dir = Path(PySide6.__file__).resolve().parent
        plugins_dir = pyside_dir / "plugins"
        platforms_dir = plugins_dir / "platforms"
        if plugins_dir.is_dir():
            os.environ.setdefault("QT_PLUGIN_PATH", str(plugins_dir))
        if platforms_dir.is_dir():
            os.environ.setdefault("QT_QPA_PLATFORM_PLUGIN_PATH", str(platforms_dir))
            return str(platforms_dir)
    except Exception:
        pass
    return None


def launch_gui(load_demo: bool = True, theme: str = "obsidian") -> int:
    """Lazy-import and launch the EDA STUDIO desktop main window."""
    ensure_qt_plugin_path()
    from .main_window import launch_gui as _launch_gui

    return _launch_gui(load_demo=load_demo, theme=theme)


def main(argv: list[str] | None = None) -> int:
    """CLI entry shim (`edastudio gui [args]`)."""
    load_demo = True
    theme = "obsidian"
    if argv:
        if "--no-demo" in argv:
            load_demo = False
        if "--light" in argv:
            theme = "drafting"
        elif "--theme" in argv:
            idx = argv.index("--theme")
            if idx + 1 < len(argv):
                theme = argv[idx + 1]
    return launch_gui(load_demo=load_demo, theme=theme)


ensure_qt_plugin_path()

__all__ = [
    "ensure_qt_plugin_path",
    "launch_gui",
    "main",
    "theme",
    "layout_viewer",
    "schematic_viewer",
    "viewer_3d",
    "timing_power_views",
    "rtl_editor",
    "flow_panel",
    "experiment_panel",
    "command_palette",
    "main_window",
]
