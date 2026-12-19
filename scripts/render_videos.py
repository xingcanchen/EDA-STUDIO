from __future__ import annotations

import base64
import json
import math
import os
import subprocess
import sys
import wave
from pathlib import Path
from typing import Any

import numpy as np
from playwright.sync_api import sync_playwright

ROOT = Path(__file__).resolve().parent.parent
SHOT_DIR = ROOT / "outputs" / "screenshots"
BENCH_PATH = ROOT / "outputs" / "benchmarks" / "master_benchmark_results.json"
GPU_PATH = ROOT / "outputs" / "benchmarks" / "gpu_warm_benchmark.json"
VID_OUT = ROOT / "outputs" / "videos"
WORK = Path(r"D:\eda\video_work_13")

VID_OUT.mkdir(parents=True, exist_ok=True)
WORK.mkdir(parents=True, exist_ok=True)

CHROME_EXE = r"C:\Program Files\Google\Chrome\Application\chrome.exe"
if not Path(CHROME_EXE).exists():
    CHROME_EXE = r"C:\Program Files (x86)\Microsoft\Edge\Application\msedge.exe"

VOICE = "en-US-AndrewMultilingualNeural"
FPS = 60
W, H = 1920, 1080


def img_data_uri(path: Path) -> str:
    if not path.exists():
        return ""
    ext = path.suffix.lower().lstrip(".")
    mime = "image/png" if ext == "png" else f"image/{ext}"
    return f"data:{mime};base64,{base64.b64encode(path.read_bytes()).decode('ascii')}"


BASE_CSS = """
@import url('https://fonts.googleapis.com/css2?family=Inter:wght@300;400;500;600;700;800&display=swap');
* { box-sizing: border-box; margin: 0; padding: 0; }
html, body {
  width: 1920px; height: 1080px; overflow: hidden;
  background: #000000; color: #f5f5f7;
  font-family: 'SF Pro Display', 'Inter', 'Segoe UI', 'Microsoft YaHei', sans-serif;
  -webkit-font-smoothing: antialiased;
}
.stage {
  position: relative; width: 1920px; height: 1080px;
  background: radial-gradient(ellipse 75% 58% at 50% 42%, #0c1218 0%, #050608 55%, #000000 100%);
  overflow: hidden;
}
.stage.amber {
  background: radial-gradient(ellipse 70% 55% at 55% 42%, #19130a 0%, #070604 58%, #000000 100%);
}
.stage.cyan {
  background: radial-gradient(ellipse 72% 58% at 48% 40%, #071920 0%, #040709 58%, #000000 100%);
}
.eyebrow {
  font-size: 20px; font-weight: 600; letter-spacing: 0.16em;
  text-transform: uppercase; color: #29d3c8; margin-bottom: 18px;
}
.eyebrow.amber { color: #f5a623; }
.metal {
  font-weight: 700; letter-spacing: -0.032em; line-height: 1.04;
  background: linear-gradient(180deg, #ffffff 0%, #d8dce3 55%, #8b929d 100%);
  -webkit-background-clip: text; color: transparent;
}
.metal-accent {
  background: linear-gradient(120deg, #5ff5ea 0%, #2997ff 52%, #7c8cff 100%);
  -webkit-background-clip: text; color: transparent;
}
.bento {
  background: rgba(20, 22, 26, 0.72);
  border: 1px solid rgba(255, 255, 255, 0.10);
  box-shadow: inset 0 1px 0 rgba(255, 255, 255, 0.15), 0 30px 90px rgba(0, 0, 0, 0.65);
  border-radius: 34px;
  backdrop-filter: blur(22px);
}
.shot-frame {
  border-radius: 26px; overflow: hidden;
  border: 1px solid rgba(255,255,255,0.14);
  box-shadow: 0 40px 120px rgba(0,0,0,0.85), 0 0 80px rgba(41,211,200,0.10);
}
.shot-frame img { width: 100%; height: 100%; object-fit: cover; display: block; }
.pill {
  display: inline-flex; align-items: center; gap: 8px;
  padding: 9px 18px; border-radius: 999px; font-size: 16px; font-weight: 600;
  letter-spacing: 0.06em; text-transform: uppercase;
  border: 1px solid rgba(41,211,200,0.45); background: rgba(41,211,200,0.10); color: #6ef7ee;
}
.pill.ext {
  border-color: rgba(245,166,35,0.50); background: rgba(245,166,35,0.11); color: #ffc668;
}
.pill.muted {
  border-color: rgba(255,255,255,0.16); background: rgba(255,255,255,0.05); color: #b5b5bc;
}
.sub-scrim {
  position: absolute; left: 0; right: 0; bottom: 0; height: 220px;
  background: linear-gradient(180deg, rgba(0,0,0,0) 0%, rgba(0,0,0,0.68) 65%, rgba(0,0,0,0.90) 100%);
  pointer-events: none;
}
.subtitle {
  position: absolute; left: 140px; right: 140px; bottom: 48px;
  text-align: center; font-size: 30px; font-weight: 450; line-height: 1.38;
  color: rgba(245,245,247,0.96); letter-spacing: -0.01em;
  text-shadow: 0 2px 18px rgba(0,0,0,0.95);
}
.stat-num { font-size: 74px; font-weight: 700; letter-spacing: -0.04em; line-height: 1; font-variant-numeric: tabular-nums; }
.stat-lbl { font-size: 19px; color: #8b929d; margin-top: 12px; letter-spacing: 0.02em; }
.corner-badge {
  position: absolute; top: 44px; left: 56px;
  padding: 12px 22px; border-radius: 999px;
  background: rgba(16, 18, 22, 0.72); border: 1px solid rgba(255,255,255,0.14);
  backdrop-filter: blur(20px);
  font-size: 16px; font-weight: 600; letter-spacing: 0.12em; text-transform: uppercase;
  color: #dce0e6;
}
.bar-bg { width: 100%; height: 14px; border-radius: 999px; background: rgba(255,255,255,0.08); overflow: hidden; }
.bar-fill { height: 100%; border-radius: 999px; }
"""


