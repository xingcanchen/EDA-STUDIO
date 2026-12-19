# EDA STUDIO — Architecture (`From RTL to Physical Intelligence`)

> Version: 1.0.0 | Target: Windows 11 (x64, MSVC 14.44 C++20, OpenMP, Python 3.13, PySide6, PyOpenGL, PyTorch CUDA 13.2)

## 1. Design Principles

1. **Strict Decoupling**: Core C++20 database, parsers, and all EDA algorithms live in `cpp/` and compile both as a standalone C++ test/library target and as the `_edastudio_core` `pybind11` module. Every compute flow runs headlessly via `python -m edastudio.cli` (`eda_cli.cmd`) with zero GUI dependency.
2. **Honest Attribution**: Every module, GUI badge, log line, and HTML report tags whether a result came from `[AUTONOMOUS]` EDA STUDIO code or `[EXTERNAL]` open-source tools (Yosys, ABC, Icarus Verilog, Verilator). No third-party capability is claimed as original.
3. **Integer Database Units (DBU)**: All physical coordinates use `int64_t` DBU (default `1000 DBU = 1 um`, customizable per tech/LEF `UNITS DATABASE MICRONS`). Zero floating-point drift in legality, DRC, or geometry equality checks.
4. **No Fake Success**: Legalization, routing, DRC, and STA report infeasibility, unrouted nets, overlaps, or missing models explicitly. Standard cells are never dropped, shrunk, or hidden to fake legality.
5. **Reproducible Experiments**: Every batch run records version, git commit (if available), input SHA-256 digests, RNG seed, exact parameters, runtime, peak RSS, and exit status.

## 2. Layered System Diagram

```
+-------------------------------------------------------------------------+
|  GUI Layer (PySide6 6.12 + PyOpenGL + Matplotlib)                       |
|  MainWindow | LayoutViewer (LOD 1M) | SchematicViewer | 3D Chip Viewer  |
|  RTL Editor | Flow Wizard | Timing/Power/Pareto Views | Cmd Palette     |
+------------------------------------+------------------------------------+
                                     | Python API (decoupled)
+------------------------------------+------------------------------------+
|  Orchestration & Python Layer (python/edastudio/)                       |
|  flow.py (14-stage checkpoints) | experiments.py (sweep/retry/Pareto)   |
|  external_tools.py (Yosys/ABC/iverilog/Verilator) | benchmarks.py       |
|  gpu_placement.py (PyTorch CUDA 13.2 WA+FFT ePlace, VRAM-guarded)       |
|  reporting.py (HTML/CSV/JSON/SVG) | cli.py (headless CLI) | i18n.py     |
+------------------------------------+------------------------------------+
                                     | pybind11 (_edastudio_core) + NumPy
+------------------------------------+------------------------------------+
|  C++20 High-Performance Engine (cpp/, MSVC /O2 /openmp, Eigen 3.4)      |
|  db (Design, Tech, Lib, Cell, Inst, Pin, Port, Net, Terminal, Macro,    |
|      Row, Site, Layer, Track, Via, Wire, Blockage, Region, Clock, Arc,  |
|      UniformGrid SpatialIndex, JSON Save/Restore, Integrity Audit)      |
|  parsers (Verilog, Yosys JSON, LEF, DEF, Liberty NLDM, SDC, Bookshelf,  |
|           CSV, SVG Export, Binary GDSII Read/Write)                     |
|  netlist_checks (Flatten, Unknown/Dup/Float/MultiDrv/Tarjan SCC Loops)  |
|  floorplan (Rows/IO/Halos, SA B*-Tree, SA Sequence Pair)                |
|  placement (Random/Heuristic, Quadratic Eigen CG/LDLT,                  |
|             Analytical LSE/WA + Electrostatic Density + Nesterov)       |
|  legalization (Greedy Row, Abacus DP, Full Legality Auditor)            |
|  detailed_place (Cell Swap, Window Reorder, Adj-Row Move, Whitespace)   |
|  routing (GCell GR: MST/RSMT-approx, Manhattan/Lee/A*/Maze, R&R;        |
|           DR: Multi-layer Tracks, Pin Access, Vias, Local Reroute;      |
|           Educational DRC: MinW/MinS/Short/Open/OffGrid/ViaEnclosure)   |
|  sta (Timing Graph, Topo, Setup/Hold, NLDM 2D LUT, Elmore RC, Top-K)    |
|  power_ir (Dynamic/Leakage/Clock Power, VDD/VSS Mesh Eigen IR Drop)     |
|  cts (H-Tree, Recursive Clustering, Simplified Buffer Insertion)        |
+-------------------------------------------------------------------------+
```

## 3. Shared Data Conventions

- **IDs**: Dense `uint32_t` indices (`INVALID_ID = UINT32_MAX`) per entity table inside `Design`, providing O(1) lookup, cache-friendly iteration, and compact NumPy export for GUI rendering of up to 1,000,000 cells.
- **Coordinate System**: Right-handed Cartesian, `1 um = dbu_per_micron` (default `1000` for Nangate45/custom, LEF `DATABASE MICRONS` respected). Orientations: `N, S, E, W, FN, FS, FE, FW` with exact `transform_point` / `transform_rect`.
- **Serialization**: Lossless JSON design checkpoint format (`version: 1`) capturing tech, cells, instances, placement/orientation, fixed flags, nets, pins, ports, rows, blockages, regions, wires, vias, clocks, and metadata. Enables pause/inspect/save/resume at every stage and Undo/Redo snapshots.
- **Spatial Index**: Hash-free uniform grid index (`SpatialGrid`) built in O(N) over die bounds, supporting fast rect queries and overlap checks at 100K-1M scale.

## 4. Autonomous vs External Tool Boundaries

| Stage | Autonomous (EDA STUDIO) | External Tool Integration (Explicitly Labeled) |
|---|---|---|
| RTL Synthesis | Structural Verilog parser, hierarchy flatten, netlist checks, JSON/Verilog export | `Yosys` + `ABC` (`D:\eda\oss-cad-suite`) for RTL → gate-level synthesis mapped to `Nangate45` Liberty |
| Simulation (check) | Netlist graph/loop/connectivity checks | `Icarus Verilog` (`iverilog`/`vvp`) and `Verilator` lint/compile when available |
| Floorplanning | Rows, IO, halos, B*-Tree SA, Sequence Pair SA | None |
| Global Placement | Heuristic baseline, Quadratic (Eigen CG/LDLT), Analytical (LSE/WA + Electrostatic + Nesterov, CPU OpenMP + GPU PyTorch CUDA) | None |
| Legalization / DP | Greedy Row, Abacus DP, Swap/Window/Adj-Row/Whitespace | None |
| CTS | H-Tree, Recursive Clustering, Simplified Buffer Insertion | None |
| Global & Detailed Routing | GCell MST/RSMT-approx, Manhattan/Lee/A*/Maze, R&R; Multi-layer Track DR; Educational DRC | None |
| STA | Timing Graph, Setup/Hold, NLDM 2D LUT, Elmore RC | OpenSTA not available natively on Windows (no WSL2); cross-checked with independent Python reference solver & analytic test cases |
| Power / IR Drop | Dynamic/Leakage/Clock Power, Resistive Mesh IR Drop (Eigen) | None |
| Export | LEF/DEF/Verilog/Bookshelf/CSV/SVG/Binary GDSII read+write | KLayout not installed natively; GDSII verified by independent binary record-level round-trip parser |
