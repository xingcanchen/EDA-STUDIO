# EDA STUDIO — Automated Test & Independent Verification Results

> Date: 2026-12-19 | Platform: Windows 11 Build 26300 (x64) | Compiler: MSVC 14.44.35207 C++20 `/O2 /openmp`

## 1. C++20 Core Engine Suite (`test_core.exe`)

**Result: 16 / 16 Suites PASSED (334 / 334 checks OK, 0 failed)**

1. `[PASS]` Geometry & 8 `Orient` Transforms (`N/S/E/W/FN/FS/FE/FW`, `RectI`, DBU↔µm)
2. `[PASS]` `LUT2D` Bilinear Interpolation (corners, midpoints, interior, clamping)
3. `[PASS]` `SpatialGrid` Broad-Phase + Narrow-Phase vs Brute-Force O(N²) (50 random queries)
4. `[PASS]` `Design` JSON Save/Load Round-Trip Equality
5. `[PASS]` Tarjan SCC Combinational Loops (3-gate loop detected; valid FF loop ignored)
6. `[PASS]` Netlist Fault Detection (unknown cell, dup instance, floating & multi-driver net)
7. `[PASS]` Structural Verilog Parser & Hierarchy Flatten
8. `[PASS]` Placement Gradient Checks (`AnalyticalLSE` max rel err **`3.387e-07`**; `AnalyticalWA` max rel err **`3.206e-08`** vs central finite differences)
9. `[PASS]` Floorplan (`BStarTreeSA` & `SequencePairSA` on 4-macro design: 0 overlap, in-bounds, rows created)
10. `[PASS]` Global Placement (4 algos) + `Abacus`/`GreedyRow` Legalization + Infeasible Legality Rejection (`ok=false`, zero dropped cells)
11. `[PASS]` Detailed Placement (HPWL non-worsening, `final_legal=true`)
12. `[PASS]` Global Routing (4 algos), Detailed Routing, & **All 6 Synthetic Educational DRC Rules** (`MIN_WIDTH`, `MIN_SPACING`, `SHORT`, `OPEN_NET`, `OFF_GRID`, `VIA_ENCLOSURE`)
13. `[PASS]` Exact Analytical STA & NLDM 2D LUT (2-gate + Elmore RC + FF setup/hold within `1e-6 ns`)
14. `[PASS]` Exact Power & Closed-Form 3×3 Static IR Drop Mesh (`3.125 mV`, pad=Vdd, center=max drop)
15. `[PASS]` CTS (`HTree` & `RecursiveClustering`, all 8 sinks reached)
16. `[PASS]` Binary GDSII Write + Record-Level `inspect_gdsii` Round-Trip

## 2. Python / Integration / CLI / GUI Suite (`pytest tests/test_edastudio.py`)

**Result: 13 / 13 Tests PASSED**

- `test_core_loaded_and_openmp` — PASSED (24 OpenMP threads)
- `test_nangate45_loading` — PASSED (137 cells, 10 routing layers, `dbu=2000`, 0 warnings/errors)
- `test_i18n_en_zh_parity` — PASSED (262/262 EN↔中文 keys aligned)
- `test_independent_sta_chain` — PASSED (`diff_dist_ns = 0.0`, `diff_lump_ns = 0.0` vs pure-Python reference)
- `test_finite_difference_gradients` — PASSED (`max_rel_error < 1e-3`)
- `test_macro_floorplan_bstar_vs_seqpair` — PASSED
- `test_placement_legalization_dp_and_independent_checks` — PASSED
- `test_routing_drc_power_ir_cts_and_exports` — PASSED (GDSII, SVG, DEF, Bookshelf)
- `test_pareto_frontier` — PASSED
- `test_external_yosys_and_iverilog` — PASSED (`Yosys 0.72+34` + `iverilog 14.0` on comma path)
- `test_gpu_parity_small` — PASSED (RTX 4090 `cuda:0`)
- `test_cli_tools_and_flow` — PASSED (headless CLI `tools --json` + 14-stage `counter` flow)
- `test_gui_smoke_offscreen` — PASSED (full 14-stage GUI flow + 1M-geometry LOD render `< 2000 ms`)

## 3. Independent Pure-Python Cross-Validators

| Design | Validator | Result |
|---|---|---|
| `adder8` (40 cells, Nangate45) | `independent_verify_hpwl` | **OK** (`353.6485 µm`, diff `0.0`) |
| `adder8` (40 cells, Nangate45) | `independent_verify_legality` | **OK** (`0` overlaps, `0` unplaced, `0` OOB, `0` misaligned) |
| `adder8` (40 cells, Nangate45) | `independent_verify_connectivity` | **OK** (`0` unknown, `0` dup, `0` dangling, `0` floating, `0` multi-drv, `0` loops) |
| `picorv32` (10,098 cells, Nangate45) | `independent_verify_legality` | **OK** (`0` overlaps, `0` unplaced, `0` OOB, `0` misaligned) |
| `sta_ref_chain` | `independent_verify_sta_chain` | **OK** (`diff_dist_ns = 0.0`, `diff_lump_ns = 0.0`) |

## 4. Known Failures / Honest Warnings (Unmasked)

- **Educational DRC on Nangate45 detailed routing** (`adder8`–`alu32`): `M1` intra-cell pin-access spacing/short violations are reported verbatim (`455`–`5,762` violations across the 6 RTL designs); `min_width = 0`, `off_grid = 0`, `via_enclosure = 0`.
- **`picorv32` under `verilator_bin`**: `verilator_ok = False` (strict lint); passes `iverilog 14.0` and `Yosys 0.72+34`.
- **Bugs caught & fixed during verification**:
  1. `build.ps1`: Windows `cmd.exe` comma-path splitting inside Ninja `vs_link_exe` → solved via `D:\eda\eda_studio_src` junction + `D:\eda\eda_studio_build`.
  2. Qt6 platform plugin discovery failure on `C:\GPT_6,3` comma path → solved in `start.cmd`, `eda_cli.cmd`, and `edastudio.gui.ensure_qt_plugin_path()`.
  3. `schematic_viewer.py` `ValueError` calling `list.index()` inside `list.sort(key=...)` → fixed by precomputing `cur_pos`.
  4. `benchmarks.py` pybind11 `stl.h` copy mutation + O(N²) loop at 1M scale → fixed with NumPy bulk `set_instance_positions_um()`.
  5. `capture_screenshots.py` `picorv32` stale overlay → switched to `win.load_design(d_rv, fit=True)`.
