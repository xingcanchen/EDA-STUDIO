"""External open-source EDA tool discovery and subprocess wrappers.

Strictly preserves honest attribution: every result returned by functions in
this module carries an explicit ``[EXTERNAL: ...]`` provenance tag and never
mutates the global system ``PATH``.
"""

from __future__ import annotations

import os
import re
import shutil
import subprocess
import tempfile
import time
from pathlib import Path
from typing import Any, Dict, List, Optional, Sequence, Tuple

DEFAULT_OSS_CAD_ROOT = Path(r"D:\eda\oss-cad-suite")
ENV_OSS_CAD_DIR = "EDA_STUDIO_OSS_CAD_DIR"


_TOOL_META: Dict[str, Dict[str, str]] = {
    "yosys": {
        "license": "ISC",
        "role": "RTL elaboration, optimization & gate-level synthesis",
        "provenance": "[EXTERNAL: Yosys]",
    },
    "yosys-abc": {
        "license": "MIT-like (UC Berkeley)",
        "role": "Technology mapping & combinational logic optimization",
        "provenance": "[EXTERNAL: ABC]",
    },
    "iverilog": {
        "license": "GPL-2.0+",
        "role": "SystemVerilog/Verilog compile & syntax verification",
        "provenance": "[EXTERNAL: Icarus Verilog]",
    },
    "vvp": {
        "license": "GPL-2.0+",
        "role": "Event-driven RTL simulation runtime",
        "provenance": "[EXTERNAL: Icarus Verilog]",
    },
    "verilator": {
        "license": "LGPL-3.0 / Artistic-2.0",
        "role": "Static RTL linting & elaboration checks",
        "provenance": "[EXTERNAL: Verilator]",
    },
    "openroad": {
        "license": "BSD-3-Clause",
        "role": "Optional reference physical design suite (Linux/WSL2)",
        "provenance": "[EXTERNAL: OpenROAD]",
    },
    "opensta": {
        "license": "BSD-3-Clause",
        "role": "Optional reference static timing engine (Linux/WSL2)",
        "provenance": "[EXTERNAL: OpenSTA]",
    },
    "klayout": {
        "license": "GPL-3.0",
        "role": "Optional external GDSII layout viewer",
        "provenance": "[EXTERNAL: KLayout]",
    },
}


def _resolve_oss_cad_paths(oss_cad_dir: Optional[str | Path] = None) -> Tuple[Optional[Path], Optional[Path], str]:
    """Return ``(bin_dir, suite_root, source_label)`` without mutating global PATH."""
    candidates: List[Tuple[Path, str]] = []
    if oss_cad_dir:
        candidates.append((Path(oss_cad_dir), "explicit_arg"))
    env_val = os.environ.get(ENV_OSS_CAD_DIR, "").strip()
    if env_val:
        candidates.append((Path(env_val), "env_override"))
    candidates.append((DEFAULT_OSS_CAD_ROOT / "bin", "oss_cad_suite"))

    for cand, label in candidates:
        if not cand.exists():
            continue
        if cand.name.lower() == "bin" and cand.is_dir():
            return cand, cand.parent, label
        bin_sub = cand / "bin"
        if bin_sub.is_dir():
            return bin_sub, cand, label
        if cand.is_dir():
            return cand, cand.parent if (cand.parent / "lib").is_dir() else cand, label
    return None, None, "not_found"


def _build_tool_env(suite_root: Optional[Path] = None, bin_dir: Optional[Path] = None) -> Dict[str, str]:
    """Create a subprocess-local environment dict with OSS CAD Suite DLL paths."""
    env = os.environ.copy()
    prepend: List[str] = []
    if bin_dir is not None and bin_dir.is_dir():
        prepend.append(str(bin_dir))
    if suite_root is not None:
        s_bin = suite_root / "bin"
        s_lib = suite_root / "lib"
        if s_bin.is_dir() and str(s_bin) not in prepend:
            prepend.append(str(s_bin))
        if s_lib.is_dir():
            prepend.append(str(s_lib))
        verilator_root = suite_root / "share" / "verilator"
        if verilator_root.is_dir() and "VERILATOR_ROOT" not in env:
            env["VERILATOR_ROOT"] = str(verilator_root)
        env.setdefault("YOSYSHQ_ROOT", str(suite_root) + os.sep)
    if prepend:
        current_path = env.get("PATH", "")
        env["PATH"] = os.pathsep.join(prepend + ([current_path] if current_path else []))
    return env


