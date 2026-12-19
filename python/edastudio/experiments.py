"""Batch Experiment Manager: sweeps, retry, checkpoint resume, caching, Pareto & charts."""

from __future__ import annotations

import csv
import itertools
import json
import math
import time
import traceback
from dataclasses import dataclass, field
from pathlib import Path
from typing import Any, Callable, Dict, List, Optional, Sequence, Tuple

from .core import (
    VERSION,
    canonical_json_hash,
    ensure_dir,
    get_git_commit,
    get_peak_rss_mb,
    load_nangate45,
    require_core,
    safe_enum,
    sha256_file,
)
from .external_tools import get_installed_tool_versions
from .flow import FlowConfig, FlowController
from .reporting import generate_experiment_report_html


def _expand_sweep(base: Dict[str, Any], sweep: Optional[Dict[str, Sequence[Any]]]) -> List[Dict[str, Any]]:
    if not sweep:
        return [dict(base)]
    keys = sorted(sweep.keys())
    value_lists = [list(sweep[k]) for k in keys]
    expanded: List[Dict[str, Any]] = []
    for combo in itertools.product(*value_lists):
        item = dict(base)
        for k, v in zip(keys, combo):
            # Support dotted keys like "placement.max_iters"
            if "." in k:
                head, tail = k.split(".", 1)
                sub = dict(item.get(head) or {})
                sub[tail] = v
                item[head] = sub
            else:
                item[k] = v
        expanded.append(item)
    return expanded


@dataclass
class ExperimentJob:
    job_key: str
    design_spec: Dict[str, Any]
    algo_spec: Dict[str, Any]
    seed: int
    params: Dict[str, Any] = field(default_factory=dict)
    attempts: int = 0
    status: str = "pending"  # pending, ok, failed, skipped_cached


def compute_pareto_frontier(
    records: Sequence[Dict[str, Any]],
    x_key: str = "runtime_ms",
    y_key: str = "hpwl_um",
    minimize_x: bool = True,
    minimize_y: bool = True,
    only_ok: bool = True,
) -> List[Dict[str, Any]]:
    """Compute exact 2D non-dominated Pareto frontier sorted by `x_key`."""
    candidates: List[Tuple[float, float, Dict[str, Any]]] = []
    for rec in records:
        if only_ok and rec.get("exit_status") not in ("ok", "skipped_cached", None):
            continue
        xv = rec.get(x_key)
        yv = rec.get(y_key)
        if xv is None or yv is None:
            continue
        try:
            fx, fy = float(xv), float(yv)
        except (TypeError, ValueError):
            continue
        if not (math.isfinite(fx) and math.isfinite(fy)):
            continue
        sx = fx if minimize_x else -fx
        sy = fy if minimize_y else -fy
        candidates.append((sx, sy, rec))

    candidates.sort(key=lambda item: (item[0], item[1]))
    frontier: List[Dict[str, Any]] = []
    best_y = float("inf")
    for sx, sy, rec in candidates:
        if sy < best_y - 1e-12:
            frontier.append(rec)
            best_y = sy
    return frontier