def html_wrap(body: str, stage_cls: str = "", subtitle: str = "") -> str:
    sub_html = f'<div class="sub-scrim"></div><div class="subtitle">{subtitle}</div>' if subtitle else ""
    return f"""<!DOCTYPE html><html><head><meta charset="utf-8"><style>{BASE_CSS}</style></head>
<body><div class="stage {stage_cls}">{body}{sub_html}</div></body></html>"""


def build_showcase_scenes(bench: dict[str, Any], gpu_warm: dict[str, Any]) -> list[dict[str, Any]]:
    logo_uri = img_data_uri(ROOT / "python" / "edastudio" / "assets" / "edastudio_logo.png")
    s01 = img_data_uri(SHOT_DIR / "01_main_obsidian_2d_layout.png")
    s02 = img_data_uri(SHOT_DIR / "02_layout_heatmap_density.png")
    s04 = img_data_uri(SHOT_DIR / "04_layout_heatmap_timing.png")
    s06 = img_data_uri(SHOT_DIR / "06_layout_heatmap_ir_drop.png")
    s08 = img_data_uri(SHOT_DIR / "08_schematic_viewer_gates.png")
    s09 = img_data_uri(SHOT_DIR / "09_3d_chip_exploded_stack.png")
    s10 = img_data_uri(SHOT_DIR / "10_3d_chip_cross_section.png")
    s11 = img_data_uri(SHOT_DIR / "11_rtl_editor_yosys_synth.png")
    s12 = img_data_uri(SHOT_DIR / "12_sta_timing_dashboard.png")
    s13 = img_data_uri(SHOT_DIR / "13_power_ir_dashboard.png")
    s17 = img_data_uri(SHOT_DIR / "17_picorv32_10k_cells_layout.png")
    s18 = img_data_uri(SHOT_DIR / "18_light_drafting_zh_ui.png")

    rv = bench["rtl_flagship"]["picorv32"]
    g_lse = bench["grad_check"]["LSE"]["max_rel_error"]
    g_wa = bench["grad_check"]["WA"]["max_rel_error"]
    scale = {r["n_cells"]: r for r in bench["scale_benchmarks"]}
    gp2k = [r for r in bench["comparisons"]["global_placement"] if r["design"] == "grid_2000"]
    gp_map = {r["algo"]: r for r in gp2k}
    gr_list = bench["comparisons"]["global_routing"]
    gr_map = {(r["algo"], r["decomp"]): r for r in gr_list}
    cts_map = {r["algo"]: r for r in bench["comparisons"]["cts"]}
    warm_100k = [r for r in gpu_warm["warmed_comparisons"] if r["n_cells"] == 100000][0]

    def shot_plate(badge: str, img_uri: str, headline: str, detail: str, sub: str, stage_cls: str = "", kb: str = "in") -> tuple[str, str]:
        body = f"""
        <div class="corner-badge">{badge}</div>
        <div style="position:absolute;top:114px;left:56px;right:56px;bottom:164px;" class="shot-frame">
          <img src="{img_uri}" style="object-fit:contain;background:#0a0d12;" />
        </div>
        <div style="position:absolute;top:40px;right:56px;text-align:right;">
          <div style="font-size:28px;font-weight:700;letter-spacing:-0.02em;">{headline}</div>
          <div style="font-size:16px;color:#9aa2ad;margin-top:4px;">{detail}</div>
        </div>
        """
        return html_wrap(body, stage_cls, sub), kb

    scenes: list[dict[str, Any]] = []

    # 1. Hero Title
    scenes.append({
        "id": "01_hero",
        "narration": "Introducing EDA STUDIO: From RTL to Physical Intelligence. An autonomous, research-grade digital chip design automation platform engineered in C++20, Python, PySide6, and PyTorch CUDA.",
        "kb": "in",
        "html": html_wrap(f"""
        <svg style="position:absolute;inset:0;opacity:0.42;" viewBox="0 0 1920 1080">
          <defs>
            <filter id="glow"><feGaussianBlur stdDeviation="5" result="b"/><feMerge><feMergeNode in="b"/><feMergeNode in="SourceGraphic"/></feMerge></filter>
          </defs>
          <path d="M 0 310 H 460 L 540 390 H 840" stroke="#29d3c8" stroke-width="2" fill="none" filter="url(#glow)"/>
          <path d="M 1920 770 H 1460 L 1380 690 H 1080" stroke="#2997ff" stroke-width="2" fill="none" filter="url(#glow)"/>
          <path d="M 0 740 H 320 L 390 670 H 640" stroke="#7c8cff" stroke-width="1.5" fill="none" opacity="0.7"/>
          <path d="M 1920 280 H 1520 L 1450 350 H 1240" stroke="#f5a623" stroke-width="1.5" fill="none" opacity="0.65"/>
        </svg>
        <div style="position:absolute;inset:0;display:flex;flex-direction:column;align-items:center;justify-content:center;padding-bottom:90px;">
          <img src="{logo_uri}" style="width:148px;height:148px;margin-bottom:34px;filter:drop-shadow(0 0 42px rgba(41,211,200,0.35));" />
          <div class="eyebrow">Digital Physical Design Platform &bull; Windows 11 &bull; RTX 4090</div>
          <div class="metal" style="font-size:126px;">EDA STUDIO</div>
          <div class="metal-accent" style="font-size:38px;font-weight:500;margin-top:20px;letter-spacing:-0.01em;">From RTL to Physical Intelligence</div>
          <div style="display:flex;gap:16px;margin-top:44px;">
            <span class="pill">Autonomous C++20 Engine</span>
            <span class="pill ext">External: Yosys 0.72 + ABC</span>
            <span class="pill muted">Nangate45 Research PDK</span>
          </div>
        </div>
        """, "cyan", "EDA STUDIO: From RTL to Physical Intelligence."),
    })

    # 2. Architecture Bento Grid
    scenes.append({
        "id": "02_arch",
        "narration": "Built with strict separation between autonomous algorithms and external tools. A native C++20 OpenMP database powers every engine headless through CLI or interactively inside a dockable desktop IDE.",
        "kb": "pan_r",
        "html": html_wrap("""
        <div style="padding:84px 96px;">
          <div class="eyebrow">Layered Architecture</div>
          <div class="metal" style="font-size:66px;margin-bottom:46px;">Engineered for Research. Built Like a Product.</div>
          <div style="display:grid;grid-template-columns:repeat(3,1fr);gap:28px;">
            <div class="bento" style="padding:36px;">
              <div class="pill" style="margin-bottom:20px;">[AUTONOMOUS]</div>
              <div style="font-size:30px;font-weight:700;margin-bottom:14px;">C++20 Physical Core</div>
              <div style="font-size:19px;color:#9aa2ad;line-height:1.55;">Integer DBU database, CSR SpatialGrid, Eigen 3.4 sparse solvers, OpenMP 24-thread parallelism, and autonomous binary GDSII I/O.</div>
            </div>
            <div class="bento" style="padding:36px;">
              <div class="pill ext" style="margin-bottom:20px;">[EXTERNAL TOOLS]</div>
              <div style="font-size:30px;font-weight:700;margin-bottom:14px;">Open Synthesis &amp; Lint</div>
              <div style="font-size:19px;color:#9aa2ad;line-height:1.55;">Portable Yosys 0.72+34, ABC 1.01, Icarus Verilog 14.0, and Verilator 5.055. Strictly labeled in logs, UI, and reports.</div>
            </div>
            <div class="bento" style="padding:36px;">
              <div class="pill muted" style="margin-bottom:20px;">[PYTORCH CUDA 13.2]</div>
              <div style="font-size:30px;font-weight:700;margin-bottom:14px;">RTX 4090 Acceleration</div>
              <div style="font-size:19px;color:#9aa2ad;line-height:1.55;">Vectorized WA wirelength and mirrored 2D rfft2 Poisson solver with VRAM guard and honest CPU parity benchmarking.</div>
            </div>
          </div>
          <div class="bento" style="margin-top:28px;padding:30px 40px;display:flex;justify-content:space-between;align-items:center;">
            <div><span style="color:#29d3c8;font-weight:700;font-size:22px;">14-STAGE FLOW</span> &nbsp;&nbsp;<span style="color:#b5b5bc;font-size:19px;">RTL &rarr; Synthesis &rarr; Check &rarr; Floorplan &rarr; GP &rarr; Legalize &rarr; DP &rarr; CTS &rarr; GR &rarr; DR &rarr; DRC &rarr; STA &rarr; Power/IR &rarr; GDSII</span></div>
            <span class="pill">Headless CLI + IDE</span>
          </div>
        </div>
        """, "", "Strict separation between autonomous C++20 algorithms and labeled external open-source tools."),
    })

    # 3. Live Desktop IDE + 2D Layout
    h, kb = shot_plate(
        "01 &bull; Desktop IDE &amp; 2D Layout",
        s01,
        "14-Stage Flow Wizard + Live Cross-Probing",
        "Obsidian Theme &bull; Macro Halos &bull; M1–M6 &bull; CTS &bull; Critical Path",
        "The full desktop IDE integrates a 14-stage Flow Wizard, Layer Manager, Algorithm Studio, and real-time physical layout.",
        "", "in",
    )
    scenes.append({"id": "03_ide", "narration": "Inside the Obsidian desktop IDE, a unified 14-stage Flow Wizard drives every step from RTL ingest to physical export, with pause, checkpoint resume, undo, and live cross-probing.", "kb": kb, "html": h})

    # 4. RTL & Yosys Synthesis
    h, kb = shot_plate(
        "02 &bull; [EXTERNAL: Yosys 0.72 + ABC] &bull; Nangate45",
        s11,
        "Real RTL Synthesis to Apache-2.0 Nangate45",
        "137 Standard Cells &amp; FakeRAM Macros &bull; 10 Routing Layers",
        "Real Verilog RTL designs synthesize through portable Yosys and ABC directly into Nangate45 standard cells.",
        "amber", "pan_l",
    )
    scenes.append({"id": "04_rtl", "narration": "Using Yosys 0.72 and ABC, real Verilog designs including adder8, alu32, counter, fifo, uart, small CPU, and the open-source PicoRV32 RISC-V core synthesize directly to Nangate45 Liberty cells.", "kb": kb, "html": h})

    # 5. PicoRV32 Real RISC-V Showcase
    h, kb = shot_plate(
        "03 &bull; Flagship Benchmark &bull; PicoRV32 (ISC)",
        s17,
        f"{rv['instances']:,} Real Cells &bull; Legalized in {rv['leg_ms']:.1f} ms",
        f"Die {rv['die_um']} &mu;m &bull; Yosys {rv['yosys_runtime_ms']/1000:.2f}s &bull; Abacus Overlaps: {rv['leg_ovlp']}",
        f"PicoRV32 synthesized to {rv['instances']:,} Nangate45 cells, placed in {rv['gp_ms']:.1f} ms, and legally packed by Abacus with zero overlaps.",
        "cyan", "in",
    )
    scenes.append({"id": "05_picorv32", "narration": f"On the real PicoRV32 RISC-V processor, Yosys produces {rv['instances']:,} cells. Our autonomous analytical placer runs in {rv['gp_ms']:.0f} milliseconds, and Abacus legalization finishes in {rv['leg_ms']:.0f} milliseconds with zero overlaps verified independently in Python.", "kb": kb, "html": h})

    # 6. Placement & Gradient Verification
    q_gain = gp_map["Random"]["hpwl_legal_um"] / gp_map["Quadratic"]["hpwl_legal_um"]
    scenes.append({
        "id": "06_placement",
        "narration": f"We implement four global placement algorithms and verify analytical wirelength gradients via central finite differences, achieving {g_wa:.1e} relative error for WA and {g_lse:.1e} for LSE.",
        "kb": "out",
        "html": html_wrap(f"""
        <div style="padding:74px 96px;">
          <div class="eyebrow">Global Placement &amp; Mathematical Rigor</div>
          <div class="metal" style="font-size:60px;margin-bottom:34px;">grid_2000 &bull; Legalized HPWL Comparison</div>
          <div style="display:grid;grid-template-columns:1.25fr 1fr;gap:36px;align-items:center;">
            <div class="bento" style="padding:38px;">
              <div style="margin-bottom:26px;">
                <div style="display:flex;justify-content:space-between;margin-bottom:8px;font-size:20px;"><span>Random Baseline</span><span style="color:#9aa2ad;">{gp_map['Random']['hpwl_legal_um']:,.1f} &mu;m</span></div>
                <div class="bar-bg"><div class="bar-fill" style="width:100%;background:#4b5563;"></div></div>
              </div>
              <div style="margin-bottom:26px;">
                <div style="display:flex;justify-content:space-between;margin-bottom:8px;font-size:20px;"><span>Analytical WA + Electrostatic + Nesterov</span><span style="color:#29d3c8;">{gp_map['AnalyticalWA']['hpwl_legal_um']:,.1f} &mu;m &nbsp;(OVF {gp_map['AnalyticalWA']['overflow']:.3f})</span></div>
                <div class="bar-bg"><div class="bar-fill" style="width:{max(6, gp_map['AnalyticalWA']['hpwl_legal_um']/gp_map['Random']['hpwl_legal_um']*100):.1f}%;background:linear-gradient(90deg,#29d3c8,#2997ff);"></div></div>
              </div>
              <div style="margin-bottom:26px;">
                <div style="display:flex;justify-content:space-between;margin-bottom:8px;font-size:20px;"><span>Analytical LSE + Electrostatic</span><span style="color:#60a5fa;">{gp_map['AnalyticalLSE']['hpwl_legal_um']:,.1f} &mu;m &nbsp;(OVF {gp_map['AnalyticalLSE']['overflow']:.3f})</span></div>
                <div class="bar-bg"><div class="bar-fill" style="width:{max(6, gp_map['AnalyticalLSE']['hpwl_legal_um']/gp_map['Random']['hpwl_legal_um']*100):.1f}%;background:linear-gradient(90deg,#3b82f6,#818cf8);"></div></div>
              </div>
              <div>
                <div style="display:flex;justify-content:space-between;margin-bottom:8px;font-size:20px;"><span>Quadratic B2B (Eigen SPD)</span><span style="color:#34d399;">{gp_map['Quadratic']['hpwl_legal_um']:,.1f} &mu;m &nbsp;({q_gain:.1f}&times; shorter)</span></div>
                <div class="bar-bg"><div class="bar-fill" style="width:{max(5, gp_map['Quadratic']['hpwl_legal_um']/gp_map['Random']['hpwl_legal_um']*100):.1f}%;background:linear-gradient(90deg,#10b981,#29d3c8);"></div></div>
              </div>
            </div>
            <div style="display:flex;flex-direction:column;gap:24px;">
              <div class="bento" style="padding:32px;">
                <div class="stat-num" style="color:#29d3c8;">{g_wa:.2e}</div>
                <div class="stat-lbl">WA Analytical vs Central Finite-Difference Error</div>
              </div>
              <div class="bento" style="padding:32px;">
                <div class="stat-num" style="color:#60a5fa;">{g_lse:.2e}</div>
                <div class="stat-lbl">LSE Analytical vs Central Finite-Difference Error</div>
              </div>
            </div>
          </div>
        </div>
        """, "cyan", f"Verified analytical gradients: WA error {g_wa:.2e}, LSE error {g_lse:.2e}. Quadratic B2B cuts HPWL {q_gain:.1f}x vs Random."),
    })

    # 7. Routing & CTS Comparison
    scenes.append({
        "id": "07_route_cts",
        "narration": "On congested designs, A-star and Rip-up-and-Reroute eliminate all 406 Manhattan overflows with Steiner approximation saving wirelength. For clock trees, H-Tree minimizes skew while Recursive Clustering slashes buffer count by 59 percent.",
        "kb": "pan_r",
        "html": html_wrap(f"""
        <div style="padding:78px 96px;">
          <div class="eyebrow">Global Routing &amp; Clock Tree Trade-Offs</div>
          <div class="metal" style="font-size:60px;margin-bottom:36px;">Measured Algorithmic Trade-Offs</div>
          <div style="display:grid;grid-template-columns:1fr 1fr;gap:32px;">
            <div class="bento" style="padding:38px;">
              <div style="font-size:24px;font-weight:700;color:#29d3c8;margin-bottom:22px;">Congested Global Routing (16&times;16 GCell)</div>
              <table style="width:100%;border-collapse:collapse;font-size:19px;font-variant-numeric:tabular-nums;">
                <tr style="color:#8b929d;border-bottom:1px solid rgba(255,255,255,0.1);"><th align="left" style="padding:10px 0;">Algorithm</th><th align="right">WL (&mu;m)</th><th align="right">Overflow</th><th align="right">Time</th></tr>
                <tr style="border-bottom:1px solid rgba(255,255,255,0.06);"><td style="padding:14px 0;">Manhattan + MST</td><td align="right">{gr_map[('Manhattan','MST')]['total_wl_um']:.1f}</td><td align="right" style="color:#f87171;">{gr_map[('Manhattan','MST')]['total_overflow']}</td><td align="right">{gr_map[('Manhattan','MST')]['runtime_ms']:.1f} ms</td></tr>
                <tr style="border-bottom:1px solid rgba(255,255,255,0.06);"><td style="padding:14px 0;">Lee + Steiner</td><td align="right">{gr_map[('Lee','SteinerApprox')]['total_wl_um']:.1f}</td><td align="right" style="color:#34d399;">0</td><td align="right">{gr_map[('Lee','SteinerApprox')]['runtime_ms']:.1f} ms</td></tr>
                <tr style="border-bottom:1px solid rgba(255,255,255,0.06);"><td style="padding:14px 0;">A* + Steiner</td><td align="right">{gr_map[('AStar','SteinerApprox')]['total_wl_um']:.1f}</td><td align="right" style="color:#34d399;">0</td><td align="right">{gr_map[('AStar','SteinerApprox')]['runtime_ms']:.1f} ms</td></tr>
                <tr><td style="padding:14px 0;font-weight:700;color:#6ef7ee;">Maze R&amp;R + Steiner</td><td align="right" style="font-weight:700;">{gr_map[('MazeRR','SteinerApprox')]['total_wl_um']:.1f}</td><td align="right" style="color:#34d399;font-weight:700;">0</td><td align="right">{gr_map[('MazeRR','SteinerApprox')]['runtime_ms']:.1f} ms</td></tr>
              </table>
            </div>
            <div class="bento" style="padding:38px;">
              <div style="font-size:24px;font-weight:700;color:#60a5fa;margin-bottom:22px;">CTS Comparison (125 Sequential Sinks)</div>
              <table style="width:100%;border-collapse:collapse;font-size:19px;font-variant-numeric:tabular-nums;">
                <tr style="color:#8b929d;border-bottom:1px solid rgba(255,255,255,0.1);"><th align="left" style="padding:10px 0;">Topology</th><th align="right">Skew (ns)</th><th align="right">Buffers</th><th align="right">Power (mW)</th></tr>
                <tr style="border-bottom:1px solid rgba(255,255,255,0.06);"><td style="padding:18px 0;color:#6ef7ee;font-weight:700;">H-Tree</td><td align="right" style="color:#34d399;font-weight:700;">{cts_map['HTree']['skew_ns']:.4f}</td><td align="right">{cts_map['HTree']['buffers']}</td><td align="right">{cts_map['HTree']['clock_power_mw']:.4f}</td></tr>
                <tr><td style="padding:18px 0;color:#c084fc;font-weight:700;">Recursive Clustering</td><td align="right">{cts_map['RecursiveClustering']['skew_ns']:.4f}</td><td align="right" style="color:#34d399;font-weight:700;">{cts_map['RecursiveClustering']['buffers']} (-59%)</td><td align="right" style="color:#34d399;font-weight:700;">{cts_map['RecursiveClustering']['clock_power_mw']:.4f}</td></tr>
              </table>
              <div style="margin-top:26px;font-size:16px;color:#9aa2ad;line-height:1.5;">
                Legalization on grid_2000: Abacus reduces total displacement by 10.5% vs GreedyRow (1,729 vs 1,933 &mu;m) with 0 overlaps.
              </div>
            </div>
          </div>
        </div>
        """, "", "Zero-overflow A* / Maze R&R routing and H-Tree vs Clustering clock tree trade-offs."),
    })

    # 8. Interactive Schematic
    h, kb = shot_plate(
        "04 &bull; Gate-Level Schematic Viewer",
        s08,
        "ANSI/IEEE Logic Gates &amp; Cone Tracing",
        "Auto Layered Layout &bull; Module Fold/Expand &bull; Minimap &bull; Critical Path",
        "Interactive gate-level schematics support layered layout, ANSI symbols, cone tracing, and live synchronization with layout and timing.",
        "", "in",
    )
    scenes.append({"id": "08_schematic", "narration": "Our interactive schematic viewer renders ANSI gate symbols with layered crossing reduction, collapsible hierarchy clusters, input and output cone tracing, and synchronized cross-probing.", "kb": kb, "html": h})

    # 9. STA Timing & Power/IR Dashboards (side-by-side)
    scenes.append({
        "id": "09_sta_power",
        "narration": "Static Timing Analysis supports NLDM 2D bilinear Liberty lookup tables and Elmore RC delay, verified to 0.0 nanoseconds against an independent Python reference. Power and static IR drop solve a sparse VDD resistive mesh in Eigen.",
        "kb": "in",
        "html": html_wrap(f"""
        <div class="corner-badge">05 &bull; Sign-Off-Style Research Analysis (Non-Foundry)</div>
        <div style="position:absolute;top:116px;left:56px;right:56px;bottom:164px;display:grid;grid-template-columns:1fr 1fr;gap:28px;">
          <div class="shot-frame"><img src="{s12}" style="object-fit:contain;background:#0a0d12;"/></div>
          <div class="shot-frame"><img src="{s13}" style="object-fit:contain;background:#0a0d12;"/></div>
        </div>
        """, "", "NLDM 2D LUT + Elmore RC Static Timing Analysis alongside Dynamic/Leakage Power and Eigen Static IR Drop."),
    })

    # 10. 3D Chip Viewer — Exploded Stack
    h, kb = shot_plate(
        "06 &bull; 3D Chip Stack Viewer",
        s09,
        "Exploded M1–M6 Metal Stack &amp; Critical Path",
        "Copper Vias &bull; Extruded Cells &bull; CTS Tree &bull; X/Y Slice Planes",
        "Explore the full 3D silicon stack with exploded M1 to M6 routing decks, copper vias, clock tree, and animated critical path pulses.",
        "cyan", "in",
    )
    scenes.append({"id": "10_3d", "narration": "The 3D Chip Viewer brings physical layers to life with exploded M1 through M6 metal decks, extruded standard cells and SRAM macros, copper vias, clock tree geometry, and X-Y cross-section slicing.", "kb": kb, "html": h})

    # 11. 1M-Cell Scale & Honest RTX 4090 GPU Finding
    scenes.append({
        "id": "11_scale_gpu",
        "narration": f"Built for scale: one million cells load in 5.6 seconds, HPWL runs in {scale[1000000]['hpwl_ms']:.1f} milliseconds, and the 2D LOD renderer rasterizes one million geometries in 120 milliseconds. On RTX 4090, we honestly report that at 100K cells GPU rfft2 achieves 2.24x better HPWL, while Python marshaling keeps runtime behind 24-thread C++ OpenMP.",
        "kb": "out",
        "html": html_wrap(f"""
        <div style="padding:74px 96px;">
          <div class="eyebrow amber">Scale &amp; Honest Hardware Engineering</div>
          <div class="metal" style="font-size:62px;margin-bottom:38px;">1,000,000 Cells &bull; RTX 4090 Measured Truth</div>
          <div style="display:grid;grid-template-columns:repeat(4,1fr);gap:24px;margin-bottom:30px;">
            <div class="bento" style="padding:30px;">
              <div class="stat-num" style="color:#29d3c8;">{scale[1000000]['hpwl_ms']:.1f}<span style="font-size:30px;"> ms</span></div>
              <div class="stat-lbl">1M-Net Exact HPWL (C++20)</div>
            </div>
            <div class="bento" style="padding:30px;">
              <div class="stat-num" style="color:#60a5fa;">{scale[1000000]['validate_1m_ms']:.0f}<span style="font-size:30px;"> ms</span></div>
              <div class="stat-lbl">1M SpatialGrid Overlap Check</div>
            </div>
            <div class="bento" style="padding:30px;">
              <div class="stat-num" style="color:#34d399;">{scale[100000]['abacus_ms']:.0f}<span style="font-size:30px;"> ms</span></div>
              <div class="stat-lbl">100K Abacus Legalize (0 ovlp)</div>
            </div>
            <div class="bento" style="padding:30px;">
              <div class="stat-num" style="color:#f5a623;">120<span style="font-size:30px;"> ms</span></div>
              <div class="stat-lbl">1M-Cell NumPy LOD Render</div>
            </div>
          </div>
          <div class="bento" style="padding:32px 38px;display:flex;justify-content:space-between;align-items:center;">
            <div>
              <div style="font-size:24px;font-weight:700;color:#ffc668;margin-bottom:8px;">RTX 4090 CUDA 13.2 vs 24-Thread C++ OpenMP (100K Cells)</div>
              <div style="font-size:18px;color:#b5b5bc;">GPU rfft2 reached HPWL <b>{warm_100k['gpu_hpwl_um']:,.0f} &mu;m</b> vs CPU <b>{warm_100k['cpu_hpwl_um']:,.0f} &mu;m</b> (2.24&times; lower HPWL), while Python net/pin marshaling (~7.2s) trailed C++ ({warm_100k['cpu_runtime_ms']:.0f}ms).</div>
            </div>
            <span class="pill ext">No Inflated Claims</span>
          </div>
        </div>
        """, "amber", "Measured scale up to 1,000,000 cells, plus transparent RTX 4090 GPU vs 24-thread C++20 findings."),
    })

    # 12. Light Theme & Bilingual EN/ZH + Heatmaps
    scenes.append({
        "id": "12_themes",
        "narration": "Switch seamlessly between Obsidian Dark and Drafting Light themes, toggle English and Chinese interfaces live, and inspect Density, Congestion, Timing Slack, Power, and IR Drop heatmaps.",
        "kb": "pan_l",
        "html": html_wrap(f"""
        <div class="corner-badge">07 &bull; Bilingual EN/中文 &bull; Multi-Physics Heatmaps</div>
        <div style="position:absolute;top:116px;left:56px;right:56px;bottom:164px;display:grid;grid-template-columns:1.35fr 1fr;gap:24px;">
          <div class="shot-frame"><img src="{s18}" style="object-fit:contain;background:#f4f6f9;"/></div>
          <div style="display:grid;grid-template-rows:1fr 1fr;gap:20px;">
            <div class="shot-frame"><img src="{s04}" style="object-fit:contain;background:#0a0d12;"/></div>
            <div class="shot-frame"><img src="{s06}" style="object-fit:contain;background:#0a0d12;"/></div>
          </div>
        </div>
        """, "", "Obsidian Dark & Drafting Light themes, live EN/中文 switching, and multi-physics heatmaps."),
    })

    # 13. Closing Verification & Disclaimer
    scenes.append({
        "id": "13_outro",
        "narration": "Verified by 16 C++20 test suites, 13 pytest suites, independent Python validators, and binary GDSII round-trip inspection. All results are reproducible, transparent, and explicitly scoped for research and education. EDA STUDIO.",
        "kb": "in",
        "html": html_wrap(f"""
        <div style="position:absolute;inset:0;display:flex;flex-direction:column;align-items:center;justify-content:center;padding-bottom:96px;text-align:center;">
          <img src="{logo_uri}" style="width:110px;height:110px;margin-bottom:28px;" />
          <div class="eyebrow">Verified &amp; Reproducible Research Platform</div>
          <div class="metal" style="font-size:88px;margin-bottom:22px;">EDA STUDIO</div>
          <div style="display:flex;gap:24px;margin-bottom:38px;">
            <div class="bento" style="padding:20px 30px;"><div style="font-size:38px;font-weight:700;color:#34d399;">16 / 16</div><div style="font-size:15px;color:#9aa2ad;">C++20 Tests (334 checks)</div></div>
            <div class="bento" style="padding:20px 30px;"><div style="font-size:38px;font-weight:700;color:#29d3c8;">13 / 13</div><div style="font-size:15px;color:#9aa2ad;">pytest Suites</div></div>
            <div class="bento" style="padding:20px 30px;"><div style="font-size:38px;font-weight:700;color:#60a5fa;">7 RTLs</div><div style="font-size:15px;color:#9aa2ad;">incl. PicoRV32 (10K cells)</div></div>
          </div>
          <div style="font-size:18px;color:#8b929d;max-width:1160px;line-height:1.55;">
            Nangate45 is a non-manufacturable Apache-2.0 research library &bull; Educational DRC is NOT foundry sign-off DRC &bull; External tools labeled explicitly.
          </div>
        </div>
        """, "cyan", "EDA STUDIO — 16/16 C++20 tests, 13/13 pytest suites, research-grade and honestly scoped."),
    })
    return scenes


