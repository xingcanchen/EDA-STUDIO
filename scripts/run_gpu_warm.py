from __future__ import annotations

import json
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "python"))

from edastudio import core  # noqa: E402
from edastudio.benchmarks import make_synthetic_grid_design  # noqa: E402
from edastudio.gpu_placement import compare_cpu_vs_gpu, probe_cuda, run_gpu_analytical_placement  # noqa: E402


def main() -> int:
    cuda = probe_cuda()
    print("CUDA probe:", cuda)
    if cuda["usable"]:
        dw = make_synthetic_grid_design(256, seed=1)
        core.run_floorplan(dw, core.FloorplanParams(), False)
        run_gpu_analytical_placement(dw, {"max_iters": 5, "record_frames": False}, device="cuda")

    rows = []
    for n in [1000, 10000, 50000, 100000]:
        d = make_synthetic_grid_design(n, seed=42)
        fp = core.FloorplanParams()
        fp.generate_tracks = False
        core.run_floorplan(d, fp, False)
        rp = core.PlacementParams()
        rp.algo = core.PlacementAlgo.Random
        rp.seed = 42
        rp.record_frames = False
        core.run_global_placement(d, rp)
        cmp = compare_cpu_vs_gpu(d, max_iters=60, seed=42)
        out = {"n_cells": n, **{k: v for k, v in cmp.items() if k not in ("cpu_history", "gpu_history")}}
        rows.append(out)
        print(
            f"WARM N={n:6d} | dev={out.get('gpu_device_used')} | "
            f"CPU={out.get('cpu_runtime_ms', 0):7.1f}ms (HPWL {out.get('cpu_hpwl_um', 0):.0f}) | "
            f"GPU={out.get('gpu_runtime_ms', 0):7.1f}ms (HPWL {out.get('gpu_hpwl_um', 0):.0f}) | "
            f"speedup={out.get('speedup', 0):.3f}x | diff={out.get('hpwl_rel_diff', 0)*100:.2f}%"
        )

    out_path = ROOT / "outputs" / "benchmarks" / "gpu_warm_benchmark.json"
    out_path.write_text(json.dumps({"cuda_probe": cuda, "warmed_comparisons": rows}, indent=2), encoding="utf-8")
    print("Saved", out_path)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