def _find_executable(
    tool_name: str,
    oss_cad_dir: Optional[str | Path] = None,
) -> Tuple[Optional[Path], Optional[Path], Optional[Path], str]:
    """Find a tool executable.

    Returns ``(exe_path, bin_dir, suite_root, source)``.
    """
    names_by_tool: Dict[str, List[str]] = {
        "yosys": ["yosys.exe", "yosys"],
        "yosys-abc": ["yosys-abc.exe", "yosys-abc", "abc.exe", "abc"],
        "iverilog": ["iverilog.exe", "iverilog"],
        "vvp": ["vvp.exe", "vvp"],
        "verilator": ["verilator_bin.exe", "verilator.exe", "verilator"],
        "openroad": ["openroad.exe", "openroad"],
        "opensta": ["sta.exe", "opensta.exe", "sta", "opensta"],
        "klayout": ["klayout_app.exe", "klayout.exe", "klayout"],
    }
    candidates = names_by_tool.get(tool_name, [tool_name])
    bin_dir, suite_root, source = _resolve_oss_cad_paths(oss_cad_dir)

    if bin_dir is not None:
        for cand in candidates:
            full = bin_dir / cand
            if full.is_file():
                return full, bin_dir, suite_root, source

    for cand in candidates:
        found = shutil.which(cand)
        if found:
            fp = Path(found)
            parent = fp.parent
            root = parent.parent if parent.name.lower() == "bin" else parent
            return fp, parent, root, "system_path"

    return None, None, None, "not_found"


def _extract_version(tool_name: str, exe_path: Path, env: Dict[str, str], timeout: int = 15) -> Optional[str]:
    """Run a lightweight version command and return a single clean version line."""
    arg_map: Dict[str, List[str]] = {
        "yosys": ["-V"],
        "yosys-abc": ["-h"],
        "iverilog": ["-V"],
        "vvp": ["-V"],
        "verilator": ["--version"],
        "openroad": ["-version"],
        "opensta": ["-version"],
        "klayout": ["-v"],
    }
    args = [str(exe_path)] + arg_map.get(tool_name, ["--version"])
    try:
        proc = subprocess.run(
            args,
            env=env,
            capture_output=True,
            text=True,
            encoding="utf-8",
            errors="replace",
            timeout=timeout,
        )
        combined = ((proc.stdout or "") + "\n" + (proc.stderr or "")).strip()
        lines = [ln.strip() for ln in combined.splitlines() if ln.strip()]
        if not lines:
            return None
        if tool_name == "yosys-abc":
            for ln in lines:
                if "ABC" in ln:
                    return ln
        return lines[0]
    except Exception:
        return None


def probe_tools(oss_cad_dir: Optional[str | Path] = None, timeout: int = 15) -> Dict[str, Dict[str, Any]]:
    """Probe availability, paths, versions, licenses, and roles of external EDA tools."""
    results: Dict[str, Dict[str, Any]] = {}
    for tool_name, meta in _TOOL_META.items():
        exe_path, bin_dir, suite_root, source = _find_executable(tool_name, oss_cad_dir=oss_cad_dir)
        installed = exe_path is not None
        version: Optional[str] = None
        note = ""
        if installed and exe_path is not None:
            env = _build_tool_env(suite_root=suite_root, bin_dir=bin_dir)
            version = _extract_version(tool_name, exe_path, env, timeout=timeout)
            if version is None:
                note = "Executable found, but version query produced no output."
        else:
            if tool_name in ("openroad", "opensta"):
                note = "Not installed natively on Windows (requires Linux/WSL2 build); autonomous solver/reference checks used."
            elif tool_name == "klayout":
                note = "Not installed; EDA STUDIO provides autonomous binary GDSII writer/inspector and SVG viewer."
            else:
                note = f"Not found in {ENV_OSS_CAD_DIR}, {DEFAULT_OSS_CAD_ROOT / 'bin'}, or PATH."

        results[tool_name] = {
            "name": tool_name,
            "installed": installed,
            "path": str(exe_path) if exe_path is not None else None,
            "version": version,
            "license": meta["license"],
            "role": meta["role"],
            "provenance": meta["provenance"],
            "source": source,
            "note": note,
        }
    return results


