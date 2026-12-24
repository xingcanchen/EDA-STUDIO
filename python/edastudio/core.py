"""EDA STUDIO Python wrapper around the C++20 `_edastudio_core` engine."""

from __future__ import annotations

import ctypes
import hashlib
import importlib
import json
import os
import subprocess
import sys
from pathlib import Path
from typing import Any, Dict, List, Optional, Sequence

__version__ = "1.0.1"
VERSION = __version__

PROJECT_ROOT = Path(__file__).resolve().parents[2]
PDK_DIR = PROJECT_ROOT / "pdks" / "nangate45"
EXAMPLES_DIR = PROJECT_ROOT / "examples"

_core = None
CORE_IMPORT_ERROR: Optional[str] = None
try:
    _core = importlib.import_module(f"{__package__}._edastudio_core")
    HAS_CORE = True
except Exception as exc:  # pragma: no cover - hit only before native build
    HAS_CORE = False
    CORE_IMPORT_ERROR = f"{type(exc).__name__}: {exc}"


_EXPORTED_CORE_NAMES: List[str] = []
if HAS_CORE and _core is not None:
    for _name in dir(_core):
        if _name.startswith("_"):
            continue
        globals()[_name] = getattr(_core, _name)
        _EXPORTED_CORE_NAMES.append(_name)


def require_core() -> Any:
    """Return the compiled `_edastudio_core` module or raise a clear error."""
    if not HAS_CORE or _core is None:
        raise ImportError(
            "Native C++ engine `_edastudio_core` is not built or failed to load "
            f"({CORE_IMPORT_ERROR}). Run `powershell -ExecutionPolicy Bypass -File build.ps1` "
            f"from `{PROJECT_ROOT}` to compile it."
        )
    return _core


def get_core_info() -> Dict[str, Any]:
    """Return runtime metadata about the C++ core engine."""
    if not HAS_CORE or _core is None:
        return {
            "available": False,
            "version": None,
            "omp_max_threads": 0,
            "error": CORE_IMPORT_ERROR,
        }
    return {
        "available": True,
        "version": getattr(_core, "__version__", __version__),
        "omp_max_threads": int(_core.omp_max_threads()) if hasattr(_core, "omp_max_threads") else 1,
        "invalid_id": int(getattr(_core, "INVALID_ID", 0xFFFFFFFF)),
        "error": None,
    }


def get_nangate45_files(
    pdk_dir: Optional[str | Path] = None,
    include_sram: bool = True,
) -> Dict[str, List[Path]]:
    """Locate Nangate45 tech LEF, macro LEF, SRAM LEF, and Liberty files."""
    base = Path(pdk_dir) if pdk_dir is not None else PDK_DIR
    lef_dir = base / "lef"
    lib_dir = base / "lib"

    tech_lefs = sorted(lef_dir.glob("*.tech.lef")) if lef_dir.is_dir() else []
    macro_lefs = sorted(lef_dir.glob("*.macro.lef")) if lef_dir.is_dir() else []
    sram_lefs = sorted(lef_dir.glob("fakeram45_*.lef")) if (include_sram and lef_dir.is_dir()) else []

    std_libs: List[Path] = []
    sram_libs: List[Path] = []
    if lib_dir.is_dir():
        for lib_path in sorted(lib_dir.glob("*.lib")):
            if lib_path.name.startswith("fakeram45_"):
                if include_sram:
                    sram_libs.append(lib_path)
            else:
                std_libs.append(lib_path)

    return {
        "base_dir": [base],
        "tech_lefs": tech_lefs,
        "macro_lefs": macro_lefs,
        "sram_lefs": sram_lefs,
        "std_libs": std_libs,
        "sram_libs": sram_libs,
    }


def get_nangate45_liberty_paths(
    pdk_dir: Optional[str | Path] = None,
    include_sram: bool = False,
) -> List[Path]:
    """Return Liberty `.lib` paths for Nangate45."""
    files = get_nangate45_files(pdk_dir=pdk_dir, include_sram=include_sram)
    return list(files["std_libs"]) + (list(files["sram_libs"]) if include_sram else [])