class ExperimentManager:
    """Reproducible batch sweep orchestrator with cache, retry, Pareto & reporting."""

    def __init__(
        self,
        output_dir: str | Path = "experiments_out",
        max_retries: int = 1,
        resume: bool = True,
        cache_enabled: bool = True,
        oss_cad_dir: Optional[str] = None,
    ) -> None:
        self.output_dir = ensure_dir(output_dir)
        self.runs_dir = ensure_dir(self.output_dir / "runs")
        self.cache_path = self.output_dir / "cache.json"
        self.max_retries = max(0, int(max_retries))
        self.resume = bool(resume)
        self.cache_enabled = bool(cache_enabled)
        self.oss_cad_dir = oss_cad_dir

        self.git_commit = get_git_commit()
        self.tool_versions = get_installed_tool_versions(oss_cad_dir=oss_cad_dir)
        self.jobs: List[ExperimentJob] = []
        self.records: List[Dict[str, Any]] = []
        self._cache: Dict[str, Dict[str, Any]] = self._load_cache()

    def _load_cache(self) -> Dict[str, Dict[str, Any]]:
        if not (self.resume or self.cache_enabled) or not self.cache_path.is_file():
            return {}
        try:
            data = json.loads(self.cache_path.read_text(encoding="utf-8"))
            if isinstance(data, dict):
                return data
        except Exception:
            pass
        return {}

    def _save_cache(self) -> None:
        try:
            self.cache_path.write_text(json.dumps(self._cache, indent=2), encoding="utf-8")
        except Exception:
            pass

    def _input_sha256(self, design_spec: Dict[str, Any]) -> str:
        path = design_spec.get("path")
        if path and Path(path).is_file():
            return sha256_file(path)
        rtl_files = design_spec.get("rtl_files") or []
        if rtl_files:
            parts = [sha256_file(p) for p in sorted(rtl_files)]
            return canonical_json_hash(parts)
        return canonical_json_hash({
            k: v for k, v in design_spec.items() if not callable(v)
        })

    def enqueue(
        self,
        designs: Sequence[Dict[str, Any]],
        algorithms: Sequence[Dict[str, Any]],
        seeds: Sequence[int] = (42,),
        param_sweep: Optional[Dict[str, Sequence[Any]]] = None,
    ) -> int:
        """Build the Cartesian experiment queue with deterministic content-hash keys."""
        added = 0
        for dspec in designs:
            input_digest = self._input_sha256(dspec)
            for aspec in algorithms:
                expanded_list = _expand_sweep(aspec, param_sweep)
                for params in expanded_list:
                    for seed in seeds:
                        serializable_algo = {k: v for k, v in params.items() if not callable(v)}
                        key_payload = {
                            "version": VERSION,
                            "design_name": dspec.get("name"),
                            "input_sha256": input_digest,
                            "algo": serializable_algo,
                            "seed": int(seed),
                        }
                        job_key = canonical_json_hash(key_payload)[:24]
                        self.jobs.append(
                            ExperimentJob(
                                job_key=job_key,
                                design_spec=dict(dspec),
                                algo_spec=serializable_algo,
                                seed=int(seed),
                                params=serializable_algo,
                            )
                        )
                        added += 1
        return added

    def _load_design_from_spec(self, dspec: Dict[str, Any], seed: int) -> Any:
        core = require_core()
        loader = dspec.get("loader")
        if callable(loader):
            return loader(seed=seed) if "seed" in getattr(loader, "__code__", object()).co_varnames else loader()

        kind = str(dspec.get("kind", "builtin")).lower()
        name = str(dspec.get("name", "design"))
        if kind == "builtin":
            from . import benchmarks

            gen = dspec.get("generator", name)
            gen_params = dict(dspec.get("params") or {})
            if "seed" not in gen_params:
                gen_params["seed"] = seed
            if gen in ("grid", "synthetic_grid"):
                return benchmarks.make_synthetic_grid_design(**gen_params)
            if gen in ("high_fanout", "hf"):
                return benchmarks.make_high_fanout_design(**gen_params)
            if gen in ("congested", "cong"):
                return benchmarks.make_congested_design(**gen_params)
            if gen in ("macro", "macro_heavy"):
                return benchmarks.make_macro_heavy_design(**gen_params)
            if gen in ("sta_ref", "sta_reference"):
                return benchmarks.make_sta_reference_design(**gen_params)
            raise ValueError(f"Unknown builtin benchmark generator: {gen!r}")

        d = core.Design()
        d.name = name
        if dspec.get("pdk", False):
            load_nangate45(d, include_sram=bool(dspec.get("include_sram", False)), load_liberty=True)
        else:
            d.tech.ensure_default_layers()
            core.ensure_generic_stdcell_lib(d.lib)

        path = dspec.get("path")
        if kind == "json":
            return core.Design.load_json(str(path))
        if kind == "yosys_json":
            core.parse_yosys_json(str(path), d, dspec.get("top", ""))
        elif kind == "verilog":
            core.parse_structural_verilog(str(path), d, dspec.get("top", ""))
        elif kind == "def":
            core.parse_def(str(path), d)
        elif kind == "bookshelf":
            core.parse_bookshelf(str(path), d)
        elif kind == "rtl":
            # Loaded in FlowController via reference_yosys.
            pass
        else:
            raise ValueError(f"Unsupported design kind: {kind!r}")
        return d

    def _run_single_job(self, job: ExperimentJob) -> Dict[str, Any]:
        dspec = job.design_spec
        aspec = job.algo_spec
        algo_name = str(aspec.get("name", aspec.get("place_algo", "default")))
        mode = str(aspec.get("mode", "autonomous"))
        job_dir = ensure_dir(self.runs_dir / job.job_key)
        t0 = time.perf_counter()

        prov = "[EXTERNAL: Yosys/ABC] + [AUTONOMOUS]" if mode == "reference_yosys" else "[AUTONOMOUS]"
        if str(aspec.get("place_backend", "cpu")) == "gpu":
            prov = f"{prov} (GPU)"

        cfg_kwargs: Dict[str, Any] = {
            "mode": mode,
            "design_name": str(dspec.get("name", "design")),
            "top_module": str(dspec.get("top", "")),
            "rtl_files": list(dspec.get("rtl_files") or []),
            "work_dir": str(job_dir),
            "seed": job.seed,
            "oss_cad_dir": self.oss_cad_dir,
            "use_nangate45": bool(dspec.get("pdk", False)),
            "save_checkpoints": False,
            "enable_undo": False,
            "record_frames": False,
            "export_html": False,
            "export_gds": False,
            "export_svg": False,
            "export_csv": False,
            "export_def": False,
            "export_verilog": False,
            "export_sdc": False,
        }
        # Allow flat keys or nested section dicts.
        for k, v in aspec.items():
            if k in ("name", "stages", "placement", "floorplan", "legalize", "detailed_place", "routing", "cts", "sta", "power"):
                continue
            if k in FlowConfig.__dataclass_fields__:
                cfg_kwargs[k] = v

        # Nested overrides mapping cleanly to FlowConfig.
        fp_cfg = aspec.get("floorplan") or {}
        if "macro_algo" in fp_cfg:
            cfg_kwargs["macro_algo"] = fp_cfg["macro_algo"]
        if "sa_iterations" in fp_cfg:
            cfg_kwargs["sa_iterations"] = fp_cfg["sa_iterations"]
        if "core_utilization" in fp_cfg:
            cfg_kwargs["core_utilization"] = fp_cfg["core_utilization"]

        pl_cfg = aspec.get("placement") or {}
        if "algo" in pl_cfg:
            cfg_kwargs["place_algo"] = pl_cfg["algo"]
        if "backend" in pl_cfg:
            cfg_kwargs["place_backend"] = pl_cfg["backend"]
        if "max_iters" in pl_cfg:
            cfg_kwargs["place_max_iters"] = pl_cfg["max_iters"]
        if "target_density" in pl_cfg:
            cfg_kwargs["target_density"] = pl_cfg["target_density"]
        if "use_nesterov" in pl_cfg:
            cfg_kwargs["use_nesterov"] = pl_cfg["use_nesterov"]
        if "use_electrostatic" in pl_cfg:
            cfg_kwargs["use_electrostatic"] = pl_cfg["use_electrostatic"]

        lg_cfg = aspec.get("legalize") or {}
        if "algo" in lg_cfg:
            cfg_kwargs["legalize_algo"] = lg_cfg["algo"]

        rt_cfg = aspec.get("routing") or {}
        if "algo" in rt_cfg:
            cfg_kwargs["route_algo"] = rt_cfg["algo"]
        if "decomp" in rt_cfg:
            cfg_kwargs["net_decomp_algo"] = rt_cfg["decomp"]
        if "gcell_nx" in rt_cfg:
            cfg_kwargs["gcell_nx"] = rt_cfg["gcell_nx"]
        if "gcell_ny" in rt_cfg:
            cfg_kwargs["gcell_ny"] = rt_cfg["gcell_ny"]

        ct_cfg = aspec.get("cts") or {}
        if "algo" in ct_cfg:
            cfg_kwargs["cts_algo"] = ct_cfg["algo"]

        design = self._load_design_from_spec(dspec, job.seed)
        cfg = FlowConfig(**cfg_kwargs)
        ctrl = FlowController(design=design, config=cfg)

        stages_to_run = aspec.get("stages")
        if stages_to_run:
            stage_results = [ctrl.run_stage(s) for s in stages_to_run]
        else:
            stage_results = ctrl.run_all()

        failed = [sr for sr in stage_results if sr.status == "fail"]
        runtime_ms = (time.perf_counter() - t0) * 1000.0
        metrics = ctrl.collect_summary_metrics()
        leg_m = ctrl.state.stage_results.get("legalize", {}).get("metrics", {})
        rec: Dict[str, Any] = {
            "job_key": job.job_key,
            "design": str(dspec.get("name", "design")),
            "algorithm": algo_name,
            "mode": mode,
            "provenance": prov,
            "software_version": VERSION,
            "git_commit": self.git_commit,
            "input_sha256": self._input_sha256(dspec),
            "seed": job.seed,
            "params": job.params,
            "attempts": job.attempts,
            "exit_status": "failed" if failed else "ok",
            "error": failed[0].error if failed else None,
            "runtime_ms": round(runtime_ms, 3),
            "peak_rss_mb": get_peak_rss_mb(),
            "tool_versions": self.tool_versions,
            # Flattened metrics for CSV / Pareto / charts
            "instances": metrics.get("instances"),
            "utilization": metrics.get("utilization"),
            "hpwl_um": metrics.get("hpwl_um"),
            "routed_wl_um": metrics.get("routed_wl_um"),
            "overflow": metrics.get("overflow"),
            "drc_violations": metrics.get("drc_total"),
            "legal": metrics.get("legal"),
            "overlap_count": leg_m.get("overlap_count"),
            "avg_disp_um": leg_m.get("avg_disp_um"),
            "max_disp_um": leg_m.get("max_disp_um"),
            "wns_ns": metrics.get("setup_wns_ns"),
            "tns_ns": metrics.get("setup_tns_ns"),
            "hold_wns_ns": metrics.get("hold_wns_ns"),
            "power_mw": metrics.get("total_power_mw"),
            "max_ir_drop_mv": metrics.get("max_ir_drop_mv"),
            "clock_skew_ns": metrics.get("clock_skew_ns"),
        }
        return rec

    def run(self, callback: Optional[Callable[[Dict[str, Any]], None]] = None) -> List[Dict[str, Any]]:
        """Execute all queued jobs with resume-skip, caching, and bounded retry."""
        self.records.clear()
        total = len(self.jobs)

        for idx, job in enumerate(self.jobs):
            if (self.resume or self.cache_enabled) and job.job_key in self._cache:
                cached = dict(self._cache[job.job_key])
                if cached.get("exit_status") in ("ok", "skipped_cached"):
                    cached["exit_status"] = "skipped_cached"
                    job.status = "skipped_cached"
                    self.records.append(cached)
                    if callback:
                        callback({"event": "job_cached", "index": idx, "total": total, "job_key": job.job_key, "record": cached})
                    continue

            last_err = ""
            final_rec: Optional[Dict[str, Any]] = None
            for attempt in range(self.max_retries + 1):
                job.attempts = attempt + 1
                try:
                    rec = self._run_single_job(job)
                    final_rec = rec
                    if rec["exit_status"] == "ok":
                        job.status = "ok"
                        break
                    last_err = str(rec.get("error") or "stage_failed")
                except Exception as exc:
                    last_err = f"{type(exc).__name__}: {exc}\n{traceback.format_exc(limit=3)}"
                    final_rec = {
                        "job_key": job.job_key,
                        "design": str(job.design_spec.get("name", "design")),
                        "algorithm": str(job.algo_spec.get("name", "default")),
                        "mode": str(job.algo_spec.get("mode", "autonomous")),
                        "provenance": "[AUTONOMOUS]",
                        "software_version": VERSION,
                        "git_commit": self.git_commit,
                        "input_sha256": self._input_sha256(job.design_spec),
                        "seed": job.seed,
                        "params": job.params,
                        "attempts": job.attempts,
                        "exit_status": "failed",
                        "error": last_err,
                        "runtime_ms": 0.0,
                        "peak_rss_mb": get_peak_rss_mb(),
                        "tool_versions": self.tool_versions,
                    }

            assert final_rec is not None
            if final_rec["exit_status"] != "ok":
                job.status = "failed"
            self.records.append(final_rec)

            # Persist per-job record & update cache.
            (self.runs_dir / f"{job.job_key}.json").write_text(json.dumps(final_rec, indent=2), encoding="utf-8")
            if final_rec["exit_status"] == "ok":
                self._cache[job.job_key] = final_rec
                self._save_cache()

            if callback:
                callback({"event": "job_done", "index": idx, "total": total, "job_key": job.job_key, "record": final_rec})

        return list(self.records)

    def export_json(self, path: Optional[str | Path] = None) -> Path:
        out = Path(path) if path else (self.output_dir / "results.json")
        out.parent.mkdir(parents=True, exist_ok=True)
        payload = {
            "software_version": VERSION,
            "git_commit": self.git_commit,
            "tool_versions": self.tool_versions,
            "count": len(self.records),
            "records": self.records,
        }
        out.write_text(json.dumps(payload, indent=2), encoding="utf-8")
        return out

    def export_csv(self, path: Optional[str | Path] = None) -> Path:
        out = Path(path) if path else (self.output_dir / "results.csv")
        out.parent.mkdir(parents=True, exist_ok=True)
        cols = [
            "job_key", "design", "algorithm", "mode", "provenance", "seed",
            "exit_status", "attempts", "instances", "utilization", "hpwl_um",
            "routed_wl_um", "overflow", "drc_violations", "legal", "overlap_count",
            "avg_disp_um", "max_disp_um", "wns_ns", "tns_ns", "hold_wns_ns",
            "power_mw", "max_ir_drop_mv", "clock_skew_ns", "runtime_ms",
            "peak_rss_mb", "software_version", "git_commit", "input_sha256", "error",
        ]
        with out.open("w", encoding="utf-8", newline="") as fh:
            writer = csv.DictWriter(fh, fieldnames=cols, extrasaction="ignore")
            writer.writeheader()
            for rec in self.records:
                writer.writerow(rec)
        return out

    def generate_charts(
        self,
        out_dir: Optional[str | Path] = None,
        formats: Sequence[str] = ("png", "svg"),
    ) -> List[Path]:
        """Generate crisp comparative Matplotlib charts using the headless Agg backend."""
        import matplotlib

        matplotlib.use("Agg", force=True)
        import matplotlib.pyplot as plt
        import numpy as np

        target_dir = ensure_dir(out_dir or (self.output_dir / "charts"))
        ok_recs = [r for r in self.records if r.get("exit_status") in ("ok", "skipped_cached")]
        if not ok_recs:
            return []

        plt.rcParams.update({
            "figure.facecolor": "#0f172a",
            "axes.facecolor": "#131c31",
            "axes.edgecolor": "#334155",
            "axes.labelcolor": "#e2e8f0",
            "xtick.color": "#cbd5e1",
            "ytick.color": "#cbd5e1",
            "text.color": "#e2e8f0",
            "grid.color": "#26334d",
        })
        saved: List[Path] = []
        designs = sorted({str(r.get("design")) for r in ok_recs})
        algos = sorted({str(r.get("algorithm")) for r in ok_recs})
        palette = ["#38bdf8", "#818cf8", "#34d399", "#fbbf24", "#fb7185", "#a78bfa", "#2dd4bf", "#f97316"]

        def _save_fig(fig: Any, stem: str) -> None:
            for fmt in formats:
                p = target_dir / f"{stem}.{fmt}"
                fig.savefig(str(p), dpi=160, bbox_inches="tight", facecolor=fig.get_facecolor())
                saved.append(p)
            plt.close(fig)

        # 1. Grouped HPWL comparison bar chart.
        if any(r.get("hpwl_um") is not None for r in ok_recs):
            fig, ax = plt.subplots(figsize=(9.5, 4.8))
            x = np.arange(len(designs))
            width = 0.78 / max(1, len(algos))
            for ai, algo in enumerate(algos):
                means = []
                stds = []
                for des in designs:
                    vals = [
                        float(r["hpwl_um"])
                        for r in ok_recs
                        if r.get("design") == des and r.get("algorithm") == algo and r.get("hpwl_um") is not None
                    ]
                    means.append(float(np.mean(vals)) if vals else 0.0)
                    stds.append(float(np.std(vals)) if len(vals) > 1 else 0.0)
                offset = (ai - (len(algos) - 1) / 2.0) * width
                ax.bar(x + offset, means, width, yerr=stds if any(stds) else None, label=algo, color=palette[ai % len(palette)], capsize=3, alpha=0.92)
            ax.set_xticks(x)
            ax.set_xticklabels(designs, rotation=15, ha="right")
            ax.set_ylabel("HPWL (µm) — lower is better")
            ax.set_title("HPWL Comparison Across Designs & Algorithms")
            ax.grid(axis="y", linestyle="--", alpha=0.45)
            ax.legend(frameon=False, fontsize=8)
            _save_fig(fig, "hpwl_comparison")

        # 2. Runtime vs HPWL Pareto frontier scatter.
        if any(r.get("hpwl_um") is not None and r.get("runtime_ms") is not None for r in ok_recs):
            frontier = compute_pareto_frontier(ok_recs, x_key="runtime_ms", y_key="hpwl_um", minimize_x=True, minimize_y=True)
            frontier_keys = {r.get("job_key") for r in frontier}
            fig, ax = plt.subplots(figsize=(8.8, 5.2))
            for ai, algo in enumerate(algos):
                pts = [r for r in ok_recs if r.get("algorithm") == algo and r.get("hpwl_um") is not None and r.get("runtime_ms") is not None]
                if not pts:
                    continue
                xs = [float(r["runtime_ms"]) for r in pts]
                ys = [float(r["hpwl_um"]) for r in pts]
                ax.scatter(xs, ys, label=algo, color=palette[ai % len(palette)], s=65, alpha=0.88, edgecolors="#e2e8f0", linewidths=0.4)
            if frontier:
                fxs = [float(r["runtime_ms"]) for r in frontier]
                fys = [float(r["hpwl_um"]) for r in frontier]
                ax.plot(fxs, fys, color="#f43f5e", linestyle="--", linewidth=1.8, label="Pareto Frontier")
                for r in frontier:
                    if r.get("job_key") in frontier_keys:
                        ax.annotate(f"{r.get('algorithm')}", (float(r["runtime_ms"]), float(r["hpwl_um"])), xytext=(6, 6), textcoords="offset points", fontsize=7.5, color="#fda4af")
            ax.set_xlabel("Runtime (ms) — lower is better")
            ax.set_ylabel("HPWL (µm) — lower is better")
            ax.set_title("Runtime vs. HPWL Pareto Frontier")
            ax.grid(True, linestyle="--", alpha=0.4)
            ax.legend(frameon=False, fontsize=8)
            _save_fig(fig, "pareto_runtime_hpwl")

        # 3. Runtime & Power / WNS summary if available.
        extra_metrics = [
            ("runtime_ms", "Total Runtime (ms)", "runtime_comparison"),
            ("power_mw", "Total Power (mW)", "power_comparison"),
            ("wns_ns", "Setup WNS (ns) — higher is better", "wns_comparison"),
        ]
        for key, ylabel, stem in extra_metrics:
            if not any(r.get(key) is not None for r in ok_recs):
                continue
            fig, ax = plt.subplots(figsize=(9.0, 4.4))
            x = np.arange(len(designs))
            width = 0.78 / max(1, len(algos))
            for ai, algo in enumerate(algos):
                vals = []
                for des in designs:
                    vs = [float(r[key]) for r in ok_recs if r.get("design") == des and r.get("algorithm") == algo and r.get(key) is not None]
                    vals.append(float(np.mean(vs)) if vs else 0.0)
                offset = (ai - (len(algos) - 1) / 2.0) * width
                ax.bar(x + offset, vals, width, label=algo, color=palette[ai % len(palette)], alpha=0.9)
            ax.set_xticks(x)
            ax.set_xticklabels(designs, rotation=15, ha="right")
            ax.set_ylabel(ylabel)
            ax.set_title(ylabel)
            ax.grid(axis="y", linestyle="--", alpha=0.45)
            ax.legend(frameon=False, fontsize=8)
            _save_fig(fig, stem)

        return saved

    def export_html_report(
        self,
        path: Optional[str | Path] = None,
        title: str = "EDA STUDIO — Batch Experiment Report",
        chart_paths: Optional[Sequence[str | Path]] = None,
    ) -> Path:
        out = Path(path) if path else (self.output_dir / "experiment_report.html")
        frontier = compute_pareto_frontier(self.records, x_key="runtime_ms", y_key="hpwl_um", minimize_x=True, minimize_y=True)
        # Prefer PNG charts when embedding to keep HTML compact and crisp.
        embed_charts: List[Path] = []
        if chart_paths:
            seen_stems: set[str] = set()
            for p in chart_paths:
                pp = Path(p)
                if pp.suffix.lower() == ".png":
                    embed_charts.append(pp)
                    seen_stems.add(pp.stem)
            for p in chart_paths:
                pp = Path(p)
                if pp.stem not in seen_stems:
                    embed_charts.append(pp)
                    seen_stems.add(pp.stem)

        return generate_experiment_report_html(
            out_path=out,
            records=self.records,
            title=title,
            pareto_records=frontier,
            pareto_axes=("runtime_ms", "hpwl_um"),
            chart_paths=embed_charts,
            tool_versions=self.tool_versions,
        )


def load_experiment_config(path: str | Path) -> Dict[str, Any]:
    """Read a JSON experiment specification file."""
    return json.loads(Path(path).read_text(encoding="utf-8"))


__all__ = [
    "ExperimentJob",
    "ExperimentManager",
    "compute_pareto_frontier",
    "load_experiment_config",
]