def get_installed_tool_versions(oss_cad_dir: Optional[str | Path] = None) -> Dict[str, str]:
    """Return compact mapping of tool name -> version string (or 'not_installed')."""
    probed = probe_tools(oss_cad_dir=oss_cad_dir)
    return {
        name: (info["version"] if info["installed"] and info["version"] else ("installed" if info["installed"] else "not_installed"))
        for name, info in probed.items()
    }


def _yosys_quote(path: str | Path) -> str:
    """Format a filesystem path safely for Yosys `.ys` scripts (handles commas & spaces)."""
    posix = str(Path(path).resolve()).replace("\\", "/")
    escaped = posix.replace('"', '\\"')
    return f'"{escaped}"'


def _parse_yosys_stat(stdout_text: str) -> Dict[str, Any]:
    """Parse cell count, wire count, chip area, and cell breakdown from Yosys `stat` output.

    Supports both classic Yosys (`Number of cells: 13`) and Yosys 0.72+ tabular
    output (`13   27.664 cells` followed by `1    1.064   AND2_X1`).
    """
    cell_count: Optional[int] = None
    wire_count: Optional[int] = None
    port_count: Optional[int] = None
    area_um2: Optional[float] = None
    cell_breakdown: Dict[str, int] = {}

    # 1. Classic Yosys format
    for m in re.finditer(r"Number of cells:\s+(\d+)", stdout_text):
        cell_count = int(m.group(1))
    for m in re.finditer(r"Number of wires:\s+(\d+)", stdout_text):
        wire_count = int(m.group(1))
    for m in re.finditer(r"Number of public wires:\s+(\d+)", stdout_text):
        port_count = int(m.group(1))

    # 2. Yosys 0.72+ tabular format (with optional area column; prefer last summary block)
    last_tabular_idx = -1
    for m in re.finditer(r"^\s*(\d+)(?:\s+(?:[0-9.eE+-]+|-))?\s+cells\s*$", stdout_text, re.MULTILINE):
        cell_count = int(m.group(1))
        last_tabular_idx = m.end()
    for m in re.finditer(r"^\s*(\d+)(?:\s+(?:[0-9.eE+-]+|-))?\s+wires\s*$", stdout_text, re.MULTILINE):
        wire_count = int(m.group(1))
    for m in re.finditer(r"^\s*(\d+)(?:\s+(?:[0-9.eE+-]+|-))?\s+ports\s*$", stdout_text, re.MULTILINE):
        port_count = int(m.group(1))

    # Matches both "Chip area for module '\top': 123.456" and "Chip area for top module '\top': 123.456"
    for m in re.finditer(r"Chip area for (?:top )?module\s+[^:]+:\s+([0-9]+(?:\.[0-9]+)?(?:[eE][+-]?[0-9]+)?)", stdout_text):
        area_um2 = float(m.group(1))

    # Extract per-cell counts from Yosys 0.72+ tabular section if present.
    if last_tabular_idx != -1:
        for line in stdout_text[last_tabular_idx:].splitlines():
            if not line.strip():
                if cell_breakdown:
                    break
                continue
            tm = re.match(r"^\s*(\d+)(?:\s+(?:[0-9.eE+-]+|-))?\s{2,}([A-Za-z0-9_$\.\\]+)\s*$", line)
            if tm:
                cell_breakdown[tm.group(2)] = int(tm.group(1))
            elif cell_breakdown:
                break
    else:
        idx = stdout_text.rfind("Number of cells:")
        if idx != -1:
            for line in stdout_text[idx:].splitlines()[1:]:
                if not line.strip():
                    break
                cm = re.match(r"^\s{2,}([A-Za-z0-9_$\.\\]+)\s+(\d+)\s*$", line)
                if cm:
                    cell_breakdown[cm.group(1)] = int(cm.group(2))

    return {
        "cell_count": cell_count,
        "wire_count": wire_count,
        "port_count": port_count,
        "area_um2": area_um2,
        "cell_breakdown": cell_breakdown,
    }


