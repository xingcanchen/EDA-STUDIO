# EDA STUDIO — Technical Project Report

**Title:** EDA STUDIO: *From RTL to Physical Intelligence*  
**Platform:** Windows 11 (x64), Intel i9-14900KF (24C/24T), 63.7 GB RAM, RTX 4090 24 GB  
**Date:** 2026-12-19 | **Version:** 1.0.0

## 1. Executive Summary

EDA STUDIO is a research-grade digital IC design automation platform combining a **native C++20/OpenMP physical design engine** (compiled with MSVC 14.44 + Eigen 3.4.0 + `pybind11`), a **PyTorch CUDA 13.2 analytical placement backend**, a **strictly labeled external open-source synthesis/lint integration** (`Yosys 0.72+34`, `ABC 1.01`, `Icarus Verilog 14.0`, `Verilator 5.055`), a **headless CLI & reproducible batch experiment framework**, and a **PySide6 / PyOpenGL desktop IDE** with a 1M-geometry LOD layout viewer and exploded 3D metal stack viewer.

## 2. System Architecture & Provenance Boundaries

- **Unified Database (`cpp/src/db.cpp`)**: Integer DBU coordinates (`int64_t`), `1000 DBU/µm` default (`2000 DBU/µm` when loading Nangate45 LEF), 20+ entity classes, 8 orientations, CSR uniform `SpatialGrid` for O(N) broad-phase spatial queries, lossless JSON state checkpoints, and iterative Tarjan SCC combinational loop checking.
- **File I/O (`cpp/src/parsers_*.cpp`)**: Structural Verilog, Yosys JSON, LEF/DEF, Liberty NLDM (zero-regex char-pointer scanner parsing 6.7 MB `NangateOpenCellLibrary_typical.lib` in <0.1s), SDC, Bookshelf, CSV, vector SVG, and autonomous binary **GDSII** writer/inspector with exact IBM System/360 Excess-64 8-byte float encoding.
- **Autonomous vs External**: External tools are invoked strictly via subprocess CLI with zero PATH mutation and tagged `[EXTERNAL: Yosys/ABC]` in UI badges, logs, JSON provenance, and HTML reports. `Nangate45` (`Apache-2.0`) is explicitly marked non-manufacturable.

## 3. Core Mathematical & Algorithmic Highlights

1. **Macro Floorplanning**: Both `B*-Tree SA` (contour packing) and `Sequence Pair SA` (DAG longest paths) achieved `0.0 µm²` overlap and `0.0 µm²` boundary violation across 3 seeds on `macro_soc_8m_400c` in ~3.1–3.2 ms.
2. **Global Placement & Exact Gradient Verification**: Central finite-difference verification matched analytical gradients to **`3.387e-07` (LSE)** and **`3.206e-08` (WA)**. On `grid_2000`, `Quadratic` B2B (Eigen SPD) achieved `5,449.0 µm` legalized HPWL (**18.4× shorter** than Random `100,095.0 µm`).
3. **Abacus Legalization**: On `grid_2000`, `Abacus` reduced total displacement by **10.5%** vs `GreedyRow` (`1,729.34` vs `1,932.54 µm`) in **`6.75 ms`** with **0 overlaps**. On real `PicoRV32` (`10,098` Nangate45 cells), Abacus legalized in **`61.0 ms`** with **0 overlaps** independently confirmed by pure-Python verification.
4. **Routing & Educational DRC**: On `congested_180` (`16×16` GCell, cap `H=8/V=8`), `Manhattan+MST` incurred `406` overflow, while `Lee`, `A*`, and `MazeRR` with `SteinerApprox` achieved **`0` overflow** (`MazeRR`: `2,854.1 µm` WL in **`7.8 ms`**). Educational DRC (`is_signoff=false`) catches all 6 injected synthetic rules (`MIN_WIDTH`, `MIN_SPACING`, `SHORT`, `OPEN_NET`, `OFF_GRID`, `VIA_ENCLOSURE`) and transparently reports `M1` intra-cell pin-access conflicts on Nangate45 designs.
5. **CTS Trade-Off**: On 125 sequential sinks, `H-Tree` achieved **`0.0021 ns` skew** (63 buffers, `0.3942 mW`), whereas `Recursive Clustering` cut buffers by **58.7%** (`26` buffers), latency by **48.0%** (`0.1472 ns`), and clock power by **45.3%** (`0.2155 mW`) at `0.0036 ns` skew.
6. **STA & Static IR Drop**: Verified against an exact closed-form 2-gate + Elmore RC + FF setup/hold chain (**`0.0 ns` diff** vs independent Python reference) and an exact closed-form 3×3 VDD resistive mesh (`3.125 mV`).

## 4. RTX 4090 GPU vs 24-Thread C++20 OpenMP Analysis

Using `PyTorch 2.15.0+cu132` (`cuda:0`, `18.2 GiB` free VRAM during warmed benchmark), our vectorized WA + mirrored 2D `rfft2` Neumann Poisson solver converged smoothly and achieved **2.24× lower HPWL** than C++ DCT-II at `100,000` cells (`2.01M` vs `4.52M µm`). However, total GPU wall time stayed flat at **`6.2–8.6 s`** across `1K–100K` cells (vs **`17.7–516.9 ms`** on 24-thread C++20 OpenMP), revealing that **Python-side net/pin marshaling**—not GPU compute—is the dominant bottleneck. Future work should move the GPU CSR buffers into C++/LibTorch or native CUDA kernels.

## 5. Scale, Verification & Windows Engineering Lessons

- **1,000,000 Cells**: DB build `5.63 s`, exact HPWL `44.65 ms`, CSR `SpatialGrid` overlap validation `882.8 ms` (`2.84 GB` peak RSS), NumPy LOD 2D render `119.5 ms` (`8.37 FPS` equiv).
- **Automated Verification**: `16/16` C++20 test suites (`334/334` checks) + `13/13` `pytest` suites + 5 independent pure-Python validators + binary GDSII round-trip inspection.
- **Real Host Issues Resolved**: Comma-in-path (`C:\GPT_6,3\...`) failures in both Ninja/`cmd.exe` (`vs_link_exe`) and Qt6 platform plugin discovery were isolated via A/B tests and permanently solved in `build.ps1`, `start.cmd`, `eda_cli.cmd`, and `edastudio.gui.ensure_qt_plugin_path()`.

## 6. Future Research Directions

1. Zero-copy C++/CUDA (or LibTorch) CSR buffers to eliminate Python marshaling and cross over 24-thread CPU on RTX 4090.
2. Multilevel clustering & true DreamPlace-style ePlace density tuning for ultra-dense macros and `PicoRV32` (`OVF < 0.10`).
3. Intra-cell pin-access legalization and rip-up track shifting on `M1` to eliminate Nangate45 `M1` spacing/short conflicts.
4. Native Linux/WSL2 `OpenSTA` / `OpenROAD` / `KLayout` cross-check bridge.
