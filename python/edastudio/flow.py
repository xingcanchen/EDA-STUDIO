"""Unified 14-stage end-to-end EDA flow controller with checkpoints & undo/redo."""

from __future__ import annotations

import copy
import json
import threading
import time
from dataclasses import asdict, dataclass, field
from datetime import datetime, timezone
from pathlib import Path
from typing import Any, Callable, Dict, List, Optional, Sequence, Tuple

from .core import (
    VERSION,
    canonical_json_hash,
    ensure_dir,
    get_nangate45_liberty_paths,
    get_peak_rss_mb,
    load_nangate45,
    require_core,
    safe_enum,
    sha256_files,
)
from .external_tools import get_installed_tool_versions, synthesize_rtl_yosys
from .reporting import generate_final_report

STAGES: List[str] = [
    "rtl_load",
    "synthesis",
    "netlist_check",
    "floorplan",
    "global_place",
    "legalize",
    "detailed_place",
    "cts",
    "global_route",
    "detailed_route",
    "drc",
    "sta",
    "power_ir",
    "export_report",
]

ProgressCallback = Callable[[Dict[str, Any]], None]


def _utc_now() -> str:
    return datetime.now(timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")


def _stage_index(stage: str | int) -> int:
    if isinstance(stage, int):
        if 0 <= stage < len(STAGES):
            return stage
        raise ValueError(f"Stage index out of range: {stage} (expected 0..{len(STAGES) - 1})")
    s = str(stage).strip().lower()
    if s in STAGES:
        return STAGES.index(s)
    raise ValueError(f"Unknown stage name: {stage!r}. Valid stages: {STAGES}")


@dataclass
class FlowConfig:
    """Configuration for the 14-stage EDA STUDIO flow."""

    mode: str = "autonomous"  # "autonomous" or "reference_yosys"
    design_name: str = "design"
    top_module: str = ""
    rtl_files: List[str] = field(default_factory=list)
    netlist_path: str = ""
    def_path: str = ""
    bookshelf_aux_path: str = ""
    sdc_path: str = ""
    liberty_path: str = ""
    use_nangate45: bool = False
    include_sram: bool = True
    work_dir: str = "flow_out"
    seed: int = 42
    oss_cad_dir: Optional[str] = None

    # Floorplan
    aspect_ratio: float = 1.0
    core_utilization: float = 0.55
    core_margin_um: float = 4.0
    macro_halo_um: float = 2.0
    auto_die_from_util: bool = True
    fixed_die_w_um: float = 100.0
    fixed_die_h_um: float = 100.0
    macro_algo: str = "BStarTreeSA"
    sa_iterations: int = 500
    record_frames: bool = True

    # Global placement
    place_algo: str = "AnalyticalWA"
    place_backend: str = "cpu"  # "cpu" or "gpu"
    allow_gpu_fallback: bool = True
    place_max_iters: int = 120
    target_density: float = 0.70
    grid_nx: int = 16
    grid_ny: int = 16
    use_nesterov: bool = True
    use_electrostatic: bool = True
    num_threads: int = 0

    # Legalization & detailed placement
    legalize_algo: str = "Abacus"
    dp_max_passes: int = 3
    dp_window_size: int = 4

    # CTS
    cts_algo: str = "HTree"
    cts_max_fanout: int = 8
    cts_insert_buffers: bool = True
    cts_write_wires: bool = True

    # Routing
    route_algo: str = "AStar"
    net_decomp_algo: str = "SteinerApprox"
    gcell_nx: int = 24
    gcell_ny: int = 24
    route_layers: int = 4
    h_capacity: int = 12
    v_capacity: int = 12
    max_rr_iters: int = 10
    dr_max_reroute_passes: int = 2
    dr_max_expansions: int = 25000
    route_clock_nets: bool = False

    # STA & Power/IR
    clock_period_ns: float = 10.0
    clock_uncertainty_ns: float = 0.2
    use_nldm_lut: bool = True
    use_elmore_rc: bool = True
    voltage_v: float = 1.1
    frequency_ghz: float = 0.5
    switching_activity: float = 0.2
    solve_ir_drop: bool = True
    ir_grid_nx: int = 24
    ir_grid_ny: int = 24

    # Synthesis & Exports
    yosys_flatten: bool = True
    high_fanout_threshold: int = 16
    export_def: bool = True
    export_verilog: bool = True
    export_sdc: bool = True
    export_svg: bool = True
    export_gds: bool = True
    export_csv: bool = True
    export_html: bool = True

    # Undo/checkpoint guards
    save_checkpoints: bool = True
    enable_undo: bool = True
    max_undo_depth: int = 24
    undo_max_instances: int = 120000

    def to_dict(self) -> Dict[str, Any]:
        return asdict(self)

    @classmethod
    def from_dict(cls, data: Dict[str, Any]) -> "FlowConfig":
        valid = {f for f in cls.__dataclass_fields__}
        filtered = {k: v for k, v in data.items() if k in valid}
        return cls(**filtered)


@dataclass
class StageResult:
    stage: str
    index: int
    status: str  # "ok", "warn", "fail", "skipped"
    provenance: str  # "[AUTONOMOUS]" or "[EXTERNAL: Yosys/ABC]"
    runtime_ms: float = 0.0
    metrics: Dict[str, Any] = field(default_factory=dict)
    message: str = ""
    checkpoint_path: Optional[str] = None
    timestamp: str = field(default_factory=_utc_now)
    error: Optional[str] = None

    def to_dict(self) -> Dict[str, Any]:
        return asdict(self)

    @classmethod
    def from_dict(cls, data: Dict[str, Any]) -> "StageResult":
        return cls(**data)


@dataclass
class FlowState:
    version: str = VERSION
    mode: str = "autonomous"
    design_name: str = "design"
    work_dir: str = "flow_out"
    current_stage_idx: int = -1
    completed_stages: List[str] = field(default_factory=list)
    stage_results: Dict[str, Dict[str, Any]] = field(default_factory=dict)
    stage_checkpoints: Dict[str, str] = field(default_factory=dict)
    paused: bool = False
    provenance_summary: Dict[str, str] = field(default_factory=dict)
    config: Dict[str, Any] = field(default_factory=dict)
    synthesized_json_path: Optional[str] = None
    synthesized_verilog_path: Optional[str] = None
    used_generic_lib: bool = False
    created_at: str = field(default_factory=_utc_now)
    updated_at: str = field(default_factory=_utc_now)

    def to_dict(self) -> Dict[str, Any]:
        return asdict(self)

    @classmethod
    def from_dict(cls, data: Dict[str, Any]) -> "FlowState":
        valid = {f for f in cls.__dataclass_fields__}
        return cls(**{k: v for k, v in data.items() if k in valid})


class FlowController:
    """Stateful controller for the 14-stage autonomous / hybrid-Yosys EDA flow."""

    def __init__(
        self,
        design: Optional[Any] = None,
        config: Optional[FlowConfig] = None,
        state: Optional[FlowState] = None,
    ) -> None:
        self.core = require_core()
        self.config = config or FlowConfig()
        self.design = design if design is not None else self.core.Design()
        if state is not None:
            self.state = state
        else:
            self.state = FlowState(
                mode=self.config.mode,
                design_name=self.config.design_name or getattr(self.design, "name", "design") or "design",
                work_dir=str(self.config.work_dir),
                config=self.config.to_dict(),
            )
        self.last_results: Dict[str, Any] = {}
        self.exported_files: Dict[str, str] = {}
        self._pause_event = threading.Event()
        self._stop_event = threading.Event()
        self._undo_stack: List[Tuple[str, Dict[str, Any]]] = []
        self._redo_stack: List[Tuple[str, Dict[str, Any]]] = []

    def _emit(self, callback: Optional[ProgressCallback], payload: Dict[str, Any]) -> None:
        if callback is None:
            return
        event = dict(payload)
        event.setdefault("timestamp", _utc_now())
        event.setdefault("total_stages", len(STAGES))
        callback(event)

    def pause(self) -> None:
        """Request a clean pause after the current stage completes."""
        self._pause_event.set()
        self.state.paused = True

    def stop(self) -> None:
        """Request stopping execution after the current stage completes."""
        self._stop_event.set()

    def clear_pause(self) -> None:
        self._pause_event.clear()
        self._stop_event.clear()
        self.state.paused = False

    def _stage_provenance(self, stage: str) -> str:
        if stage == "synthesis" and self.config.mode == "reference_yosys":
            return "[EXTERNAL: Yosys/ABC]"
        if stage == "global_place" and self.config.place_backend == "gpu":
            return "[AUTONOMOUS: PyTorch CUDA]"
        return "[AUTONOMOUS]"

    def _can_snapshot_design(self) -> bool:
        return (
            self.config.enable_undo
            and len(self.design.instances) <= self.config.undo_max_instances
        )

    def _push_undo_snapshot(self) -> None:
        if not self._can_snapshot_design():
            return
        try:
            snap_json = self.design.to_json_string()
            snap_state = copy.deepcopy(self.state.to_dict())
            self._undo_stack.append((snap_json, snap_state))
            if len(self._undo_stack) > self.config.max_undo_depth:
                self._undo_stack.pop(0)
            self._redo_stack.clear()
        except Exception:
            pass

    def can_undo(self) -> bool:
        return bool(self._undo_stack)

    def can_redo(self) -> bool:
        return bool(self._redo_stack)

    def undo(self) -> bool:
        """Restore the previous design & flow state snapshot."""
        if not self._undo_stack:
            return False
        cur_json = self.design.to_json_string()
        cur_state = copy.deepcopy(self.state.to_dict())
        prev_json, prev_state = self._undo_stack.pop()
        self._redo_stack.append((cur_json, cur_state))
        self.design = self.core.Design.from_json_string(prev_json)
        self.state = FlowState.from_dict(prev_state)
        return True

    def redo(self) -> bool:
        """Re-apply a previously undone design & flow state snapshot."""
        if not self._redo_stack:
            return False
        cur_json = self.design.to_json_string()
        cur_state = copy.deepcopy(self.state.to_dict())
        nxt_json, nxt_state = self._redo_stack.pop()
        self._undo_stack.append((cur_json, cur_state))
        self.design = self.core.Design.from_json_string(nxt_json)
        self.state = FlowState.from_dict(nxt_state)
        return True

    def save_checkpoint(self, work_dir: Optional[str | Path] = None, stage_idx: Optional[int] = None) -> Dict[str, str]:
        """Persist `flow_state.json` and `design_stage_XX.json`."""
        out_dir = ensure_dir(work_dir or self.config.work_dir)
        idx = self.state.current_stage_idx if stage_idx is None else int(stage_idx)
        stage_label = f"{idx:02d}_{STAGES[idx]}" if 0 <= idx < len(STAGES) else "00_init"
        design_path = out_dir / f"design_stage_{stage_label}.json"
        state_path = out_dir / "flow_state.json"

        self.design.save_json(str(design_path))
        if 0 <= idx < len(STAGES):
            self.state.stage_checkpoints[STAGES[idx]] = str(design_path)
        self.state.work_dir = str(out_dir)
        self.state.updated_at = _utc_now()
        self.state.config = self.config.to_dict()
        state_path.write_text(json.dumps(self.state.to_dict(), indent=2), encoding="utf-8")
        return {"flow_state": str(state_path), "design_checkpoint": str(design_path)}

    @classmethod
    def load_checkpoint(cls, flow_state_path: str | Path, design_checkpoint_path: Optional[str | Path] = None) -> "FlowController":
        """Restore a `FlowController` from a saved `flow_state.json` checkpoint."""
        core = require_core()
        sp = Path(flow_state_path)
        if not sp.is_file():
            raise FileNotFoundError(f"Flow checkpoint not found: {sp}")
        raw = json.loads(sp.read_text(encoding="utf-8"))
        state = FlowState.from_dict(raw)
        cfg = FlowConfig.from_dict(state.config or {})

        dp: Optional[Path] = Path(design_checkpoint_path) if design_checkpoint_path else None
        if dp is None:
            for st_name in reversed(STAGES):
                cand = state.stage_checkpoints.get(st_name)
                if cand and Path(cand).is_file():
                    dp = Path(cand)
                    break
        if dp is not None and dp.is_file():
            design = core.Design.load_json(str(dp))
        else:
            design = core.Design()
        return cls(design=design, config=cfg, state=state)

    def _ensure_tech_and_lib(self) -> None:
        if len(self.design.tech.layers) == 0:
            self.design.tech.ensure_default_layers()
        if len(self.design.lib.cells) == 0:
            if self.config.use_nangate45:
                pdk_res = load_nangate45(self.design, include_sram=self.config.include_sram, load_liberty=True)
                if not pdk_res["ok"]:
                    self.core.ensure_generic_stdcell_lib(self.design.lib)
                    self.state.used_generic_lib = True
            else:
                self.core.ensure_generic_stdcell_lib(self.design.lib)
                self.state.used_generic_lib = True

    def _effective_liberty_path(self) -> Optional[Path]:
        if self.config.liberty_path:
            p = Path(self.config.liberty_path)
            if p.is_file():
                return p
            return p
        if self.config.use_nangate45:
            libs = get_nangate45_liberty_paths(include_sram=False)
            if libs:
                return libs[0]
        return None

    def _exec_stage(self, stage: str, idx: int) -> StageResult:
        t0 = time.perf_counter()
        cfg = self.config
        c = self.core
        d = self.design
        prov = self._stage_provenance(stage)
        out_dir = ensure_dir(cfg.work_dir)

        try:
            if stage == "rtl_load":
                metrics: Dict[str, Any] = {}
                msg_parts: List[str] = []
                # Load PDK if requested and not yet loaded.
                if cfg.use_nangate45 and len(d.lib.cells) == 0:
                    pdk_res = load_nangate45(d, include_sram=cfg.include_sram, load_liberty=True)
                    metrics["pdk_loaded"] = bool(pdk_res["ok"])
                    metrics["pdk_cells"] = int(pdk_res["cell_count"])
                    if not pdk_res["ok"]:
                        return StageResult(stage, idx, "fail", prov, (time.perf_counter() - t0) * 1000.0, metrics, "Failed loading Nangate45 PDK", error=pdk_res.get("error"))
                    msg_parts.append(f"Loaded Nangate45 ({pdk_res['cell_count']} cells)")
                elif cfg.liberty_path and Path(cfg.liberty_path).is_file() and len(d.lib.cells) == 0:
                    lres = c.parse_liberty(cfg.liberty_path, d.lib)
                    metrics["liberty_ok"] = bool(lres.ok)
                    msg_parts.append(f"Loaded Liberty ({len(d.lib.cells)} cells)")

                if cfg.netlist_path:
                    np = Path(cfg.netlist_path)
                    if not np.is_file():
                        return StageResult(stage, idx, "fail", prov, (time.perf_counter() - t0) * 1000.0, metrics, f"Netlist not found: {np}", error=str(np))
                    if np.suffix.lower() == ".json":
                        pr = c.parse_yosys_json(str(np), d, cfg.top_module)
                    elif np.suffix.lower() in (".v", ".sv"):
                        pr = c.parse_structural_verilog(str(np), d, cfg.top_module)
                    else:
                        return StageResult(stage, idx, "fail", prov, (time.perf_counter() - t0) * 1000.0, metrics, f"Unsupported netlist format: {np.suffix}", error="unsupported_format")
                    if not pr.ok:
                        return StageResult(stage, idx, "fail", prov, (time.perf_counter() - t0) * 1000.0, metrics, "; ".join(pr.messages[:5]), error="parse_failed")
                    msg_parts.append(f"Loaded netlist {np.name}")
                elif cfg.def_path:
                    dp = Path(cfg.def_path)
                    if not dp.is_file():
                        return StageResult(stage, idx, "fail", prov, (time.perf_counter() - t0) * 1000.0, metrics, f"DEF not found: {dp}", error=str(dp))
                    pr = c.parse_def(str(dp), d)
                    if not pr.ok:
                        return StageResult(stage, idx, "fail", prov, (time.perf_counter() - t0) * 1000.0, metrics, "; ".join(pr.messages[:5]), error="def_parse_failed")
                    msg_parts.append(f"Loaded DEF {dp.name}")
                elif cfg.bookshelf_aux_path:
                    bp = Path(cfg.bookshelf_aux_path)
                    pr = c.parse_bookshelf(str(bp), d)
                    if not pr.ok:
                        return StageResult(stage, idx, "fail", prov, (time.perf_counter() - t0) * 1000.0, metrics, "; ".join(pr.messages[:5]), error="bookshelf_parse_failed")
                    msg_parts.append(f"Loaded Bookshelf {bp.name}")
                elif cfg.rtl_files:
                    missing = [p for p in cfg.rtl_files if not Path(p).is_file()]
                    if missing:
                        return StageResult(stage, idx, "fail", prov, (time.perf_counter() - t0) * 1000.0, metrics, f"Missing RTL file(s): {missing}", error="missing_rtl")
                    if cfg.mode == "reference_yosys":
                        msg_parts.append(f"Staged {len(cfg.rtl_files)} RTL file(s) for [EXTERNAL: Yosys/ABC] synthesis")
                    else:
                        # Autonomous mode accepts structural Verilog only.
                        if len(cfg.rtl_files) == 1:
                            pr = c.parse_structural_verilog(cfg.rtl_files[0], d, cfg.top_module)
                            if not pr.ok:
                                return StageResult(
                                    stage, idx, "fail", prov, (time.perf_counter() - t0) * 1000.0, metrics,
                                    "Autonomous structural parser could not load behavioral RTL. "
                                    "Switch flow mode to 'reference_yosys' for RTL->gate synthesis via [EXTERNAL: Yosys/ABC].",
                                    error="; ".join(pr.messages[:3]) or "structural_parse_failed",
                                )
                            msg_parts.append(f"Parsed structural Verilog {Path(cfg.rtl_files[0]).name}")
                        else:
                            return StageResult(
                                stage, idx, "fail", prov, (time.perf_counter() - t0) * 1000.0, metrics,
                                "Multiple behavioral RTL files require 'reference_yosys' mode ([EXTERNAL: Yosys/ABC]).",
                                error="multi_rtl_requires_yosys",
                            )
                else:
                    self._ensure_tech_and_lib()
                    msg_parts.append(f"Using in-memory design '{d.name}' ({len(d.instances)} instances)")

                if cfg.sdc_path and Path(cfg.sdc_path).is_file():
                    sr = c.parse_sdc(cfg.sdc_path, d)
                    metrics["sdc_ok"] = bool(sr.ok)
                    msg_parts.append(f"Loaded SDC ({len(d.clocks)} clocks)")

                if cfg.design_name and not d.name:
                    d.name = cfg.design_name
                if cfg.top_module and not d.top_module:
                    d.top_module = cfg.top_module
                self.state.design_name = d.name or cfg.design_name
                d.flow_provenance = ["[HYBRID: Yosys/ABC + AUTONOMOUS]" if cfg.mode == "reference_yosys" else "[AUTONOMOUS]"]

                metrics.update({
                    "instances": len(d.instances),
                    "nets": len(d.nets),
                    "ports": len(d.ports),
                    "cells_in_lib": len(d.lib.cells),
                    "used_generic_lib": self.state.used_generic_lib,
                })
                return StageResult(stage, idx, "ok", prov, (time.perf_counter() - t0) * 1000.0, metrics, "; ".join(msg_parts))

            if stage == "synthesis":
                if cfg.mode == "reference_yosys":
                    if not cfg.rtl_files:
                        return StageResult(stage, idx, "skipped", "[AUTONOMOUS]", (time.perf_counter() - t0) * 1000.0, {"instances": len(d.instances)}, "No RTL files given; keeping loaded netlist.")
                    top = cfg.top_module or d.top_module or Path(cfg.rtl_files[0]).stem
                    lib_path = self._effective_liberty_path()
                    out_json = out_dir / f"{top}_yosys.json"
                    out_v = out_dir / f"{top}_yosys.v"
                    log_p = out_dir / f"{top}_yosys.log"
                    sres = synthesize_rtl_yosys(
                        rtl_files=cfg.rtl_files,
                        top_module=top,
                        liberty_path=lib_path,
                        out_json=out_json,
                        out_verilog=out_v,
                        log_path=log_p,
                        flatten=cfg.yosys_flatten,
                        oss_cad_dir=cfg.oss_cad_dir,
                    )
                    self.last_results["synthesis"] = sres
                    if not sres["ok"]:
                        return StageResult(stage, idx, "fail", "[EXTERNAL: Yosys/ABC]", sres["runtime_ms"], {"exit_code": sres["exit_code"]}, sres.get("error") or "Yosys synthesis failed", error=sres.get("error"))
                    self.state.synthesized_json_path = str(out_json)
                    self.state.synthesized_verilog_path = str(out_v)
                    self._ensure_tech_and_lib()
                    pr = c.parse_yosys_json(str(out_json), d, top)
                    if not pr.ok:
                        return StageResult(stage, idx, "fail", "[EXTERNAL: Yosys/ABC]", (time.perf_counter() - t0) * 1000.0, {"yosys_cells": sres["cell_count"]}, "; ".join(pr.messages[:5]), error="yosys_json_import_failed")
                    d.sync_instance_sizes_from_lib()
                    d.flow_provenance = ["[HYBRID: Yosys/ABC + AUTONOMOUS]"]
                    metrics = {
                        "tool_version": sres["tool_version"],
                        "cell_count": sres["cell_count"],
                        "area_um2": round(sres["area_um2"], 3),
                        "used_liberty": sres["used_liberty"],
                        "instances_loaded": len(d.instances),
                        "nets_loaded": len(d.nets),
                    }
                    msg = f"[EXTERNAL: Yosys/ABC] mapped {sres['cell_count']} cells ({sres['area_um2']:.2f} um^2)"
                    if sres.get("note"):
                        msg += f" — {sres['note']}"
                    return StageResult(stage, idx, "ok", "[EXTERNAL: Yosys/ABC]", (time.perf_counter() - t0) * 1000.0, metrics, msg)
                else:
                    self._ensure_tech_and_lib()
                    if len(d.instances) == 0:
                        return StageResult(stage, idx, "fail", prov, (time.perf_counter() - t0) * 1000.0, {}, "No instances in design after rtl_load.", error="empty_netlist")
                    d.sync_instance_sizes_from_lib()
                    d.rebuild_maps()
                    metrics = {"instances": len(d.instances), "nets": len(d.nets), "used_generic_lib": self.state.used_generic_lib}
                    return StageResult(stage, idx, "ok", "[AUTONOMOUS]", (time.perf_counter() - t0) * 1000.0, metrics, "Autonomous structural elaboration complete (no external synthesis invoked).")

            if stage == "netlist_check":
                self._ensure_tech_and_lib()
                rep = c.run_netlist_checks(d, cfg.high_fanout_threshold)
                self.last_results["netlist_check"] = rep
                metrics = {
                    "ok": bool(rep.ok),
                    "total_instances": int(rep.total_instances),
                    "total_nets": int(rep.total_nets),
                    "unknown_cells": len(rep.unknown_cells),
                    "duplicate_instances": len(rep.duplicate_instances),
                    "floating_nets": len(rep.floating_nets),
                    "single_pin_nets": len(rep.single_pin_nets),
                    "multi_driver_nets": len(rep.multi_driver_nets),
                    "combinational_loops": len(rep.combinational_loops),
                    "high_fanout_count": int(rep.high_fanout_count),
                }
                status = "ok" if rep.ok else "warn"
                msg = "Netlist checks clean" if rep.ok else f"Warnings: unknown={metrics['unknown_cells']}, multi_drv={metrics['multi_driver_nets']}, loops={metrics['combinational_loops']}"
                return StageResult(stage, idx, status, prov, (time.perf_counter() - t0) * 1000.0, metrics, msg)

            if stage == "floorplan":
                self._ensure_tech_and_lib()
                fp = c.FloorplanParams()
                fp.aspect_ratio = cfg.aspect_ratio
                fp.core_utilization = cfg.core_utilization
                fp.core_margin_um = cfg.core_margin_um
                fp.macro_halo_um = cfg.macro_halo_um
                fp.auto_die_from_util = cfg.auto_die_from_util
                fp.fixed_die_w_um = cfg.fixed_die_w_um
                fp.fixed_die_h_um = cfg.fixed_die_h_um
                fp.macro_algo = safe_enum(c.MacroAlgo, cfg.macro_algo, c.MacroAlgo.BStarTreeSA)
                fp.sa_iterations = int(cfg.sa_iterations)
                fp.seed = int(cfg.seed)
                if d.tech.sites:
                    dbu = float(d.tech.dbu_per_micron)
                    fp.site_width_um = d.tech.sites[0].width / dbu
                    fp.row_height_um = d.tech.sites[0].height / dbu
                res = c.run_floorplan(d, fp, bool(cfg.record_frames))
                self.last_results["floorplan"] = res
                metrics = {
                    "algo": res.algo_name,
                    "die_w_um": round(res.die_w_um, 3),
                    "die_h_um": round(res.die_h_um, 3),
                    "actual_util": round(res.actual_util, 4),
                    "hpwl_um": round(res.hpwl_um, 3),
                    "overlap_um2": round(res.overlap_um2, 3),
                    "num_rows": int(res.num_rows),
                    "num_io_placed": int(res.num_io_placed),
                }
                return StageResult(stage, idx, "ok" if res.ok else "warn", prov, float(res.runtime_ms), metrics, res.message or f"Floorplan complete ({res.algo_name})")

            if stage == "global_place":
                pp = c.PlacementParams()
                pp.algo = safe_enum(c.PlacementAlgo, cfg.place_algo, c.PlacementAlgo.AnalyticalWA)
                pp.max_iters = int(cfg.place_max_iters)
                pp.target_density = float(cfg.target_density)
                pp.grid_nx = int(cfg.grid_nx)
                pp.grid_ny = int(cfg.grid_ny)
                pp.use_nesterov = bool(cfg.use_nesterov)
                pp.use_electrostatic = bool(cfg.use_electrostatic)
                pp.seed = int(cfg.seed)
                pp.num_threads = int(cfg.num_threads)
                pp.record_frames = bool(cfg.record_frames)

                res = None
                if cfg.place_backend == "gpu":
                    try:
                        from . import gpu_placement  # type: ignore[attr-defined]
                        if hasattr(gpu_placement, "run_gpu_analytical_placement"):
                            res = gpu_placement.run_gpu_analytical_placement(d, pp)
                        elif hasattr(gpu_placement, "run_gpu_global_placement"):
                            res = gpu_placement.run_gpu_global_placement(d, pp)
                        elif hasattr(gpu_placement, "run_gpu_placement"):
                            res = gpu_placement.run_gpu_placement(d, pp)
                    except Exception as gpu_exc:
                        if not cfg.allow_gpu_fallback:
                            return StageResult(stage, idx, "fail", prov, (time.perf_counter() - t0) * 1000.0, {}, f"GPU placement failed: {gpu_exc}", error=str(gpu_exc))
                        prov = "[AUTONOMOUS]"
                        res = c.run_global_placement(d, pp)
                        res.message = f"GPU unavailable ({gpu_exc}); ran CPU OpenMP fallback. {res.message}"

                if res is None:
                    prov = "[AUTONOMOUS]"
                    res = c.run_global_placement(d, pp)

                self.last_results["global_place"] = res
                metrics = {
                    "algo": res.algo_name,
                    "backend": res.backend,
                    "hpwl_before_um": round(res.hpwl_before_um, 3),
                    "hpwl_after_um": round(res.hpwl_after_um, 3),
                    "overflow_final": round(res.overflow_final, 4),
                    "max_density_final": round(res.max_density_final, 4),
                    "iters_run": int(res.iters_run),
                    "converged": bool(res.converged),
                }
                return StageResult(stage, idx, "ok" if res.ok else "warn", prov, float(res.runtime_ms), metrics, res.message or f"Global placement ({res.backend}) complete")

            if stage == "legalize":
                lp = c.LegalizeParams()
                lp.algo = safe_enum(c.LegalizeAlgo, cfg.legalize_algo, c.LegalizeAlgo.Abacus)
                res = c.run_legalization(d, lp)
                self.last_results["legalize"] = res
                metrics = {
                    "algo": res.algo_name,
                    "hpwl_before_um": round(res.hpwl_before_um, 3),
                    "hpwl_after_um": round(res.hpwl_after_um, 3),
                    "avg_disp_um": round(res.avg_disp_um, 3),
                    "max_disp_um": round(res.max_disp_um, 3),
                    "overlap_count": int(res.overlap_count),
                    "unplaced_cells": int(res.unplaced_cells),
                    "row_misaligned": int(res.row_misaligned),
                    "site_misaligned": int(res.site_misaligned),
                    "out_of_bounds": int(res.out_of_bounds),
                }
                status = "ok" if (res.ok and res.overlap_count == 0 and res.unplaced_cells == 0) else "warn"
                return StageResult(stage, idx, status, prov, float(res.runtime_ms), metrics, res.message or f"Legalization ({res.algo_name}) complete")

            if stage == "detailed_place":
                dp = c.DetailedPlaceParams()
                dp.max_passes = int(cfg.dp_max_passes)
                dp.window_size = int(cfg.dp_window_size)
                dp.seed = int(cfg.seed)
                res = c.run_detailed_placement(d, dp)
                self.last_results["detailed_place"] = res
                metrics = {
                    "hpwl_before_um": round(res.hpwl_before_um, 3),
                    "hpwl_after_um": round(res.hpwl_after_um, 3),
                    "improvement_pct": round(res.improvement_pct, 3),
                    "swaps_accepted": int(res.swaps_accepted),
                    "reorders_accepted": int(res.reorders_accepted),
                    "row_moves_accepted": int(res.row_moves_accepted),
                    "whitespace_moves_accepted": int(res.whitespace_moves_accepted),
                    "final_legal": bool(res.final_legal),
                }
                return StageResult(stage, idx, "ok" if res.final_legal else "warn", prov, float(res.runtime_ms), metrics, res.message or "Detailed placement complete")

            if stage == "cts":
                cp = c.CTSParams()
                cp.algo = safe_enum(c.CTSAlgo, cfg.cts_algo, c.CTSAlgo.HTree)
                cp.max_fanout = int(cfg.cts_max_fanout)
                cp.voltage_v = float(cfg.voltage_v)
                cp.frequency_ghz = float(cfg.frequency_ghz)
                cp.insert_buffers = bool(cfg.cts_insert_buffers)
                cp.write_wires_to_design = bool(cfg.cts_write_wires)
                res = c.run_cts(d, cp)
                self.last_results["cts"] = res
                metrics = {
                    "algo": res.algo_name,
                    "clock_wl_um": round(res.clock_wl_um, 3),
                    "max_latency_ns": round(res.max_latency_ns, 5),
                    "min_latency_ns": round(res.min_latency_ns, 5),
                    "clock_skew_ns": round(res.clock_skew_ns, 5),
                    "buffer_count": int(res.buffer_count),
                    "sink_count": int(res.sink_count),
                    "estimated_clock_power_mw": round(res.estimated_clock_power_mw, 5),
                }
                return StageResult(stage, idx, "ok" if res.ok else "warn", prov, float(res.runtime_ms), metrics, res.message or f"CTS ({res.algo_name}) complete")

            if stage == "global_route":
                gp = c.GlobalRouteParams()
                gp.algo = safe_enum(c.RouteAlgo, cfg.route_algo, c.RouteAlgo.AStar)
                gp.decomp = safe_enum(c.NetDecompAlgo, cfg.net_decomp_algo, c.NetDecompAlgo.SteinerApprox)
                gp.gcell_nx = int(cfg.gcell_nx)
                gp.gcell_ny = int(cfg.gcell_ny)
                gp.num_layers = int(cfg.route_layers)
                gp.h_capacity = int(cfg.h_capacity)
                gp.v_capacity = int(cfg.v_capacity)
                gp.max_rr_iters = int(cfg.max_rr_iters)
                gp.route_clock_nets = bool(cfg.route_clock_nets)
                gp.record_frames = bool(cfg.record_frames)
                res = c.run_global_routing(d, gp)
                self.last_results["global_route"] = res
                metrics = {
                    "algo": res.algo_name,
                    "total_wl_um": round(res.total_wl_um, 3),
                    "total_overflow": int(res.total_overflow),
                    "max_overflow": int(res.max_overflow),
                    "routed_nets": int(res.routed_nets),
                    "unrouted_nets": int(res.unrouted_nets),
                    "via_count": int(res.via_count),
                }
                status = "ok" if (res.ok and res.unrouted_nets == 0) else "warn"
                return StageResult(stage, idx, status, prov, float(res.runtime_ms), metrics, res.message or f"Global routing ({res.algo_name}) complete")

            if stage == "detailed_route":
                drp = c.DetailedRouteParams()
                drp.num_layers = int(cfg.route_layers)
                drp.max_search_expansions = int(cfg.dr_max_expansions)
                drp.max_reroute_passes = int(cfg.dr_max_reroute_passes)
                drp.route_clock_nets = bool(cfg.route_clock_nets)
                res = c.run_detailed_routing(d, drp)
                self.last_results["detailed_route"] = res
                metrics = {
                    "routed_nets": int(res.routed_nets),
                    "unrouted_nets": int(res.unrouted_nets),
                    "wire_segments": int(res.wire_segments),
                    "via_count": int(res.via_count),
                    "total_wl_um": round(res.total_wl_um, 3),
                }
                status = "ok" if (res.ok and res.unrouted_nets == 0) else "warn"
                return StageResult(stage, idx, status, prov, float(res.runtime_ms), metrics, res.message or "Detailed routing complete")

            if stage == "drc":
                rep = c.run_educational_drc(d, True)
                self.last_results["drc"] = rep
                total_v = len(rep.violations)
                metrics = {
                    "is_signoff": False,
                    "total_violations": total_v,
                    "min_width_count": int(rep.min_width_count),
                    "min_spacing_count": int(rep.min_spacing_count),
                    "short_count": int(rep.short_count),
                    "open_net_count": int(rep.open_net_count),
                    "off_grid_count": int(rep.off_grid_count),
                    "via_enclosure_count": int(rep.via_enclosure_count),
                }
                status = "ok" if total_v == 0 else "warn"
                return StageResult(stage, idx, status, prov, float(rep.runtime_ms), metrics, rep.disclaimer)

            if stage == "sta":
                sp = c.STAParams()
                sp.default_clock_period_ns = float(cfg.clock_period_ns)
                sp.default_clock_uncertainty_ns = float(cfg.clock_uncertainty_ns)
                sp.use_nldm_lut = bool(cfg.use_nldm_lut)
                sp.use_elmore_rc = bool(cfg.use_elmore_rc)
                res = c.run_sta(d, sp)
                self.last_results["sta"] = res
                metrics = {
                    "clock_period_ns": round(res.clock_period_ns, 4),
                    "setup_wns_ns": round(res.setup_wns_ns, 5),
                    "setup_tns_ns": round(res.setup_tns_ns, 5),
                    "setup_violations": int(res.setup_violations),
                    "hold_wns_ns": round(res.hold_wns_ns, 5),
                    "hold_tns_ns": round(res.hold_tns_ns, 5),
                    "hold_violations": int(res.hold_violations),
                    "has_cycle": bool(res.has_cycle),
                    "used_liberty_lut": bool(res.used_liberty_lut),
                }
                status = "ok" if (res.ok and not res.has_cycle) else "warn"
                return StageResult(stage, idx, status, prov, float(res.runtime_ms), metrics, res.message or "STA complete")

            if stage == "power_ir":
                pwr = c.PowerParams()
                pwr.voltage_v = float(cfg.voltage_v)
                pwr.frequency_ghz = float(cfg.frequency_ghz)
                pwr.switching_activity = float(cfg.switching_activity)
                pwr.solve_ir_drop = bool(cfg.solve_ir_drop)
                pwr.grid_nx = int(cfg.ir_grid_nx)
                pwr.grid_ny = int(cfg.ir_grid_ny)
                res = c.run_power_ir(d, pwr)
                self.last_results["power_ir"] = res
                metrics = {
                    "total_power_mw": round(res.total_power_mw, 5),
                    "dynamic_power_mw": round(res.dynamic_power_mw, 5),
                    "internal_power_mw": round(res.internal_power_mw, 5),
                    "switching_power_mw": round(res.switching_power_mw, 5),
                    "leakage_power_mw": round(res.leakage_power_mw, 5),
                    "clock_power_mw": round(res.clock_power_mw, 5),
                    "ir_solved": bool(res.ir_solved),
                    "vdd_min_v": round(res.vdd_min_v, 5),
                    "max_ir_drop_mv": round(res.max_ir_drop_mv, 4),
                    "avg_ir_drop_mv": round(res.avg_ir_drop_mv, 4),
                    "peak_current_ma": round(res.peak_current_ma, 4),
                }
                return StageResult(stage, idx, "ok" if res.ok else "warn", prov, float(res.runtime_ms), metrics, res.model_note or "Power/IR complete")

            if stage == "export_report":
                base = d.name or cfg.design_name or "design"
                exported: Dict[str, str] = {}
                if cfg.export_def:
                    p = out_dir / f"{base}.def"
                    if c.write_def(str(p), d):
                        exported["def"] = str(p)
                if cfg.export_verilog:
                    p = out_dir / f"{base}_final.v"
                    if c.write_structural_verilog(str(p), d):
                        exported["verilog"] = str(p)
                if cfg.export_sdc:
                    p = out_dir / f"{base}.sdc"
                    if c.write_sdc(str(p), d):
                        exported["sdc"] = str(p)
                svg_path: Optional[Path] = None
                if cfg.export_svg:
                    svg_path = out_dir / f"{base}_layout.svg"
                    if c.write_svg(str(svg_path), d, 1600, 1200, False, True, True):
                        exported["svg"] = str(svg_path)
                gds_ok = None
                if cfg.export_gds:
                    p = out_dir / f"{base}.gds"
                    if c.write_gdsii(str(p), d):
                        gstats = c.inspect_gdsii(str(p))
                        gds_ok = bool(gstats.ok)
                        exported["gds"] = str(p)
                if cfg.export_csv:
                    pi = out_dir / f"{base}_instances.csv"
                    pn = out_dir / f"{base}_nets.csv"
                    if c.write_instances_csv(str(pi), d):
                        exported["instances_csv"] = str(pi)
                    if c.write_nets_csv(str(pn), d):
                        exported["nets_csv"] = str(pn)

                agg_metrics = self.collect_summary_metrics()
                agg_metrics["gds_roundtrip_ok"] = gds_ok
                input_files = list(cfg.rtl_files) + ([cfg.netlist_path] if cfg.netlist_path else []) + ([cfg.def_path] if cfg.def_path else [])
                prov_hash = sha256_files(input_files) if input_files else canonical_json_hash({"name": base, "instances": len(d.instances), "nets": len(d.nets), "seed": cfg.seed})

                if cfg.export_html:
                    stage_list = [self.state.stage_results[s] for s in STAGES if s in self.state.stage_results]
                    sta_res = self.last_results.get("sta")
                    top_paths = [
                        {
                            "startpoint": tp.startpoint,
                            "endpoint": tp.endpoint,
                            "arrival_ns": tp.arrival_ns,
                            "required_ns": tp.required_ns,
                            "slack_ns": tp.slack_ns,
                        }
                        for tp in (getattr(sta_res, "top_setup_paths", []) or [])
                    ]
                    drc_res = self.last_results.get("drc")
                    drc_list = [
                        {
                            "rule": v.rule,
                            "severity": v.severity,
                            "layer_idx": v.layer_idx,
                            "net_a": v.net_a,
                            "message": v.message,
                        }
                        for v in (getattr(drc_res, "violations", []) or [])
                    ]
                    pwr_res = self.last_results.get("power_ir")
                    mod_pwr = [
                        {
                            "module_path": mp.module_path,
                            "inst_count": mp.inst_count,
                            "dynamic_mw": mp.dynamic_mw,
                            "leakage_mw": mp.leakage_mw,
                            "clock_mw": mp.clock_mw,
                            "total_mw": mp.total_mw,
                        }
                        for mp in (getattr(pwr_res, "module_breakdown", []) or [])
                    ]
                    html_path = out_dir / f"{base}_report.html"
                    generate_final_report(
                        out_path=html_path,
                        design_name=base,
                        flow_mode=cfg.mode,
                        stage_results=stage_list,
                        metrics=agg_metrics,
                        svg_path=svg_path,
                        top_setup_paths=top_paths,
                        drc_violations=drc_list,
                        module_power=mod_pwr,
                        tool_versions=get_installed_tool_versions(cfg.oss_cad_dir),
                        provenance_hash=prov_hash,
                    )
                    exported["html_report"] = str(html_path)

                metrics_path = out_dir / f"{base}_metrics.json"
                metrics_path.write_text(json.dumps({"provenance_hash": prov_hash, "metrics": agg_metrics, "exported_files": exported}, indent=2), encoding="utf-8")
                exported["metrics_json"] = str(metrics_path)
                self.exported_files.update(exported)
                return StageResult(
                    stage, idx, "ok", prov, (time.perf_counter() - t0) * 1000.0,
                    {"files_exported": len(exported), "gds_roundtrip_ok": gds_ok, "provenance_hash": prov_hash[:12]},
                    f"Exported {len(exported)} artifact(s) to {out_dir}",
                )

            return StageResult(stage, idx, "fail", prov, 0.0, {}, f"Unhandled stage: {stage}", error="unhandled_stage")
        except Exception as exc:
            return StageResult(
                stage, idx, "fail", prov, (time.perf_counter() - t0) * 1000.0, {},
                f"{type(exc).__name__}: {exc}", error=f"{type(exc).__name__}: {exc}",
            )

    def collect_summary_metrics(self) -> Dict[str, Any]:
        """Gather summary KPI metrics from current `Design` and recorded stage results."""
        d = self.design
        dbu = float(d.tech.dbu_per_micron) if d.tech.dbu_per_micron > 0 else 1000.0
        leg = self.state.stage_results.get("legalize", {}).get("metrics", {})
        gr = self.state.stage_results.get("global_route", {}).get("metrics", {})
        dr = self.state.stage_results.get("detailed_route", {}).get("metrics", {})
        drc = self.state.stage_results.get("drc", {}).get("metrics", {})
        sta = self.state.stage_results.get("sta", {}).get("metrics", {})
        pwr = self.state.stage_results.get("power_ir", {}).get("metrics", {})
        cts = self.state.stage_results.get("cts", {}).get("metrics", {})
        total_rt = sum(float(v.get("runtime_ms", 0.0)) for v in self.state.stage_results.values())
        return {
            "instances": len(d.instances),
            "macros": int(d.macro_count()),
            "nets": len(d.nets),
            "die_size_um": f"{d.die_area.width() / dbu:.1f} × {d.die_area.height() / dbu:.1f}",
            "utilization": round(float(d.utilization()), 4),
            "hpwl_um": round(float(d.compute_hpwl(False)), 3),
            "legal": int(leg.get("overlap_count", -1) == 0 and leg.get("unplaced_cells", -1) == 0) if leg else None,
            "routed_wl_um": dr.get("total_wl_um", gr.get("total_wl_um", float(d.total_routed_wl_um()))),
            "overflow": gr.get("total_overflow"),
            "drc_total": drc.get("total_violations"),
            "drc_short": drc.get("short_count"),
            "drc_open": drc.get("open_net_count"),
            "setup_wns_ns": sta.get("setup_wns_ns"),
            "setup_tns_ns": sta.get("setup_tns_ns"),
            "hold_wns_ns": sta.get("hold_wns_ns"),
            "hold_violations": sta.get("hold_violations"),
            "total_power_mw": pwr.get("total_power_mw"),
            "internal_power_mw": pwr.get("internal_power_mw", 0.0),
            "switching_power_mw": pwr.get("switching_power_mw", 0.0),
            "leakage_power_mw": pwr.get("leakage_power_mw", 0.0),
            "clock_power_mw": pwr.get("clock_power_mw", 0.0),
            "vdd_min_v": pwr.get("vdd_min_v"),
            "max_ir_drop_mv": pwr.get("max_ir_drop_mv"),
            "avg_ir_drop_mv": pwr.get("avg_ir_drop_mv"),
            "peak_current_ma": pwr.get("peak_current_ma"),
            "clock_skew_ns": cts.get("clock_skew_ns"),
            "clock_buffers": cts.get("buffer_count"),
            "total_runtime_ms": round(total_rt, 3),
            "peak_rss_mb": get_peak_rss_mb(),
        }

    def run_stage(self, stage: str | int, callback: Optional[ProgressCallback] = None) -> StageResult:
        """Execute a single stage, push undo snapshot, and optionally save checkpoint."""
        idx = _stage_index(stage)
        stage_name = STAGES[idx]
        prov = self._stage_provenance(stage_name)

        self._push_undo_snapshot()
        self._emit(callback, {
            "event": "stage_start",
            "stage": stage_name,
            "stage_index": idx,
            "progress_pct": round((idx / len(STAGES)) * 100.0, 1),
            "provenance": prov,
            "message": f"Starting {stage_name} {prov}",
        })

        res = self._exec_stage(stage_name, idx)
        self.state.current_stage_idx = idx
        self.state.stage_results[stage_name] = res.to_dict()
        self.state.provenance_summary[stage_name] = res.provenance
        if res.status != "fail" and stage_name not in self.state.completed_stages:
            self.state.completed_stages.append(stage_name)

        if self.config.save_checkpoints and stage_name != "export_report":
            try:
                cp = self.save_checkpoint(stage_idx=idx)
                res.checkpoint_path = cp["design_checkpoint"]
                self.state.stage_results[stage_name]["checkpoint_path"] = cp["design_checkpoint"]
            except Exception:
                pass
        elif self.config.save_checkpoints and stage_name == "export_report":
            # Save flow_state.json even after export_report.
            try:
                out_dir = ensure_dir(self.config.work_dir)
                (out_dir / "flow_state.json").write_text(json.dumps(self.state.to_dict(), indent=2), encoding="utf-8")
            except Exception:
                pass

        self._emit(callback, {
            "event": "stage_error" if res.status == "fail" else "stage_done",
            "stage": stage_name,
            "stage_index": idx,
            "progress_pct": round(((idx + 1) / len(STAGES)) * 100.0, 1),
            "provenance": res.provenance,
            "status": res.status,
            "runtime_ms": round(res.runtime_ms, 2),
            "metrics": res.metrics,
            "message": res.message,
            "error": res.error,
        })
        return res

    def run_from(
        self,
        start_stage: str | int,
        end_stage: Optional[str | int] = None,
        callback: Optional[ProgressCallback] = None,
        restore_prior_checkpoint: bool = False,
    ) -> List[StageResult]:
        """Run stages `[start_stage .. end_stage]` sequentially."""
        self.clear_pause()
        s_idx = _stage_index(start_stage)
        e_idx = _stage_index(end_stage) if end_stage is not None else len(STAGES) - 1
        if e_idx < s_idx:
            raise ValueError(f"end_stage ({STAGES[e_idx]}) precedes start_stage ({STAGES[s_idx]})")

        if restore_prior_checkpoint and s_idx > 0:
            prior_name = STAGES[s_idx - 1]
            prior_cp = self.state.stage_checkpoints.get(prior_name)
            if prior_cp and Path(prior_cp).is_file():
                self.design = self.core.Design.load_json(prior_cp)

        # Invalidate downstream state cleanly.
        for k in range(s_idx, len(STAGES)):
            sname = STAGES[k]
            self.state.stage_results.pop(sname, None)
            if sname in self.state.completed_stages:
                self.state.completed_stages.remove(sname)

        results: List[StageResult] = []
        for idx in range(s_idx, e_idx + 1):
            if self._stop_event.is_set():
                break
            if self._pause_event.is_set():
                self.state.paused = True
                self._emit(callback, {
                    "event": "flow_paused",
                    "stage": STAGES[idx],
                    "stage_index": idx,
                    "progress_pct": round((idx / len(STAGES)) * 100.0, 1),
                    "message": f"Flow paused before {STAGES[idx]}",
                })
                break
            res = self.run_stage(idx, callback=callback)
            results.append(res)
            if res.status == "fail":
                break

        if results and results[-1].index == len(STAGES) - 1 and results[-1].status != "fail":
            self._emit(callback, {
                "event": "flow_complete",
                "stage": STAGES[-1],
                "stage_index": len(STAGES) - 1,
                "progress_pct": 100.0,
                "message": "All 14 stages completed.",
            })
        return results

    def resume(self, callback: Optional[ProgressCallback] = None) -> List[StageResult]:
        """Resume from the next stage after `current_stage_idx`."""
        nxt = self.state.current_stage_idx + 1
        if nxt >= len(STAGES):
            return []
        return self.run_from(nxt, callback=callback)

    def run_all(self, callback: Optional[ProgressCallback] = None) -> List[StageResult]:
        """Execute all 14 stages from `rtl_load` through `export_report`."""
        return self.run_from(0, len(STAGES) - 1, callback=callback)


__all__ = [
    "STAGES",
    "FlowConfig",
    "StageResult",
    "FlowState",
    "FlowController",
]
