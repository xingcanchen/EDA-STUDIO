<p align="center">
  <img src="python/edastudio/assets/edastudio_banner.png" alt="EDA STUDIO Banner" width="100%" />
</p>

# EDA STUDIO — *From RTL to Physical Intelligence*

A research-grade, open-architecture **digital IC physical design & algorithm benchmarking platform** built for Windows 11 with **C++20 / OpenMP**, **Eigen 3.4**, **Pybind11**, **Python 3.13**, **PySide6 (Qt 6)**, **PyOpenGL**, and **PyTorch CUDA 13.2 (RTX 4090)**.

> **Honesty & Attribution Notice:** EDA STUDIO strictly separates **autonomous C++20/Python algorithms** written in this repository from **external open-source tools** (`Yosys 0.72+34`, `ABC 1.01`, `Icarus Verilog 14.0`, `Verilator 5.055`). Bundled `Nangate45` (`Apache-2.0`) is explicitly non-manufacturable and Educational DRC is **NOT** foundry sign-off DRC.

---

> **Quick Links:** [📥 Download Release `v1.0.1` (Windows x64)](https://github.com/xingcanchen/EDA-STUDIO/releases/tag/v1.0.1) · [📖 Complete User Manual (`INSTRUCTION.md`)](INSTRUCTION.md) · [中文说明 (`README_ZH.md`)](README_ZH.md) · [Technical Report](TECHNICAL_REPORT.md) · [Benchmarks](BENCHMARKS.md)

<p align="center">
  <img src="outputs/screenshots/ui_v2_cadence_dark_layout.png" alt="EDA STUDIO — Cadence Dark Theme" width="49%" />
  <img src="outputs/screenshots/ui_v2_quartus_light_zh.png" alt="EDA STUDIO — Quartus Light Theme (中文)" width="49%" />
</p>
<p align="center">
  <img src="outputs/screenshots/ui_v2_cadence_3d_stack.png" alt="EDA STUDIO — 3D Exploded M1–M6 Metal Stack" width="49%" />
  <img src="outputs/screenshots/ui_v2_cadence_lsw_layers.png" alt="EDA STUDIO — Virtuoso-Style LSW Layer Palette" width="49%" />
</p>

## Key Capabilities

- **Unified Integer-DBU Design Database (`cpp/src/db.cpp`)**: 20+ entity types (`Design`, `Tech`, `Library`, `Cell`, `Instance`, `Pin`, `Port`, `Net`, `Macro`, `Row`, `Site`, `Layer`, `Track`, `Via`, `Wire`, `Blockage`, `Region`, `Clock`, `TimingArc`), 8 orientations, CSR `SpatialGrid`, lossless JSON save/restore, Tarjan SCC loop check.
- **Standard EDA Formats**: Structural Verilog, Yosys JSON, LEF/DEF (parses real `Nangate45` + `fakeram45`), Liberty (NLDM 2D LUT), SDC, Bookshelf, CSV, vector SVG, and autonomous binary **GDSII** reader/writer.
- **Autonomous Physical Design Suite**:
  - **Floorplanning**: `B*-Tree SA` & `Sequence Pair SA` macro packing, rows, tracks, IO perimeter, halos.
  - **Global Placement**: `Random`, `Quadratic` (B2B Eigen `SimplicialLDLT`/`CG`), `AnalyticalLSE`, `AnalyticalWA` (DCT-II/DST-I electrostatic Poisson + Nesterov + finite-diff grad check: `3.2e-8`), plus **PyTorch CUDA `rfft2` GPU backend** on RTX 4090.
  - **Legalization & Detailed Placement**: `GreedyRow` & `Abacus` DP (zero overlaps, never drops/shrinks cells, reports infeasibility honestly) + Swap / Window Reorder / Adj-Row / Whitespace optimization.
  - **Clock Tree Synthesis**: `H-Tree` & `Recursive Clustering` with simplified buffer insertion.
  - **Global & Detailed Routing + Educational DRC**: 3D GCell (`MST` / Iterated 1-Steiner, `Manhattan`, `Lee`, `A*`, `MazeRR`), 3D Track DR, 6 explicit educational DRC rules (`MIN_WIDTH`, `MIN_SPACING`, `SHORT`, `OPEN_NET`, `OFF_GRID`, `VIA_ENCLOSURE`).
  - **STA, Power & Static IR Drop**: Setup/Hold timing graph, NLDM 2D LUT + Elmore RC, Top-K paths, Dynamic/Leakage/Clock power, Eigen sparse VDD resistive mesh IR drop.
- **Desktop IDE & 3D Chip Viewer (`PySide6` + `PyOpenGL`)**:
  - Obsidian Dark / Drafting Light themes, live **EN / 中文** toggle (262 aligned keys), `Ctrl+K` Command Palette, 14-stage Flow Wizard with pause/checkpoint/undo, **1M-geometry NumPy LOD 2D viewer (`119.5 ms`)**, ANSI gate-level schematic viewer with cones & minimap, exploded **3D M1–M6 metal stack viewer** with cross-section slicing, and batch Experiment Manager with **Pareto Frontier**.

---

## Measured Highlights (`i9-14900KF` · `RTX 4090` · `Windows 11`)

- **PicoRV32 (ISC RISC-V core)**: Synthesized with `Yosys 0.72+34` + `Nangate45` → **10,098 cells** (`4.06 s`), GP **`132.5 ms`**, Abacus legalized **`61.0 ms`** (**0 overlaps**, independently verified in Python).
- **1,000,000-cell Scale**: DB build `5.63 s`, exact HPWL **`44.65 ms`**, `SpatialGrid` overlap validation **`882.8 ms`**, LOD render **`119.5 ms`**.
- **Verification**: `16/16` C++20 suites (`334/334` checks) + `13/13` `pytest` suites passing.
- **RTX 4090 GPU Finding (Uninflated)**: At 100K cells, GPU `rfft2` reached **2.24× lower HPWL** (`2.01M` vs `4.52M µm`), while Python pin/net marshaling (~`7.2 s`) trailed our 24-thread C++20 OpenMP engine (`516.9 ms`).

---

## Quick Start

> Full step-by-step setup, GUI walkthrough, RTL synthesis guide, CLI reference, and troubleshooting: **[INSTRUCTION.md](INSTRUCTION.md)**

```powershell
# Launch Desktop IDE (toggle Cadence Dark / Quartus Light & EN / 中文 in toolbar)
.\start.cmd

# Headless CLI — probe external tools
.\eda_cli.cmd tools

# Headless CLI — full 14-stage Yosys+Nangate45 flow
.\eda_cli.cmd flow --mode reference_yosys --rtl examples\rtl\small_cpu.v --top small_cpu --liberty pdks\nangate45\lib\NangateOpenCellLibrary_typical.lib --work-dir outputs\run_cpu

# Rebuild C++20 engine & run unit tests
powershell -NoProfile -ExecutionPolicy Bypass -File build.ps1 -RunTests
```

### Release Package (`v1.0.1`)
Download **`EDA_Studio_v1.0.1_win64.zip`** from the [GitHub Releases](https://github.com/xingcanchen/EDA-STUDIO/releases/tag/v1.0.1) page, unzip it, and double-click `start.cmd`. Python and Yosys are included; nothing else to install.

## Documentation Index

- [INSTRUCTION.md](INSTRUCTION.md) (Full User Manual / 完整使用说明) · [ARCHITECTURE.md](ARCHITECTURE.md) · [ALGORITHMS.md](ALGORITHMS.md) · [API.md](API.md) · [USER_MANUAL.md](USER_MANUAL.md)
- [BENCHMARKS.md](BENCHMARKS.md) · [TEST_RESULTS.md](TEST_RESULTS.md) · [KNOWN_LIMITATIONS.md](KNOWN_LIMITATIONS.md)
- [THIRD_PARTY_LICENSES.md](THIRD_PARTY_LICENSES.md) · [TECHNICAL_REPORT.md](TECHNICAL_REPORT.md) · [CAREER_KIT.md](CAREER_KIT.md) · [README_ZH.md](README_ZH.md)
