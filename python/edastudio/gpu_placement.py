"""GPU-accelerated Weighted-Average + 2D FFT Electrostatic Analytical Placement.

Uses PyTorch CUDA (RTX 4090 / CUDA 13.2) when free VRAM permits, with safe
VRAM probing and graceful fallback to PyTorch CPU on low-VRAM or OOM conditions.
All calculations are [AUTONOMOUS] EDA STUDIO implementations.
"""

from __future__ import annotations

import math
import time
from typing import Any, Dict, List, Optional, Tuple

import numpy as np

try:
    import torch
    _TORCH_IMPORT_ERROR: Optional[str] = None
except Exception as exc:  # pragma: no cover - environment dependent
    torch = None  # type: ignore[assignment]
    _TORCH_IMPORT_ERROR = str(exc)

try:
    from . import _edastudio_core as _core
except Exception:  # pragma: no cover - allow direct script import before build
    try:
        import _edastudio_core as _core  # type: ignore[no-redef]
    except Exception:
        _core = None  # type: ignore[assignment]


_DEFAULT_PARAMS: Dict[str, Any] = {
    "max_iters": 150,
    "target_density": 0.70,
    "grid_nx": 16,
    "grid_ny": 16,
    "gamma_ratio": 0.04,
    "initial_lambda": 1e-4,
    "lambda_growth": 1.08,
    "learning_rate": 0.08,
    "use_nesterov": True,
    "convergence_overflow": 0.12,
    "seed": 42,
    "record_every": 5,
    "record_frames": True,
    "min_free_vram_mb": 128.0,
}


def probe_cuda(min_free_mb: float = 128.0) -> Dict[str, Any]:
    """Safely probe PyTorch CUDA availability and free VRAM via mem_get_info()."""
    info: Dict[str, Any] = {
        "available": False,
        "usable": False,
        "device_name": "",
        "free_vram_mb": 0.0,
        "total_vram_mb": 0.0,
        "torch_version": None,
        "cuda_version": None,
        "reason": "",
    }
    if torch is None:
        info["reason"] = f"PyTorch unavailable: {_TORCH_IMPORT_ERROR}"
        return info

    info["torch_version"] = str(torch.__version__)
    info["cuda_version"] = str(torch.version.cuda) if torch.version.cuda else None

    if not torch.cuda.is_available():
        info["reason"] = "CUDA not available in current PyTorch runtime."
        return info

    try:
        info["available"] = True
        info["device_name"] = str(torch.cuda.get_device_name(0))
        free_b, total_b = torch.cuda.mem_get_info(0)
        free_mb = float(free_b) / (1024.0 * 1024.0)
        total_mb = float(total_b) / (1024.0 * 1024.0)
        info["free_vram_mb"] = round(free_mb, 2)
        info["total_vram_mb"] = round(total_mb, 2)
        if free_mb >= float(min_free_mb):
            info["usable"] = True
            info["reason"] = f"CUDA ready ({free_mb:.1f} MiB free / {total_mb:.1f} MiB total)"
        else:
            info["usable"] = False
            info["reason"] = (
                f"Insufficient free VRAM: {free_mb:.1f} MiB free < {min_free_mb:.1f} MiB required"
            )
    except Exception as exc:
        info["usable"] = False
        info["reason"] = f"CUDA probe failed: {exc}"
    return info


def _transform_offset(ox: float, oy: float, w: float, h: float, orient_val: int) -> Tuple[float, float]:
    """Match C++ edastudio::transform_point() for Orient enum integer values."""
    # Orient: N=0, S=1, E=2, W=3, FN=4, FS=5, FE=6, FW=7
    if orient_val == 0:    # N
        return ox, oy
    if orient_val == 4:    # FN
        return w - ox, oy
    if orient_val == 1:    # S
        return w - ox, h - oy
    if orient_val == 5:    # FS
        return ox, h - oy
    if orient_val == 2:    # E
        return oy, w - ox
    if orient_val == 6:    # FE
        return oy, ox
    if orient_val == 3:    # W
        return h - oy, ox
    if orient_val == 7:    # FW
        return h - oy, w - ox
    return ox, oy


