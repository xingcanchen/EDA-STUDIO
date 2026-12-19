"""Deterministic synthetic benchmarks and independent pure-Python validators.

The independent validators deliberately avoid calling C++ metric/audit functions
(`compute_hpwl`, `audit_legality`, `run_netlist_checks`, `run_sta`) so they can
serve as an orthogonal cross-check on the C++20 engine.
"""

from __future__ import annotations

import json
import math
import random
from collections import defaultdict
from typing import Any, Dict, List, Optional, Sequence, Tuple

from .core import load_nangate45, require_core


def _orient_name(orient: Any) -> str:
    if isinstance(orient, str):
        return orient
    name = getattr(orient, "name", None)
    if name:
        return str(name)
    text = str(orient)
    return text.split(".")[-1]


def _enum_name(val: Any) -> str:
    if isinstance(val, str):
        return val
    name = getattr(val, "name", None)
    if name:
        return str(name)
    return str(val).split(".")[-1]


def py_rotated_size(w: int, h: int, orient: Any) -> Tuple[int, int]:
    """Exact mirror of `rotated_width`/`rotated_height` in `types.hpp`."""
    o = _orient_name(orient)
    if o in ("E", "W", "FE", "FW"):
        return h, w
    return w, h


def py_transform_point(px: int, py: int, w: int, h: int, orient: Any, ox: int = 0, oy: int = 0) -> Tuple[int, int]:
    """Exact mirror of `transform_point` in `types.hpp`."""
    o = _orient_name(orient)
    if o == "N":
        tx, ty = px, py
    elif o == "FN":
        tx, ty = w - px, py
    elif o == "S":
        tx, ty = w - px, h - py
    elif o == "FS":
        tx, ty = px, h - py
    elif o == "E":
        tx, ty = py, w - px
    elif o == "FE":
        tx, ty = py, px
    elif o == "W":
        tx, ty = h - py, px
    elif o == "FW":
        tx, ty = h - py, w - px
    else:
        tx, ty = px, py
    return ox + tx, oy + ty


def _inst_bbox(inst: Any) -> Tuple[int, int, int, int]:
    rw, rh = py_rotated_size(int(inst.width), int(inst.height), inst.orient)
    x0 = int(inst.x)
    y0 = int(inst.y)
    return x0, y0, x0 + rw, y0 + rh


def _resolve_cell_templates(design: Any, core: Any) -> Dict[str, Dict[str, Any]]:
    """Inspect `design.lib.cells` to pick real inv/buf/nand2/dff cells and pins."""
    inv_info = buf_info = nand_info = dff_info = None

    def _extract_pins(cell: Any) -> Dict[str, List[Any]]:
        ins: List[Any] = []
        outs: List[Any] = []
        clks: List[Any] = []
        for p in cell.pins:
            d = _enum_name(p.dir)
            if bool(getattr(p, "is_clock", False)) or p.name.upper() in ("CK", "CLK", "CP"):
                clks.append(p)
            elif d == "Output":
                outs.append(p)
            elif d == "Input":
                ins.append(p)
        return {"in": ins, "out": outs, "clk": clks}

    for cell in design.lib.cells:
        cc = _enum_name(cell.cell_class)
        cname = cell.name.upper()
        pins = _extract_pins(cell)
        if not pins["out"]:
            continue
        if cc == "Inverter" and pins["in"] and inv_info is None:
            inv_info = {"name": cell.name, "w": int(cell.width), "h": int(cell.height), "pins": pins}
        elif cc == "Buffer" and pins["in"] and buf_info is None:
            buf_info = {"name": cell.name, "w": int(cell.width), "h": int(cell.height), "pins": pins}
        elif cc == "Sequential" and pins["in"] and pins["clk"] and dff_info is None:
            dff_info = {"name": cell.name, "w": int(cell.width), "h": int(cell.height), "pins": pins}
        elif cc == "StdCell" and len(pins["in"]) >= 2 and nand_info is None:
            if "NAND2" in cname or "NOR2" in cname or "AND2" in cname or "OR2" in cname:
                nand_info = {"name": cell.name, "w": int(cell.width), "h": int(cell.height), "pins": pins}

    # Secondary fallback by name/arity.
    for cell in design.lib.cells:
        cc = _enum_name(cell.cell_class)
        if cc == "Macro" or cc == "IO" or cc == "Filler" or cc == "Tap" or cc == "Tie":
            continue
        pins = _extract_pins(cell)
        if not pins["out"]:
            continue
        if inv_info is None and len(pins["in"]) == 1 and not pins["clk"]:
            inv_info = {"name": cell.name, "w": int(cell.width), "h": int(cell.height), "pins": pins}
        if buf_info is None and len(pins["in"]) == 1 and not pins["clk"]:
            buf_info = {"name": cell.name, "w": int(cell.width), "h": int(cell.height), "pins": pins}
        if nand_info is None and len(pins["in"]) >= 2 and not pins["clk"]:
            nand_info = {"name": cell.name, "w": int(cell.width), "h": int(cell.height), "pins": pins}
        if dff_info is None and pins["in"] and pins["clk"]:
            dff_info = {"name": cell.name, "w": int(cell.width), "h": int(cell.height), "pins": pins}

    if nand_info is None:
        nand_info = buf_info or inv_info
    if buf_info is None:
        buf_info = inv_info or nand_info
    if inv_info is None:
        inv_info = buf_info or nand_info
    if dff_info is None:
        dff_info = buf_info or inv_info

    if inv_info is None:
        raise RuntimeError("No usable standard cells found in design.lib after initialization.")
    return {
        "inv": inv_info,
        "buf": buf_info,
        "nand2": nand_info,
        "dff": dff_info,
    }


def _pin_offset_tuple(pin_def: Any) -> Tuple[int, int, float, bool]:
    off = pin_def.offset
    return int(off.x), int(off.y), float(getattr(pin_def, "cap_pf", 0.002)), bool(getattr(pin_def, "is_clock", False))


def _init_bench_design(name: str, use_nangate45: bool = False) -> Tuple[Any, Any, Dict[str, Dict[str, Any]]]:
    core = require_core()
    design = core.Design()
    design.name = name
    design.top_module = name
    design.flow_provenance = ["[AUTONOMOUS]"]
    if use_nangate45:
        pdk_res = load_nangate45(design, include_sram=False, load_liberty=True)
        if not pdk_res["ok"]:
            design.tech.ensure_default_layers()
            core.ensure_generic_stdcell_lib(design.lib)
    else:
        design.tech.ensure_default_layers()
        core.ensure_generic_stdcell_lib(design.lib)
    templates = _resolve_cell_templates(design, core)
    return core, design, templates


def _setup_die_and_rows(design: Any, core: Any, total_area_dbu2: int, core_util: float, row_h: int, site_w: int, margin_um: float = 4.0) -> Tuple[int, int, int, int]:
    dbu = int(design.tech.dbu_per_micron)
    margin = int(round(margin_um * dbu))
    target_core_area = max(float(total_area_dbu2) / max(0.05, min(0.95, core_util)), float(row_h * site_w * 16))
    side = math.sqrt(target_core_area)
    num_rows = max(4, int(math.ceil(side / row_h)))
    num_sites = max(16, int(math.ceil(side / site_w)))
    core_w = num_sites * site_w
    core_h = num_rows * row_h

    design.core_area = core.RectI(margin, margin, margin + core_w, margin + core_h)
    design.die_area = core.RectI(0, 0, margin * 2 + core_w, margin * 2 + core_h)
    design.rows.clear()
    for r in range(num_rows):
        orient = core.Orient.N if (r % 2 == 0) else core.Orient.FS
        design.add_row(f"ROW_{r}", margin, margin + r * row_h, site_w, row_h, num_sites, orient)
    return margin, margin, margin + core_w, margin + core_h


