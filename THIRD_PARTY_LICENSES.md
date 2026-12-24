# Third-Party Dependencies, External Tools & Licenses

EDA STUDIO strictly distinguishes between **autonomous algorithms written in this repository** and **third-party libraries / external EDA tools**. No third-party tool capability is represented as original work.

## 1. External Open-Source EDA Tools (Bundled Separately / Invoked via CLI)

| Tool | Source / Path | License | Role in EDA STUDIO |
|---|---|---|---|
| Yosys + ABC | YosysHQ `oss-cad-suite-windows-x64-20261219` (Yosys + ABC are bundled in `tools/yosys` of the Release zip since v1.0.1) | ISC (Yosys) / MIT-like (ABC) | Optional RTL → gate-level synthesis reference flow (`[EXTERNAL: Yosys/ABC]`) |
| Icarus Verilog (`iverilog`/`vvp`) | Same OSS CAD Suite | GPL-2.0+ | Optional RTL simulation cross-check (`[EXTERNAL: iverilog]`) |
| Verilator | Same OSS CAD Suite | LGPL-3.0 / Artistic-2.0 | Optional RTL lint/check (`[EXTERNAL: Verilator]`) |
| OpenROAD / OpenSTA | Not installed on this host (no WSL2) | BSD-3-Clause | Documented as optional external integration if installed on Linux/WSL2 |
| KLayout | Not installed on this host | GPL-3.0 | Optional external GDSII viewer; EDA STUDIO includes autonomous binary GDSII read/write & verifier |

> Exact runtime versions are probed dynamically by `edastudio.external_tools.probe_tools()` and written into every experiment record and HTML report.

## 2. Open-Source PDK & Example RTL

| Asset | Source | License | Notes |
|---|---|---|---|
| Nangate Open Cell Library (`Nangate45`, `PDKv1.3_v2010_12.Apache.CCL`) + `fakeram45` | `The-OpenROAD-Project/OpenROAD-flow-scripts` (`pdks/nangate45/`) | Apache-2.0 | Explicitly non-manufacturable research standard cell library. Do NOT claim layouts are tapeout-ready. |
| PicoRV32 (`examples/rtl/picorv32/picorv32.v`) | `YosysHQ/picorv32` | ISC | Real open-source RV32I CPU benchmark. License preserved in `COPYING`. |
| Custom Example RTL (`adder8`, `alu32`, `counter`, `fifo`, `uart`, `small_cpu`) | Written for EDA STUDIO | MIT (this project) | Clean, self-contained educational RTL designs. No course/private designs used. |

## 3. C++ Header-Only Libraries (`third_party/`)

| Library | Version | License | Usage |
|---|---|---|---|
| Eigen | 3.4.0 | MPL-2.0 | Sparse linear algebra (`SimplicialLDLT`, `ConjugateGradient`, `SparseLU`) for Quadratic Placement & Static IR Drop |
| nlohmann/json | 3.12.0 | MIT | Yosys JSON netlist parsing, design state checkpoint save/restore, CLI/experiment interchange |

## 4. Python / Build Stack (`.venv` + System Site Packages)

| Package | License | Usage |
|---|---|---|
| pybind11 | BSD-3-Clause | C++20 ↔ Python binding (`_edastudio_core`) |
| CMake / Ninja | BSD-3-Clause / Apache-2.0 | Build system (MSVC 14.44 C++20) |
| PySide6 (Qt 6) | LGPL-3.0 | Desktop GUI framework |
| PyOpenGL | BSD | Interactive 3D Chip Viewer |
| NumPy / SciPy / Matplotlib / NetworkX | BSD / PSF | Numerical utilities, charts, independent reference checks |
| PyTorch (CUDA 13.2) | BSD-3-Clause | Optional GPU-accelerated analytical placement backend on RTX 4090 |
| pytest | MIT | Automated test suite |
| FFmpeg (system) | LGPL/GPL | Demo video encoding (external host tool) |