def _extract_problem(design: Any) -> Dict[str, Any]:
    """Extract compact NumPy arrays from a C++ Design object."""
    dbu = float(design.tech.dbu_per_micron) if design.tech.dbu_per_micron > 0 else 1000.0
    inv_dbu = 1.0 / dbu

    core = design.core_area
    if core.width() <= 0 or core.height() <= 0:
        core = design.die_area
    core_x0 = float(core.x0) * inv_dbu
    core_y0 = float(core.y0) * inv_dbu
    core_x1 = float(core.x1) * inv_dbu
    core_y1 = float(core.y1) * inv_dbu
    core_w = max(1e-3, core_x1 - core_x0)
    core_h = max(1e-3, core_y1 - core_y0)

    rects = np.asarray(design.export_instance_rects_um(), dtype=np.float64)
    flags = np.asarray(design.export_instance_flags(), dtype=np.uint8)
    n_insts = int(rects.shape[0])

    is_movable = ((flags & 1) == 0) & ((flags & 2) == 0)  # not macro & not fixed
    var_to_inst = np.nonzero(is_movable)[0].astype(np.int64)
    inst_to_var = np.full(n_insts, -1, dtype=np.int64)
    inst_to_var[var_to_inst] = np.arange(var_to_inst.shape[0], dtype=np.int64)

    n_vars = int(var_to_inst.shape[0])
    init_ll_x = rects[:, 0].copy() if n_insts > 0 else np.empty(0, dtype=np.float64)
    init_ll_y = rects[:, 1].copy() if n_insts > 0 else np.empty(0, dtype=np.float64)
    all_w = rects[:, 2].copy() if n_insts > 0 else np.empty(0, dtype=np.float64)
    all_h = rects[:, 3].copy() if n_insts > 0 else np.empty(0, dtype=np.float64)

    half_w = (0.5 * all_w[var_to_inst]).astype(np.float32) if n_vars > 0 else np.empty(0, dtype=np.float32)
    half_h = (0.5 * all_h[var_to_inst]).astype(np.float32) if n_vars > 0 else np.empty(0, dtype=np.float32)
    area = np.maximum(1e-6, (all_w[var_to_inst] * all_h[var_to_inst])).astype(np.float32) if n_vars > 0 else np.empty(0, dtype=np.float32)
    orig_cx = (init_ll_x[var_to_inst] + 0.5 * all_w[var_to_inst]).astype(np.float32) if n_vars > 0 else np.empty(0, dtype=np.float32)
    orig_cy = (init_ll_y[var_to_inst] + 0.5 * all_h[var_to_inst]).astype(np.float32) if n_vars > 0 else np.empty(0, dtype=np.float32)

    fixed_mask = ~is_movable
    fixed_rects = rects[fixed_mask] if n_insts > 0 else np.empty((0, 4), dtype=np.float64)

    invalid_id = int(_core.INVALID_ID) if _core is not None else 0xFFFFFFFF
    instances = design.instances
    pins = design.pins
    ports = design.ports
    nets = design.nets

    mov_pin_net: List[int] = []
    mov_pin_var: List[int] = []
    mov_pin_dx: List[float] = []
    mov_pin_dy: List[float] = []
    fix_pin_net: List[int] = []
    fix_pin_x: List[float] = []
    fix_pin_y: List[float] = []
    net_weights: List[float] = []
    fixed_only_hpwl = 0.0

    for net in nets:
        # NetUse: Signal=0, Clock=1, Power=2, Ground=3, Reset=4
        use_val = int(net.use)
        if use_val in (1, 2, 3):
            continue

        tmp_mov: List[Tuple[int, float, float]] = []
        tmp_fix: List[Tuple[float, float]] = []
        for pid in net.pin_ids:
            if pid >= len(pins):
                continue
            pin = pins[pid]
            iid = int(pin.inst_id)
            if iid != invalid_id and iid < n_insts:
                v = int(inst_to_var[iid])
                if v >= 0:
                    inst = instances[iid]
                    bw = float(inst.width) * inv_dbu
                    bh = float(inst.height) * inv_dbu
                    ox, oy = _transform_offset(
                        float(pin.offset.x) * inv_dbu,
                        float(pin.offset.y) * inv_dbu,
                        bw,
                        bh,
                        int(inst.orient),
                    )
                    dx = ox - float(half_w[v])
                    dy = oy - float(half_h[v])
                    tmp_mov.append((v, dx, dy))
                else:
                    loc = design.pin_location(pid)
                    tmp_fix.append((float(loc.x) * inv_dbu, float(loc.y) * inv_dbu))
            else:
                port_id = int(pin.port_id)
                if port_id != invalid_id and port_id < len(ports):
                    pt = ports[port_id]
                    tmp_fix.append((float(pt.x) * inv_dbu, float(pt.y) * inv_dbu))

        if len(tmp_mov) + len(tmp_fix) < 2:
            continue
        w_val = float(net.weight) if float(net.weight) > 0.0 else 1.0
        if not tmp_mov:
            xs = [f[0] for f in tmp_fix]
            ys = [f[1] for f in tmp_fix]
            fixed_only_hpwl += w_val * ((max(xs) - min(xs)) + (max(ys) - min(ys)))
            continue

        nid = len(net_weights)
        net_weights.append(w_val)
        for v, dx, dy in tmp_mov:
            mov_pin_net.append(nid)
            mov_pin_var.append(v)
            mov_pin_dx.append(dx)
            mov_pin_dy.append(dy)
        for fx, fy in tmp_fix:
            fix_pin_net.append(nid)
            fix_pin_x.append(fx)
            fix_pin_y.append(fy)

    return {
        "inv_dbu": inv_dbu,
        "core_x0": core_x0,
        "core_y0": core_y0,
        "core_x1": core_x1,
        "core_y1": core_y1,
        "core_w": core_w,
        "core_h": core_h,
        "n_insts": n_insts,
        "n_vars": n_vars,
        "var_to_inst": var_to_inst,
        "init_ll_x": init_ll_x,
        "init_ll_y": init_ll_y,
        "half_w": half_w,
        "half_h": half_h,
        "area": area,
        "total_movable_area": float(np.sum(area)) if n_vars > 0 else 0.0,
        "avg_cell_area": float(np.mean(area)) if n_vars > 0 else 1.0,
        "orig_cx": orig_cx,
        "orig_cy": orig_cy,
        "fixed_rects": fixed_rects,
        "net_weights": np.asarray(net_weights, dtype=np.float32),
        "mov_pin_net": np.asarray(mov_pin_net, dtype=np.int64),
        "mov_pin_var": np.asarray(mov_pin_var, dtype=np.int64),
        "mov_pin_dx": np.asarray(mov_pin_dx, dtype=np.float32),
        "mov_pin_dy": np.asarray(mov_pin_dy, dtype=np.float32),
        "fix_pin_net": np.asarray(fix_pin_net, dtype=np.int64),
        "fix_pin_x": np.asarray(fix_pin_x, dtype=np.float32),
        "fix_pin_y": np.asarray(fix_pin_y, dtype=np.float32),
        "fixed_only_hpwl": fixed_only_hpwl,
    }