def synthesize_rtl_yosys(
    rtl_files: Sequence[str | Path] | str | Path,
    top_module: str,
    liberty_path: Optional[str | Path] = None,
    out_json: Optional[str | Path] = None,
    out_verilog: Optional[str | Path] = None,
    log_path: Optional[str | Path] = None,
    flatten: bool = True,
    extra_verilog_args: Optional[Sequence[str]] = None,
    oss_cad_dir: Optional[str | Path] = None,
    timeout: int = 300,
) -> Dict[str, Any]:
    """Synthesize Verilog RTL using external Yosys + ABC (`[EXTERNAL: Yosys/ABC]`).

    If ``liberty_path`` is missing or None, gracefully falls back to generic
    Yosys ``techmap`` and reports ``used_liberty=False``.
    """
    t0 = time.perf_counter()
    if isinstance(rtl_files, (str, Path)):
        rtl_list = [Path(rtl_files)]
    else:
        rtl_list = [Path(p) for p in rtl_files]

    base_result: Dict[str, Any] = {
        "ok": False,
        "tool_version": None,
        "stdout_log": "",
        "stderr_log": "",
        "cell_count": 0,
        "wire_count": 0,
        "area_um2": 0.0,
        "cell_breakdown": {},
        "used_liberty": False,
        "liberty_path": str(liberty_path) if liberty_path else None,
        "out_json": str(out_json) if out_json else None,
        "out_verilog": str(out_verilog) if out_verilog else None,
        "script_path": None,
        "log_path": str(log_path) if log_path else None,
        "runtime_ms": 0.0,
        "command": [],
        "exit_code": -1,
        "provenance": "[EXTERNAL: Yosys/ABC]",
        "error": None,
        "note": "",
    }

    if not rtl_list:
        base_result["error"] = "No RTL input files provided."
        return base_result
    missing = [str(p) for p in rtl_list if not p.is_file()]
    if missing:
        base_result["error"] = f"Missing RTL input file(s): {', '.join(missing)}"
        return base_result
    if not top_module or not top_module.strip():
        base_result["error"] = "top_module must be non-empty."
        return base_result

    exe_path, bin_dir, suite_root, _ = _find_executable("yosys", oss_cad_dir=oss_cad_dir)
    if exe_path is None:
        base_result["error"] = "Yosys executable not found (checked EDA_STUDIO_OSS_CAD_DIR, D:\\eda\\oss-cad-suite\\bin, PATH)."
        return base_result

    env = _build_tool_env(suite_root=suite_root, bin_dir=bin_dir)
    tool_version = _extract_version("yosys", exe_path, env)
    base_result["tool_version"] = tool_version

    lib_path_obj: Optional[Path] = Path(liberty_path) if liberty_path else None
    use_liberty = bool(lib_path_obj is not None and lib_path_obj.is_file())
    if lib_path_obj is not None and not use_liberty:
        base_result["note"] = f"Liberty file not found ({lib_path_obj}); falling back to generic Yosys techmap."
    elif lib_path_obj is None:
        base_result["note"] = "No Liberty file supplied; running generic Yosys techmap."

    # Determine output directories safely.
    if out_json:
        Path(out_json).resolve().parent.mkdir(parents=True, exist_ok=True)
    if out_verilog:
        Path(out_verilog).resolve().parent.mkdir(parents=True, exist_ok=True)
    if log_path:
        Path(log_path).resolve().parent.mkdir(parents=True, exist_ok=True)

    # Build Yosys synthesis script.
    read_flags = list(extra_verilog_args or [])
    read_cmd_parts = ["read_verilog"] + read_flags + [_yosys_quote(p) for p in rtl_list]
    lines: List[str] = [
        " ".join(read_cmd_parts),
        f"hierarchy -check -top {top_module.strip()}",
        "proc",
        "opt",
        "fsm",
        "opt",
        "memory",
        "opt",
    ]
    if flatten:
        lines.append("flatten")
    lines.extend(["techmap", "opt"])

    if use_liberty and lib_path_obj is not None:
        qlib = _yosys_quote(lib_path_obj)
        lines.extend([
            f"dfflibmap -liberty {qlib}",
            f"abc -liberty {qlib}",
            "clean",
            "opt_clean -purge",
            f"stat -liberty {qlib}",
        ])
    else:
        lines.extend([
            "clean",
            "opt_clean -purge",
            "stat",
        ])

    if out_json:
        lines.append(f"write_json {_yosys_quote(out_json)}")
    if out_verilog:
        lines.append(f"write_verilog -noattr {_yosys_quote(out_verilog)}")

    script_text = "\n".join(lines) + "\n"
    temp_dir: Optional[tempfile.TemporaryDirectory[str]] = None
    stage_dir: Optional[tempfile.TemporaryDirectory[str]] = None
    junction: Optional[Path] = None
    if out_json:
        script_path = Path(out_json).resolve().parent / f"{top_module.strip()}_synth.ys"
    elif out_verilog:
        script_path = Path(out_verilog).resolve().parent / f"{top_module.strip()}_synth.ys"
    else:
        temp_dir = tempfile.TemporaryDirectory(prefix="edastudio_yosys_")
        script_path = Path(temp_dir.name) / f"{top_module.strip()}_synth.ys"

    try:
        script_path.write_text(script_text, encoding="utf-8")
        cmd = [str(exe_path), "-s", str(script_path)]
        base_result["script_path"] = str(script_path)
        base_result["command"] = cmd

        # Yosys on Windows cannot open non-ASCII paths (e.g. Chinese folder or user names).
        # In that case run it inside a scratch folder and refer to every file by a plain relative name.
        run_cwd: Optional[str] = None
        moves: List[Tuple[Path, Path]] = []
        involved = [*rtl_list, script_path, Path(tempfile.gettempdir()), exe_path]
        involved += [Path(p) for p in (lib_path_obj if use_liberty else None, out_json, out_verilog) if p]
        if os.name == "nt" and not all(str(Path(p).resolve()).isascii() for p in involved):
            ascii_bases = [
                str(b) for b in (tempfile.gettempdir(), os.environ.get("PUBLIC"), os.environ.get("ProgramData"))
                if b and str(b).isascii() and os.access(b, os.W_OK)
            ]
            stage_dir = tempfile.TemporaryDirectory(prefix="edastudio_yosys_", dir=ascii_bases[0] if ascii_bases else None)
            stage = Path(stage_dir.name)
            staged = script_text
            for i, src in enumerate(rtl_list):
                shutil.copyfile(src, stage / f"in{i}{src.suffix}")
                staged = staged.replace(_yosys_quote(src), f"in{i}{src.suffix}")
            if use_liberty and lib_path_obj is not None:
                shutil.copyfile(lib_path_obj, stage / "cells.lib")
                staged = staged.replace(_yosys_quote(lib_path_obj), "cells.lib")
            for dst, name in ((out_json, "out.json"), (out_verilog, "out.v")):
                if dst:
                    staged = staged.replace(_yosys_quote(dst), name)
                    moves.append((stage / name, Path(dst).resolve()))
            (stage / "run.ys").write_text(staged, encoding="utf-8")
            run_exe = Path(exe_path)
            if not str(run_exe).isascii() and suite_root is not None:
                # Yosys also has to find its own share/ folder: reach it through a short-lived ASCII junction.
                import _winapi

                for base in ascii_bases:
                    link = Path(base) / f"edastudio_tools_{os.getpid()}_{time.time_ns()}"
                    try:
                        _winapi.CreateJunction(str(suite_root), str(link))
                    except OSError:
                        continue
                    junction = link
                    run_exe = link / run_exe.relative_to(suite_root)
                    env = _build_tool_env(suite_root=link, bin_dir=link / "bin")
                    env["YOSYSHQ_ROOT"] = str(link) + os.sep
                    break
            cmd = [str(run_exe), "-s", "run.ys"]
            base_result["command"] = cmd
            run_cwd = str(stage)
            env.update({k: str(stage) for k in ("TEMP", "TMP", "TMPDIR")})

        proc = subprocess.run(
            cmd,
            env=env,
            cwd=run_cwd,
            capture_output=True,
            text=True,
            encoding="utf-8",
            errors="replace",
            timeout=timeout,
        )
        for produced, dst in moves:
            if produced.is_file():
                shutil.move(str(produced), str(dst))
        runtime_ms = (time.perf_counter() - t0) * 1000.0
        stdout_log = proc.stdout or ""
        stderr_log = proc.stderr or ""
        stats = _parse_yosys_stat(stdout_log)

        if log_path:
            full_log = (
                f"# Command: {' '.join(cmd)}\n"
                f"# Tool: {tool_version or 'unknown'}\n"
                f"# Provenance: [EXTERNAL: Yosys/ABC]\n"
                f"# Exit code: {proc.returncode}\n"
                f"# Runtime (ms): {runtime_ms:.2f}\n\n"
                f"--- SCRIPT ---\n{script_text}\n"
                f"--- STDOUT ---\n{stdout_log}\n"
                f"--- STDERR ---\n{stderr_log}\n"
            )
            Path(log_path).write_text(full_log, encoding="utf-8")

        base_result.update({
            "ok": proc.returncode == 0,
            "stdout_log": stdout_log,
            "stderr_log": stderr_log,
            "cell_count": int(stats["cell_count"] or 0),
            "wire_count": int(stats["wire_count"] or 0),
            "port_count": int(stats["port_count"] or 0),
            "area_um2": float(stats["area_um2"] or 0.0),
            "cell_breakdown": stats["cell_breakdown"],
            "used_liberty": use_liberty,
            "runtime_ms": round(runtime_ms, 3),
            "exit_code": int(proc.returncode),
            "error": None if proc.returncode == 0 else (stderr_log.strip().splitlines()[-1] if stderr_log.strip() else f"Yosys exited with code {proc.returncode}"),
        })
        if proc.returncode == 0:
            if out_json and not Path(out_json).is_file():
                base_result["ok"] = False
                base_result["error"] = f"Yosys exited 0 but did not produce JSON output: {out_json}"
            if out_verilog and not Path(out_verilog).is_file():
                base_result["ok"] = False
                base_result["error"] = f"Yosys exited 0 but did not produce Verilog output: {out_verilog}"
        return base_result
    except subprocess.TimeoutExpired:
        base_result["runtime_ms"] = round((time.perf_counter() - t0) * 1000.0, 3)
        base_result["error"] = f"Yosys synthesis timed out after {timeout}s."
        return base_result
    except Exception as exc:
        base_result["runtime_ms"] = round((time.perf_counter() - t0) * 1000.0, 3)
        base_result["error"] = f"{type(exc).__name__}: {exc}"
        return base_result
    finally:
        if junction is not None:
            try:
                os.rmdir(junction)  # removes the junction only, never the folder it points to
            except OSError:
                pass
        for td in (stage_dir, temp_dir):
            if td is not None:
                td.cleanup()