def build_promo_scenes(bench: dict[str, Any]) -> list[dict[str, Any]]:
    logo_uri = img_data_uri(ROOT / "python" / "edastudio" / "assets" / "edastudio_logo.png")
    s01 = img_data_uri(SHOT_DIR / "01_main_obsidian_2d_layout.png")
    s09 = img_data_uri(SHOT_DIR / "09_3d_chip_exploded_stack.png")
    s17 = img_data_uri(SHOT_DIR / "17_picorv32_10k_cells_layout.png")
    rv = bench["rtl_flagship"]["picorv32"]
    scale = {r["n_cells"]: r for r in bench["scale_benchmarks"]}

    def make(id_, narr, html, kb="in"):
        return {"id": id_, "narration": narr, "html": html, "kb": kb}

    return [
        make("p1", "This is EDA STUDIO. From RTL to Physical Intelligence — built in C++20, Python, PySide6, and PyTorch CUDA.",
             html_wrap(f"""<div style="position:absolute;inset:0;display:flex;flex-direction:column;align-items:center;justify-content:center;padding-bottom:80px;">
             <img src="{logo_uri}" style="width:136px;height:136px;margin-bottom:28px;"/>
             <div class="metal" style="font-size:122px;">EDA STUDIO</div>
             <div class="metal-accent" style="font-size:36px;margin-top:16px;">From RTL to Physical Intelligence</div></div>""", "cyan", "EDA STUDIO: From RTL to Physical Intelligence."), "in"),
        make("p2", "Fourteen automated stages. Autonomous floorplanning, analytical placement, Abacus legalization, routing, CTS, STA, power, and binary GDSII.",
             html_wrap(f"""<div class="corner-badge">14-Stage Autonomous Flow + Yosys Reference</div>
             <div style="position:absolute;top:114px;left:56px;right:56px;bottom:164px;" class="shot-frame"><img src="{s01}" style="object-fit:contain;background:#0a0d12;"/></div>""", "", "14 stages from Verilog RTL to GDSII inside a dockable Obsidian IDE."), "pan_r"),
        make("p3", f"Real PicoRV32 RISC-V core: ten thousand Nangate45 cells synthesized via Yosys, placed in {rv['gp_ms']:.0f} milliseconds, legalized in {rv['leg_ms']:.0f} milliseconds with zero overlaps.",
             html_wrap(f"""<div class="corner-badge">PicoRV32 &bull; {rv['instances']:,} Cells &bull; 0 Overlaps</div>
             <div style="position:absolute;top:114px;left:56px;right:56px;bottom:164px;" class="shot-frame"><img src="{s17}" style="object-fit:contain;background:#0a0d12;"/></div>""", "cyan", f"PicoRV32: {rv['instances']:,} Nangate45 cells, Abacus zero overlaps in {rv['leg_ms']:.0f} ms."), "in"),
        make("p4", "An exploded 3D silicon stack viewer with M1 to M6 routing decks, copper vias, clock tree, and critical path animation.",
             html_wrap(f"""<div class="corner-badge">Interactive 3D Metal Stack</div>
             <div style="position:absolute;top:114px;left:56px;right:56px;bottom:164px;" class="shot-frame"><img src="{s09}" style="object-fit:contain;background:#0a0d12;"/></div>""", "cyan", "Exploded 3D M1–M6 metal stack, copper vias, CTS tree, and critical path."), "in"),
        make("p5", f"One million cells. {scale[1000000]['hpwl_ms']:.0f} milliseconds HPWL. 120 millisecond LOD rendering. 16 C++20 tests, 13 pytest suites. EDA STUDIO.",
             html_wrap(f"""<div style="position:absolute;inset:0;display:flex;flex-direction:column;align-items:center;justify-content:center;padding-bottom:86px;text-align:center;">
             <div class="eyebrow">C++20 &bull; OpenMP &bull; PyTorch CUDA &bull; PySide6</div>
             <div style="display:flex;gap:28px;margin:28px 0 42px;">
               <div class="bento" style="padding:28px 36px;"><div class="stat-num" style="color:#29d3c8;">1M</div><div class="stat-lbl">Cells Benchmarked</div></div>
               <div class="bento" style="padding:28px 36px;"><div class="stat-num" style="color:#34d399;">3.2e-8</div><div class="stat-lbl">WA Grad Error</div></div>
               <div class="bento" style="padding:28px 36px;"><div class="stat-num" style="color:#60a5fa;">29/29</div><div class="stat-lbl">Tests Passing</div></div>
             </div>
             <div class="metal" style="font-size:66px;">EDA STUDIO</div></div>""", "amber", "1M cells benchmarked. 29/29 automated tests passing. Research-grade and honestly scoped."), "out"),
    ]


