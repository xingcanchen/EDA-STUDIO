# EDA STUDIO — Portfolio, Resume & Interview Kit

> **Integrity Rule:** Every bullet below strictly distinguishes **what the candidate directed/verified/owns**, **AI-assisted implementation**, **autonomous code vs external tools**, and **real measured data**. Do not claim third-party tools (`Yosys`, `ABC`, `Eigen`, `Nangate45`) as original code, and disclose AI-assisted engineering honestly where relevant.

---

## 1. English GitHub Repository Pitch

**EDA STUDIO — From RTL to Physical Intelligence**  
A Windows-native research platform for digital IC physical design algorithms, benchmarking, and 2D/3D silicon visualization. Built with a decoupled **C++20/OpenMP + Eigen 3.4** engine (`pybind11`), optional **PyTorch CUDA 13.2 (RTX 4090)** analytical placement backend, strictly labeled **Yosys 0.72 / ABC / Icarus Verilog** integration, **PySide6 + PyOpenGL** desktop IDE (1M-geometry LOD 2D view + exploded 3D M1–M6 metal stack), and reproducible batch experiment reporting with Pareto frontiers.

- **Real Open Benchmarks:** Synthesizes & processes `adder8`..`small_cpu` and **`PicoRV32`** (10,098 Nangate45 cells, Abacus legalized in 61 ms with 0 overlaps).
- **Verified Math & Scale:** Finite-difference gradient checks (`3.2e-8` WA, `3.4e-7` LSE), analytic STA reference (`0.0 ns` diff), closed-form 3×3 IR drop (`3.125 mV`), 1M-cell HPWL in `44.7 ms`, 1M-geometry LOD render in `119.5 ms`.
- **Honest Scope:** Research-only `Nangate45` (`Apache-2.0`), 6-rule educational DRC (`is_signoff=false`), and transparent CPU vs GPU bottleneck analysis.

---

## 2. Resume Bullets (English — Honest Attribution)

**EDA STUDIO — Research Digital IC Physical Design Platform** *(C++20, OpenMP, Eigen, Python, PySide6, PyTorch CUDA; AI-assisted multi-agent build directed & verified by candidate)*
- Architected a decoupled C++20/Python EDA platform spanning 14 stages (RTL → Yosys/ABC reference synthesis → Floorplan → Global/Detailed Placement → Legalization → CTS → Global/Detailed Routing → Educational DRC → STA → Power/IR Drop → Binary GDSII/DEF/SVG export) with strict `[AUTONOMOUS]` vs `[EXTERNAL]` provenance tracking.
- Implemented and verified core physical design algorithms in C++20/OpenMP: `B*-Tree` / `Sequence Pair` SA floorplanning, Eigen B2B quadratic placement (**18.4×** lower HPWL than random on `grid_2000`), `LSE`/`WA` analytical placement with DCT-II electrostatic density & Nesterov acceleration (finite-diff gradient error **`3.2e-8`**), `Abacus` legalization (**-10.5%** displacement vs greedy), `A*`/`Maze R&R` global routing (`0` overflow on congested grid), NLDM 2D LUT + Elmore RC STA, and sparse VDD resistive mesh IR drop.
- Benchmarked real **PicoRV32** (10,098 Nangate45 cells via `Yosys 0.72+34`; Abacus `61 ms`, `0` overlaps independently verified) and 1M-cell synthetic netlists (`44.7 ms` exact HPWL, `883 ms` `SpatialGrid` check, `119.5 ms` NumPy LOD 2D render).
- Evaluated **RTX 4090 PyTorch CUDA** `rfft2` placement against 24-thread C++20 OpenMP: achieved **2.24× lower HPWL** at 100K cells while honestly isolating Python net/pin marshaling (~`7.2 s`) as the bottleneck vs native C++ (`517 ms`).
- Built automated verification (**16/16** C++20 suites, **334** checks; **13/13** `pytest` suites) plus pure-Python independent validators for HPWL, legality, connectivity, and analytic STA.

---

## 3. 简历项目描述（中文 · 诚实区分口径）

