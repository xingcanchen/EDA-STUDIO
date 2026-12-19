# EDA STUDIO — API Reference (`C++20` & `Python`)

> Module: `edastudio` (Python wrapper) / `_edastudio_core` (`pybind11` C++20 extension)

## 1. Quick Start (Python Headless)

```python
from edastudio.core import (
    Design, load_nangate45, parse_structural_verilog, parse_yosys_json,
    FloorplanParams, PlacementParams, PlacementAlgo, LegalizeParams, LegalizeAlgo,
    DetailedPlaceParams, CTSParams, CTSAlgo, GlobalRouteParams, RouteAlgo,
    DetailedRouteParams, STAParams, PowerParams,
    run_floorplan, run_global_placement, run_legalization, run_detailed_placement,
    run_cts, run_global_routing, run_detailed_routing, run_educational_drc,
    run_sta, run_power_ir, write_def, write_svg, write_gdsii, inspect_gdsii,
)
from edastudio.flow import FlowRunner

runner = FlowRunner(mode="reference_yosys")
summary = runner.run_full(
    rtl_files=["examples/rtl/alu32.v"],
    top_module="alu32",
    output_dir="outputs/demo_alu32",
)
```

## 2. Core Data Types (`_edastudio_core`)

| Type | Key Fields / Methods |
|---|---|
| `Design` | `name`, `top_module`, `tech`, `lib`, `die_area`, `core_area`, `instances`, `ports`, `pins`, `nets`, `rows`, `tracks`, `wires`, `vias`, `blockages`, `regions`, `clocks`, `hierarchy`, `flow_provenance`; `add_*`, `find_*`, `compute_hpwl()`, `utilization()`, `validate()`, `save_json()`, `load_json()`, `export_instance_rects_um()`, `export_instance_flags()`, `set_instance_positions_um()` |
| `Technology` | `dbu_per_micron` (default `1000`), `manufacturing_grid`, `nominal_voltage`, `sites`, `layers`, `dbu_to_um()`, `um_to_dbu()` |
| `Library` / `Cell` | `cells`, `find_cell()`, `pins`, `timing_arcs` (`LUT2D`), `area_um2`, `leakage_nw`, `internal_energy_pj` |
| `Instance` | `id`, `name`, `module_path`, `cell_id`, `cell_name`, `x`, `y`, `width`, `height`, `orient`, `status`, `is_macro`, `is_clock_buffer`, `halo_x`, `halo_y`, `region_id`, `bbox()`, `bbox_with_halo()` |
| `IntegrityReport` | `ok`, `unknown_cells`, `duplicate_instances`, `floating_nets`, `multi_driver_nets`, `combinational_loops`, `loop_paths`, `overlapping_pairs`, `out_of_bounds_instances`, `diagnostics` |

## 3. Parsers & Writers

- `parse_lef(path, design)` / `parse_def(path, design)` / `write_def(path, design)`
- `parse_liberty(path, lib)`
- `parse_structural_verilog(path, design, top_override="")` / `write_structural_verilog(path, design)`
- `parse_yosys_json(path, design, top_override="")`
- `parse_sdc(path, design)` / `write_sdc(path, design)`
- `parse_bookshelf(aux_path, design)` / `write_bookshelf(out_dir, base_name, design)`
- `write_instances_csv(path, design)` / `write_nets_csv(path, design)`
- `write_svg(path, design, width_px=1600, height_px=1200, draw_nets=False, draw_wires=True, draw_labels=True)`
- `write_gdsii(path, design)` / `inspect_gdsii(path) -> GDSStats`

## 4. Physical Design Engines

| Function | Algorithm Enum / Options | Return Struct |
|---|---|---|
| `run_floorplan(design, params, record_frames=True)` | `MacroAlgo.BStarTreeSA`, `SequencePairSA` | `FloorplanResult` (`die_w_um`, `hpwl_um`, `overlap_um2`, `history`, `frames`) |
| `run_global_placement(design, params)` | `PlacementAlgo.Random`, `Quadratic`, `AnalyticalLSE`, `AnalyticalWA` | `PlacementResult` (`hpwl_before_um`, `hpwl_after_um`, `overflow_final`, `history`, `frames`) |
| `check_placement_gradients(design, algo, gamma_um, eps_um, max_vars)` | `AnalyticalLSE`, `AnalyticalWA` | `GradCheckResult` (`ok`, `max_rel_error`) |
| `run_legalization(design, params)` | `LegalizeAlgo.GreedyRow`, `Abacus` | `LegalizeResult` (`ok`, `overlap_count`, `unplaced_cells`, `total_disp_um`) |
| `audit_legality(design, check_blockages=True, check_macros=True)` | — | `LegalizeResult` |
| `run_detailed_placement(design, params)` | Swap, Window Reorder, Adj Row, Whitespace | `DetailedPlaceResult` (`improvement_pct`, `final_legal`, `sample_traces`) |
| `run_cts(design, params)` | `CTSAlgo.HTree`, `RecursiveClustering` | `CTSResult` (`clock_skew_ns`, `clock_wl_um`, `buffer_count`, `tree_nodes`) |
| `run_global_routing(design, params)` | `RouteAlgo.Manhattan`, `Lee`, `AStar`, `MazeRR`; `NetDecompAlgo.MST`, `SteinerApprox` | `GRouteResult` (`total_overflow`, `max_overflow`, `congestion_map`, `history`) |
| `run_detailed_routing(design, params)` | Multi-layer 3D track A* + local reroute | `DetailedRouteResult` (`routed_nets`, `wire_segments`, `via_count`) |
| `run_educational_drc(design, check_connectivity=True)` | 6 educational rules (`is_signoff=False`) | `DRCReport` |
| `run_sta(design, params)` | Setup/Hold, NLDM 2D LUT, Elmore RC | `STAResult` (`setup_wns_ns`, `setup_tns_ns`, `top_setup_paths`, `inst_worst_slack_ns`) |
| `run_power_ir(design, params)` | Dynamic/Leakage/Clock + Eigen IR Drop | `PowerIRResult` (`total_power_mw`, `max_ir_drop_mv`, `voltage_map_v`, `ir_drop_map_mv`) |

## 5. Python Orchestration Modules

- `edastudio.external_tools`: `probe_tools()`, `synthesize_rtl_yosys()`, `lint_rtl_verilator()`, `check_rtl_iverilog()`
- `edastudio.gpu_placement`: `probe_cuda()`, `run_gpu_analytical_placement()`, `compare_cpu_vs_gpu()`
- `edastudio.flow`: `FlowRunner` (14 stages, pause/resume/checkpoint/undo-redo)
- `edastudio.experiments`: `ExperimentRunner`, `compute_pareto_frontier()`
- `edastudio.benchmarks`: synthetic generators (100 to 1M cells), independent pure-Python validators
- `edastudio.reporting`: standalone HTML engineering report generator
- `edastudio.cli`: headless CLI (`tools`, `synth`, `flow`, `bench`, `exp`, `verify`, `export`, `gui`)