def _estimate_footprint_mb(prob: Dict[str, Any], nx: int, ny: int) -> float:
    """Conservative float32 VRAM footprint estimate in MiB (with workspace headroom)."""
    n_vars = prob["n_vars"]
    n_nets = len(prob["net_weights"])
    n_mp = len(prob["mov_pin_net"])
    n_fp = len(prob["fix_pin_net"])
    grid_bytes = (2 * ny) * (2 * nx) * 16 * 8  # FFT buffers + mirrored planes
    vec_bytes = n_vars * 4 * 48 + n_nets * 4 * 24 + (n_mp + n_fp) * 8 * 16
    total_bytes = grid_bytes + vec_bytes + 16 * 1024 * 1024  # 16 MiB CUDA context safety pad
    return float(total_bytes) / (1024.0 * 1024.0)


def _compute_fixed_density_np(prob: Dict[str, Any], nx: int, ny: int) -> np.ndarray:
    """Exact rectangle-to-bin fixed/macro density grid (row-major [ny, nx])."""
    grid = np.zeros((ny, nx), dtype=np.float32)
    fixed_rects = prob["fixed_rects"]
    if fixed_rects.shape[0] == 0:
        return grid
    cx0, cy0 = prob["core_x0"], prob["core_y0"]
    cx1, cy1 = prob["core_x1"], prob["core_y1"]
    bw = prob["core_w"] / float(nx)
    bh = prob["core_h"] / float(ny)
    inv_area = 1.0 / (bw * bh)

    for r in fixed_rects:
        x0 = max(cx0, float(r[0]))
        y0 = max(cy0, float(r[1]))
        x1 = min(cx1, float(r[0] + r[2]))
        y1 = min(cy1, float(r[1] + r[3]))
        if x1 <= x0 or y1 <= y0:
            continue
        ix0 = max(0, min(nx - 1, int((x0 - cx0) / bw)))
        ix1 = max(0, min(nx - 1, int((x1 - cx0) / bw)))
        iy0 = max(0, min(ny - 1, int((y0 - cy0) / bh)))
        iy1 = max(0, min(ny - 1, int((y1 - cy0) / bh)))
        for iy in range(iy0, iy1 + 1):
            by0 = cy0 + iy * bh
            oy = min(y1, by0 + bh) - max(y0, by0)
            if oy <= 0.0:
                continue
            for ix in range(ix0, ix1 + 1):
                bx0 = cx0 + ix * bw
                ox = min(x1, bx0 + bw) - max(x0, bx0)
                if ox > 0.0:
                    grid[iy, ix] += float(ox * oy * inv_area)
    return grid