def lint_rtl_verilator(
    rtl_files: Sequence[str | Path] | str | Path,
    top_module: Optional[str] = None,
    extra_args: Optional[Sequence[str]] = None,
    oss_cad_dir: Optional[str | Path] = None,
    timeout: int = 60,
) -> Dict[str, Any]:
    """Run static RTL linting via external Verilator (`[EXTERNAL: Verilator]`)."""
    t0 = time.perf_counter()
    rtl_list = [Path(rtl_files)] if isinstance(rtl_files, (str, Path)) else [Path(p) for p in rtl_files]
    result: Dict[str, Any] = {
        "ok": False,
        "tool_version": None,
        "stdout_log": "",
        "stderr_log": "",
        "warning_count": 0,
        "error_count": 0,
        "exit_code": -1,
        "runtime_ms": 0.0,
        "command": [],
        "provenance": "[EXTERNAL: Verilator]",
        "error": None,
    }
    if not rtl_list:
        result["error"] = "No RTL input files provided."
        return result
    missing = [str(p) for p in rtl_list if not p.is_file()]
    if missing:
        result["error"] = f"Missing RTL input file(s): {', '.join(missing)}"
        return result

    exe_path, bin_dir, suite_root, _ = _find_executable("verilator", oss_cad_dir=oss_cad_dir)
    if exe_path is None:
        result["error"] = "Verilator executable not found."
        return result

    env = _build_tool_env(suite_root=suite_root, bin_dir=bin_dir)
    result["tool_version"] = _extract_version("verilator", exe_path, env)

    cmd: List[str] = [str(exe_path), "--lint-only", "-Wall"]
    if top_module:
        cmd.extend(["--top-module", top_module])
    if extra_args:
        cmd.extend(list(extra_args))
    cmd.extend(str(p.resolve()) for p in rtl_list)
    result["command"] = cmd

    try:
        proc = subprocess.run(
            cmd,
            env=env,
            capture_output=True,
            text=True,
            encoding="utf-8",
            errors="replace",
            timeout=timeout,
        )
        combined = (proc.stdout or "") + "\n" + (proc.stderr or "")
        warn_count = len(re.findall(r"%Warning", combined))
        err_count = len(re.findall(r"%Error", combined))
        result.update({
            "ok": proc.returncode == 0 and err_count == 0,
            "stdout_log": proc.stdout or "",
            "stderr_log": proc.stderr or "",
            "warning_count": warn_count,
            "error_count": err_count,
            "exit_code": int(proc.returncode),
            "runtime_ms": round((time.perf_counter() - t0) * 1000.0, 3),
            "error": None if proc.returncode == 0 else (proc.stderr.strip().splitlines()[-1] if proc.stderr.strip() else f"Verilator exited with code {proc.returncode}"),
        })
        return result
    except subprocess.TimeoutExpired:
        result["runtime_ms"] = round((time.perf_counter() - t0) * 1000.0, 3)
        result["error"] = f"Verilator timed out after {timeout}s."
        return result
    except Exception as exc:
        result["runtime_ms"] = round((time.perf_counter() - t0) * 1000.0, 3)
        result["error"] = f"{type(exc).__name__}: {exc}"
        return result


