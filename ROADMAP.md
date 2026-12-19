# EDA STUDIO — Roadmap

## Phase 1: Environment & Architecture Freeze
- [x] Hardware, compiler (MSVC 14.44), Python 3.13, GPU (RTX 4090), disk audit
- [x] Isolated `.venv` (`--system-site-packages`) with `pybind11`, `cmake`, `ninja`, `pytest`, `PySide6`, `PyOpenGL`
- [x] Portable `OSS CAD Suite` (Yosys/ABC/iverilog/Verilator) placed on `D:\eda\oss-cad-suite`
- [x] Open-source `Nangate45` (Apache-2.0) + `FakeRAM45` macros + `PicoRV32` (ISC) + `Eigen 3.4` + `nlohmann/json`
- [x] Freeze `ARCHITECTURE.md` and shared C++20 headers

## Phase 2: C++20 Core Engine + End-to-End Minimal Pipeline (Vertical Slice)
- [ ] Core DB (`Design`, 20+ entity types, DBU, transforms, spatial grid, JSON checkpoint, validator)
- [ ] Parsers (Structural Verilog, Yosys JSON, LEF, DEF, Liberty NLDM, SDC, Bookshelf, CSV, SVG, binary GDSII)
- [ ] Netlist checks (flatten, unknown/dup/floating/multi-driver/Tarjan SCC combinational loops)
- [ ] CMake + MSVC + pybind11 build (`_edastudio_core`)
- [ ] Standalone C++ tests + Python smoke test running end-to-end on `alu32` / `counter`

## Phase 3: Physical Design Algorithms (Autonomous Core)
- [ ] Floorplanning: rows, IO pins, halos, blockages, B*-Tree SA & Sequence Pair SA (with animation trace)
- [ ] Global Placement: (A) Random/Heuristic, (B) Quadratic (Eigen), (C) Analytical LSE/WA + Electrostatic + Nesterov + finite-diff gradient check + GPU PyTorch CUDA backend
- [ ] Legalization: Greedy Row-based & Abacus DP + strict legality auditor
- [ ] Detailed Placement: Cell Swapping, Local Window Reordering, Adjacent Row Move, Whitespace Opt
- [ ] Global Routing: GCell grid, MST/RSMT-approx, Manhattan, Lee, A*, Maze, Rip-up & Reroute
- [ ] Detailed Routing & Educational DRC: multi-layer tracks, pin access, vias, local reroute, 6 explicit rules
- [ ] CTS: H-Tree & Recursive Clustering + simplified buffer insertion
- [ ] STA: Timing Graph, Setup/Hold, NLDM 2D LUT interp, Elmore RC, Top-K paths, Histogram
- [ ] Power & IR Drop: Dynamic/Leakage/Clock Power, VDD/VSS resistive mesh Eigen solver

## Phase 4: Orchestration, Benchmarks & Verification
- [ ] 14-stage Flow Runner (Autonomous vs Yosys-Ref), pause/inspect/save/resume
- [ ] Headless CLI (`eda_cli.cmd`)
- [ ] Batch Experiment Framework (sweeps, seeds, queue, retry, resume, CSV/JSON/HTML, Pareto Frontier)
- [ ] Benchmarks: `adder8`, `alu32`, `counter`, `fifo`, `uart`, `small_cpu`, `picorv32`, high-fanout, congested, macro-heavy, synthetic 100 / 1K / 10K / 100K / 1M cell scale tests
- [ ] Independent validators + CPU vs GPU parity benchmark + finite-diff gradient check + Yosys/iverilog cross-checks

## Phase 5: Professional Desktop GUI & 3D Chip Viewer
- [ ] Original precision-engineering Dark/Light theme, EN/ZH i18n, dockable panels, Undo/Redo, Ctrl+K palette
- [ ] High-performance 2D Layout Viewer (LOD, layers, opacity, heatmaps, box-select, cross-probe, live algo animations, 1M geometry perf test, PNG/SVG export)
- [ ] Interactive Schematic Viewer (ANSI gates, auto layout, fold/expand, cones, critical path, minimap)
- [ ] OpenGL 3D Chip Viewer (exploded metal stack, vias, 3D cells/macros, animated critical path, CTS, cross-section)
- [ ] Timing/Power/Pareto charts, RTL editor with Yosys runner, Flow Wizard, Experiment Manager

## Phase 6: Documentation, Media, Release & Career Kit
- [ ] Original SVG/PNG logo
- [ ] Automated capture of 16+ live software screenshots
- [ ] 3–5 min technical showcase video + 60s career promo video (actual rendered outputs + narration/music)
- [ ] EN/ZH `README.md`, `ALGORITHMS.md`, `API.md`, `USER_MANUAL.md`, `BENCHMARKS.md`, `TEST_RESULTS.md`, `KNOWN_LIMITATIONS.md`, `TECHNICAL_REPORT.md`, `CAREER_KIT.md`, `HANDOFF.md`
- [ ] Clean Windows release archive (`outputs/EDA_Studio_v1.0.0_win64.zip`)
