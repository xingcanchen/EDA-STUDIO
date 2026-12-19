# EDA STUDIO — Handoff & Continuation Guide

## Current Status (2026-12-19)
- **Project complete & verified at v1.0.0** inside `C:\GPT_6,3\13_EDA_Studio` (with portable OSS CAD Suite on `D:\eda\oss-cad-suite`, build junction `D:\eda\eda_studio_src`, Ninja/MSVC build dir `D:\eda\eda_studio_build`).
- C++20 `_edastudio_core` compiled cleanly (MSVC 14.44 + OpenMP 24T + Eigen 3.4.0); `test_core.exe`: **16/16 (334/334 checks)**.
- Python suite (`pytest tests/test_edastudio.py`): **13/13 passed**.
- Real benchmarks completed for 6 custom RTLs + **`PicoRV32`** (10,098 Nangate45 cells), algorithm matrices, warmed RTX 4090 GPU parity, and **100 → 1,000,000 cell** scale tests.
- 20 real GUI/3D/heatmap/theme/PicoRV32 screenshots captured in `outputs/screenshots/`.
- Showcase videos rendered in `outputs/videos/`.
- Clean distributable zip packaged in `outputs/EDA_Studio_v1.0.0_win64.zip`.

## How to Resume / Extend
1. **Rebuild C++**: `powershell -NoProfile -ExecutionPolicy Bypass -File C:\GPT_6,3\13_EDA_Studio\build.ps1 -RunTests`
2. **Re-run pytest**: `QT_QPA_PLATFORM=offscreen .venv\Scripts\python.exe -m pytest -v tests\test_edastudio.py`
3. **Launch Desktop IDE**: `C:\GPT_6,3\13_EDA_Studio\start.cmd`
4. **Priority Next Engineering Improvements**:
   - Intra-cell `M1` pin-access pattern router to resolve Nangate45 `M1` spacing/short DRC warnings.
   - Zero-copy C++/LibTorch CSR GPU analytical placer to eliminate Python marshaling overhead (~6–7s).
   - Multi-iter / adaptive `lambda` tuning for dense 10K+ designs like `PicoRV32` (`OVF < 0.12`).
   - WSL2 / Linux `OpenSTA` & `KLayout` optional cross-verification bridge.