def load_nangate45(
    design: Any,
    pdk_dir: Optional[str | Path] = None,
    include_sram: bool = True,
    load_liberty: bool = True,
) -> Dict[str, Any]:
    """Load Nangate45 tech LEF, macro LEF, fakeram45 SRAM LEFs, and Liberty `.lib` files.

    Order:
      1. `pdks/nangate45/lef/*.tech.lef`
      2. `pdks/nangate45/lef/*.macro.lef`
      3. `pdks/nangate45/lef/fakeram45_*.lef` (if `include_sram=True`)
      4. `pdks/nangate45/lib/*.lib` (if `load_liberty=True`; SRAM libs gated by `include_sram`)
    """
    core = require_core()
    files = get_nangate45_files(pdk_dir=pdk_dir, include_sram=include_sram)
    base = files["base_dir"][0]

    loaded_files: List[str] = []
    results: List[Dict[str, Any]] = []
    total_warnings = 0
    total_errors = 0
    ok = True

    if not base.is_dir():
        return {
            "ok": False,
            "pdk_dir": str(base),
            "files_loaded": [],
            "results": [],
            "warnings": 0,
            "errors": 1,
            "cell_count": len(design.lib.cells),
            "layer_count": len(design.tech.layers),
            "site_count": len(design.tech.sites),
            "error": f"Nangate45 PDK directory not found: {base}",
            "disclaimer": "Nangate45 (PDKv1.3) is a non-manufacturable research PDK.",
        }

    lef_sequence: List[Path] = list(files["tech_lefs"]) + list(files["macro_lefs"]) + list(files["sram_lefs"])
    for path in lef_sequence:
        res = core.parse_lef(str(path), design)
        total_warnings += int(res.warnings)
        total_errors += int(res.errors)
        if not res.ok:
            ok = False
        loaded_files.append(str(path))
        results.append({
            "path": str(path),
            "format": res.format or "LEF",
            "ok": bool(res.ok),
            "warnings": int(res.warnings),
            "errors": int(res.errors),
            "messages": list(res.messages[:20]),
        })

    if load_liberty:
        lib_sequence: List[Path] = list(files["std_libs"]) + list(files["sram_libs"])
        for path in lib_sequence:
            res = core.parse_liberty(str(path), design.lib)
            total_warnings += int(res.warnings)
            total_errors += int(res.errors)
            if not res.ok:
                ok = False
            loaded_files.append(str(path))
            results.append({
                "path": str(path),
                "format": res.format or "Liberty",
                "ok": bool(res.ok),
                "warnings": int(res.warnings),
                "errors": int(res.errors),
                "messages": list(res.messages[:20]),
            })

    if len(design.tech.layers) == 0:
        design.tech.ensure_default_layers()

    if not getattr(design, "license_info", ""):
        design.license_info = "Nangate45 PDKv1.3 (Apache-2.0, non-manufacturable research library)"
    if hasattr(design, "sync_instance_sizes_from_lib") and len(design.instances) > 0:
        design.sync_instance_sizes_from_lib()

    return {
        "ok": ok and bool(lef_sequence),
        "pdk_dir": str(base),
        "files_loaded": loaded_files,
        "results": results,
        "warnings": total_warnings,
        "errors": total_errors,
        "cell_count": len(design.lib.cells),
        "layer_count": len(design.tech.layers),
        "site_count": len(design.tech.sites),
        "dbu_per_micron": int(design.tech.dbu_per_micron),
        "disclaimer": (
            "Nangate45 Open Cell Library (PDKv1.3) is provided strictly for research and "
            "education and is purposely non-manufacturable."
        ),
    }


def safe_enum(enum_cls: Any, value: Any, default: Any = None) -> Any:
    """Resolve an enum member from an enum instance, string name, or integer value."""
    if value is None:
        return default
    if isinstance(value, enum_cls):
        return value
    if isinstance(value, str):
        stripped = value.strip()
        # Exact match first
        if hasattr(enum_cls, stripped):
            return getattr(enum_cls, stripped)
        # Case-insensitive & normalized match
        norm = stripped.lower().replace("-", "").replace("_", "").replace(" ", "")
        for name in dir(enum_cls):
            if name.startswith("_"):
                continue
            if name.lower().replace("_", "") == norm:
                candidate = getattr(enum_cls, name)
                if isinstance(candidate, enum_cls):
                    return candidate
        raise ValueError(f"Unknown {enum_cls.__name__} value: {value!r}")
    return enum_cls(value)