def check_rtl_iverilog(
    rtl_files: Sequence[str | Path] | str | Path,
    top_module: Optional[str] = None,
    std: str = "2012",
    extra_args: Optional[Sequence[str]] = None,
    oss_cad_dir: Optional[str | Path] = None,
    timeout: int = 60,
) -> Dict[str, Any]:
    """Compile/syntax-check RTL using Icarus Verilog (`iverilog -g2012 -o nul ...`)."""
    t0 = time.perf_counter()
    rtl_list = [Path(rtl_files)] if isinstance(rtl_files, (str, Path)) else [Path(p) for p in rtl_files]
    result: Dict[str, Any] = {
        "ok": False,
        "tool_version": None,
        "stdout_log": "",
        "stderr_log": "",
        "exit_code": -1,
        "runtime_ms": 0.0,
        "command": [],
        "provenance": "[EXTERNAL: Icarus Verilog]",
        "error": None,
    }
    if not rtl_list:
        result["error"] = "No RTL input files provided."
        return result
    missing = [str(p) for p in rtl_list if not p.is_file()]
    if missing:
        result["error"] = f"Missing RTL input file(s): {', '.join(missing)}"
        return result

    exe_path, bin_dir, suite_root, _ = _find_executable("iverilog", oss_cad_dir=oss_cad_dir)
    if exe_path is None:
        result["error"] = "iverilog executable not found."
        return result

    env = _build_tool_env(suite_root=suite_root, bin_dir=bin_dir)
    result["tool_version"] = _extract_version("iverilog", exe_path, env)

    null_sink = "nul" if os.name == "nt" else "/dev/null"
    cmd: List[str] = [str(exe_path), f"-g{std}", "-o", null_sink]
    if top_module:
        cmd.extend(["-s", top_module])
    if extra_args:
        cmd.extend(list(extra_args))
    cmd.extend(str(p.resolve()) for p in rtl_list)
    result["command"] = cmd

    try:
        proc = subprocess.run(
            cmd,
            env=env,
            capture_output=True,
            text=True,
            encoding="utf-8",
            errors="replace",
            timeout=timeout,
        )
        result.update({
            "ok": proc.returncode == 0,
            "stdout_log": proc.stdout or "",
            "stderr_log": proc.stderr or "",
            "exit_code": int(proc.returncode),
            "runtime_ms": round((time.perf_counter() - t0) * 1000.0, 3),
            "error": None if proc.returncode == 0 else (proc.stderr.strip().splitlines()[-1] if proc.stderr.strip() else f"iverilog exited with code {proc.returncode}"),
        })
        return result
    except subprocess.TimeoutExpired:
        result["runtime_ms"] = round((time.perf_counter() - t0) * 1000.0, 3)
        result["error"] = f"iverilog timed out after {timeout}s."
        return result
    except Exception as exc:
        result["runtime_ms"] = round((time.perf_counter() - t0) * 1000.0, 3)
        result["error"] = f"{type(exc).__name__}: {exc}"
        return result