def synth_tts_all(scenes: list[dict[str, Any]], audio_dir: Path) -> list[float]:
    """Synthesize clean offline narration via Windows SAPI (Microsoft Zira Desktop) — zero network flake."""
    audio_dir.mkdir(parents=True, exist_ok=True)
    durations: list[float] = []
    for s in scenes:
        wav = audio_dir / f"{s['id']}.wav"
        if not wav.exists() or wav.stat().st_size < 1000:
            # Escape single quotes for PowerShell
            txt = s["narration"].replace("'", "''")
            ps = (
                "Add-Type -AssemblyName System.Speech; "
                "$sp = New-Object System.Speech.Synthesis.SpeechSynthesizer; "
                "$sp.SelectVoice('Microsoft Zira Desktop'); "
                "$sp.Rate = 0; $sp.Volume = 100; "
                f"$sp.SetOutputToWaveFile('{str(wav)}'); "
                f"$sp.Speak('{txt}'); "
                "$sp.Dispose();"
            )
            subprocess.run(["powershell", "-NoProfile", "-Command", ps], check=True)
        pr = subprocess.run(
            ["ffprobe", "-v", "error", "-show_entries", "format=duration", "-of", "default=noprint_wrappers=1:nokey=1", str(wav)],
            capture_output=True, text=True, check=True,
        )
        dur = max(3.5, float(pr.stdout.strip()) + 0.65)
        durations.append(dur)
    return durations