**EDA STUDIO — 研究型数字芯片物理设计自动化平台**（C++20、OpenMP、Eigen、Python、PySide6、PyOpenGL、PyTorch CUDA；由本人负责需求架构决策、约束边界与实测验收，采用多 Agent AI 辅助编码开发）
- 设计并验收前后端解耦的 14 阶段研究型 EDA 平台（支持命令行批处理与双主题中英文桌面 IDE），严格区分自主实现物理设计引擎与外部开源工具（`Yosys 0.72+34`、`ABC 1.01`、`Icarus Verilog 14.0`），并明确标注 `Nangate45` 为非流片研究库、教学 DRC 非签核级。
- 核心 C++20/OpenMP 模块实测覆盖：`B*-Tree`/`Sequence Pair` 退火宏规划（0 重叠）、Eigen 二次规划与 `LSE/WA` 解析布局（中心差分梯度误差达 **`3.206e-08`**）、`Abacus` 合法化（位移较贪心降低 **10.5%**）、`A*`/`Maze R&R` 全局布线（拥塞案例 `0` 溢出）、`H-Tree`/聚类 CTS、NLDM 2D LUT + Elmore RC 时序分析（独立参考误差 `0.0 ns`）及 Eigen 静态 IR Drop。
- 完成开源 **PicoRV32** RISC-V 核心实测（Yosys 综合 **10,098 单元**，`Abacus` 合法化 `61.0 ms`、独立校验 **0 重叠**）及 **100 万单元**规模压测（HPWL `44.65 ms`、`SpatialGrid` 检测 `882.8 ms`、LOD 2D 渲染 `119.5 ms`）。
- 实测对比 **RTX 4090 PyTorch CUDA** `rfft2` 与 24 线程 C++20 OpenMP：10 万单元下 GPU 取得 **2.24× 更优 HPWL**，同时如实定位 Python 端 net/pin 封送（~`7.2 s`）为主要耗时瓶颈（C++ 仅 `516.9 ms`）。

---

## 4. Technical Interview Questions & Reference Answers

1. **Q: Why use integer DBU (`int64_t`) instead of `double` for a chip database?**  
   *A:* Floating-point rounding breaks deterministic grid snapping, overlap equality checks, and foundry manufacturing grids (`1000 DBU/µm` or `2000 DBU/µm` in Nangate45). Integer DBU guarantees exact arithmetic for DRC spacing, Abacus site snapping, and lossless GDSII/DEF round-trips.
2. **Q: Why did your RTX 4090 PyTorch backend run slower than 24-thread C++20 OpenMP on 100K cells?**  
   *A:* Warmed steady-state timings stayed flat at ~6.2–8.6 s across 1K–100K cells while C++ scaled from 17.7 ms to 516.9 ms. Profiling shows Python-side net/pin marshaling into tensors dominated wall time—not the `rfft2` Poisson kernel. Moving CSR netlists directly to C++/LibTorch or CUDA kernels would eliminate host-side overhead.
3. **Q: How do you verify an analytical placement gradient without trusting the optimizer blindly?**  
   *A:* Share a single `eval_wirelength_and_grad` helper between the solver and `check_placement_gradients`, perturb movable coordinates by `±eps`, and compare `(f(x+ε)-f(x-ε))/(2ε)` against the analytic gradient. Ours achieved `3.387e-07` (LSE) and `3.206e-08` (WA) relative error.
4. **Q: Why did Nangate45 detailed routing still report `M1` `MIN_SPACING` / `SHORT` violations while `open_net = 0` on `adder8`?**  
   *A:* Educational DRC enforces exact same-layer pin/wire spacing (`130 DBU` on Nangate45 `M1`). The simplified track router creates direct pin-access stubs on `M1` without intra-cell pin-access pattern selection or rip-up track shifting, so adjacent cell pins trigger real spacing/short flags. We report those honestly instead of suppressing `M1` DRC checks.
5. **Q: Explain the H-Tree vs Recursive Clustering trade-off you measured.**  
   *A:* On 125 sequential sinks, H-Tree achieved 42% lower skew (`0.0021` vs `0.0036 ns`) by enforcing geometric symmetry, at the cost of 63 buffers and `0.3942 mW`. Recursive Clustering merged nearby sinks bottom-up, cutting buffers by 58.7% (`26`), latency by 48.0% (`0.1472 ns`), and clock power by 45.3% (`0.2155 mW`).
6. **Q: What did you personally build vs AI-assisted vs third-party?**  
   *A:* Always answer transparently: third-party tools (`Yosys`, `ABC`, `iverilog`, `Verilator`, `Eigen`, `nlohmann/json`, `Nangate45`, `PicoRV32`) are documented in `THIRD_PARTY_LICENSES.md`. AI agents accelerated multi-module implementation under explicit frozen headers, while the candidate owns architectural requirements, debugging/acceptance criteria, honest scoping, and live explanation of every equation and benchmark result.
