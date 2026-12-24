<p align="center">
  <img src="python/edastudio/assets/edastudio_banner.png" alt="EDA STUDIO Banner" width="100%" />
</p>

# EDA STUDIO — *From RTL to Physical Intelligence*（中文说明）

一个面向 **Windows 11** 的研究型数字芯片物理设计自动化与算法基准平台，基于 **C++20 / OpenMP**、**Eigen 3.4**、**Pybind11**、**Python 3.13**、**PySide6 (Qt 6)**、**PyOpenGL** 与 **PyTorch CUDA 13.2（RTX 4090）** 构建。

> **开源归属与诚实声明**：本平台严格区分**自主实现算法（`[AUTONOMOUS]`）**与**外部开源工具集成（`[EXTERNAL]`：`Yosys 0.72+34`、`ABC 1.01`、`Icarus Verilog 14.0`、`Verilator 5.055`）**。随附的 `Nangate45`（Apache-2.0）明确标注为**不可流片的研究用单元库**；教学级 DRC（`is_signoff=false`）**不是晶圆厂签核级 DRC**。

---

> **快速导航**：[📥 下载发行包 `v1.0.1`](https://github.com/xingcanchen/EDA-STUDIO/releases/tag/v1.0.1) · [📖 完整使用说明书 (`INSTRUCTION.md`)](INSTRUCTION.md) · [English README](README.md) · [技术报告](TECHNICAL_REPORT.md) · [基准报告](BENCHMARKS.md)

<p align="center">
  <img src="outputs/screenshots/ui_v2_cadence_dark_layout.png" alt="Cadence Dark" width="49%" />
  <img src="outputs/screenshots/ui_v2_quartus_light_zh.png" alt="Quartus Light 中文" width="49%" />
</p>

## 核心功能

1. **统一整数 DBU 核心数据库（C++20）**：覆盖 20+ 类物理与逻辑对象，支持 8 种单元方向、CSR `SpatialGrid` 空间索引、无损 JSON 检查点与 Tarjan SCC 组合环检测。
2. **多格式解析与导出**：Structural Verilog、Yosys JSON、LEF/DEF（实测完整解析 `Nangate45` + `fakeram45`）、Liberty（NLDM 2D LUT）、SDC、Bookshelf、CSV、矢量 SVG 及自主实现的二进制 **GDSII** 读写与校验。
3. **自主物理设计引擎**：
   - **Floorplanning**：`B*-Tree SA` 与 `Sequence Pair SA` 宏单元退火规划、自动行/轨道/IO 生成。
   - **Global Placement**：`Random`、`Quadratic`（Eigen B2B 稀疏求解）、`AnalyticalLSE`、`AnalyticalWA`（DCT-II/DST-I 静电势 + Nesterov，有限差分梯度误差 **`3.206e-08`**），以及基于 RTX 4090 的 **PyTorch CUDA `rfft2` 后端**。
   - **Legalization & Detailed Placement**：`GreedyRow` 与 `Abacus`（零重叠，绝不丢弃/缩小单元，不可行时明确报错）及交换/窗口重排/邻行移动/空白优化。
   - **CTS**：`H-Tree` 与 `Recursive Clustering` 简化缓冲器插入与偏斜/功耗评估。
   - **Global/Detailed Routing 与 6 条教学级 DRC**：3D GCell（MST / 迭代 1-Steiner，`Manhattan`/`Lee`/`A*`/`MazeRR`）、多层 Track 详细布线与 6 规则教学检查。
   - **STA 与功耗/压降**：NLDM 2D 双线性插值 + Elmore RC Setup/Hold 分析（独立 Python 参考误差 `0.0 ns`）；动态/漏电/时钟功耗与 Eigen 稀疏 VDD 电阻网静态 IR Drop。
4. **专业桌面 IDE 与 3D 芯片视图**：Obsidian 深色 / Drafting 浅色双主题、实时 **EN/中文** 切换（262 个对齐词条）、`Ctrl+K` 命令面板、14 阶段端到端流程向导、**100 万几何 NumPy LOD 版图渲染（`119.5 ms`）**、ANSI 门级原理图、**M1–M6 爆炸式 3D 芯片堆叠视图**（支持 X/Y 剖面切片）与 Pareto 前沿批量实验平台。

---

## 实测亮点（`i9-14900KF` · `RTX 4090` · `Windows 11`）

- **`PicoRV32` 开源 RISC-V 核心**：经 `Yosys 0.72+34` + `Nangate45` 综合为 **10,098 个标准单元**（`4.06 s`），全局布局 **`132.5 ms`**，Abacus 合法化 **`61.0 ms`**（**0 重叠**，通过独立 Python 校验）。
- **100 万单元规模压测**：建库 `5.63 s`，精确 HPWL **`44.65 ms`**，`SpatialGrid` 重叠检测 **`882.8 ms`**，LOD 渲染 **`119.5 ms`**。
- **自动化验证**：C++20 `test_core.exe` **16/16（334/334 项）** + `pytest` **13/13** 全部通过。
- **RTX 4090 实测透明结论**：10 万单元下 GPU `rfft2` 得到 **2.24× 更低 HPWL**（`2.01M` vs `4.52M µm`），但由于 Python 端 net/pin 封送开销约 `7.2 s`，总耗时仍落后于 24 线程 C++20 OpenMP（`516.9 ms`）。

---

## 快速开始

> 完整图文使用说明、RTL 综合、GUI 操作、CLI 命令与常见问题排查请见 **[INSTRUCTION.md](INSTRUCTION.md)**。

```powershell
# 启动桌面 IDE（工具栏支持一键切换 Cadence Dark / Quartus Light 与 中/英文）
.\start.cmd

# 命令行运行完整 14 阶段 Yosys + Nangate45 流程
.\eda_cli.cmd flow --mode reference_yosys --rtl examples\rtl\small_cpu.v --top small_cpu --liberty pdks\nangate45\lib\NangateOpenCellLibrary_typical.lib --work-dir outputs\run_cpu

# 重新编译 C++20 核心并运行单元测试
powershell -NoProfile -ExecutionPolicy Bypass -File build.ps1 -RunTests
```

发行包 `EDA_Studio_v1.0.1_win64.zip` 解压后双击 `start.cmd` 就能用，不用另装 Python 和 Yosys，下载见 [GitHub Releases](https://github.com/xingcanchen/EDA-STUDIO/releases/tag/v1.0.1)。

详见 [INSTRUCTION.md](INSTRUCTION.md)、[ARCHITECTURE.md](ARCHITECTURE.md)、[ALGORITHMS.md](ALGORITHMS.md)、[BENCHMARKS.md](BENCHMARKS.md)、[TEST_RESULTS.md](TEST_RESULTS.md)、[KNOWN_LIMITATIONS.md](KNOWN_LIMITATIONS.md) 与 [CAREER_KIT.md](CAREER_KIT.md)。