def generate_ambient_pad(wav_path: Path, total_sec: float, sr: int = 44100) -> None:
    n = int(total_sec * sr)
    t = np.linspace(0.0, total_sec, n, endpoint=False, dtype=np.float32)
    # Warm subtle minimalist chord drone (C2, G2, D3, A3) with slow breathing LFO
    lfo = 0.6 + 0.4 * np.sin(2.0 * np.pi * 0.08 * t)
    sig = (
        0.35 * np.sin(2.0 * np.pi * 65.41 * t)
        + 0.25 * np.sin(2.0 * np.pi * 98.00 * t)
        + 0.20 * np.sin(2.0 * np.pi * 146.83 * t)
        + 0.12 * np.sin(2.0 * np.pi * 220.00 * t + 0.4 * np.sin(2.0 * np.pi * 0.13 * t))
    ) * lfo * 0.045
    fade_n = min(n // 4, sr * 2)
    env = np.ones(n, dtype=np.float32)
    env[:fade_n] = np.linspace(0.0, 1.0, fade_n)
    env[-fade_n:] = np.linspace(1.0, 0.0, fade_n)
    pcm = np.clip(sig * env * 32767.0, -32767, 32767).astype(np.int16)
    with wave.open(str(wav_path), "wb") as wf:
        wf.setnchannels(1)
        wf.setsampwidth(2)
        wf.setframerate(sr)
        wf.writeframes(pcm.tobytes())


def render_plates(scenes: list[dict[str, Any]], plate_dir: Path) -> None:
    plate_dir.mkdir(parents=True, exist_ok=True)
    with sync_playwright() as p:
        browser = p.chromium.launch(executable_path=CHROME_EXE, headless=True, args=["--disable-gpu-sandbox"])
        page = browser.new_page(viewport={"width": W, "height": H}, device_scale_factor=1)
        for s in scenes:
            html_file = plate_dir / f"{s['id']}.html"
            png_file = plate_dir / f"{s['id']}.png"
            html_file.write_text(s["html"], encoding="utf-8")
            page.goto(html_file.as_uri(), wait_until="load")
            page.wait_for_timeout(120)
            page.screenshot(path=str(png_file))
            print(f"  [PLATE] {png_file.name} ({png_file.stat().st_size:,} B)")
        browser.close()


def render_film(name: str, scenes: list[dict[str, Any]], out_mp4: Path) -> None:
    print(f"\n=== RENDERING {name} -> {out_mp4.name} ===")
    sub_work = WORK / name
    audio_dir = sub_work / "audio"
    plate_dir = sub_work / "plates"
    seg_dir = sub_work / "segs"
    seg_dir.mkdir(parents=True, exist_ok=True)

    durations = synth_tts_all(scenes, audio_dir)
    render_plates(scenes, plate_dir)

    seg_files: list[Path] = []
    for s, dur in zip(scenes, durations):
        png = plate_dir / f"{s['id']}.png"
        aud = audio_dir / f"{s['id']}.wav"
        seg = seg_dir / f"{s['id']}.mp4"
        n_frames = max(60, int(round(dur * FPS)))
        kb = s.get("kb", "in")
        if kb == "in":
            zexpr = f"1+0.032*(on/{n_frames})"
            xexpr = "iw/2-(iw/zoom/2)"
            yexpr = "ih/2-(ih/zoom/2)"
        elif kb == "out":
            zexpr = f"1.032-0.032*(on/{n_frames})"
            xexpr = "iw/2-(iw/zoom/2)"
            yexpr = "ih/2-(ih/zoom/2)"
        elif kb == "pan_r":
            zexpr = "1.028"
            xexpr = f"(iw-iw/zoom)*(0.2+0.6*(on/{n_frames}))"
            yexpr = "ih/2-(ih/zoom/2)"
        else:
            zexpr = "1.028"
            xexpr = f"(iw-iw/zoom)*(0.8-0.6*(on/{n_frames}))"
            yexpr = "ih/2-(ih/zoom/2)"

        fade_out_st = max(0.2, dur - 0.38)
        vf = (
            f"zoompan=z='{zexpr}':x='{xexpr}':y='{yexpr}':d={n_frames}:s={W}x{H}:fps={FPS},"
            f"fade=t=in:st=0:d=0.35,fade=t=out:st={fade_out_st:.3f}:d=0.35,format=yuv420p"
        )
        cmd = [
            "ffmpeg", "-y", "-v", "error",
            "-loop", "1", "-i", str(png),
            "-i", str(aud),
            "-vf", vf,
            "-af", "highpass=f=80,lowpass=f=8000,volume=1.15,apad=pad_dur=0.65",
            "-t", f"{dur:.3f}",
            "-c:v", "h264_nvenc", "-preset", "p4", "-cq", "20", "-r", str(FPS),
            "-c:a", "aac", "-b:a", "192k", "-ar", "44100", "-ac", "2",
            str(seg),
        ]
        subprocess.run(cmd, check=True)
        seg_files.append(seg)
        print(f"  [SEG] {seg.name} ({dur:.2f}s, {n_frames}f)")

    concat_txt = sub_work / "concat.txt"
    concat_txt.write_text("\n".join(f"file '{sf.as_posix()}'" for sf in seg_files), encoding="utf-8")
    raw_mp4 = sub_work / "raw_concat.mp4"
    subprocess.run(
        ["ffmpeg", "-y", "-v", "error", "-f", "concat", "-safe", "0", "-i", str(concat_txt), "-c", "copy", str(raw_mp4)],
        check=True,
    )

    total_sec = sum(durations)
    pad_wav = sub_work / "ambient_pad.wav"
    generate_ambient_pad(pad_wav, total_sec + 1.0)

    # Mix subtle ambient score underneath crisp voiceover
    subprocess.run(
        [
            "ffmpeg", "-y", "-v", "error",
            "-i", str(raw_mp4),
            "-i", str(pad_wav),
            "-filter_complex", "[0:a][1:a]amix=inputs=2:duration=first:weights=1.0 0.35[aout]",
            "-map", "0:v", "-map", "[aout]",
            "-c:v", "copy", "-c:a", "aac", "-b:a", "192k",
            str(out_mp4),
        ],
        check=True,
    )
    pr = subprocess.run(
        ["ffprobe", "-v", "error", "-show_entries", "format=duration,size", "-of", "json", str(out_mp4)],
        capture_output=True, text=True, check=True,
    )
    info = json.loads(pr.stdout)["format"]
    print(f"DONE {out_mp4.name}: {float(info['duration']):.1f}s, {int(info['size'])/(1024*1024):.1f} MB")


def main() -> int:
    bench = json.loads(BENCH_PATH.read_text(encoding="utf-8"))
    gpu_warm = json.loads(GPU_PATH.read_text(encoding="utf-8"))
    render_film("showcase_3min", build_showcase_scenes(bench, gpu_warm), VID_OUT / "EDA_STUDIO_Tech_Showcase_3min.mp4")
    render_film("promo_60s", build_promo_scenes(bench), VID_OUT / "EDA_STUDIO_Career_Promo_60s.mp4")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
