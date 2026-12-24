# EDA STUDIO — User Manual (EN / 中文用户手册)

## 1. Launching / 启动方式

### GUI (Desktop IDE)
Double-click or run:
```powershell
.\start.cmd
```
Or pass headless options via CLI:
```powershell
.\eda_cli.cmd tools
.\eda_cli.cmd flow --mode reference_yosys --rtl examples\rtl\small_cpu.v --top small_cpu --liberty pdks\nangate45\lib\NangateOpenCellLibrary_typical.lib --work-dir outputs\my_cpu
```

### Rebuilding C++20 Engine
```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File build.ps1 -RunTests
```
> Note: `build.ps1` automatically routes around comma-containing Windows paths using a junction at `D:\eda\eda_studio_src` and builds in `D:\eda\eda_studio_build`.

---

## 2. Desktop IDE Overview / 界面说明

- **Top Toolbar**: Branding, provenance badge (`[AUTONOMOUS]` / `[HYBRID: Yosys/ABC + AUTONOMOUS]`), Load Demo, Run Flow, Fit (`F`), Undo/Redo (`Ctrl+Z` / `Ctrl+Y`), Command Palette (`Ctrl+K`), Light/Dark theme switch, EN/中文 toggle.
- **Left Docks**:
  - **Flow Wizard**: 14-stage pipeline with Autonomous vs Reference (`Yosys+ABC`) mode, one-click Run Full Flow, Pause/Resume, Save/Load Checkpoint, single-stage `>` run button.
  - **Design Hierarchy**: Module tree from hierarchical Verilog / Yosys JSON; double-click to inspect/highlight.
  - **Layer Manager**: Visibility toggles and global opacity slider for Substrate, Rows, Blockages, StdCells, Macros, M1–M6, Vias, CTS, Nets, DRC.
  - **Library Browser**: Loaded cells (Nangate45 + FakeRAM45 or generic), dimensions, pin counts, timing arcs.
- **Central Tabs** (`1`–`7` shortcuts):
  1. **2D Layout**: LOD renderer (tested to 1M geometries), cursor-anchored zoom, pan, rubber-band box-select, heatmaps (Density, Congestion, Timing Slack, Power, IR Drop), playback slider for SA/GP animations, PNG/SVG export.
  2. **Schematic**: Auto-layered ANSI/IEEE gate symbols, collapsible module clusters, input/output cone tracing, critical path highlight, search & minimap.
  3. **3D Chip Viewer**: Exploded M1–M6 metal stack slider, X/Y cross-section slice planes, Class/Slack/Power coloring, vias, CTS tree, animated critical path pulse.
  4. **RTL & Synthesis**: Syntax-highlighted Verilog editor, example presets, Nangate45 `.lib` & top-module selector, async `[EXTERNAL: Yosys/ABC]` synthesis with live log and stats.
  5. **Timing (STA)**: WNS/TNS/Violations KPIs, Slack Histogram, clickable Top-K critical paths (cross-probes Schematic + 2D + 3D!), Path Delay Waterfall.
  6. **Power & IR**: Breakdown donut, V/F sweep curves, 2D IR drop/power heatmap, module power table.
  7. **Experiments**: Multi-design / multi-algo / multi-seed sweeps, async worker, sortable table, interactive Pareto Frontier, CSV/JSON export.
- **Right Docks**: Object Inspector, Algorithm Studio (live parameter controls for Floorplan, Placement, Legalize, Detailed Place, CTS, Routing, STA, Power/IR), Design Metrics.
- **Bottom Docks**: Console & Logs, Convergence Plots, Errors/Warnings, Reports, Experiment Results.

---

## 3. Headless CLI Commands / 命令行用法

| Command | Purpose |
|---|---|
| `eda_cli.cmd tools [--json]` | Probe external tools (`yosys`, `yosys-abc`, `iverilog`, `verilator`, `openroad`, `opensta`, `klayout`) |
| `eda_cli.cmd synth --rtl ... --top ... --nangate45 --out-dir ...` | Run `[EXTERNAL: Yosys/ABC]` RTL → Nangate45 synthesis |
| `eda_cli.cmd flow --mode autonomous|reference_yosys --rtl ... --top ... --liberty ... --work-dir ...` | Run full 14-stage flow + checkpoints + HTML report |
| `eda_cli.cmd bench --sizes 1000 --out-dir ...` | Generate synthetic benchmark and run core metrics |
| `eda_cli.cmd verify --design ...` | Run independent Python validators (HPWL, legality, connectivity) |
| `eda_cli.cmd export --design ... --formats def,verilog,sdc,svg,gds,csv,html` | Export physical/netlist outputs |
| `eda_cli.cmd gui` | Launch desktop IDE |

---

## 4. Troubleshooting / 常见问题

- **Qt platform plugin popup**: Fixed automatically via `start.cmd`, `eda_cli.cmd`, and `edastudio.gui.ensure_qt_plugin_path()`. Always invoke the GUI through `start.cmd` or `eda_cli.cmd gui`.
- **GPU out-of-memory**: `edastudio.gpu_placement` checks `torch.cuda.mem_get_info()` first and falls back cleanly to CPU when VRAM is reserved by other applications.
- **DRC warnings on dense designs**: Educational DRC reports real spacing/short/open/via violations without masking them; try increasing core utilization margin (lower `core_utilization`), increasing `gcell` capacities, or adjusting `track_pitch_dbu`.