def _run_pytorch_solver(
    prob: Dict[str, Any],
    params: Dict[str, Any],
    dev: "torch.device",
) -> Tuple[np.ndarray, np.ndarray, float, float, int, List[Dict[str, Any]], List[Dict[str, Any]]]:
    """Run vectorized WA + mirrored 2D FFT Electrostatic + Nesterov solver on `dev`."""
    nx = max(4, min(128, int(params["grid_nx"])))
    ny = max(4, min(128, int(params["grid_ny"])))
    max_iters = max(1, int(params["max_iters"]))
    target_density = max(0.1, min(2.0, float(params["target_density"])))
    gamma_ratio = float(params["gamma_ratio"])
    initial_lambda = max(1e-7, float(params["initial_lambda"]))
    lambda_growth = max(1.001, float(params["lambda_growth"]))
    lr = float(params["learning_rate"])
    use_nesterov = bool(params["use_nesterov"])
    conv_ov = float(params["convergence_overflow"])
    seed = int(params["seed"])
    record_every = max(1, int(params["record_every"]))
    record_frames = bool(params["record_frames"])

    n_vars = prob["n_vars"]
    n_insts = prob["n_insts"]
    n_nets = int(prob["net_weights"].shape[0])

    core_x0 = float(prob["core_x0"])
    core_y0 = float(prob["core_y0"])
    core_x1 = float(prob["core_x1"])
    core_y1 = float(prob["core_y1"])
    core_w = float(prob["core_w"])
    core_h = float(prob["core_h"])
    bw = core_w / float(nx)
    bh = core_h / float(ny)
    bin_area = bw * bh
    total_mov_area = max(1e-9, float(prob["total_movable_area"]))

    if n_vars == 0:
        return prob["init_ll_x"], prob["init_ll_y"], 0.0, 0.0, 0, [], []

    torch.manual_seed(seed)
    dtype = torch.float32

    half_w = torch.tensor(prob["half_w"], dtype=dtype, device=dev)
    half_h = torch.tensor(prob["half_h"], dtype=dtype, device=dev)
    area = torch.tensor(prob["area"], dtype=dtype, device=dev)
    charge = area / max(1e-9, float(prob["avg_cell_area"]))
    orig_cx = torch.tensor(prob["orig_cx"], dtype=dtype, device=dev)
    orig_cy = torch.tensor(prob["orig_cy"], dtype=dtype, device=dev)

    cx_min_t = core_x0 + half_w
    cx_max_t = torch.maximum(cx_min_t, core_x1 - half_w)
    cy_min_t = core_y0 + half_h
    cy_max_t = torch.maximum(cy_min_t, core_y1 - half_h)

    cx = orig_cx.clone()
    cy = orig_cy.clone()

    # Mirror CPU initialization: if cells are collapsed, jitter around core center
    span_x = float((cx.max() - cx.min()).item()) if n_vars > 1 else 0.0
    span_y = float((cy.max() - cy.min()).item()) if n_vars > 1 else 0.0
    if span_x < 0.05 * core_w and span_y < 0.05 * core_h:
        rng = np.random.default_rng(seed)
        jx = rng.uniform(-0.08, 0.08, size=n_vars).astype(np.float32) * core_w
        jy = rng.uniform(-0.08, 0.08, size=n_vars).astype(np.float32) * core_h
        cx = torch.clamp(torch.tensor(0.5 * (core_x0 + core_x1) + jx, dtype=dtype, device=dev), cx_min_t, cx_max_t)
        cy = torch.clamp(torch.tensor(0.5 * (core_y0 + core_y1) + jy, dtype=dtype, device=dev), cy_min_t, cy_max_t)

    # Pin / net tensors
    has_nets = n_nets > 0
    if has_nets:
        net_w = torch.tensor(prob["net_weights"], dtype=dtype, device=dev)
        mp_net = torch.tensor(prob["mov_pin_net"], dtype=torch.int64, device=dev)
        mp_var = torch.tensor(prob["mov_pin_var"], dtype=torch.int64, device=dev)
        mp_dx = torch.tensor(prob["mov_pin_dx"], dtype=dtype, device=dev)
        mp_dy = torch.tensor(prob["mov_pin_dy"], dtype=dtype, device=dev)
        has_fix = prob["fix_pin_net"].shape[0] > 0
        if has_fix:
            fp_net = torch.tensor(prob["fix_pin_net"], dtype=torch.int64, device=dev)
            fp_x = torch.tensor(prob["fix_pin_x"], dtype=dtype, device=dev)
            fp_y = torch.tensor(prob["fix_pin_y"], dtype=dtype, device=dev)
        else:
            fp_net = fp_x = fp_y = None
    else:
        net_w = mp_net = mp_var = mp_dx = mp_dy = fp_net = fp_x = fp_y = None
        has_fix = False

    fixed_rho = torch.tensor(_compute_fixed_density_np(prob, nx, ny), dtype=dtype, device=dev)

    # Precompute 2D FFT wavevectors for mirrored even-periodic domain [2*ny, 2*nx] (Neumann BC)
    lref = math.sqrt(max(1e-6, core_w * core_h))
    dx_norm = (core_w / lref) / float(nx)
    dy_norm = (core_h / lref) / float(ny)
    kx = 2.0 * math.pi * torch.fft.rfftfreq(2 * nx, d=dx_norm, device=dev, dtype=dtype).view(1, -1)
    ky = 2.0 * math.pi * torch.fft.fftfreq(2 * ny, d=dy_norm, device=dev, dtype=dtype).view(-1, 1)
    k2 = kx * kx + ky * ky
    k2[0, 0] = 1.0  # avoid division by zero; DC component zeroed explicitly

    def wa_wl_and_grad(x: torch.Tensor, y: torch.Tensor, gamma: float) -> Tuple[torch.Tensor, torch.Tensor, torch.Tensor, float]:
        if not has_nets:
            z = torch.zeros_like(x)
            return torch.tensor(0.0, dtype=dtype, device=dev), z, z, float(prob["fixed_only_hpwl"])

        inv_g = 1.0 / max(1e-6, gamma)
        neg_inf = -1e30
        pos_inf = 1e30

        def eval_axis(coords: torch.Tensor, mp_off: torch.Tensor, fp_c: Optional[torch.Tensor]) -> Tuple[torch.Tensor, torch.Tensor, torch.Tensor]:
            m_pos = coords[mp_var] + mp_off
            vmax = torch.full((n_nets,), neg_inf, dtype=dtype, device=dev)
            vmin = torch.full((n_nets,), pos_inf, dtype=dtype, device=dev)
            vmax.scatter_reduce_(0, mp_net, m_pos, reduce="amax", include_self=True)
            vmin.scatter_reduce_(0, mp_net, m_pos, reduce="amin", include_self=True)
            if has_fix and fp_c is not None:
                vmax.scatter_reduce_(0, fp_net, fp_c, reduce="amax", include_self=True)
                vmin.scatter_reduce_(0, fp_net, fp_c, reduce="amin", include_self=True)

            hpwl_axis = torch.sum(net_w * (vmax - vmin))

            dmax_m = m_pos - vmax[mp_net]
            dmin_m = m_pos - vmin[mp_net]
            a_m = torch.exp(dmax_m * inv_g)
            b_m = torch.exp(-dmin_m * inv_g)

            sp = torch.zeros((n_nets,), dtype=dtype, device=dev)
            sm = torch.zeros((n_nets,), dtype=dtype, device=dev)
            tp = torch.zeros((n_nets,), dtype=dtype, device=dev)
            tm = torch.zeros((n_nets,), dtype=dtype, device=dev)
            sp.scatter_add_(0, mp_net, a_m)
            sm.scatter_add_(0, mp_net, b_m)
            tp.scatter_add_(0, mp_net, dmax_m * a_m)
            tm.scatter_add_(0, mp_net, dmin_m * b_m)

            if has_fix and fp_c is not None:
                dmax_f = fp_c - vmax[fp_net]
                dmin_f = fp_c - vmin[fp_net]
                a_f = torch.exp(dmax_f * inv_g)
                b_f = torch.exp(-dmin_f * inv_g)
                sp.scatter_add_(0, fp_net, a_f)
                sm.scatter_add_(0, fp_net, b_f)
                tp.scatter_add_(0, fp_net, dmax_f * a_f)
                tm.scatter_add_(0, fp_net, dmin_f * b_f)

            inv_sp = 1.0 / torch.clamp(sp, min=1e-30)
            inv_sm = 1.0 / torch.clamp(sm, min=1e-30)
            mu_p_off = tp * inv_sp
            mu_m_off = tm * inv_sm

            wl_axis = torch.sum(net_w * ((vmax - vmin) + mu_p_off - mu_m_off))

            gp = (a_m * inv_sp[mp_net]) * (1.0 + (dmax_m - mu_p_off[mp_net]) * inv_g)
            gm = (b_m * inv_sm[mp_net]) * (1.0 - (dmin_m - mu_m_off[mp_net]) * inv_g)
            g_pin = net_w[mp_net] * (gp - gm)

            g_var = torch.zeros_like(coords)
            g_var.scatter_add_(0, mp_var, g_pin)
            return wl_axis, g_var, hpwl_axis

        wlx, gx, hx = eval_axis(x, mp_dx, fp_x)
        wly, gy, hy = eval_axis(y, mp_dy, fp_y)
        return wlx + wly, gx, gy, float((hx + hy).item()) + float(prob["fixed_only_hpwl"])

    def density_and_field(x: torch.Tensor, y: torch.Tensor) -> Tuple[torch.Tensor, torch.Tensor, torch.Tensor, float, float]:
        # Bilinear splat of cell areas onto [ny, nx] density grid (pure GPU scatter_add_)
        gx = torch.clamp((x - core_x0) / bw - 0.5, 0.0, float(nx - 1))
        gy = torch.clamp((y - core_y0) / bh - 0.5, 0.0, float(ny - 1))
        ix0 = torch.clamp(gx.floor().to(torch.int64), 0, nx - 1)
        iy0 = torch.clamp(gy.floor().to(torch.int64), 0, ny - 1)
        ix1 = torch.clamp(ix0 + 1, 0, nx - 1)
        iy1 = torch.clamp(iy0 + 1, 0, ny - 1)
        tx = gx - ix0.to(dtype)
        ty = gy - iy0.to(dtype)

        w00 = (1.0 - tx) * (1.0 - ty)
        w10 = tx * (1.0 - ty)
        w01 = (1.0 - tx) * ty
        w11 = tx * ty

        norm_a = area / bin_area
        flat_rho = torch.zeros((ny * nx,), dtype=dtype, device=dev)
        i00 = iy0 * nx + ix0
        i10 = iy0 * nx + ix1
        i01 = iy1 * nx + ix0
        i11 = iy1 * nx + ix1
        flat_rho.scatter_add_(0, i00, norm_a * w00)
        flat_rho.scatter_add_(0, i10, norm_a * w10)
        flat_rho.scatter_add_(0, i01, norm_a * w01)
        flat_rho.scatter_add_(0, i11, norm_a * w11)

        rho = flat_rho.view(ny, nx) + fixed_rho
        excess = torch.clamp(rho - target_density, min=0.0)
        ov_val = float((torch.sum(excess) * bin_area / total_mov_area).item())
        max_d = float(torch.max(rho).item())

        # Mirror excess density evenly to [2*ny, 2*nx] for Neumann BC via 2D rfft2
        top = torch.cat([excess, torch.flip(excess, dims=[1])], dim=1)
        bot = torch.flip(top, dims=[0])
        rho_sym = torch.cat([top, bot], dim=0)

        rho_hat = torch.fft.rfft2(rho_sym)
        rho_hat[0, 0] = 0.0
        phi_hat = rho_hat / k2

        # E = -grad(phi) => -i * k * phi_hat
        ex_full = torch.fft.irfft2(-1j * kx * phi_hat, s=(2 * ny, 2 * nx))
        ey_full = torch.fft.irfft2(-1j * ky * phi_hat, s=(2 * ny, 2 * nx))
        ex_flat = ex_full[:ny, :nx].reshape(-1)
        ey_flat = ey_full[:ny, :nx].reshape(-1)

        fx = charge * (w00 * ex_flat[i00] + w10 * ex_flat[i10] + w01 * ex_flat[i01] + w11 * ex_flat[i11])
        fy = charge * (w00 * ey_flat[i00] + w10 * ey_flat[i10] + w01 * ey_flat[i01] + w11 * ey_flat[i11])
        return rho, fx, fy, ov_val, max_d

    gamma0 = max(0.5, gamma_ratio * 0.5 * (core_w + core_h))
    max_step = 0.06 * min(core_w, core_h)
    min_step = 1e-4 * min(core_w, core_h)

    if n_insts > 200000:
        frame_cap = 4 if record_frames else 0
    elif n_insts > 50000:
        frame_cap = 12 if record_frames else 0
    else:
        frame_cap = 40 if record_frames else 0
    frame_step = max(record_every, (max_iters + frame_cap - 1) // frame_cap) if frame_cap > 0 else max_iters + 1

    u_x, u_y = cx.clone(), cy.clone()
    look_x, look_y = cx.clone(), cy.clone()
    prev_look_x: Optional[torch.Tensor] = None
    prev_look_y: Optional[torch.Tensor] = None
    prev_gx: Optional[torch.Tensor] = None
    prev_gy: Optional[torch.Tensor] = None
    best_x, best_y = cx.clone(), cy.clone()
    best_ov = float("inf")
    best_hpwl = float("inf")

    a_nest = 1.0
    lam = initial_lambda
    d_scale = 1.0
    d_scale_init = False
    history: List[Dict[str, Any]] = []
    frames: List[Dict[str, Any]] = []
    iters_run = 0
    var_to_inst = prob["var_to_inst"]

    for it in range(max_iters):
        prog = float(it) / float(max(1, max_iters - 1))
        gamma = gamma0 * (1.0 - 0.35 * prog)

        smooth_wl, gx_wl, gy_wl, hpwl_um = wa_wl_and_grad(look_x, look_y, gamma)
        rho, fx_d, fy_d, ov_val, max_d = density_and_field(look_x, look_y)

        wl_l1 = float((torch.sum(gx_wl.abs()) + torch.sum(gy_wl.abs())).item())
        d_l1 = float((torch.sum(fx_d.abs()) + torch.sum(fy_d.abs())).item())
        if not d_scale_init and d_l1 > 1e-12 and wl_l1 > 1e-12:
            d_scale = wl_l1 / d_l1
            d_scale_init = True

        eff_lam = lam * d_scale
        gx_tot = gx_wl - eff_lam * fx_d
        gy_tot = gy_wl - eff_lam * fy_d

        grad_norm = float(torch.sqrt(torch.sum(gx_tot * gx_tot) + torch.sum(gy_tot * gy_tot)).item())
        rms_g = grad_norm / math.sqrt(float(2 * n_vars))

        step_alpha = (lr * 0.25 * min(core_w, core_h) / rms_g) if rms_g > 1e-9 else min_step
        if prev_look_x is not None and prev_look_y is not None and prev_gx is not None and prev_gy is not None:
            dx_sq = float((torch.sum((look_x - prev_look_x) ** 2) + torch.sum((look_y - prev_look_y) ** 2)).item())
            dg_sq = float((torch.sum((gx_tot - prev_gx) ** 2) + torch.sum((gy_tot - prev_gy) ** 2)).item())
            if dg_sq > 1e-18 and dx_sq > 1e-18:
                bb_step = math.sqrt(dx_sq / dg_sq)
                step_alpha = min(step_alpha * 1.5, bb_step * 0.9)
        max_alpha = (max_step / rms_g) if rms_g > 1e-9 else max_step
        step_alpha = max(min_step / max(rms_g, 1.0), min(max(min_step, max_alpha), step_alpha))

        if it == 0 or it == max_iters - 1 or it % record_every == 0:
            avg_disp = float(torch.mean(torch.sqrt((look_x - orig_cx) ** 2 + (look_y - orig_cy) ** 2)).item())
            history.append({
                "iter": it,
                "hpwl_um": hpwl_um,
                "smooth_wl_um": float(smooth_wl.item()),
                "overflow": ov_val,
                "max_density": max_d,
                "lambda": lam,
                "grad_norm": grad_norm,
                "avg_disp_um": avg_disp,
            })

        if frame_cap > 0 and len(frames) < frame_cap and (it == 0 or it == max_iters - 1 or it % frame_step == 0):
            xs_all = prob["init_ll_x"].astype(np.float32).copy()
            ys_all = prob["init_ll_y"].astype(np.float32).copy()
            xs_all[var_to_inst] = (look_x - half_w).detach().cpu().numpy()
            ys_all[var_to_inst] = (look_y - half_h).detach().cpu().numpy()
            frames.append({
                "iter": it,
                "hpwl_um": hpwl_um,
                "overflow": ov_val,
                "xs_um": xs_all,
                "ys_um": ys_all,
                "density_grid": rho.detach().cpu().numpy().reshape(-1).astype(np.float32),
                "grid_nx": nx,
                "grid_ny": ny,
            })

        feasible = ov_val <= conv_ov
        if (feasible and (best_ov > conv_ov or hpwl_um < best_hpwl)) or (
            not feasible and best_ov > conv_ov and ov_val < best_ov
        ):
            best_ov = ov_val
            best_hpwl = hpwl_um
            best_x = look_x.clone()
            best_y = look_y.clone()

        iters_run = it + 1
        if it >= 15 and feasible:
            best_x, best_y = look_x.clone(), look_y.clone()
            best_ov = ov_val
            break

        dx = -step_alpha * gx_tot
        dy = -step_alpha * gy_tot
        mag = torch.sqrt(dx * dx + dy * dy)
        clip_s = torch.clamp(max_step / torch.clamp(mag, min=1e-12), max=1.0)
        u_nx = torch.clamp(look_x + dx * clip_s, cx_min_t, cx_max_t)
        u_ny = torch.clamp(look_y + dy * clip_s, cy_min_t, cy_max_t)

        restart_dot = float((torch.sum(gx_tot * (u_nx - u_x)) + torch.sum(gy_tot * (u_ny - u_y))).item())

        prev_look_x = look_x.clone()
        prev_look_y = look_y.clone()
        prev_gx = gx_tot.clone()
        prev_gy = gy_tot.clone()

        if use_nesterov:
            if restart_dot > 0.0:
                a_nest = 1.0
                look_x = u_nx.clone()
                look_y = u_ny.clone()
            else:
                a_next = 0.5 * (1.0 + math.sqrt(4.0 * a_nest * a_nest + 1.0))
                beta = (a_nest - 1.0) / a_next
                a_nest = a_next
                look_x = torch.clamp(u_nx + beta * (u_nx - u_x), cx_min_t, cx_max_t)
                look_y = torch.clamp(u_ny + beta * (u_ny - u_y), cy_min_t, cy_max_t)
        else:
            look_x = u_nx.clone()
            look_y = u_ny.clone()
        u_x, u_y = u_nx, u_ny

        scaled_d = eff_lam * d_l1
        if ov_val > conv_ov:
            if d_l1 > 1e-12 and scaled_d < 0.08 * wl_l1:
                lam *= max(lambda_growth, 1.35)
            elif d_l1 > 1e-12 and scaled_d > 12.0 * wl_l1:
                lam *= 1.0 + 0.25 * (lambda_growth - 1.0)
            else:
                lam *= lambda_growth
        lam = min(lam, 1e6)

    if dev.type == "cuda":
        torch.cuda.synchronize(dev)

    final_ll_x = prob["init_ll_x"].copy()
    final_ll_y = prob["init_ll_y"].copy()
    final_ll_x[var_to_inst] = (best_x - half_w).detach().cpu().numpy().astype(np.float64)
    final_ll_y[var_to_inst] = (best_y - half_h).detach().cpu().numpy().astype(np.float64)
    return final_ll_x, final_ll_y, best_ov, best_hpwl, iters_run, history, frames


def run_gpu_analytical_placement(
    design: Any,
    params_dict: Optional[Dict[str, Any]] = None,
    device: str = "auto",
) -> Dict[str, Any]:
    """Run PyTorch WA + 2D FFT Electrostatic Analytical Placement with VRAM safety guard.

    Updates `design` in place via `design.set_instance_positions_um(xs, ys)`.
    """
    t0 = time.perf_counter()
    params = dict(_DEFAULT_PARAMS)
    if params_dict:
        params.update(params_dict)

    hpwl_before = float(design.compute_hpwl(False)) / float(
        design.tech.dbu_per_micron if design.tech.dbu_per_micron > 0 else 1000
    )

    if torch is None:
        return {
            "ok": False,
            "backend": "Unavailable",
            "device_used": "none",
            "free_vram_mb_before": 0.0,
            "hpwl_before_um": hpwl_before,
            "hpwl_after_um": hpwl_before,
            "overflow_final": 0.0,
            "runtime_ms": (time.perf_counter() - t0) * 1000.0,
            "iters_run": 0,
            "history": [],
            "frames": [],
            "fallback_reason": f"PyTorch not installed: {_TORCH_IMPORT_ERROR}",
        }

    prob = _extract_problem(design)
    nx = max(4, min(128, int(params["grid_nx"])))
    ny = max(4, min(128, int(params["grid_ny"])))
    est_mb = _estimate_footprint_mb(prob, nx, ny)
    min_free_mb = max(float(params.get("min_free_vram_mb", 128.0)), est_mb * 1.25)

    cuda_info = probe_cuda(min_free_mb=min_free_mb)
    free_vram_before = float(cuda_info["free_vram_mb"])
    fallback_reason = ""
    target_device = "cpu"

    req = str(device).strip().lower()
    if req == "cpu":
        target_device = "cpu"
        fallback_reason = "Explicitly requested CPU device."
    elif req in ("auto", "cuda", "cuda:0"):
        if cuda_info["usable"]:
            target_device = "cuda:0"
        else:
            target_device = "cpu"
            fallback_reason = str(cuda_info["reason"]) or "CUDA unavailable or insufficient free VRAM."
    else:
        target_device = req

    if target_device.startswith("cuda"):
        try:
            dev = torch.device(target_device)
            xs_out, ys_out, ov_final, _, iters_run, history, frames = _run_pytorch_solver(prob, params, dev)
            backend = f"GPU-PyTorch-CUDA ({cuda_info['device_name']})"
            device_used = target_device
        except torch.cuda.OutOfMemoryError as oom_exc:
            torch.cuda.empty_cache()
            fallback_reason = f"CUDA OOM caught ({oom_exc}); fell back to PyTorch CPU."
            dev = torch.device("cpu")
            xs_out, ys_out, ov_final, _, iters_run, history, frames = _run_pytorch_solver(prob, params, dev)
            backend = "CPU-PyTorch-Fallback"
            device_used = "cpu"
        except Exception as exc:
            fallback_reason = f"CUDA execution error ({exc}); fell back to PyTorch CPU."
            dev = torch.device("cpu")
            xs_out, ys_out, ov_final, _, iters_run, history, frames = _run_pytorch_solver(prob, params, dev)
            backend = "CPU-PyTorch-Fallback"
            device_used = "cpu"
    else:
        dev = torch.device("cpu")
        xs_out, ys_out, ov_final, _, iters_run, history, frames = _run_pytorch_solver(prob, params, dev)
        backend = "CPU-PyTorch"
        device_used = "cpu"

    if prob["n_insts"] > 0:
        design.set_instance_positions_um(
            np.ascontiguousarray(xs_out, dtype=np.float64),
            np.ascontiguousarray(ys_out, dtype=np.float64),
        )

    hpwl_after = float(design.compute_hpwl(False)) / float(
        design.tech.dbu_per_micron if design.tech.dbu_per_micron > 0 else 1000
    )

    if _core is not None:
        final_grid = _core.compute_density_grid(design, nx, ny)
        bin_area = (prob["core_w"] / float(nx)) * (prob["core_h"] / float(ny))
        td = float(params["target_density"])
        ov_area = sum(max(0.0, float(d) - td) * bin_area for d in final_grid)
        ov_final = ov_area / prob["total_movable_area"] if prob["total_movable_area"] > 1e-9 else 0.0

    runtime_ms = (time.perf_counter() - t0) * 1000.0
    note = (
        f"[AUTONOMOUS] Analytical WA+FFT2 Placement ({backend}, device={device_used}): "
        f"HPWL {hpwl_before:.2f} -> {hpwl_after:.2f} um, overflow={ov_final:.4f}, "
        f"iters={iters_run}, time={runtime_ms:.1f} ms"
    )
    if fallback_reason:
        note += f" [fallback: {fallback_reason}]"
    try:
        design.flow_provenance.append(note)
    except Exception:
        pass

    return {
        "ok": True,
        "backend": backend,
        "device_used": device_used,
        "free_vram_mb_before": free_vram_before,
        "est_footprint_mb": round(est_mb, 3),
        "hpwl_before_um": hpwl_before,
        "hpwl_after_um": hpwl_after,
        "overflow_final": float(ov_final),
        "runtime_ms": runtime_ms,
        "iters_run": int(iters_run),
        "history": history,
        "frames": frames,
        "fallback_reason": fallback_reason,
    }


def compare_cpu_vs_gpu(design: Any, max_iters: int = 60, seed: int = 42) -> Dict[str, Any]:
    """Compare C++ CPU AnalyticalWA vs PyTorch CUDA/CPU WA+FFT2 from identical state.

    Restores the caller's original design placement before returning.
    """
    if _core is None:
        raise RuntimeError("_edastudio_core extension module is not loaded.")

    snap_json = design.to_json_string()
    orig_rects = np.asarray(design.export_instance_rects_um(), dtype=np.float64)
    orig_flags = np.asarray(design.export_instance_flags(), dtype=np.uint8)
    mov_mask = ((orig_flags & 1) == 0) & ((orig_flags & 2) == 0) if orig_flags.size else np.empty(0, dtype=bool)

    shared_params = {
        "max_iters": int(max_iters),
        "target_density": 0.70,
        "grid_nx": 16,
        "grid_ny": 16,
        "gamma_ratio": 0.04,
        "initial_lambda": 1e-4,
        "lambda_growth": 1.08,
        "learning_rate": 0.08,
        "use_nesterov": True,
        "convergence_overflow": 0.12,
        "seed": int(seed),
        "record_every": 5,
        "record_frames": False,
    }

    # 1. C++ CPU AnalyticalWA
    cpu_design = _core.Design.from_json_string(snap_json)
    cp = _core.PlacementParams()
    cp.algo = _core.PlacementAlgo.AnalyticalWA
    cp.max_iters = shared_params["max_iters"]
    cp.target_density = shared_params["target_density"]
    cp.grid_nx = shared_params["grid_nx"]
    cp.grid_ny = shared_params["grid_ny"]
    cp.gamma_ratio = shared_params["gamma_ratio"]
    cp.initial_lambda = shared_params["initial_lambda"]
    cp.lambda_growth = shared_params["lambda_growth"]
    cp.learning_rate = shared_params["learning_rate"]
    cp.use_nesterov = shared_params["use_nesterov"]
    cp.use_electrostatic = True
    cp.convergence_overflow = shared_params["convergence_overflow"]
    cp.seed = shared_params["seed"]
    cp.record_every = shared_params["record_every"]
    cp.record_frames = False

    cpu_res = _core.run_global_placement(cpu_design, cp)
    cpu_rects = np.asarray(cpu_design.export_instance_rects_um(), dtype=np.float64)

    # 2. PyTorch CUDA (or safe CPU fallback) from exact same snapshot
    gpu_design = _core.Design.from_json_string(snap_json)
    gpu_res = run_gpu_analytical_placement(gpu_design, params_dict=shared_params, device="auto")
    gpu_rects = np.asarray(gpu_design.export_instance_rects_um(), dtype=np.float64)

    # Caller's `design` was never mutated (both runs used isolated JSON copies).

    if cpu_rects.size and gpu_rects.size and np.any(mov_mask):
        dx = gpu_rects[mov_mask, 0] - cpu_rects[mov_mask, 0]
        dy = gpu_rects[mov_mask, 1] - cpu_rects[mov_mask, 1]
        dists = np.sqrt(dx * dx + dy * dy)
        max_delta = float(np.max(dists))
        mean_delta = float(np.mean(dists))
    else:
        max_delta = 0.0
        mean_delta = 0.0

    cpu_hpwl = float(cpu_res.hpwl_after_um)
    gpu_hpwl = float(gpu_res["hpwl_after_um"])
    hpwl_rel_diff = abs(gpu_hpwl - cpu_hpwl) / max(abs(cpu_hpwl), 1e-6)
    cpu_ms = float(cpu_res.runtime_ms)
    gpu_ms = float(gpu_res["runtime_ms"])
    speedup = cpu_ms / max(gpu_ms, 1e-6)

    parity_note = (
        f"CPU={cpu_res.backend} (float64 DCT-II) vs GPU={gpu_res['backend']} "
        f"(float32 mirrored rfft2, device={gpu_res['device_used']}); "
        f"HPWL rel diff={hpwl_rel_diff * 100.0:.2f}%, max_pos_delta={max_delta:.3f} um."
    )
    if gpu_res["fallback_reason"]:
        parity_note += f" Fallback: {gpu_res['fallback_reason']}"

    return {
        "cpu_backend": str(cpu_res.backend),
        "gpu_backend": str(gpu_res["backend"]),
        "gpu_device_used": str(gpu_res["device_used"]),
        "fallback_reason": str(gpu_res["fallback_reason"]),
        "free_vram_mb_before": float(gpu_res["free_vram_mb_before"]),
        "hpwl_initial_um": float(cpu_res.hpwl_before_um),
        "cpu_hpwl_um": cpu_hpwl,
        "gpu_hpwl_um": gpu_hpwl,
        "hpwl_rel_diff": hpwl_rel_diff,
        "cpu_overflow": float(cpu_res.overflow_final),
        "gpu_overflow": float(gpu_res["overflow_final"]),
        "max_pos_delta_um": max_delta,
        "mean_pos_delta_um": mean_delta,
        "cpu_runtime_ms": cpu_ms,
        "gpu_runtime_ms": gpu_ms,
        "speedup": speedup,
        "cpu_iters": int(cpu_res.iters_run),
        "gpu_iters": int(gpu_res["iters_run"]),
        "parity_note": parity_note,
    }