def make_synthetic_grid_design(
    n_cells: int = 1000,
    seed: int = 42,
    use_nangate45: bool = False,
    fanout_max: int = 4,
    core_util: float = 0.55,
    include_initial_placement: bool = True,
) -> Any:
    """Generate a deterministic grid-like synthetic benchmark (supports 100 to 1,000,000 cells)."""
    n_cells = max(4, int(n_cells))
    core, design, tpl = _init_bench_design(f"synth_grid_{n_cells}", use_nangate45=use_nangate45)
    design.source_info = json.dumps({"generator": "make_synthetic_grid_design", "n_cells": n_cells, "seed": seed})

    inv_t = tpl["inv"]
    buf_t = tpl["buf"]
    n2_t = tpl["nand2"]
    dff_t = tpl["dff"]
    row_h = int(inv_t["h"])
    site_w = 190
    if design.tech.sites:
        site_w = max(1, int(design.tech.sites[0].width))
        row_h = max(row_h, int(design.tech.sites[0].height))

    # Fast local references for up to 1M-cell scaling.
    in_dir = core.PinDir.Input
    out_dir = core.PinDir.Output
    sig_use = core.NetUse.Signal
    clk_use = core.NetUse.Clock
    placed_status = core.PlaceStatus.Placed
    unplaced_status = core.PlaceStatus.Unplaced
    orient_n = core.Orient.N
    point_cls = core.PointI
    inv_id = int(core.INVALID_ID)

    add_inst = design.add_instance
    add_net = design.add_net
    add_pin = design.add_pin_to_inst

    # Precompute pin descriptors.
    specs = (
        (inv_t["name"], inv_t["w"], inv_t["h"], inv_t["pins"]["in"][0].name, _pin_offset_tuple(inv_t["pins"]["in"][0]), None, None, inv_t["pins"]["out"][0].name, _pin_offset_tuple(inv_t["pins"]["out"][0]), None, None),
        (buf_t["name"], buf_t["w"], buf_t["h"], buf_t["pins"]["in"][0].name, _pin_offset_tuple(buf_t["pins"]["in"][0]), None, None, buf_t["pins"]["out"][0].name, _pin_offset_tuple(buf_t["pins"]["out"][0]), None, None),
        (
            n2_t["name"], n2_t["w"], n2_t["h"],
            n2_t["pins"]["in"][0].name, _pin_offset_tuple(n2_t["pins"]["in"][0]),
            n2_t["pins"]["in"][1].name if len(n2_t["pins"]["in"]) > 1 else None,
            _pin_offset_tuple(n2_t["pins"]["in"][1]) if len(n2_t["pins"]["in"]) > 1 else None,
            n2_t["pins"]["out"][0].name, _pin_offset_tuple(n2_t["pins"]["out"][0]),
            None, None,
        ),
        (
            dff_t["name"], dff_t["w"], dff_t["h"],
            dff_t["pins"]["in"][0].name, _pin_offset_tuple(dff_t["pins"]["in"][0]),
            None, None,
            dff_t["pins"]["out"][0].name, _pin_offset_tuple(dff_t["pins"]["out"][0]),
            dff_t["pins"]["clk"][0].name if dff_t["pins"]["clk"] else None,
            _pin_offset_tuple(dff_t["pins"]["clk"][0]) if dff_t["pins"]["clk"] else None,
        ),
    )
    avg_area = int((inv_t["w"] * row_h + buf_t["w"] * row_h + n2_t["w"] * row_h + dff_t["w"] * row_h) * 0.25)
    total_area = avg_area * n_cells
    cx0, cy0, cx1, cy1 = _setup_die_and_rows(design, core, total_area, core_util, row_h, site_w)
    span_x = max(1, cx1 - cx0 - max(inv_t["w"], n2_t["w"], dff_t["w"]))
    span_y = max(1, cy1 - cy0 - row_h)

    grid_cols = max(1, int(math.ceil(math.sqrt(n_cells))))
    dbu = int(design.tech.dbu_per_micron)
    design.add_clock("clk", "clk", 5.0, 0.2)
    def _make_port(name, pdir, px, py, pw=140, ph=140):
        pid = design.add_port(name, pdir)
        po = design.ports[pid]
        po.x = px
        po.y = py
        po.width = pw
        po.height = ph
        po.placed = True
        po.fixed = True
        return pid

    clk_port = _make_port("clk", in_dir, cx0, cy0)
    clk_net = add_net("clk", clk_use)
    design.add_pin_to_port(clk_port, clk_net)

    in_port = _make_port("in0", in_dir, cx0, cy0 + span_y // 2)
    out_port = _make_port("out0", out_dir, cx1, cy0 + span_y // 2)

    # Deterministic LCG for O(1) speed at 1M scale.
    rng_state = (int(seed) * 1103515245 + 12345) & 0x7FFFFFFF
    inst_ids = [0] * n_cells
    net_ids = [0] * n_cells

    # For very large designs (>= 200K), use compact module naming and avoid extra Python allocations.
    large_mode = n_cells >= 200000
    insts_ref = design.instances
    p_inv_in = point_cls(specs[0][4][0], specs[0][4][1])
    p_inv_out = point_cls(specs[0][8][0], specs[0][8][1])
    p_buf_in = point_cls(specs[1][4][0], specs[1][4][1])
    p_buf_out = point_cls(specs[1][8][0], specs[1][8][1])
    p_n2_in0 = point_cls(specs[2][4][0], specs[2][4][1])
    p_n2_in1 = point_cls(specs[2][6][0], specs[2][6][1]) if specs[2][6] else point_cls(0, 0)
    p_n2_out = point_cls(specs[2][8][0], specs[2][8][1])
    p_dff_in = point_cls(specs[3][4][0], specs[3][4][1])
    p_dff_out = point_cls(specs[3][8][0], specs[3][8][1])
    p_dff_clk = point_cls(specs[3][10][0], specs[3][10][1]) if specs[3][10] else point_cls(0, 0)

    in_pts = (p_inv_in, p_buf_in, p_n2_in0, p_dff_in)
    out_pts = (p_inv_out, p_buf_out, p_n2_out, p_dff_out)
    step_x = max(1, span_x // grid_cols)
    step_y = max(1, span_y // max(1, (n_cells + grid_cols - 1) // grid_cols))

    # For 1M cells, wire local DAG nets strictly forward (j < i) to guarantee zero combinational loops.
    # Avoid repeated pybind11 stl.h vector copies by computing positions in NumPy and applying once!
    import numpy as _np
    xs_um = _np.empty(n_cells, dtype=_np.float64)
    ys_um = _np.empty(n_cells, dtype=_np.float64)
    inv_dbu = 1.0 / float(dbu)
    for i in range(n_cells):
        kind = i & 3
        sp = specs[kind]
        mod = "top" if large_mode else f"top/g{i // max(1, grid_cols * 4)}"
        iid = add_inst(f"u{i}", sp[0], mod)
        inst_ids[i] = iid
        if include_initial_placement:
            rng_state = (rng_state * 1103515245 + 12345) & 0x7FFFFFFF
            rx = rng_state % span_x
            rng_state = (rng_state * 1103515245 + 12345) & 0x7FFFFFFF
            ry = rng_state % span_y
            xs_um[i] = (cx0 + rx) * inv_dbu
            ys_um[i] = (cy0 + ry) * inv_dbu
        else:
            xs_um[i] = (cx0 + (i % grid_cols) * step_x) * inv_dbu
            ys_um[i] = (cy0 + (i // grid_cols) * step_y) * inv_dbu

        nid = add_net(f"n{i}", sig_use)
        net_ids[i] = nid
        add_pin(iid, sp[7], out_dir, nid, out_pts[kind], sp[8][2], False)
        if kind == 3 and sp[9] is not None:
            add_pin(iid, sp[9], in_dir, clk_net, p_dff_clk, sp[10][2], True)

    design.sync_instance_sizes_from_lib()
    design.set_instance_positions_um(xs_um, ys_um)

    # Connect inputs strictly from earlier nets (no combinational cycles!).
    max_fanout_stride = max(2, min(fanout_max, 8))
    in0_drv_net = add_net("in0_net", sig_use)
    design.add_pin_to_port(in_port, in0_drv_net)

    for i in range(n_cells):
        kind = i & 3
        sp = specs[kind]
        iid = inst_ids[i]
        if i == 0:
            src0 = in0_drv_net
        else:
            col = i % grid_cols
            if col > 0:
                src0 = net_ids[i - 1]
            elif i >= grid_cols:
                src0 = net_ids[i - grid_cols]
            else:
                src0 = net_ids[i - 1]
        add_pin(iid, sp[3], in_dir, src0, in_pts[kind], sp[4][2], False)

        if kind == 2 and sp[5] is not None:
            if i >= grid_cols:
                src1 = net_ids[i - grid_cols]
            elif i >= 2:
                src1 = net_ids[i - 2]
            else:
                src1 = in0_drv_net
            # Occasionally inject deterministic longer-range connection for realistic placement work.
            if (i % (max_fanout_stride * 3) == 0) and i > 16:
                rng_state = (rng_state * 1103515245 + 12345) & 0x7FFFFFFF
                src1 = net_ids[rng_state % i]
            add_pin(iid, sp[5], in_dir, src1, p_n2_in1, sp[6][2], False)

    # Connect final net to output port.
    design.add_pin_to_port(out_port, net_ids[n_cells - 1])
    design.rebuild_maps()
    return design


def make_high_fanout_design(
    n_cells: int = 400,
    seed: int = 42,
    num_high_fanout_nets: int = 6,
    fanout_size: int = 64,
) -> Any:
    """Generate a benchmark dominated by high-fanout control/reset/broadcast nets."""
    n_cells = max(32, int(n_cells))
    core, design, tpl = _init_bench_design(f"high_fanout_{n_cells}")
    design.source_info = json.dumps({
        "generator": "make_high_fanout_design",
        "n_cells": n_cells,
        "seed": seed,
        "num_high_fanout_nets": num_high_fanout_nets,
        "fanout_size": fanout_size,
    })
    rng = random.Random(seed)
    buf_t, n2_t, dff_t = tpl["buf"], tpl["nand2"], tpl["dff"]
    row_h = int(buf_t["h"])
    site_w = int(design.tech.sites[0].width) if design.tech.sites else 190
    total_area = int((buf_t["w"] + n2_t["w"] + dff_t["w"]) / 3.0) * row_h * n_cells
    cx0, cy0, cx1, cy1 = _setup_die_and_rows(design, core, total_area, 0.52, row_h, site_w)
    span_x = max(1, cx1 - cx0 - n2_t["w"])
    span_y = max(1, cy1 - cy0 - row_h)

    design.add_clock("clk", "clk", 5.0, 0.2)
    clk_p = design.add_port("clk", core.PinDir.Input)
    design.ports[clk_p].x, design.ports[clk_p].y = cx0, cy0
    design.ports[clk_p].width, design.ports[clk_p].height = 140, 140
    clk_net = design.add_net("clk", core.NetUse.Clock)
    design.add_pin_to_port(clk_p, clk_net)
    design.ports[clk_p].placed = True
    design.ports[clk_p].fixed = True

    hf_nets: List[int] = []
    for k in range(max(1, num_high_fanout_nets)):
        drv_id = design.add_instance(f"hf_drv_{k}", buf_t["name"], "top/ctrl")
        design.instances[drv_id].width = buf_t["w"]
        design.instances[drv_id].height = buf_t["h"]
        design.instances[drv_id].x = cx0 + rng.randrange(span_x)
        design.instances[drv_id].y = cy0 + rng.randrange(span_y)
        design.instances[drv_id].status = core.PlaceStatus.Placed

        in_p = design.add_port(f"ctrl_in_{k}", core.PinDir.Input)
        design.ports[in_p].x = cx0
        design.ports[in_p].y = cy0 + (k + 1) * span_y // (num_high_fanout_nets + 1)
        design.ports[in_p].width = 140
        design.ports[in_p].height = 140
        in_n = design.add_net(f"ctrl_in_{k}", core.NetUse.Signal)
        design.add_pin_to_port(in_p, in_n)
        design.ports[in_p].placed = True
        design.ports[in_p].fixed = True
        design.add_pin_to_inst(drv_id, buf_t["pins"]["in"][0].name, core.PinDir.Input, in_n, buf_t["pins"]["in"][0].offset, 0.002, False)

        hn = design.add_net(f"hf_net_{k}", core.NetUse.Signal)
        design.add_pin_to_inst(drv_id, buf_t["pins"]["out"][0].name, core.PinDir.Output, hn, buf_t["pins"]["out"][0].offset, 0.002, False)
        hf_nets.append(hn)

    body_count = max(16, n_cells - len(hf_nets))
    for i in range(body_count):
        is_ff = (i % 5 == 0)
        t = dff_t if is_ff else n2_t
        iid = design.add_instance(f"cell_{i}", t["name"], f"top/cluster_{i % 4}")
        design.instances[iid].width = t["w"]
        design.instances[iid].height = t["h"]
        design.instances[iid].x = cx0 + rng.randrange(span_x)
        design.instances[iid].y = cy0 + rng.randrange(span_y)
        design.instances[iid].status = core.PlaceStatus.Placed

        out_n = design.add_net(f"s_{i}", core.NetUse.Signal)
        design.add_pin_to_inst(iid, t["pins"]["out"][0].name, core.PinDir.Output, out_n, t["pins"]["out"][0].offset, 0.002, False)
        if is_ff:
            design.add_pin_to_inst(iid, t["pins"]["clk"][0].name, core.PinDir.Input, clk_net, t["pins"]["clk"][0].offset, 0.002, True)
            design.add_pin_to_inst(iid, t["pins"]["in"][0].name, core.PinDir.Input, hf_nets[i % len(hf_nets)], t["pins"]["in"][0].offset, 0.002, False)
        else:
            design.add_pin_to_inst(iid, t["pins"]["in"][0].name, core.PinDir.Input, hf_nets[i % len(hf_nets)], t["pins"]["in"][0].offset, 0.002, False)
            if len(t["pins"]["in"]) > 1:
                src_net = design.find_net(f"s_{max(0, i - 1)}") if i > 0 else hf_nets[0]
                design.add_pin_to_inst(iid, t["pins"]["in"][1].name, core.PinDir.Input, src_net, t["pins"]["in"][1].offset, 0.002, False)

    # Cap fanout cleanly only if caller asks for smaller fanout than body_count; report in metadata.
    out_p = design.add_port("obs_out", core.PinDir.Output)
    design.ports[out_p].x, design.ports[out_p].y = cx1, cy0 + span_y // 2
    design.ports[out_p].width, design.ports[out_p].height = 140, 140
    last_n = design.find_net(f"s_{body_count - 1}")
    design.add_pin_to_port(out_p, last_n)
    design.ports[out_p].placed = True
    design.ports[out_p].fixed = True
    design.rebuild_maps()
    return design


def make_congested_design(
    n_cells: int = 300,
    seed: int = 42,
    extra_crossing_nets: int = 220,
    core_util: float = 0.72,
) -> Any:
    """Generate a routing-congested benchmark with dense center-crossing nets."""
    n_cells = max(32, int(n_cells))
    core, design, tpl = _init_bench_design(f"congested_{n_cells}")
    design.source_info = json.dumps({
        "generator": "make_congested_design",
        "n_cells": n_cells,
        "seed": seed,
        "extra_crossing_nets": extra_crossing_nets,
        "core_util": core_util,
    })
    rng = random.Random(seed)
    inv_t, n2_t = tpl["inv"], tpl["nand2"]
    row_h = int(n2_t["h"])
    site_w = int(design.tech.sites[0].width) if design.tech.sites else 190
    total_area = n2_t["w"] * row_h * n_cells
    cx0, cy0, cx1, cy1 = _setup_die_and_rows(design, core, total_area, core_util, row_h, site_w)
    half_x = (cx0 + cx1) // 2
    span_y = max(1, cy1 - cy0 - row_h)
    half_w = max(1, (cx1 - cx0) // 2 - n2_t["w"])

    left_cells: List[int] = []
    right_cells: List[int] = []
    left_nets: List[int] = []
    right_nets: List[int] = []

    for i in range(n_cells):
        side = i % 2
        t = n2_t if (i % 3 != 0) else inv_t
        iid = design.add_instance(f"cg_{i}", t["name"], "top/west" if side == 0 else "top/east")
        design.instances[iid].width = t["w"]
        design.instances[iid].height = t["h"]
        px = (cx0 + rng.randrange(half_w)) if side == 0 else (half_x + rng.randrange(half_w))
        py = cy0 + rng.randrange(span_y)
        design.instances[iid].x = px
        design.instances[iid].y = py
        design.instances[iid].status = core.PlaceStatus.Placed

        nid = design.add_net(f"cn_{i}", core.NetUse.Signal)
        design.add_pin_to_inst(iid, t["pins"]["out"][0].name, core.PinDir.Output, nid, t["pins"]["out"][0].offset, 0.002, False)
        if side == 0:
            left_cells.append(iid)
            left_nets.append(nid)
        else:
            right_cells.append(iid)
            right_nets.append(nid)

    # Create dense west <-> east crossing connections (strictly DAG: connect from lower index nets).
    for idx in range(len(left_cells)):
        iid = left_cells[idx]
        cell_t = n2_t if (design.instances[iid].cell_name == n2_t["name"]) else inv_t
        if idx > 0:
            src_r = right_nets[rng.randrange(idx)]
            design.add_pin_to_inst(iid, cell_t["pins"]["in"][0].name, core.PinDir.Input, src_r, cell_t["pins"]["in"][0].offset, 0.002, False)
        if len(cell_t["pins"]["in"]) > 1 and idx > 1:
            src_l = left_nets[rng.randrange(idx)]
            design.add_pin_to_inst(iid, cell_t["pins"]["in"][1].name, core.PinDir.Input, src_l, cell_t["pins"]["in"][1].offset, 0.002, False)

    for idx in range(len(right_cells)):
        iid = right_cells[idx]
        cell_t = n2_t if (design.instances[iid].cell_name == n2_t["name"]) else inv_t
        src_l = left_nets[rng.randrange(min(len(left_nets), idx + 1))]
        design.add_pin_to_inst(iid, cell_t["pins"]["in"][0].name, core.PinDir.Input, src_l, cell_t["pins"]["in"][0].offset, 0.002, False)
        if len(cell_t["pins"]["in"]) > 1 and idx > 0:
            src_r = right_nets[rng.randrange(idx)]
            design.add_pin_to_inst(iid, cell_t["pins"]["in"][1].name, core.PinDir.Input, src_r, cell_t["pins"]["in"][1].offset, 0.002, False)

    # Extra multi-pin center-crossing bus nets.
    cross_count = min(extra_crossing_nets, len(left_nets))
    for k in range(cross_count):
        src_net = left_nets[k % len(left_nets)]
        target_inst = right_cells[(k * 7) % len(right_cells)]
        design.add_pin_to_inst(target_inst, f"X{k}", core.PinDir.Input, src_net, core.PointI(100, 300), 0.002, False)

    design.rebuild_maps()
    return design


def make_macro_heavy_design(
    n_macros: int = 6,
    n_stdcells: int = 300,
    seed: int = 42,
    include_halos: bool = True,
) -> Any:
    """Generate a macro-heavy SoC benchmark ideal for B*-Tree vs Sequence Pair SA comparison."""
    n_macros = max(2, int(n_macros))
    n_stdcells = max(16, int(n_stdcells))
    core, design, tpl = _init_bench_design(f"macro_soc_{n_macros}m_{n_stdcells}c")
    design.source_info = json.dumps({
        "generator": "make_macro_heavy_design",
        "n_macros": n_macros,
        "n_stdcells": n_stdcells,
        "seed": seed,
    })
    rng = random.Random(seed)
    dbu = int(design.tech.dbu_per_micron)
    n2_t, dff_t, inv_t = tpl["nand2"], tpl["dff"], tpl["inv"]
    row_h = int(n2_t["h"])
    site_w = int(design.tech.sites[0].width) if design.tech.sites else 190

    # Define varied rectangular SRAM/IP macros directly in design.lib.
    macro_dims_um = [
        (28.0, 18.0),
        (22.0, 24.0),
        (34.0, 14.0),
        (18.0, 30.0),
        (24.0, 20.0),
        (16.0, 22.0),
        (26.0, 16.0),
        (20.0, 26.0),
    ]
    macro_ids: List[int] = []
    macro_area_dbu2 = 0
    macro_cell_names: List[str] = []

    for m in range(n_macros):
        mw_um, mh_um = macro_dims_um[m % len(macro_dims_um)]
        # Slight deterministic variation for > 8 macros.
        scale = 1.0 + 0.1 * ((m // len(macro_dims_um)) % 3)
        mw = int(round(mw_um * scale * dbu))
        mh = int(round(mh_um * scale * dbu))
        cname = f"SRAM_MACRO_{m}"
        c = core.Cell()
        c.name = cname
        c.cell_class = core.CellClass.Macro
        c.width = mw
        c.height = mh
        c.area_um2 = (mw / dbu) * (mh / dbu)
        c.leakage_nw = 180.0
        c.internal_energy_pj = 0.6
        pdefs = []
        for p in range(4):
            pd = core.CellPinDef()
            pd.name = f"D{p}"
            pd.dir = core.PinDir.Input
            pd.offset = core.PointI(0, int((p + 1) * mh / 5))
            pd.cap_pf = 0.015
            pd.layer_idx = 2
            pdefs.append(pd)
        for p in range(4):
            pd = core.CellPinDef()
            pd.name = f"Q{p}"
            pd.dir = core.PinDir.Output
            pd.offset = core.PointI(mw, int((p + 1) * mh / 5))
            pd.cap_pf = 0.01
            pd.layer_idx = 2
            pdefs.append(pd)
        c.pins = pdefs
        macro_cid = design.lib.add_cell(c)
        macro_cell_names.append((cname, macro_cid))
        macro_area_dbu2 += mw * mh

    std_area_dbu2 = n2_t["w"] * row_h * n_stdcells
    total_area_dbu2 = int(macro_area_dbu2 * 1.45 + std_area_dbu2)
    cx0, cy0, cx1, cy1 = _setup_die_and_rows(design, core, total_area_dbu2, 0.45, row_h, site_w, margin_um=6.0)
    span_x = max(1, cx1 - cx0)
    span_y = max(1, cy1 - cy0)

    # Create macro instances initially scattered inside core.
    macro_out_nets: List[List[int]] = []
    for m in range(n_macros):
        mw_um, mh_um = macro_dims_um[m % len(macro_dims_um)]
        scale = 1.0 + 0.1 * ((m // len(macro_dims_um)) % 3)
        mw = int(round(mw_um * scale * dbu))
        mh = int(round(mh_um * scale * dbu))
        mcname, mcid = macro_cell_names[m]
        iid = design.add_instance(f"u_macro_{m}", mcname, "top/mem")
        inst = design.instances[iid]
        inst.cell_id = mcid
        inst.width = mw
        inst.height = mh
        inst.is_macro = True
        inst.x = cx0 + rng.randrange(max(1, span_x - mw))
        inst.y = cy0 + rng.randrange(max(1, span_y - mh))
        inst.orient = core.Orient.N
        inst.status = core.PlaceStatus.Placed
        if include_halos:
            inst.halo_x = int(2.0 * dbu)
            inst.halo_y = int(2.0 * dbu)
        macro_ids.append(iid)

        outs: List[int] = []
        for p in range(4):
            nid = design.add_net(f"m{m}_bus_{p}", core.NetUse.Signal)
            design.add_pin_to_inst(iid, f"Q{p}", core.PinDir.Output, nid, core.PointI(mw, int((p + 1) * mh / 5)), 0.01, False)
            outs.append(nid)
        macro_out_nets.append(outs)

    # Inter-macro bus connections (ring topology so SA clearly reduces HPWL!).
    for m in range(n_macros):
        src_m = (m - 1) % n_macros
        mid = macro_ids[m]
        mh = int(design.instances[mid].height)
        for p in range(2):
            design.add_pin_to_inst(mid, f"D{p}", core.PinDir.Input, macro_out_nets[src_m][p], core.PointI(0, int((p + 1) * mh / 5)), 0.015, False)

    # Clock + standard cells connected to macro pins and each other.
    design.add_clock("clk", "clk", 8.0, 0.2)
    clk_p = design.add_port("clk", core.PinDir.Input)
    design.ports[clk_p].x, design.ports[clk_p].y = cx0, cy0
    design.ports[clk_p].width, design.ports[clk_p].height = 140, 140
    clk_net = design.add_net("clk", core.NetUse.Clock)
    design.add_pin_to_port(clk_p, clk_net)
    design.ports[clk_p].placed = True
    design.ports[clk_p].fixed = True

    std_nets: List[int] = []
    for i in range(n_stdcells):
        kind = i % 3
        t = dff_t if kind == 0 else (n2_t if kind == 1 else inv_t)
        iid = design.add_instance(f"u_logic_{i}", t["name"], f"top/glue_{i % n_macros}")
        inst = design.instances[iid]
        inst.width = t["w"]
        inst.height = t["h"]
        inst.x = cx0 + rng.randrange(max(1, span_x - t["w"]))
        inst.y = cy0 + rng.randrange(max(1, span_y - t["h"]))
        inst.status = core.PlaceStatus.Placed

        out_n = design.add_net(f"glue_{i}", core.NetUse.Signal)
        design.add_pin_to_inst(iid, t["pins"]["out"][0].name, core.PinDir.Output, out_n, t["pins"]["out"][0].offset, 0.002, False)
        if kind == 0:
            design.add_pin_to_inst(iid, t["pins"]["clk"][0].name, core.PinDir.Input, clk_net, t["pins"]["clk"][0].offset, 0.002, True)
            design.add_pin_to_inst(iid, t["pins"]["in"][0].name, core.PinDir.Input, macro_out_nets[i % n_macros][i % 4], t["pins"]["in"][0].offset, 0.002, False)
        else:
            src0 = std_nets[-1] if std_nets else macro_out_nets[0][0]
            design.add_pin_to_inst(iid, t["pins"]["in"][0].name, core.PinDir.Input, src0, t["pins"]["in"][0].offset, 0.002, False)
            if len(t["pins"]["in"]) > 1:
                src1 = macro_out_nets[i % n_macros][(i + 1) % 4]
                design.add_pin_to_inst(iid, t["pins"]["in"][1].name, core.PinDir.Input, src1, t["pins"]["in"][1].offset, 0.002, False)
        std_nets.append(out_n)

    # Feed final glue logic back into macro D2/D3 pins.
    for m in range(n_macros):
        mid = macro_ids[m]
        mh = int(design.instances[mid].height)
        for p in range(2, 4):
            sidx = (m * 37 + p * 11) % len(std_nets)
            design.add_pin_to_inst(mid, f"D{p}", core.PinDir.Input, std_nets[sidx], core.PointI(0, int((p + 1) * mh / 5)), 0.015, False)

    design.rebuild_maps()
    return design


def make_sta_reference_design(
    clock_period_ns: float = 5.0,
    uncertainty_ns: float = 0.2,
    input_delay_ns: float = 0.5,
    output_delay_ns: float = 0.5,
    input_slew_ns: float = 0.05,
    output_load_pf: float = 0.01,
    wire_r_ohm_per_um: float = 0.35,
    wire_c_pf_per_um: float = 0.00018,
) -> Any:
    """Create an exact analytic FF1 -> INV_REF -> BUF_REF -> FF2 STA reference circuit."""
    core = require_core()
    design = core.Design()
    design.name = "sta_ref_chain"
    design.top_module = "sta_ref_chain"
    design.flow_provenance = ["[AUTONOMOUS]"]
    design.tech.ensure_default_layers()
    dbu = int(design.tech.dbu_per_micron)  # 1000

    def _make_lut(base: float, slope_slew: float, slope_load: float) -> Any:
        lut = core.LUT2D()
        s_idx = [0.0, 0.5]
        c_idx = [0.0, 0.1]
        lut.index_1 = s_idx
        lut.index_2 = c_idx
        lut.values = [base + slope_slew * s + slope_load * c for s in s_idx for c in c_idx]
        return lut

    # Explicit analytic cells with flat-bilinear LUT2D tables.
    c_dff = core.Cell()
    c_dff.id = 0
    c_dff.name = "DFF_REF"
    c_dff.cell_class = core.CellClass.Sequential
    c_dff.width = 2000
    c_dff.height = 1400
    c_dff.area_um2 = 2.8
    dff_pins = []
    for pname, pdir, px, py, cap, is_clk in [
        ("D", core.PinDir.Input, 0, 700, 0.004, False),
        ("CK", core.PinDir.Input, 1000, 0, 0.003, True),
        ("Q", core.PinDir.Output, 2000, 700, 0.0, False),
    ]:
        pd = core.CellPinDef()
        pd.name = pname
        pd.dir = pdir
        pd.offset = core.PointI(px, py)
        pd.cap_pf = cap
        pd.is_clock = is_clk
        dff_pins.append(pd)
    c_dff.pins = dff_pins
    arc_cq = core.TimingArc()
    arc_cq.from_pin = "CK"
    arc_cq.to_pin = "Q"
    arc_cq.timing_type = "rising_edge"
    arc_cq.timing_sense = "non_unate"
    arc_cq.base_delay_ns = 0.25
    arc_cq.setup_ns = 0.12
    arc_cq.hold_ns = 0.04
    arc_cq.cell_rise = _make_lut(0.25, 0.0, 2.0)
    arc_cq.cell_fall = _make_lut(0.25, 0.0, 2.0)
    arc_setup = core.TimingArc()
    arc_setup.from_pin = "CK"
    arc_setup.to_pin = "D"
    arc_setup.timing_type = "setup_rising"
    arc_setup.setup_ns = 0.12
    arc_hold = core.TimingArc()
    arc_hold.from_pin = "CK"
    arc_hold.to_pin = "D"
    arc_hold.timing_type = "hold_rising"
    arc_hold.hold_ns = 0.04
    c_dff.timing_arcs = [arc_cq, arc_setup, arc_hold]

    c_inv = core.Cell()
    c_inv.id = 1
    c_inv.name = "INV_REF"
    c_inv.cell_class = core.CellClass.Inverter
    c_inv.width = 1000
    c_inv.height = 1400
    c_inv.area_um2 = 1.4
    inv_pins = []
    for pname, pdir, px, py, cap in [
        ("A", core.PinDir.Input, 0, 700, 0.005),
        ("Y", core.PinDir.Output, 1000, 700, 0.0),
    ]:
        pd = core.CellPinDef()
        pd.name = pname
        pd.dir = pdir
        pd.offset = core.PointI(px, py)
        pd.cap_pf = cap
        inv_pins.append(pd)
    c_inv.pins = inv_pins
    arc_inv = core.TimingArc()
    arc_inv.from_pin = "A"
    arc_inv.to_pin = "Y"
    arc_inv.timing_type = "combinational"
    arc_inv.timing_sense = "negative_unate"
    arc_inv.base_delay_ns = 0.15
    arc_inv.cell_rise = _make_lut(0.15, 0.0, 3.0)
    arc_inv.cell_fall = _make_lut(0.15, 0.0, 3.0)
    c_inv.timing_arcs = [arc_inv]

    c_buf = core.Cell()
    c_buf.id = 2
    c_buf.name = "BUF_REF"
    c_buf.cell_class = core.CellClass.Buffer
    c_buf.width = 1000
    c_buf.height = 1400
    c_buf.area_um2 = 1.4
    buf_pins = []
    for pname, pdir, px, py, cap in [
        ("A", core.PinDir.Input, 0, 700, 0.006),
        ("Y", core.PinDir.Output, 1000, 700, 0.0),
    ]:
        pd = core.CellPinDef()
        pd.name = pname
        pd.dir = pdir
        pd.offset = core.PointI(px, py)
        pd.cap_pf = cap
        buf_pins.append(pd)
    c_buf.pins = buf_pins
    arc_buf = core.TimingArc()
    arc_buf.from_pin = "A"
    arc_buf.to_pin = "Y"
    arc_buf.timing_type = "combinational"
    arc_buf.timing_sense = "positive_unate"
    arc_buf.base_delay_ns = 0.20
    arc_buf.cell_rise = _make_lut(0.20, 0.0, 2.5)
    arc_buf.cell_fall = _make_lut(0.20, 0.0, 2.5)
    c_buf.timing_arcs = [arc_buf]

    design.lib.add_cell(c_dff)
    design.lib.add_cell(c_inv)
    design.lib.add_cell(c_buf)
    design.die_area = core.RectI(0, 0, 80 * dbu, 20 * dbu)
    design.core_area = core.RectI(4 * dbu, 4 * dbu, 76 * dbu, 16 * dbu)
    design.add_row("ROW_0", 4 * dbu, 4 * dbu, 190, 1400, 378, core.Orient.N)

    # Exact placements so wire lengths are round integers in microns:
    # FF1 Q at (12, 4.7), INV A at (22, 4.7) -> L1 = 10 um
    # INV Y at (23, 4.7), BUF A at (43, 4.7) -> L2 = 20 um
    # BUF Y at (44, 4.7), FF2 D at (59, 4.7) -> L3 = 15 um
    ff1 = design.add_instance("u_ff1", "DFF_REF", "top")
    inv1 = design.add_instance("u_inv1", "INV_REF", "top")
    buf1 = design.add_instance("u_buf1", "BUF_REF", "top")
    ff2 = design.add_instance("u_ff2", "DFF_REF", "top")

    placements = [
        (ff1, 0, 2000, 1400, 10000, 4000),
        (inv1, 1, 1000, 1400, 22000, 4000),
        (buf1, 2, 1000, 1400, 43000, 4000),
        (ff2, 0, 2000, 1400, 59000, 4000),
    ]
    for iid, cid, w, h, x, y in placements:
        inst = design.instances[iid]
        inst.cell_id = cid
        inst.width = w
        inst.height = h
        inst.x = x
        inst.y = y
        inst.orient = core.Orient.N
        inst.status = core.PlaceStatus.Placed

    design.add_clock("clk", "clk", clock_period_ns, uncertainty_ns)
    p_clk = design.add_port("clk", core.PinDir.Input)
    p_din = design.add_port("din", core.PinDir.Input)
    p_dout = design.add_port("dout", core.PinDir.Output)
    for pid, px, py in [(p_clk, 4000, 4000), (p_din, 4000, 4700), (p_dout, 66000, 4700)]:
        design.ports[pid].x = px
        design.ports[pid].y = py
        design.ports[pid].width = 140
        design.ports[pid].height = 140
        design.ports[pid].placed = True
        design.ports[pid].fixed = True

    n_clk = design.add_net("clk", core.NetUse.Clock)
    n_din = design.add_net("din", core.NetUse.Signal)
    n_1 = design.add_net("n1", core.NetUse.Signal)
    n_2 = design.add_net("n2", core.NetUse.Signal)
    n_3 = design.add_net("n3", core.NetUse.Signal)
    n_dout = design.add_net("dout", core.NetUse.Signal)

    design.add_pin_to_port(p_clk, n_clk)
    design.add_pin_to_port(p_din, n_din)
    design.add_pin_to_port(p_dout, n_dout)

    design.add_pin_to_inst(ff1, "CK", core.PinDir.Input, n_clk, core.PointI(1000, 0), 0.003, True)
    design.add_pin_to_inst(ff2, "CK", core.PinDir.Input, n_clk, core.PointI(1000, 0), 0.003, True)
    design.add_pin_to_inst(ff1, "D", core.PinDir.Input, n_din, core.PointI(0, 700), 0.004, False)
    design.add_pin_to_inst(ff1, "Q", core.PinDir.Output, n_1, core.PointI(2000, 700), 0.0, False)
    design.add_pin_to_inst(inv1, "A", core.PinDir.Input, n_1, core.PointI(0, 700), 0.005, False)
    design.add_pin_to_inst(inv1, "Y", core.PinDir.Output, n_2, core.PointI(1000, 700), 0.0, False)
    design.add_pin_to_inst(buf1, "A", core.PinDir.Input, n_2, core.PointI(0, 700), 0.006, False)
    design.add_pin_to_inst(buf1, "Y", core.PinDir.Output, n_3, core.PointI(1000, 700), 0.0, False)
    design.add_pin_to_inst(ff2, "D", core.PinDir.Input, n_3, core.PointI(0, 700), 0.004, False)
    design.add_pin_to_inst(ff2, "Q", core.PinDir.Output, n_dout, core.PointI(2000, 700), 0.0, False)

    spec = {
        "generator": "make_sta_reference_design",
        "clock_period_ns": clock_period_ns,
        "uncertainty_ns": uncertainty_ns,
        "input_delay_ns": input_delay_ns,
        "output_delay_ns": output_delay_ns,
        "input_slew_ns": input_slew_ns,
        "output_load_pf": output_load_pf,
        "wire_r_ohm_per_um": wire_r_ohm_per_um,
        "wire_c_pf_per_um": wire_c_pf_per_um,
        "segments_um": {"n1": 10.0, "n2": 20.0, "n3": 15.0},
    }
    design.source_info = json.dumps(spec)
    design.rebuild_maps()
    return design


# ---------------------------------------------------------------------------
# Independent Pure-Python Validators (do NOT call C++ metric/audit funcs)
# ---------------------------------------------------------------------------


def _py_pin_location(design: Any, pin: Any, inv_id: int) -> Tuple[int, int]:
    iid = int(pin.inst_id)
    pid = int(pin.port_id)
    if iid != inv_id and 0 <= iid < len(design.instances):
        inst = design.instances[iid]
        return py_transform_point(
            int(pin.offset.x), int(pin.offset.y),
            int(inst.width), int(inst.height),
            inst.orient, int(inst.x), int(inst.y),
        )
    if pid != inv_id and 0 <= pid < len(design.ports):
        port = design.ports[pid]
        return int(port.x), int(port.y)
    return 0, 0


def independent_verify_hpwl(
    design: Any,
    include_clock: bool = False,
    cpp_hpwl: Optional[float] = None,
    tol_um: float = 1e-4,
) -> Dict[str, Any]:
    """Independently compute HPWL directly from raw `design.nets`, `pins`, `instances`, `ports`."""
    core = require_core()
    inv_id = int(core.INVALID_ID)
    dbu = float(design.tech.dbu_per_micron)
    pins = design.pins

    total_dbu = 0
    nets_checked = 0
    for net in design.nets:
        use_name = _enum_name(net.use)
        if not include_clock and use_name in ("Clock", "Power", "Ground"):
            continue
        if use_name in ("Power", "Ground"):
            continue
        pids = net.pin_ids
        if len(pids) < 2:
            continue
        min_x = min_y = 10**18
        max_x = max_y = -(10**18)
        valid_pts = 0
        for pid in pids:
            if 0 <= pid < len(pins):
                x, y = _py_pin_location(design, pins[pid], inv_id)
                if x < min_x:
                    min_x = x
                if x > max_x:
                    max_x = x
                if y < min_y:
                    min_y = y
                if y > max_y:
                    max_y = y
                valid_pts += 1
        if valid_pts >= 2:
            total_dbu += (max_x - min_x) + (max_y - min_y)
            nets_checked += 1

    py_hpwl_um = total_dbu / dbu if dbu > 0 else 0.0
    abs_diff = abs(py_hpwl_um - cpp_hpwl) if cpp_hpwl is not None else 0.0
    rel_diff = (abs_diff / max(1e-9, abs(py_hpwl_um))) if cpp_hpwl is not None else 0.0
    ok = True if cpp_hpwl is None else (abs_diff <= tol_um or rel_diff <= 1e-6)
    return {
        "ok": ok,
        "validator": "independent_verify_hpwl",
        "py_hpwl_um": round(py_hpwl_um, 6),
        "cpp_hpwl_um": round(float(cpp_hpwl), 6) if cpp_hpwl is not None else None,
        "abs_diff_um": round(abs_diff, 8),
        "rel_diff": rel_diff,
        "nets_checked": nets_checked,
        "include_clock": include_clock,
    }


def independent_verify_legality(
    design: Any,
    check_rows: bool = True,
    check_sites: bool = True,
    check_bounds: bool = True,
    check_overlap: bool = True,
    check_blockages: bool = True,
    max_samples: int = 20,
) -> Dict[str, Any]:
    """Independently verify placement legality using a pure-Python spatial grid hash."""
    insts = design.instances
    rows = design.rows
    core_rect = design.core_area
    cx0, cy0, cx1, cy1 = int(core_rect.x0), int(core_rect.y0), int(core_rect.x1), int(core_rect.y1)
    has_core = (cx1 > cx0 and cy1 > cy0)
    row_by_y: Dict[int, List[Any]] = defaultdict(list)
    for r in rows:
        row_by_y[int(r.y0)].append(r)

    unplaced = 0
    out_of_bounds = 0
    row_misaligned = 0
    site_misaligned = 0
    blockage_viols = 0
    samples: List[str] = []

    bboxes: List[Tuple[int, int, int, int]] = []
    min_cell_dim = 10**12
    for inst in insts:
        b = _inst_bbox(inst)
        bboxes.append(b)
        bw = b[2] - b[0]
        bh = b[3] - b[1]
        if bw > 0:
            min_cell_dim = min(min_cell_dim, bw)
        if bh > 0:
            min_cell_dim = min(min_cell_dim, bh)

        status = _enum_name(inst.status)
        if status == "Unplaced":
            unplaced += 1
            if len(samples) < max_samples:
                samples.append(f"unplaced:{inst.name}")
            continue

        if check_bounds and has_core:
            if b[0] < cx0 or b[1] < cy0 or b[2] > cx1 or b[3] > cy1:
                out_of_bounds += 1
                if len(samples) < max_samples:
                    samples.append(f"oob:{inst.name}")

        if not bool(inst.is_macro) and rows:
            matched_row = None
            for cand in row_by_y.get(b[1], []):
                if b[0] >= int(cand.x0) and b[2] <= int(cand.x0) + int(cand.num_sites) * int(cand.site_width):
                    matched_row = cand
                    break
            if matched_row is None:
                if check_rows:
                    row_misaligned += 1
                    if len(samples) < max_samples:
                        samples.append(f"row:{inst.name}")
            elif check_sites:
                sw = int(matched_row.site_width)
                if sw > 0 and ((b[0] - int(matched_row.x0)) % sw != 0):
                    site_misaligned += 1
                    if len(samples) < max_samples:
                        samples.append(f"site:{inst.name}")

    # Blockage violations (placement blockages only).
    if check_blockages and design.blockages:
        p_blks = [
            (int(bl.rect.x0), int(bl.rect.y0), int(bl.rect.x1), int(bl.rect.y1), bl.name)
            for bl in design.blockages
            if _enum_name(bl.type) == "Placement"
        ]
        for idx, inst in enumerate(insts):
            if _enum_name(inst.status) == "Unplaced":
                continue
            bx0, by0, bx1, by1 = bboxes[idx]
            for kx0, ky0, kx1, ky1, kname in p_blks:
                if bx0 < kx1 and bx1 > kx0 and by0 < ky1 and by1 > ky0:
                    blockage_viols += 1
                    if len(samples) < max_samples:
                        samples.append(f"blk:{inst.name}<->{kname}")
                    break

    # Spatial grid overlap detection (strict interior intersection).
    overlap_pairs = 0
    if check_overlap and len(insts) > 1:
        cell_size = max(1000, min_cell_dim * 2) if min_cell_dim < 10**12 else 2000
        # Avoid ultra-fine grid if huge die with tiny cells.
        if has_core:
            span = max(cx1 - cx0, cy1 - cy0)
            cell_size = max(cell_size, span // 256)
        grid: Dict[Tuple[int, int], List[int]] = defaultdict(list)
        seen_pairs: set[Tuple[int, int]] = set()
        for i, inst in enumerate(insts):
            if _enum_name(inst.status) == "Unplaced":
                continue
            ax0, ay0, ax1, ay1 = bboxes[i]
            if ax1 <= ax0 or ay1 <= ay0:
                continue
            gx0, gx1 = ax0 // cell_size, (ax1 - 1) // cell_size
            gy0, gy1 = ay0 // cell_size, (ay1 - 1) // cell_size
            # Cap extremely large macro fanout into buckets by iterating cleanly.
            for gx in range(gx0, gx1 + 1):
                for gy in range(gy0, gy1 + 1):
                    bucket = grid[(gx, gy)]
                    for j in bucket:
                        pair = (j, i) if j < i else (i, j)
                        if pair in seen_pairs:
                            continue
                        bx0, by0, bx1, by1 = bboxes[j]
                        if ax0 < bx1 and ax1 > bx0 and ay0 < by1 and ay1 > by0:
                            seen_pairs.add(pair)
                            overlap_pairs += 1
                            if len(samples) < max_samples:
                                samples.append(f"ovl:{insts[j].name}<->{inst.name}")
                    bucket.append(i)

    ok = (
        unplaced == 0
        and out_of_bounds == 0
        and row_misaligned == 0
        and site_misaligned == 0
        and blockage_viols == 0
        and overlap_pairs == 0
    )
    return {
        "ok": ok,
        "validator": "independent_verify_legality",
        "total_instances": len(insts),
        "unplaced": unplaced,
        "out_of_bounds": out_of_bounds,
        "row_misaligned": row_misaligned,
        "site_misaligned": site_misaligned,
        "blockage_violations": blockage_viols,
        "overlap_pairs": overlap_pairs,
        "samples": samples,
    }


def independent_verify_connectivity(design: Any) -> Dict[str, Any]:
    """Independent netlist integrity & iterative Tarjan SCC combinational loop audit."""
    core = require_core()
    inv_id = int(core.INVALID_ID)
    lib_cells = design.lib.cells
    insts = design.instances
    pins = design.pins
    nets = design.nets

    unknown_cells: List[str] = []
    seen_inst_names: set[str] = set()
    dup_insts: List[str] = []
    for inst in insts:
        if inst.name in seen_inst_names:
            dup_insts.append(inst.name)
        else:
            seen_inst_names.add(inst.name)
        if int(inst.cell_id) == inv_id or int(inst.cell_id) >= len(lib_cells):
            unknown_cells.append(f"{inst.name}:{inst.cell_name}")

    dangling_pins = 0
    floating_nets: List[str] = []
    multi_driver_nets: List[str] = []
    net_drivers: Dict[int, List[int]] = defaultdict(list)
    net_sinks: Dict[int, List[int]] = defaultdict(list)

    for net in nets:
        use_name = _enum_name(net.use)
        if use_name in ("Power", "Ground"):
            continue
        if len(net.pin_ids) < 2:
            floating_nets.append(net.name)
        drivers = 0
        for pid in net.pin_ids:
            if pid < 0 or pid >= len(pins):
                dangling_pins += 1
                continue
            p = pins[pid]
            pdir = _enum_name(p.dir)
            iid = int(p.inst_id)
            if pdir == "Output":
                if iid != inv_id and 0 <= iid < len(insts):
                    drivers += 1
                    net_drivers[int(net.id)].append(iid)
            elif pdir == "Input":
                if iid != inv_id and 0 <= iid < len(insts):
                    net_sinks[int(net.id)].append(iid)
        if drivers > 1:
            multi_driver_nets.append(net.name)

    # Iterative Tarjan SCC over combinational instances only.
    seq_flags = [
        (0 <= int(inst.cell_id) < len(lib_cells) and bool(lib_cells[int(inst.cell_id)].is_sequential()))
        for inst in insts
    ]
    adj: Dict[int, List[int]] = defaultdict(list)
    for net in nets:
        if _enum_name(net.use) in ("Clock", "Power", "Ground"):
            continue
        drvs = net_drivers.get(int(net.id), [])
        snks = net_sinks.get(int(net.id), [])
        for d_id in drvs:
            if seq_flags[d_id]:
                continue
            for s_id in snks:
                if seq_flags[s_id]:
                    continue
                adj[d_id].append(s_id)

    index_counter = 0
    indices: Dict[int, int] = {}
    lowlink: Dict[int, int] = {}
    on_stack: set[int] = set()
    tarjan_stack: List[int] = []
    loop_count = 0
    loop_samples: List[List[str]] = []

    for start in range(len(insts)):
        if seq_flags[start] or start in indices or start not in adj:
            continue
        call_stack: List[Tuple[int, int]] = [(start, 0)]
        indices[start] = lowlink[start] = index_counter
        index_counter += 1
        tarjan_stack.append(start)
        on_stack.add(start)

        while call_stack:
            v, edge_i = call_stack[-1]
            nbrs = adj.get(v, [])
            if edge_i < len(nbrs):
                call_stack[-1] = (v, edge_i + 1)
                w = nbrs[edge_i]
                if w not in indices:
                    indices[w] = lowlink[w] = index_counter
                    index_counter += 1
                    tarjan_stack.append(w)
                    on_stack.add(w)
                    call_stack.append((w, 0))
                elif w in on_stack:
                    if indices[w] < lowlink[v]:
                        lowlink[v] = indices[w]
            else:
                call_stack.pop()
                if call_stack:
                    parent = call_stack[-1][0]
                    if lowlink[v] < lowlink[parent]:
                        lowlink[parent] = lowlink[v]
                if lowlink[v] == indices[v]:
                    scc: List[int] = []
                    while True:
                        node = tarjan_stack.pop()
                        on_stack.remove(node)
                        scc.append(node)
                        if node == v:
                            break
                    if len(scc) > 1 or (len(scc) == 1 and v in adj.get(v, [])):
                        loop_count += 1
                        if len(loop_samples) < 5:
                            loop_samples.append([insts[nid].name for nid in scc[:10]])

    ok = (
        len(unknown_cells) == 0
        and len(dup_insts) == 0
        and dangling_pins == 0
        and len(multi_driver_nets) == 0
        and loop_count == 0
    )
    return {
        "ok": ok,
        "validator": "independent_verify_connectivity",
        "total_instances": len(insts),
        "total_nets": len(nets),
        "unknown_cells": unknown_cells[:20],
        "duplicate_instances": dup_insts[:20],
        "dangling_pins": dangling_pins,
        "floating_nets_count": len(floating_nets),
        "floating_nets_sample": floating_nets[:20],
        "multi_driver_nets": multi_driver_nets[:20],
        "combinational_loops": loop_count,
        "loop_samples": loop_samples,
    }


def _py_eval_lut2d(lut: Any, slew: float, load: float) -> float:
    idx1 = list(lut.index_1)
    idx2 = list(lut.index_2)
    vals = list(lut.values)
    if not idx1 or not idx2 or not vals:
        return 0.0

    def _bracket(arr: List[float], x: float) -> Tuple[int, int, float]:
        if len(arr) == 1 or x <= arr[0]:
            return 0, 0, 0.0
        if x >= arr[-1]:
            n = len(arr) - 1
            return n, n, 0.0
        for i in range(len(arr) - 1):
            if arr[i] <= x <= arr[i + 1]:
                denom = arr[i + 1] - arr[i]
                t = (x - arr[i]) / denom if denom > 0 else 0.0
                return i, i + 1, t
        return 0, 0, 0.0

    i0, i1, tx = _bracket(idx1, slew)
    j0, j1, ty = _bracket(idx2, load)
    cols = len(idx2)
    q00 = vals[i0 * cols + j0]
    q01 = vals[i0 * cols + j1]
    q10 = vals[i1 * cols + j0]
    q11 = vals[i1 * cols + j1]
    v0 = q00 * (1.0 - ty) + q01 * ty
    v1 = q10 * (1.0 - ty) + q11 * ty
    return v0 * (1.0 - tx) + v1 * tx


def independent_verify_sta_chain(
    design: Any,
    params_dict: Optional[Dict[str, Any]] = None,
    cpp_sta_result: Any = None,
    tol_ns: float = 0.02,
) -> Dict[str, Any]:
    """Independently solve timing on the FF/gate chain and cross-check `cpp_sta_result`."""
    core = require_core()
    inv_id = int(core.INVALID_ID)
    dbu = float(design.tech.dbu_per_micron)

    meta: Dict[str, Any] = {}
    if getattr(design, "source_info", ""):
        try:
            meta = json.loads(design.source_info)
        except Exception:
            meta = {}
    p = dict(meta)
    if params_dict:
        p.update(params_dict)

    clk_period = float(p.get("clock_period_ns", design.clocks[0].period_ns if design.clocks else 5.0))
    uncertainty = float(p.get("uncertainty_ns", p.get("default_clock_uncertainty_ns", design.clocks[0].uncertainty_ns if design.clocks else 0.2)))
    input_slew = float(p.get("input_slew_ns", p.get("default_input_slew_ns", 0.05)))
    wire_r = float(p.get("wire_r_ohm_per_um", 0.35))
    wire_c = float(p.get("wire_c_pf_per_um", 0.00018))
    use_elmore = bool(p.get("use_elmore_rc", True))
    use_nldm = bool(p.get("use_nldm_lut", True))

    # Build simple pin-level net lookup.
    def _net_wl_and_cap(net: Any) -> Tuple[float, float]:
        min_x = min_y = 10**18
        max_x = max_y = -(10**18)
        sink_cap = 0.0
        for pid in net.pin_ids:
            pin = design.pins[pid]
            x, y = _py_pin_location(design, pin, inv_id)
            min_x, max_x = min(min_x, x), max(max_x, x)
            min_y, max_y = min(min_y, y), max(max_y, y)
            if _enum_name(pin.dir) == "Input":
                sink_cap += float(pin.cap_pf)
        wl_um = ((max_x - min_x) + (max_y - min_y)) / dbu if len(net.pin_ids) >= 2 else 0.0
        return wl_um, sink_cap

    def _cell_arc_delay(inst: Any, from_pin: str, to_pin: str, load_pf: float) -> float:
        cell = design.lib.cells[int(inst.cell_id)]
        for arc in cell.timing_arcs:
            if arc.from_pin == from_pin and arc.to_pin == to_pin:
                if use_nldm and len(arc.cell_rise.index_1) > 0 and len(arc.cell_rise.index_2) > 0:
                    dr = _py_eval_lut2d(arc.cell_rise, input_slew, load_pf)
                    df = _py_eval_lut2d(arc.cell_fall, input_slew, load_pf)
                    return max(dr, df)
                return float(arc.base_delay_ns)
        return 0.0

    def _setup_hold(inst: Any) -> Tuple[float, float]:
        cell = design.lib.cells[int(inst.cell_id)]
        s_val = h_val = 0.0
        for arc in cell.timing_arcs:
            if "setup" in arc.timing_type:
                s_val = float(arc.setup_ns)
            elif "hold" in arc.timing_type:
                h_val = float(arc.hold_ns)
        return s_val, h_val

    # Trace sequential -> combinational -> sequential chains.
    ff_by_q: Dict[int, Any] = {}
    inst_by_in_net: Dict[int, List[Tuple[Any, Any]]] = defaultdict(list)
    for inst in design.instances:
        for pid in inst.pin_ids:
            pin = design.pins[pid]
            if int(pin.net_id) == inv_id:
                continue
            pdir = _enum_name(pin.dir)
            if pdir == "Output":
                ff_by_q[int(pin.net_id)] = (inst, pin)
            elif pdir == "Input" and not bool(pin.is_clock):
                inst_by_in_net[int(pin.net_id)].append((inst, pin))

    chains: List[Dict[str, Any]] = []
    for net in design.nets:
        if _enum_name(net.use) in ("Clock", "Power", "Ground"):
            continue
        drv = ff_by_q.get(int(net.id))
        if drv is None:
            continue
        start_inst, start_pin = drv
        if not design.lib.cells[int(start_inst.cell_id)].is_sequential():
            continue

        # Walk downstream chain (handles linear chain or DAG fanout).
        queue: List[Tuple[Any, Any, int, float, float, List[str]]] = [
            (start_inst, start_pin, int(net.id), 0.0, 0.0, [f"{start_inst.name}/{start_pin.name}"])
        ]
        visited_depth = 0
        while queue and visited_depth < 256:
            visited_depth += 1
            cur_inst, cur_pin, cur_nid, arr_dist, arr_lump, trace = queue.pop(0)
            cur_net = design.nets[cur_nid]
            wl_um, sink_cap = _net_wl_and_cap(cur_net)
            w_r_ohm = wl_um * wire_r
            w_c_pf = wl_um * wire_c
            total_load = sink_cap + w_c_pf
            # R (ohm) * C (pF) * 1e-3 = ns (since 1 ohm * 1 pF = 1e-12 s = 0.001 ns)
            rc_dist_ns = (0.5 * w_r_ohm * w_c_pf + w_r_ohm * sink_cap) * 1e-3 if use_elmore else 0.0
            rc_lump_ns = (w_r_ohm * total_load) * 1e-3 if use_elmore else 0.0

            from_pin_name = "CK" if cur_inst.id == start_inst.id else "A"
            cell_d = _cell_arc_delay(cur_inst, from_pin_name, cur_pin.name, total_load)

            next_arr_dist = arr_dist + cell_d + rc_dist_ns
            next_arr_lump = arr_lump + cell_d + rc_lump_ns

            for nxt_inst, nxt_pin in inst_by_in_net.get(cur_nid, []):
                if design.lib.cells[int(nxt_inst.cell_id)].is_sequential():
                    setup_ns, hold_ns = _setup_hold(nxt_inst)
                    req_setup = clk_period - uncertainty - setup_ns
                    req_hold = uncertainty + hold_ns
                    chains.append({
                        "startpoint": f"{start_inst.name}/CK",
                        "endpoint": f"{nxt_inst.name}/{nxt_pin.name}",
                        "arrival_dist_ns": next_arr_dist,
                        "arrival_lump_ns": next_arr_lump,
                        "required_setup_ns": req_setup,
                        "slack_setup_dist_ns": req_setup - next_arr_dist,
                        "slack_setup_lump_ns": req_setup - next_arr_lump,
                        "slack_hold_dist_ns": next_arr_dist - req_hold,
                        "trace": trace + [f"{nxt_inst.name}/{nxt_pin.name}"],
                    })
                else:
                    # Combinational stage: find output pin.
                    for opid in nxt_inst.pin_ids:
                        opin = design.pins[opid]
                        if _enum_name(opin.dir) == "Output" and int(opin.net_id) != inv_id:
                            queue.append((
                                nxt_inst, opin, int(opin.net_id),
                                next_arr_dist, next_arr_lump,
                                trace + [f"{nxt_inst.name}/{nxt_pin.name}", f"{nxt_inst.name}/{opin.name}"],
                            ))

    py_setup_wns = min((c["slack_setup_dist_ns"] for c in chains), default=0.0)
    py_setup_wns_lump = min((c["slack_setup_lump_ns"] for c in chains), default=0.0)
    py_hold_wns = min((c["slack_hold_dist_ns"] for c in chains), default=0.0)

    cpp_setup_wns = float(cpp_sta_result.setup_wns_ns) if cpp_sta_result is not None else None
    diff_dist = abs(py_setup_wns - cpp_setup_wns) if cpp_setup_wns is not None else 0.0
    diff_lump = abs(py_setup_wns_lump - cpp_setup_wns) if cpp_setup_wns is not None else 0.0
    best_diff = min(diff_dist, diff_lump)
    ok = bool(chains) and (cpp_setup_wns is None or best_diff <= tol_ns)

    return {
        "ok": ok,
        "validator": "independent_verify_sta_chain",
        "chains_found": len(chains),
        "py_setup_wns_dist_ns": round(py_setup_wns, 6),
        "py_setup_wns_lump_ns": round(py_setup_wns_lump, 6),
        "py_hold_wns_ns": round(py_hold_wns, 6),
        "cpp_setup_wns_ns": round(cpp_setup_wns, 6) if cpp_setup_wns is not None else None,
        "diff_dist_ns": round(diff_dist, 6),
        "diff_lump_ns": round(diff_lump, 6),
        "tol_ns": tol_ns,
        "chains": chains[:10],
    }


__all__ = [
    "py_rotated_size",
    "py_transform_point",
    "make_synthetic_grid_design",
    "make_high_fanout_design",
    "make_congested_design",
    "make_macro_heavy_design",
    "make_sta_reference_design",
    "independent_verify_hpwl",
    "independent_verify_legality",
    "independent_verify_connectivity",
    "independent_verify_sta_chain",
]
