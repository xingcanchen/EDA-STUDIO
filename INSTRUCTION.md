# EDA STUDIO 使用说明书（Instruction Manual）

> **版本**：v1.0.0 · **平台**：Windows 11 (x64) · **目录**：`C:\GPT_6,3\13_EDA_Studio`  
> **界面风格**：深色主题借鉴 **Cadence Virtuoso / Innovus**（枪灰工作站配色 + 经典金属层色板），浅色主题借鉴 **Intel Quartus Prime**（经典工业蓝 `#0068B5` 高对比度日间界面）。  
> **重要声明**：随附的 `Nangate45` 标准单元库（Apache-2.0）仅用于研究与教学，**不可用于真实流片**；教学级 DRC（`is_signoff=false`）**不是晶圆厂签核级 DRC**。

---

## 目录

1. [快速启动（30 秒上手）](#1-快速启动30-秒上手)
2. [环境依赖与目录说明](#2-环境依赖与目录说明)
3. [界面分区导览（Quartus / Cadence 工作站布局）](#3-界面分区导览quartus--cadence-工作站布局)
4. [桌面端完整操作流程](#4-桌面端完整操作流程)
   - [4.1 运行内置示例 SoC（推荐新手第一步）](#41-运行内置示例-soc推荐新手第一步)
   - [4.2 导入并综合你自己的 Verilog RTL（Yosys + Nangate45）](#42-导入并综合你自己的-verilog-rtl)
   - [4.3 打开已有设计文件（JSON / DEF / 结构化 Verilog）](#43-打开已有设计文件)
   - [4.4 单步调试、暂停、快照保存与恢复、撤销重做](#44-单步调试暂停快照与撤销重做)
5. [七大核心视图使用说明](#5-七大核心视图使用说明)
6. [图层面板（LSW）、热力图与跨视图联动定位](#6-图层面板lsw热力图与跨视图联动定位)
7. [导出结果（PNG / SVG / DEF / GDSII / HTML 报告）](#7-导出结果)
8. [无界面命令行（CLI）完整手册](#8-无界面命令行cli完整手册)
9. [重新编译 C++20 核心与运行测试](#9-重新编译-c20-核心与运行测试)
10. [快捷键速查表](#10-快捷键速查表)
11. [常见问题与排查（Troubleshooting）](#11-常见问题与排查)
12. [English Quick Reference](#12-english-quick-reference)

---

## 1. 快速启动（30 秒上手）

### 启动桌面图形界面（GUI）
直接双击或运行：
```powershell
C:\GPT_6,3\13_EDA_Studio\start.cmd
```
- 冷启动时 Python 会加载 `PySide6`、`PyOpenGL`、`Matplotlib` 与 `_edastudio_core`（24 线程 OpenMP），约 **8–11 秒**后主窗口自动显示。
- 启动后会自动加载内置示例 `edastudio_demo_soc`（含标准单元 + 2 个 SRAM 宏），此时点击左上角 **`▶ Start Full Flow`（`▶ 运行全流程`）** 即可在一秒内跑完 14 阶段物理实现流程。

> **提示**：请务必通过 `start.cmd` 或 `eda_cli.cmd` 启动，**不要**直接双击 `.venv\Scripts\python.exe` 运行脚本，因为启动脚本已自动配置好含逗号路径（`C:\GPT_6,3`）下所需的 `QT_PLUGIN_PATH`、`QT_QPA_PLATFORM_PLUGIN_PATH` 和 `PYTHONPATH`。

### 一键体验主题与中英文切换
- 点击顶部工具栏 **`Quartus Light` / `Cadence Dark`** 按钮：实时在 **Intel Quartus Prime 经典浅色** 与 **Cadence Innovus/Virtuoso 深色** 之间切换。
- 点击顶部工具栏 **`中文` / `EN`** 按钮：实时切换界面标签、停靠面板标题、任务流程、图层面板与表头语言。

---

## 2. 环境依赖与目录说明

| 路径 | 用途 | 备注 |
|---|---|---|
| `start.cmd` | 桌面 GUI 启动器 | 自动配置 Qt6 插件路径与 UTF-8 |
| `eda_cli.cmd` | 无界面 CLI 启动器 | 适合批量实验与脚本自动化 |
| `build.ps1` | C++20 核心编译脚本 | 自动创建无逗号联接 `D:\eda\eda_studio_src` 并编译到 `D:\eda\eda_studio_build` |
| `cpp/` | C++20 物理设计核心源码 | 数据库、解析器、布局/布线/DRC/CTS/STA/IR Drop |
| `python/edastudio/` | Python 编排层、GPU 后端、CLI、GUI | 含 `flow.py`、`experiments.py`、`gpu_placement.py`、`gui/` |
| `pdks/nangate45/` | 开源研究标准单元库 + `fakeram45` 宏 | Apache-2.0，仅研究/教学用 |
| `examples/rtl/` | 示例 Verilog-2001 设计 | `adder8`、`alu32`、`counter`、`fifo`、`uart`、`small_cpu`、`picorv32` |
| `outputs/` | 实测基准、报告、截图、视频与发行包 | `screenshots/`、`videos/`、`benchmarks/`、`flagship_*/` |
| `D:\eda\oss-cad-suite` | 便携外部开源 EDA 工具集 | `Yosys 0.72+34`、`ABC 1.01`、`iverilog 14.0`、`Verilator 5.055` |

---

## 3. 界面分区导览（Quartus / Cadence 工作站布局）

界面采用经典工业 EDA 可停靠工作站布局，所有面板均可拖动、停靠、标签化折叠或从菜单 `View` 中重新显示（关闭后自动记忆布局）：

| 区域 | 面板标签（EN / 中文） | 功能 |
|---|---|---|
| **顶部** | 菜单栏 + 工具栏 | 品牌标识、归属徽章（`AUTONOMOUS` 自研引擎 / `EXTERNAL` 外部工具）、`Demo SoC`、`Start Flow`、`Zoom Fit (F)`、`Undo/Redo`、`Find (Ctrl+K)`、主题切换、语言切换 |
| **左侧** | `Tasks` / `任务流程` | 类似 Quartus Prime Tasks 窗口的 14 阶段流程控制、模式切换、进度条、检查点存取 |
| **左侧** | `Hierarchy` / `设计层次` | 层次化模块与实例树；双击实例在原理图与版图中同步高亮定位 |
| **左侧** | `Layers` / `图层面板` | 类似 Cadence Virtuoso LSW 的图层选择面板：色块、`V` 可见开关、透明度滑块与百分比 |
| **左侧** | `Library` / `单元库` | 当前加载的标准单元/宏列表（名称、类别、尺寸 `W×H µm`、引脚数） |
| **中央** | 7 个文档标签页（`1`–`7` 快捷键） | `Layout`、`Schematic`、`3D Stack`、`RTL & Synth`、`Timing (STA)`、`Power & IR`、`Experiments` |
| **右侧** | `Metrics` / `关键指标` | 实例数、宏数量、触发器数、HPWL、布线总长、面积、利用率、DRC、WNS/TNS、功耗与最大 IR Drop |
| **右侧** | `Inspector` / `属性检查` | 点击任意单元/宏后的详细信息（模块路径、坐标、尺寸、方向、状态、引脚数、最差 Slack） |
| **右侧** | `Params` / `算法参数` | 实时调整 Floorplan / GP / Legalize / DP / CTS / GR / DR / STA / Power 参数并单步运行 |
| **底部** | `Messages` / `消息日志` | 带时间戳与 `[AUTONOMOUS]` / `[EXTERNAL]` 归属标记的运行日志 |
| **底部** | `Curves` / `收敛曲线` | Floorplan 退火、全局布局 HPWL/Overflow、全局布线 R&R 迭代收敛曲线 |
| **底部** | `Issues` / `告警清单` | 教学级 DRC 违例与网表告警列表（严重级别、规则码、涉及网络、详细说明） |
| **底部** | `Report` / `工程报告` | 汇总指标文本报告（含来源标记与教学级 DRC 免责声明） |
| **底部** | `Results` / `实验结果` | 批量实验的简要汇总表 |
| **状态栏** | 分段式状态栏 | 当前状态消息 ｜ 设计名与实例数 ｜ HPWL ｜ WNS ｜ C++20 引擎线程数 |

---

## 4. 桌面端完整操作流程

### 4.1 运行内置示例 SoC（推荐新手第一步）
1. 启动 `start.cmd`（如未自动加载，点击工具栏 **`Demo SoC`**）。
2. 在左侧 **`Tasks` / `任务流程`** 确认模式为 `Autonomous Flow`（自研全流程）。
3. 点击 **`▶ Start Full Flow`**。
4. 观察 14 个阶段逐一变为绿色 `✓`（教学 DRC 与存在组合环或违例的检查会显示琥珀色 `▲`，如实呈现不掩盖）。
5. 完成后即可依次浏览：
   - **`Layout`**（2D 版图，可切换热力图与 Playback 动画滑块）
   - **`Schematic`**（门级原理图）
   - **`3D Stack`**（拖动 `Explode` 滑块展开 M1–M6 金属层，`Slice X/Y` 做剖面观察）
   - **`Timing (STA)`**（点击关键路径表格任意一行，会在原理图 + 2D 版图 + 3D 堆叠中同步高亮！）
   - **`Power & IR`**（功耗构成环图、电压/频率缩放曲线、IR Drop 热力图）

### 4.2 导入并综合你自己的 Verilog RTL
1. 按 **`4`** 切换到 **`RTL & Synth`** 标签页。
2. 点击预设下拉加载自带示例（如 `examples\rtl\small_cpu.v`），或点击打开按钮选择自己的 `.v` 文件。
3. 填写 **`Top Module`**（例如 `small_cpu`）并选择标准单元库（默认 `pdks\nangate45\lib\NangateOpenCellLibrary_typical.lib`）。
4. 点击运行综合（界面的综合徽章会明确标注 **`[EXTERNAL: Yosys/ABC]`**）。
5. 综合完成后日志窗口显示门数量、面积估算与单元统计，**综合后的 Yosys JSON 网表会自动导入主工程**。
6. 切回左侧 `Tasks`，选择算法参数并运行后续布局、合法化、布线、STA 和功耗分析。

> **注意**：`RTL & Synth` 内部调用的是便携版 `D:\eda\oss-cad-suite\bin\yosys.exe` 与 `ABC`；如果移动了 OSS CAD Suite 目录，请设置环境变量 `EDA_STUDIO_OSS_CAD_DIR` 指向其 `bin` 上级目录。

### 4.3 打开已有设计文件
点击菜单 **`File → Open Design Checkpoint / DEF / Verilog...`**（`Ctrl+O`），支持三类文件：
- **`.json`**：EDA STUDIO 无损检查点快照（含完整网表、单元库、布局、布线、过孔、时钟与分析状态）
- **`.def`**：标准 DEF 物理设计文件
- **`.v`**：结构化门级 Verilog 网表

> **大设计性能提示**：打开 `picorv32`（`10,098` 单元）等万门以上设计时，2D 版图视图可流畅缩放渲染；门级原理图适合查看中小规模子模块（数百单元以内），请避免对万门扁平网表强行展开全部门符号。

### 4.4 单步调试、暂停、快照与撤销重做
- **运行单个阶段**：点击 `Tasks` 面板每行右侧的 **`▸`** 按钮，或在右侧 **`Params` / `算法参数`** 修改参数后点对应按钮（如 `Run Floorplan`、`Run Placement`、`Leg`、`DP`、`CTS`、`GR`、`DR`、`STA`、`Pwr`）。
- **暂停 / 继续**：全流程运行期间点击 **`Pause`**（变成 `Resume`），当前阶段结束后暂停。
- **保存 / 恢复快照**：点击 **`Save Ckpt`** 保存为 JSON 文件（或 `Ctrl+S`）；点击 **`Load Ckpt`** 可随时回到历史状态。
- **撤销 / 重做**：使用工具栏 `Undo` / `Redo` 或 `Ctrl+Z` / `Ctrl+Y`。

---

## 5. 七大核心视图使用说明

1. **`Layout`（2D 物理版图，快捷键 `1`）**
   - 鼠标滚轮：以光标为中心的无级缩放
   - 右键拖拽 / 中键拖拽：平移画布；按 **`F`** 适应全图
   - 左键点击 / 框选：选中实例或网络并联动右栏 `Inspector`
   - 顶部控件：`Heatmap`（无 / 密度 / 拥塞 / 时序 / 功耗 / IR Drop）、`Nets` / `CTS` / `DRC` 叠加开关、`Playback`（切换 `Floorplan SA` / `Global Place` 并拖动滑块或点 `▶` 播放算法迭代动画！）
2. **`Schematic`（门级原理图，快捷键 `2`）**
   - 自动分层布局并绘制 IEEE/ANSI 逻辑门符号（AND/NAND/OR/NOR/XOR/XNOR/INV/BUF/MUX/DFF/Macro）
   - 双击模块框可折叠/展开层次
   - 顶部输入实例或网络名 → `Find` / `Input Cone`（输入锥）/ `Output Cone`（输出锥）/ `Clear` / `Expand All`
   - 右下角带实时缩略导航图（Minimap）
3. **`3D Stack`（3D 芯片堆叠视图，快捷键 `3`）**
   - `Explode` 滑块（`0–100%`）：拉开硅衬底、标准单元、宏、M1–M6 金属层与 CTS 时钟树
   - `Slice X` / `Slice Y`：实时剖面观察芯片内部过孔与关键路径
   - `Color`：按单元类别（Class）、时序余量（Slack）或功耗（Power）着色
   - `Vias` / `CTS` 开关、`Reset Cam` 重置视角；交互桌面环境支持 PyOpenGL 4.0，无头截图自动使用光影等轴测 `SW-ISO 3D` 渲染器
4. **`RTL & Synth`（RTL 编辑与综合，快捷键 `4`）**
   - 语法高亮 Verilog 编辑器 + 行号 + 外部 `Yosys/ABC` 综合调用与日志统计
5. **`Timing (STA)`（静态时序分析，快捷键 `5`）**
   - 上方 5 张 KPI 卡（Setup WNS/TNS、Hold WNS、Endpoints、Clock Period）
   - 中间左侧为端点 Slack 直方图，右侧为关键路径逐级延迟瀑布图
   - 下方 **Top-K 关键路径表**：**点击任意一行**，会在 `Layout`、`Schematic`、`3D Stack` 中同步高亮该路径！
6. **`Power & IR`（功耗与静态 IR Drop，快捷键 `6`）**
   - 功耗构成环图（Switching / Internal / Clock / Leakage）
   - 电压与频率缩放曲线（`V-f` Sweep）+ 当前工作点红点标记
   - 16×16 静态 IR Drop 热力图（mV）与按模块降序排列的功耗明细表
7. **`Experiments`（批量实验与 Pareto 前沿，快捷键 `7`）**
   - 选择多设计 × 多算法 × 随机种子后台批量运行，查看可排序结果表与 **Pareto 前沿散点图**（`HPWL vs Runtime` / `Power vs WNS` / `HPWL vs Overflow`），并支持导出 CSV/JSON。

---

## 6. 图层面板（LSW）、热力图与跨视图联动定位

- **图层配色遵循 Cadence Virtuoso / Innovus 惯例**：
  - `M1` 钢蓝 · `M2` 玫红 · `M3` 翠绿 · `M4` 琥珀金 · `M5` 紫罗兰 · `M6` 青蓝 · `Vias` 亮银
  - 可独立勾选可见性，并通过滑块（带 `%` 数值）精细调节透明度，例如将 `M1`–`M3` 设为 `40%` 专门查看上层 `CTS` 与 `DRC Markers`。
- **跨视图交叉定位（Cross-Probing）**：
  - 在 `Layout` 点击某单元 → `Schematic` 高亮该门 + `Inspector` 显示坐标与 Slack + `RTL` 跳转至对应符号。
  - 在 `Hierarchy` 双击某实例 → 自动缩放定位至该实例。
  - 在 `Timing (STA)` 点击关键路径 → 同步在 `Layout`、`Schematic`、`3D Stack` 绘制红色发光路径。

---

## 7. 导出结果

在菜单 **`File`** 中可直接导出：
- `Export Layout PNG...`（高清位图，默认 `1920×1200`）
- `Export Layout SVG...`（矢量版图）
- `Export 3D Stack PNG...`（当前 3D 爆炸视图快照）
- `Save Checkpoint (JSON)...`（完整工程状态）

若需导出 **DEF / GDSII / Bookshelf / CSV / 结构化 Verilog / 自包含 HTML 工程报告**，推荐通过下方 CLI 的 `flow` 或 `export` 命令一键生成。

---

## 8. 无界面命令行（CLI）完整手册

所有核心计算与实验均可在无 GUI 环境下稳定运行：

```powershell
# 1. 探测 C++20 核心与外部开源工具版本
C:\GPT_6,3\13_EDA_Studio\eda_cli.cmd tools
C:\GPT_6,3\13_EDA_Studio\eda_cli.cmd tools --json

# 2. 单独调用 [EXTERNAL: Yosys/ABC] 综合 RTL 到 Nangate45
C:\GPT_6,3\13_EDA_Studio\eda_cli.cmd synth --rtl examples\rtl\alu32.v --top alu32 --work-dir outputs\my_alu_synth

# 3. 一键跑完 14 阶段端到端流程（生成 DEF / GDSII / SVG / CSV / HTML 报告 / 全部阶段检查点）
C:\GPT_6,3\13_EDA_Studio\eda_cli.cmd flow --mode reference_yosys --rtl examples\rtl\small_cpu.v --top small_cpu --work-dir outputs\my_cpu

# 4. 从指定检查点恢复继续运行
C:\GPT_6,3\13_EDA_Studio\eda_cli.cmd flow --resume outputs\my_cpu\flow_state.json

# 5. 生成合成基准（支持 100 / 1000 / 10000 / 100000 / 1000000 单元）
C:\GPT_6,3\13_EDA_Studio\eda_cli.cmd bench --cells 10000 --work-dir outputs\my_bench

# 6. 使用纯 Python 独立校验器核查网表/HPWL/合法性
C:\GPT_6,3\13_EDA_Studio\eda_cli.cmd verify --checkpoint outputs\my_cpu\design_stage_12_power_ir.json

# 7. 查看所有可用参数
C:\GPT_6,3\13_EDA_Studio\eda_cli.cmd flow --help
```

---

## 9. 重新编译 C++20 核心与运行测试

```powershell
# 增量编译 _edastudio_core 与 test_core.exe，并自动运行 16 组 C++ 单元测试
powershell -NoProfile -ExecutionPolicy Bypass -File C:\GPT_6,3\13_EDA_Studio\build.ps1 -RunTests

# 运行完整 Python 集成 / CLI / GPU / GUI 烟雾测试（13 项）
$env:QT_QPA_PLATFORM = 'offscreen'
C:\GPT_6,3\13_EDA_Studio\.venv\Scripts\python.exe -m pytest -v C:\GPT_6,3\13_EDA_Studio\tests\test_edastudio.py

# 重新打包纯净 Windows 发行版 zip
powershell -NoProfile -ExecutionPolicy Bypass -File C:\GPT_6,3\13_EDA_Studio\scripts\build_release.ps1
```

---

## 10. 快捷键速查表

| 快捷键 | 功能 |
|---|---|
| `1` – `7` | 切换中央 7 个视图标签（`Layout` / `Schematic` / `3D Stack` / `RTL` / `Timing` / `Power & IR` / `Experiments`） |
| `F` | 适应当前视图（Zoom Fit） |
| `Ctrl+K` | 打开全局命令面板（可搜索跳转视图、运行单阶段、切换主题/语言） |
| `Ctrl+O` | 打开检查点 / DEF / 结构化 Verilog |
| `Ctrl+S` | 保存 JSON 检查点 |
| `Ctrl+Z` / `Ctrl+Y` | 撤销 / 重做检查点 |

---

## 11. 常见问题与排查（Troubleshooting）

1. **双击 `start.cmd` 后等了几秒才弹出窗口？**  
   正常现象。冷启动加载 `PySide6`、`PyOpenGL`、`Matplotlib` 与内置示例约需 **8–11 秒**。如发生报错，`start.cmd` 现已配置 `pause`，黑框会保留错误信息供排查。
2. **弹窗提示 `no Qt platform plugin could be initialized`？**  
   由于路径 `C:\GPT_6,3` 含英文逗号，Qt6 需要显式 `QT_QPA_PLATFORM_PLUGIN_PATH`。请始终用 `start.cmd` / `eda_cli.cmd` 启动，脚本与 `edastudio.gui.__init__` 均已内置自动修复。
3. **教学 DRC 显示几百条 `M1` `MIN_SPACING` / `SHORT`？**  
   这是如实报告的简化布线器局限：当前教育级轨道布线器在 `Nangate45` 密集 `M1` 引脚访问桩处未做单元内引脚访问避让；而 `min_width = 0`、`off_grid = 0`、`via_enclosure = 0`（`adder8` 上 `open_net = 0`）。可通过降低 `core_utilization`（如 `0.35`）或换用更宽松的工艺间距进行实验观察。
4. **GPU（RTX 4090）模式提示回退到 CPU？**  
   `edastudio.gpu_placement` 会先用 `torch.cuda.mem_get_info()` 探测剩余显存；当本机其他软件（如 ComfyUI）占满显存时，会安全回退到 CPU 而不是崩溃，并在日志写明 `fallback_reason`。
5. **想恢复被拖乱或关掉的窗口布局？**  
   在顶部菜单 **`View`** 中重新勾选对应停靠面板（`Tasks`、`Hierarchy`、`Layers`、`Library`、`Inspector`、`Params`、`Metrics`、`Messages`、`Curves`、`Issues`、`Report`）。

---

## 12. English Quick Reference

- **Launch GUI:** Double-click `C:\GPT_6,3\13_EDA_Studio\start.cmd` (wait ~10 s for cold start). Toggle **`Quartus Light` / `Cadence Dark`** and **`中文` / `EN`** directly in the toolbar.
- **Run Flagship Demo:** Click **`▶ Start Full Flow`** in the left **`Tasks`** pane (or press `Ctrl+K` → *Run Full 14-Stage Flow*). Click any row in **`Timing (STA)`** to cross-probe Schematic + 2D Layout + 3D Stack.
- **Headless CLI:** `eda_cli.cmd tools`, `eda_cli.cmd synth`, `eda_cli.cmd flow --mode reference_yosys --rtl examples\rtl\small_cpu.v --top small_cpu --work-dir outputs\my_cpu`, `eda_cli.cmd verify`.
- **Rebuild & Test:** `powershell -NoProfile -ExecutionPolicy Bypass -File build.ps1 -RunTests` then `pytest -v tests\test_edastudio.py` (`QT_QPA_PLATFORM=offscreen`).
- **Disclaimer:** Bundled `Nangate45` is strictly non-manufacturable (Apache-2.0); Educational DRC (`is_signoff=false`) is NOT foundry sign-off; external tools (`Yosys`/`ABC`/`iverilog`/`Verilator`) are clearly labeled `[EXT]`.