def run_iverilog_sim(
    rtl_files: Sequence[str | Path] | str | Path,
    top_module: Optional[str] = None,
    std: str = "2012",
    out_vvp: Optional[str | Path] = None,
    oss_cad_dir: Optional[str | Path] = None,
    timeout: int = 120,
) -> Dict[str, Any]:
    """Compile RTL/testbench with `iverilog` and simulate with `vvp`."""
    t0 = time.perf_counter()
    rtl_list = [Path(rtl_files)] if isinstance(rtl_files, (str, Path)) else [Path(p) for p in rtl_files]
    result: Dict[str, Any] = {
        "ok": False,
        "iverilog_version": None,
        "vvp_version": None,
        "compile_log": "",
        "sim_log": "",
        "exit_code": -1,
        "runtime_ms": 0.0,
        "provenance": "[EXTERNAL: Icarus Verilog]",
        "error": None,
    }
    iv_exe, iv_bin, iv_root, _ = _find_executable("iverilog", oss_cad_dir=oss_cad_dir)
    vvp_exe, _, _, _ = _find_executable("vvp", oss_cad_dir=oss_cad_dir)
    if iv_exe is None or vvp_exe is None:
        result["error"] = "Both iverilog and vvp executables are required."
        return result

    env = _build_tool_env(suite_root=iv_root, bin_dir=iv_bin)
    result["iverilog_version"] = _extract_version("iverilog", iv_exe, env)
    result["vvp_version"] = _extract_version("vvp", vvp_exe, env)

    temp_dir: Optional[tempfile.TemporaryDirectory[str]] = None
    if out_vvp is None:
        temp_dir = tempfile.TemporaryDirectory(prefix="edastudio_iv_")
        vvp_path = Path(temp_dir.name) / "sim.vvp"
    else:
        vvp_path = Path(out_vvp).resolve()
        vvp_path.parent.mkdir(parents=True, exist_ok=True)

    try:
        c_cmd = [str(iv_exe), f"-g{std}", "-o", str(vvp_path)]
        if top_module:
            c_cmd.extend(["-s", top_module])
        c_cmd.extend(str(p.resolve()) for p in rtl_list)
        c_proc = subprocess.run(c_cmd, env=env, capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=timeout)
        result["compile_log"] = (c_proc.stdout or "") + (c_proc.stderr or "")
        if c_proc.returncode != 0:
            result["exit_code"] = int(c_proc.returncode)
            result["error"] = f"iverilog compile failed with code {c_proc.returncode}"
            result["runtime_ms"] = round((time.perf_counter() - t0) * 1000.0, 3)
            return result

        s_proc = subprocess.run([str(vvp_exe), str(vvp_path)], env=env, capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=timeout)
        result["sim_log"] = (s_proc.stdout or "") + (s_proc.stderr or "")
        result["exit_code"] = int(s_proc.returncode)
        result["ok"] = s_proc.returncode == 0
        if not result["ok"]:
            result["error"] = f"vvp exited with code {s_proc.returncode}"
        result["runtime_ms"] = round((time.perf_counter() - t0) * 1000.0, 3)
        return result
    except subprocess.TimeoutExpired:
        result["runtime_ms"] = round((time.perf_counter() - t0) * 1000.0, 3)
        result["error"] = f"Simulation timed out after {timeout}s."
        return result
    finally:
        if temp_dir is not None:
            temp_dir.cleanup()


__all__ = [
    "DEFAULT_OSS_CAD_ROOT",
    "ENV_OSS_CAD_DIR",
    "probe_tools",
    "get_installed_tool_versions",
    "synthesize_rtl_yosys",
    "lint_rtl_verilator",
    "check_rtl_iverilog",
    "run_iverilog_sim",
]