def get_peak_rss_mb() -> float:
    """Return process peak resident set size (MiB) without requiring psutil."""
    try:
        if sys.platform == "win32":
            class _PROCESS_MEMORY_COUNTERS(ctypes.Structure):
                _fields_ = [
                    ("cb", ctypes.c_ulong),
                    ("PageFaultCount", ctypes.c_ulong),
                    ("PeakWorkingSetSize", ctypes.c_size_t),
                    ("WorkingSetSize", ctypes.c_size_t),
                    ("QuotaPeakPagedPoolUsage", ctypes.c_size_t),
                    ("QuotaPagedPoolUsage", ctypes.c_size_t),
                    ("QuotaPeakNonPagedPoolUsage", ctypes.c_size_t),
                    ("QuotaNonPagedPoolUsage", ctypes.c_size_t),
                    ("PagefileUsage", ctypes.c_size_t),
                    ("PeakPagefileUsage", ctypes.c_size_t),
                ]

            counters = _PROCESS_MEMORY_COUNTERS()
            counters.cb = ctypes.sizeof(counters)
            kernel32 = ctypes.windll.kernel32
            kernel32.GetCurrentProcess.restype = ctypes.c_void_p
            kernel32.GetCurrentProcess.argtypes = []
            handle = kernel32.GetCurrentProcess()
            fn = getattr(kernel32, "K32GetProcessMemoryInfo", None)
            if fn is None:
                fn = ctypes.windll.psapi.GetProcessMemoryInfo
            fn.restype = ctypes.c_int
            fn.argtypes = [ctypes.c_void_p, ctypes.c_void_p, ctypes.c_ulong]
            if fn(handle, ctypes.byref(counters), counters.cb):
                return round(counters.PeakWorkingSetSize / (1024.0 * 1024.0), 3)
            return 0.0
        import resource

        usage = resource.getrusage(resource.RUSAGE_SELF).ru_maxrss
        # macOS reports bytes, Linux reports KiB
        divisor = (1024.0 * 1024.0) if sys.platform == "darwin" else 1024.0
        return round(usage / divisor, 3)
    except Exception:
        return 0.0


def get_git_commit(cwd: Optional[str | Path] = None) -> str:
    """Return the current git commit SHA if available, else 'unavailable'."""
    target = str(cwd or PROJECT_ROOT)
    try:
        proc = subprocess.run(
            ["git", "rev-parse", "HEAD"],
            cwd=target,
            capture_output=True,
            text=True,
            timeout=5,
        )
        if proc.returncode == 0:
            sha = proc.stdout.strip()
            if sha:
                return sha
    except Exception:
        pass
    return "unavailable"


def sha256_bytes(data: bytes) -> str:
    """Compute SHA-256 hex digest of bytes."""
    return hashlib.sha256(data).hexdigest()


def sha256_file(path: str | Path) -> str:
    """Compute SHA-256 hex digest of a file (streams in 1 MiB chunks)."""
    p = Path(path)
    if not p.is_file():
        return ""
    h = hashlib.sha256()
    with p.open("rb") as fh:
        while True:
            chunk = fh.read(1024 * 1024)
            if not chunk:
                break
            h.update(chunk)
    return h.hexdigest()


def sha256_files(paths: Sequence[str | Path]) -> str:
    """Compute a combined deterministic SHA-256 digest across ordered input files."""
    h = hashlib.sha256()
    for item in sorted((Path(p) for p in paths), key=lambda x: str(x).replace("\\", "/").lower()):
        h.update(str(item.name).encode("utf-8"))
        h.update(b"\0")
        h.update(sha256_file(item).encode("ascii"))
        h.update(b"\n")
    return h.hexdigest()


def canonical_json_hash(obj: Any) -> str:
    """Compute deterministic SHA-256 digest of a JSON-serializable object."""
    payload = json.dumps(obj, sort_keys=True, separators=(",", ":"), default=str).encode("utf-8")
    return sha256_bytes(payload)


def ensure_dir(path: str | Path) -> Path:
    """Create directory (and parents) if missing and return Path."""
    p = Path(path)
    p.mkdir(parents=True, exist_ok=True)
    return p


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
    "safe_enum",
    "get_peak_rss_mb",
    "get_git_commit",
    "sha256_bytes",
    "sha256_file",
    "sha256_files",
    "canonical_json_hash",
    "ensure_dir",
] + _EXPORTED_CORE_NAMES
