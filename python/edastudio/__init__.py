"""EDA STUDIO — From RTL to Physical Intelligence.

Autonomous C++20 physical design engine with optional explicitly attributed
external tool integration (Yosys/ABC, Icarus Verilog, Verilator).
"""

from __future__ import annotations

from .core import (
    CORE_IMPORT_ERROR,
    EXAMPLES_DIR,
    HAS_CORE,
    PDK_DIR,
    PROJECT_ROOT,
    VERSION,
    __version__,
    get_core_info,
    get_nangate45_files,
    get_nangate45_liberty_paths,
    load_nangate45,
    require_core,
)

__all__ = [
    "__version__",
    "VERSION",
    "PROJECT_ROOT",
    "PDK_DIR",
    "EXAMPLES_DIR",
    "HAS_CORE",
    "CORE_IMPORT_ERROR",
    "require_core",
    "get_core_info",
    "get_nangate45_files",
    "get_nangate45_liberty_paths",
    "load_nangate45",
]
