# EDA STUDIO — Known Limitations & Scope Boundaries

This document states exactly what EDA STUDIO **does** and **does NOT** support, so research results and portfolio claims stay 100% honest and reproducible.

## 1. PDK & Foundry Sign-Off
- Bundled `Nangate45` (`PDKv1.3_v2010_12.Apache.CCL`, Apache-2.0) and `fakeram45` are **explicitly non-manufacturable research libraries**.
- **Educational DRC** (`run_educational_drc`, `is_signoff = false`) checks 6 geometric/connectivity rules (`MIN_WIDTH`, `MIN_SPACING`, `SHORT`, `OPEN_NET`, `OFF_GRID`, `VIA_ENCLOSURE`). It is **NOT** foundry sign-off DRC and does not implement spacing tables, EOL rules, antenna rules, density fill, LVS, or OPC/litho checks.
- Generated GDSII/DEF files are **NOT tapeout-ready**.

## 2. External Open-Source Tools (Host Environment)
- Installed portably on Windows (`D:\eda\oss-cad-suite`): **Yosys**, **ABC**, **Icarus Verilog**, **Verilator**.
- **Not installed natively on Windows** (WSL2 is not enabled on this host): **OpenROAD**, **OpenSTA**, **KLayout**.
  - STA is cross-checked against analytic closed-form test cases and an independent pure-Python reference solver (`independent_verify_sta_chain`).
  - Binary GDSII output is verified by an autonomous binary record-level parser (`inspect_gdsii`).
  - On a Linux/WSL2 host with OpenROAD/OpenSTA/KLayout installed, `external_tools.probe_tools()` automatically detects them.

## 3. STA, Power & IR Drop Models
- **STA unsupported constraints**: multi-cycle paths, false paths, OCV/AOCV/POCV, CRPR, crosstalk/SI, generated/divided clocks, MMMC multi-corner analysis, SDF back-annotation.
- **Parasitics**: Elmore RC lumped/pi-model approximation based on Manhattan/routed wirelength and tech `R`/`C` per micron — no 2.5D/3D field extraction (SPEF).
- **Power & IR Drop**: Engineering approximation using Liberty leakage/internal energy + activity-factor switching power and a simplified uniform VDD resistive mesh (`G * ΔV = I`). No transient/dynamic IR drop, electromigration (EM), decoupling capacitors, or package RLC model.

## 4. Detailed Routing & Large-Scale Placement
- The educational 3D track detailed router scales the track pitch safely to keep memory bounded on dense designs; congested designs or tight macro channels can leave unrouted nets or spacing/open violations, which are **reported honestly** without faking success.
- **1,000,000-cell scale**: Core DB construction, HPWL, CSR `SpatialGrid` overlap validation, and NumPy LOD 2D visualization are benchmarked at 1M cells. Full iterative Detailed Routing, STA, and SA macro floorplanning target smaller research designs (hundreds to tens of thousands of cells).
- **GPU Backend**: System `nvcc` CUDA Toolkit is not installed on this host; GPU acceleration uses **PyTorch CUDA 13.2** (`float32` vectorized WA + 2D `rfft2` Neumann Poisson). `gpu_placement.py` probes free VRAM (`torch.cuda.mem_get_info()`) and gracefully falls back to CPU if another process (e.g., ComfyUI) leaves insufficient free VRAM.

## 5. Windows Path Note
- Paths containing commas (e.g., `C:\GPT_6,3\...`) trigger known quirks in Ninja/`cmd.exe` and Qt6 plugin discovery.
  - `build.ps1` handles this automatically via a comma-free NTFS junction (`D:\eda\eda_studio_src`) and build directory (`D:\eda\eda_studio_build`).
  - `start.cmd`, `eda_cli.cmd`, and `edastudio.gui.ensure_qt_plugin_path()` explicitly set `QT_PLUGIN_PATH` and `QT_QPA_PLATFORM_PLUGIN_PATH` so the GUI starts reliably from any directory.

## 6. Interactive 3D Offscreen Capture
- Under `QT_QPA_PLATFORM=offscreen` (headless automated tests/screenshots), OpenGL context creation may fall back to the built-in depth-sorted lit isometric `QPainter` 3D renderer (`SW-ISO 3D`); on an interactive Windows desktop with RTX 4090, `QOpenGLWidget`/PyOpenGL 4.0 renders interactively.
