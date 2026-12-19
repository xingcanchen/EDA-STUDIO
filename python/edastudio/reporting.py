"""Self-contained dark/light engineering HTML report generators.

All generated reports are single-file HTML documents with zero external CDN
dependencies, explicit ``[AUTONOMOUS]`` / ``[EXTERNAL]`` attribution badges,
embedded SVG/PNG visuals, and honest research/PDK disclaimers.
"""

from __future__ import annotations

import base64
import html
import json
import mimetypes
from datetime import datetime, timezone
from pathlib import Path
from typing import Any, Dict, List, Optional, Sequence

from .core import VERSION

_COMMON_CSS = """
:root {
  --bg: #0b1020;
  --bg-elev: #121a2f;
  --bg-card: #162038;
  --border: #253456;
  --text: #e6edf7;
  --text-dim: #94a3b8;
  --accent: #38bdf8;
  --accent-2: #818cf8;
  --ok: #34d399;
  --warn: #fbbf24;
  --err: #f87171;
  --auto-bg: rgba(16, 185, 129, 0.16);
  --auto-fg: #34d399;
  --ext-bg: rgba(251, 146, 60, 0.18);
  --ext-fg: #fb923c;
  --shadow: 0 12px 32px rgba(0, 0, 0, 0.35);
}
[data-theme="light"] {
  --bg: #f4f6fb;
  --bg-elev: #ffffff;
  --bg-card: #ffffff;
  --border: #d8e0ec;
  --text: #0f172a;
  --text-dim: #475569;
  --accent: #0284c7;
  --accent-2: #4f46e5;
  --ok: #059669;
  --warn: #b45309;
  --err: #dc2626;
  --auto-bg: rgba(5, 150, 105, 0.12);
  --auto-fg: #047857;
  --ext-bg: rgba(234, 88, 12, 0.12);
  --ext-fg: #c2410c;
  --shadow: 0 8px 24px rgba(15, 23, 42, 0.08);
}
* { box-sizing: border-box; }
body {
  margin: 0;
  font-family: "Inter", "Segoe UI", system-ui, -apple-system, sans-serif;
  background: var(--bg);
  color: var(--text);
  line-height: 1.5;
}
.container { max-width: 1320px; margin: 0 auto; padding: 28px 24px 64px; }
header.hero {
  background: linear-gradient(135deg, var(--bg-elev), var(--bg-card));
  border: 1px solid var(--border);
  border-radius: 16px;
  padding: 24px 28px;
  box-shadow: var(--shadow);
  display: flex;
  flex-wrap: wrap;
  justify-content: space-between;
  gap: 16px;
  align-items: center;
}
.hero h1 { margin: 0 0 6px; font-size: 26px; letter-spacing: -0.02em; }
.hero .subtitle { color: var(--text-dim); font-size: 14px; }
.hero-meta { display: flex; flex-wrap: wrap; gap: 10px; align-items: center; }
button.theme-btn {
  background: var(--bg-elev);
  color: var(--text);
  border: 1px solid var(--border);
  border-radius: 10px;
  padding: 8px 14px;
  font-size: 13px;
  cursor: pointer;
}
button.theme-btn:hover { border-color: var(--accent); }
.badge {
  display: inline-block;
  padding: 3px 9px;
  border-radius: 999px;
  font-size: 11px;
  font-weight: 600;
  letter-spacing: 0.03em;
  white-space: nowrap;
}
.badge-auto { background: var(--auto-bg); color: var(--auto-fg); border: 1px solid rgba(52,211,153,0.35); }
.badge-ext { background: var(--ext-bg); color: var(--ext-fg); border: 1px solid rgba(251,146,60,0.35); }
.badge-ok { background: rgba(52,211,153,0.16); color: var(--ok); }
.badge-warn { background: rgba(251,191,36,0.16); color: var(--warn); }
.badge-err { background: rgba(248,113,113,0.16); color: var(--err); }
.badge-skip { background: rgba(148,163,184,0.16); color: var(--text-dim); }
.badge-info { background: rgba(56,189,248,0.16); color: var(--accent); }
.kpi-grid {
  display: grid;
  grid-template-columns: repeat(auto-fill, minmax(185px, 1fr));
  gap: 14px;
  margin-top: 22px;
}
.kpi {
  background: var(--bg-card);
  border: 1px solid var(--border);
  border-radius: 12px;
  padding: 14px 16px;
}
.kpi .label { font-size: 12px; color: var(--text-dim); }
.kpi .val { font-size: 21px; font-weight: 700; margin-top: 4px; font-variant-numeric: tabular-nums; }
.kpi .sub { font-size: 11px; color: var(--text-dim); margin-top: 2px; }
section.panel {
  background: var(--bg-card);
  border: 1px solid var(--border);
  border-radius: 14px;
  padding: 20px 22px;
  margin-top: 20px;
  box-shadow: var(--shadow);
}
section.panel h2 {
  margin: 0 0 14px;
  font-size: 17px;
  border-bottom: 1px solid var(--border);
  padding-bottom: 8px;
}
.two-col { display: grid; grid-template-columns: repeat(auto-fit, minmax(360px, 1fr)); gap: 18px; }
.svg-frame {
  background: #070b14;
  border: 1px solid var(--border);
  border-radius: 10px;
  overflow: hidden;
  padding: 8px;
  text-align: center;
}
[data-theme="light"] .svg-frame { background: #f8fafc; }
.svg-frame svg, .svg-frame img { max-width: 100%; height: auto; display: block; margin: 0 auto; }
table { width: 100%; border-collapse: collapse; font-size: 13px; }
th, td { padding: 8px 10px; border-bottom: 1px solid var(--border); text-align: left; vertical-align: top; }
th { color: var(--text-dim); font-weight: 600; font-size: 12px; background: var(--bg-elev); position: sticky; top: 0; }
td.num, th.num { text-align: right; font-variant-numeric: tabular-nums; }
.table-wrap { overflow-x: auto; max-height: 460px; overflow-y: auto; border: 1px solid var(--border); border-radius: 10px; }
.disclaimer {
  background: rgba(251, 191, 36, 0.08);
  border: 1px solid rgba(251, 191, 36, 0.35);
  border-radius: 12px;
  padding: 14px 18px;
  margin-top: 22px;
  font-size: 13px;
}
.disclaimer ul { margin: 8px 0 0; padding-left: 18px; }
.chart-grid { display: grid; grid-template-columns: repeat(auto-fit, minmax(460px, 1fr)); gap: 16px; }
.chart-card { background: var(--bg-elev); border: 1px solid var(--border); border-radius: 10px; padding: 12px; }
.chart-card img { width: 100%; height: auto; border-radius: 6px; }
.mono { font-family: "Cascadia Code", "Consolas", ui-monospace, monospace; font-size: 12px; }
.filter-input {
  width: 280px;
  max-width: 100%;
  padding: 7px 12px;
  margin-bottom: 10px;
  border-radius: 8px;
  border: 1px solid var(--border);
  background: var(--bg-elev);
  color: var(--text);
  font-size: 13px;
}
footer { margin-top: 28px; color: var(--text-dim); font-size: 12px; text-align: center; }
@media print {
  body { background: #fff; color: #000; }
  button.theme-btn, .filter-input { display: none; }
}
"""

_COMMON_JS = """
function toggleTheme() {
  const root = document.documentElement;
  const cur = root.getAttribute("data-theme") || "dark";
  const nxt = cur === "dark" ? "light" : "dark";
  root.setAttribute("data-theme", nxt);
  const btn = document.getElementById("themeBtn");
  if (btn) btn.textContent = nxt === "dark" ? "Light Mode" : "Dark Mode";
}
function filterTable(inputId, tableId) {
  const q = (document.getElementById(inputId).value || "").toLowerCase();
  const rows = document.querySelectorAll("#" + tableId + " tbody tr");
  rows.forEach(r => {
    r.style.display = r.textContent.toLowerCase().includes(q) ? "" : "none";
  });
}
"""


def _esc(val: Any) -> str:
    return html.escape("" if val is None else str(val))


def _fmt_num(val: Any, digits: int = 3) -> str:
    if val is None or val == "":
        return "—"
    if isinstance(val, bool):
        return "YES" if val else "NO"
    if isinstance(val, int):
        return f"{val:,}"
    if isinstance(val, float):
        if abs(val) >= 1e5 or (0 < abs(val) < 1e-4):
            return f"{val:.3e}"
        return f"{val:.{digits}f}"
    return _esc(val)


def _prov_badge(prov: str) -> str:
    up = (prov or "").upper()
    if "EXTERNAL" in up or "YOSYS" in up or "VERILATOR" in up or "IVERILOG" in up:
        return f'<span class="badge badge-ext">{_esc(prov)}</span>'
    return f'<span class="badge badge-auto">{_esc(prov or "[AUTONOMOUS]")}</span>'


def _status_badge(status: str) -> str:
    up = (status or "").upper()
    if up in ("OK", "PASS", "PASSED", "DONE", "COMPLETED"):
        return f'<span class="badge badge-ok">{_esc(up)}</span>'
    if up in ("WARN", "WARNING", "PAUSED"):
        return f'<span class="badge badge-warn">{_esc(up)}</span>'
    if up in ("SKIPPED", "CACHED", "SKIPPED_CACHED"):
        return f'<span class="badge badge-skip">{_esc(up)}</span>'
    if up in ("FAIL", "FAILED", "ERROR"):
        return f'<span class="badge badge-err">{_esc(up)}</span>'
    return f'<span class="badge badge-info">{_esc(up or "INFO")}</span>'


def _embed_image_data_uri(path: Path) -> Optional[str]:
    if not path.is_file():
        return None
    mime, _ = mimetypes.guess_type(str(path))
    if path.suffix.lower() == ".svg":
        mime = "image/svg+xml"
    mime = mime or "application/octet-stream"
    b64 = base64.b64encode(path.read_bytes()).decode("ascii")
    return f"data:{mime};base64,{b64}"


def _inline_power_bars(power_dict: Dict[str, Any]) -> str:
    items = [
        ("Internal", float(power_dict.get("internal_power_mw", 0.0)), "#38bdf8"),
        ("Switching", float(power_dict.get("switching_power_mw", 0.0)), "#818cf8"),
        ("Clock", float(power_dict.get("clock_power_mw", 0.0)), "#a78bfa"),
        ("Leakage", float(power_dict.get("leakage_power_mw", 0.0)), "#fbbf24"),
    ]
    max_v = max([v for _, v, _ in items] + [1e-9])
    rows = []
    for idx, (lbl, val, color) in enumerate(items):
        y = 14 + idx * 32
        w = max(2.0, (val / max_v) * 320.0)
        rows.append(
            f'<text x="8" y="{y + 15}" fill="currentColor" font-size="12">{_esc(lbl)}</text>'
            f'<rect x="92" y="{y + 2}" width="{w:.1f}" height="18" rx="4" fill="{color}"/>'
            f'<text x="{98 + w:.1f}" y="{y + 15}" fill="currentColor" font-size="11">{val:.4f} mW</text>'
        )
    return (
        '<svg viewBox="0 0 510 148" xmlns="http://www.w3.org/2000/svg" '
        'style="width:100%;max-width:520px;height:auto;">'
        + "".join(rows)
        + "</svg>"
    )


def generate_final_report(
    out_path: str | Path,
    design_name: str,
    flow_mode: str = "autonomous",
    stage_results: Optional[Sequence[Dict[str, Any]]] = None,
    metrics: Optional[Dict[str, Any]] = None,
    svg_path: Optional[str | Path] = None,
    svg_content: Optional[str] = None,
    top_setup_paths: Optional[Sequence[Dict[str, Any]]] = None,
    drc_violations: Optional[Sequence[Dict[str, Any]]] = None,
    module_power: Optional[Sequence[Dict[str, Any]]] = None,
    tool_versions: Optional[Dict[str, Any]] = None,
    provenance_hash: str = "",
    extra_notes: Optional[Sequence[str]] = None,
    default_theme: str = "dark",
) -> Path:
    """Write a standalone dark/light engineering HTML Final Report."""
    m = dict(metrics or {})
    stages = list(stage_results or [])
    ts = datetime.now(timezone.utc).strftime("%Y-%m-%d %H:%M:%S UTC")

    if svg_content is None and svg_path is not None:
        sp = Path(svg_path)
        if sp.is_file():
            svg_content = sp.read_text(encoding="utf-8", errors="replace")

    if svg_content and "<svg" in svg_content:
        layout_html = svg_content
    else:
        layout_html = (
            '<svg viewBox="0 0 600 260" xmlns="http://www.w3.org/2000/svg">'
            '<rect width="600" height="260" fill="#0f172a"/>'
            '<text x="300" y="135" fill="#64748b" font-size="14" text-anchor="middle">'
            'No layout SVG snapshot supplied for this run.</text></svg>'
        )

    mode_badge = (
        '<span class="badge badge-ext">HYBRID: [EXTERNAL: Yosys/ABC] + [AUTONOMOUS]</span>'
        if "yosys" in flow_mode.lower()
        else '<span class="badge badge-auto">[AUTONOMOUS]</span>'
    )

    kpis = [
        ("Instances", _fmt_num(m.get("instances"), 0), f"Macros: {_fmt_num(m.get('macros', 0), 0)}"),
        ("Utilization", f"{float(m['utilization']) * 100:.1f}%" if m.get("utilization") is not None else "—", f"Die: {_esc(m.get('die_size_um', '—'))}"),
        ("HPWL", f"{_fmt_num(m.get('hpwl_um'), 2)} µm", f"Legal: {_fmt_num(m.get('legal'), 0)}"),
        ("Routed WL", f"{_fmt_num(m.get('routed_wl_um'), 2)} µm", f"Overflow: {_fmt_num(m.get('overflow'), 0)}"),
        ("DRC (Edu)", _fmt_num(m.get("drc_total"), 0), f"Shorts: {_fmt_num(m.get('drc_short', 0), 0)} | Opens: {_fmt_num(m.get('drc_open', 0), 0)}"),
        ("Setup WNS", f"{_fmt_num(m.get('setup_wns_ns'), 4)} ns", f"TNS: {_fmt_num(m.get('setup_tns_ns'), 4)} ns"),
        ("Hold WNS", f"{_fmt_num(m.get('hold_wns_ns'), 4)} ns", f"Viols: {_fmt_num(m.get('hold_violations', 0), 0)}"),
        ("Total Power", f"{_fmt_num(m.get('total_power_mw'), 4)} mW", f"Max IR: {_fmt_num(m.get('max_ir_drop_mv'), 3)} mV"),
        ("Clock Skew", f"{_fmt_num(m.get('clock_skew_ns'), 4)} ns", f"Buffers: {_fmt_num(m.get('clock_buffers', 0), 0)}"),
        ("Total Runtime", f"{_fmt_num(m.get('total_runtime_ms'), 1)} ms", f"Peak RSS: {_fmt_num(m.get('peak_rss_mb'), 1)} MiB"),
    ]
    kpi_html = "".join(
        f'<div class="kpi"><div class="label">{_esc(lbl)}</div><div class="val">{_esc(val)}</div><div class="sub">{_esc(sub)}</div></div>'
        for lbl, val, sub in kpis
    )

    stage_rows_html = []
    for idx, st in enumerate(stages, start=1):
        key_metrics = ", ".join(
            f"{k}={_fmt_num(v, 3)}"
            for k, v in (st.get("metrics") or {}).items()
            if isinstance(v, (int, float, bool, str)) and len(str(v)) < 32
        )[:220]
        stage_rows_html.append(
            f"<tr>"
            f"<td class='num'>{idx}</td>"
            f"<td class='mono'>{_esc(st.get('stage'))}</td>"
            f"<td>{_status_badge(str(st.get('status', 'ok')))}</td>"
            f"<td>{_prov_badge(str(st.get('provenance', '[AUTONOMOUS]')))}</td>"
            f"<td class='num'>{_fmt_num(st.get('runtime_ms', 0.0), 2)}</td>"
            f"<td>{_esc(key_metrics or st.get('message', '—'))}</td>"
            f"</tr>"
        )

    sta_rows_html = ""
    for p in list(top_setup_paths or [])[:10]:
        sta_rows_html += (
            f"<tr><td class='mono'>{_esc(p.get('startpoint'))}</td>"
            f"<td class='mono'>{_esc(p.get('endpoint'))}</td>"
            f"<td class='num'>{_fmt_num(p.get('arrival_ns'), 4)}</td>"
            f"<td class='num'>{_fmt_num(p.get('required_ns'), 4)}</td>"
            f"<td class='num'>{_fmt_num(p.get('slack_ns'), 4)}</td></tr>"
        )
    if not sta_rows_html:
        sta_rows_html = '<tr><td colspan="5" style="color:var(--text-dim);">No setup path records captured.</td></tr>'

    drc_rows_html = ""
    for v in list(drc_violations or [])[:50]:
        drc_rows_html += (
            f"<tr><td>{_esc(v.get('rule'))}</td><td>{_status_badge(str(v.get('severity', 'WARN')))}</td>"
            f"<td class='num'>{_esc(v.get('layer_idx'))}</td>"
            f"<td class='mono'>{_esc(v.get('net_a'))}</td>"
            f"<td>{_esc(v.get('message'))}</td></tr>"
        )
    if not drc_rows_html:
        drc_rows_html = '<tr><td colspan="5" style="color:var(--ok);">No educational DRC violations reported.</td></tr>'

    mod_rows_html = ""
    for mp in list(module_power or [])[:20]:
        mod_rows_html += (
            f"<tr><td class='mono'>{_esc(mp.get('module_path'))}</td>"
            f"<td class='num'>{_fmt_num(mp.get('inst_count'), 0)}</td>"
            f"<td class='num'>{_fmt_num(mp.get('dynamic_mw'), 4)}</td>"
            f"<td class='num'>{_fmt_num(mp.get('leakage_mw'), 4)}</td>"
            f"<td class='num'>{_fmt_num(mp.get('clock_mw'), 4)}</td>"
            f"<td class='num'>{_fmt_num(mp.get('total_mw'), 4)}</td></tr>"
        )
    if not mod_rows_html:
        mod_rows_html = '<tr><td colspan="6" style="color:var(--text-dim);">No module breakdown captured.</td></tr>'

    tool_rows_html = ""
    for tname, tinfo in (tool_versions or {}).items():
        if isinstance(tinfo, dict):
            installed = bool(tinfo.get("installed"))
            ver = tinfo.get("version") or "—"
            lic = tinfo.get("license") or "—"
            role = tinfo.get("role") or "—"
        else:
            installed = str(tinfo) != "not_installed"
            ver = str(tinfo)
            lic = "—"
            role = "—"
        badge = _status_badge("OK" if installed else "SKIPPED")
        tool_rows_html += (
            f"<tr><td class='mono'>{_esc(tname)}</td><td>{badge}</td>"
            f"<td>{_esc(ver)}</td><td>{_esc(lic)}</td><td>{_esc(role)}</td></tr>"
        )
    if not tool_rows_html:
        tool_rows_html = '<tr><td colspan="5" style="color:var(--text-dim);">Tool versions not probed for this report.</td></tr>'

    notes_html = ""
    if extra_notes:
        notes_html = "<ul>" + "".join(f"<li>{_esc(n)}</li>" for n in extra_notes) + "</ul>"

    doc = f"""<!DOCTYPE html>
<html lang="en" data-theme="{_esc(default_theme)}">
<head>
<meta charset="utf-8"/>
<meta name="viewport" content="width=device-width, initial-scale=1"/>
<title>EDA STUDIO Final Report — {_esc(design_name)}</title>
<style>{_COMMON_CSS}</style>
</head>
<body>
<div class="container">
  <header class="hero">
    <div>
      <h1>EDA STUDIO — Final Engineering Report</h1>
      <div class="subtitle">Design: <strong>{_esc(design_name)}</strong> &nbsp;|&nbsp; Version {VERSION} &nbsp;|&nbsp; Generated {ts}</div>
    </div>
    <div class="hero-meta">
      {mode_badge}
      <button id="themeBtn" class="theme-btn" onclick="toggleTheme()">{'Light Mode' if default_theme == 'dark' else 'Dark Mode'}</button>
    </div>
  </header>

  <div class="kpi-grid">{kpi_html}</div>

  <section class="panel">
    <h2>Layout Snapshot</h2>
    <div class="svg-frame">{layout_html}</div>
  </section>

  <section class="panel">
    <h2>14-Stage Flow Execution &amp; Attribution</h2>
    <div class="table-wrap">
      <table>
        <thead><tr><th class="num">#</th><th>Stage</th><th>Status</th><th>Provenance</th><th class="num">Runtime (ms)</th><th>Key Metrics / Notes</th></tr></thead>
        <tbody>{"".join(stage_rows_html) if stage_rows_html else '<tr><td colspan="6">No stage records provided.</td></tr>'}</tbody>
      </table>
    </div>
  </section>

  <div class="two-col">
    <section class="panel">
      <h2>Static Timing Analysis (Top Setup Paths)</h2>
      <div class="table-wrap">
        <table>
          <thead><tr><th>Startpoint</th><th>Endpoint</th><th class="num">Arrival (ns)</th><th class="num">Required (ns)</th><th class="num">Slack (ns)</th></tr></thead>
          <tbody>{sta_rows_html}</tbody>
        </table>
      </div>
    </section>

    <section class="panel">
      <h2>Power Breakdown &amp; IR Drop</h2>
      {_inline_power_bars(m)}
      <div style="margin-top:10px;font-size:13px;color:var(--text-dim);">
        VDD Min: <strong>{_fmt_num(m.get('vdd_min_v'), 4)} V</strong> &nbsp;|&nbsp;
        Max IR Drop: <strong>{_fmt_num(m.get('max_ir_drop_mv'), 3)} mV</strong> &nbsp;|&nbsp;
        Avg IR Drop: <strong>{_fmt_num(m.get('avg_ir_drop_mv'), 3)} mV</strong> &nbsp;|&nbsp;
        Peak Current: <strong>{_fmt_num(m.get('peak_current_ma'), 3)} mA</strong>
      </div>
      <div class="table-wrap" style="margin-top:12px;">
        <table>
          <thead><tr><th>Module</th><th class="num">Insts</th><th class="num">Dyn (mW)</th><th class="num">Leak (mW)</th><th class="num">Clk (mW)</th><th class="num">Total (mW)</th></tr></thead>
          <tbody>{mod_rows_html}</tbody>
        </table>
      </div>
    </section>
  </div>

  <section class="panel">
    <h2>Educational DRC Violations <span class="badge badge-warn">NOT SIGN-OFF</span></h2>
    <div class="table-wrap">
      <table>
        <thead><tr><th>Rule</th><th>Severity</th><th class="num">Layer</th><th>Net</th><th>Message</th></tr></thead>
        <tbody>{drc_rows_html}</tbody>
      </table>
    </div>
  </section>

  <section class="panel">
    <h2>External Tool Environment &amp; Provenance</h2>
    <p style="font-size:13px;color:var(--text-dim);margin-top:0;">
      Reproducibility SHA-256: <span class="mono">{_esc(provenance_hash or 'unavailable')}</span>
    </p>
    <div class="table-wrap">
      <table>
        <thead><tr><th>Tool</th><th>Status</th><th>Version</th><th>License</th><th>Role</th></tr></thead>
        <tbody>{tool_rows_html}</tbody>
      </table>
    </div>
  </section>

  <div class="disclaimer">
    <strong>Research-Only Scope &amp; Honest Disclaimers</strong>
    <ul>
      <li><strong>Nangate45 PDK (PDKv1.3):</strong> Open-source, purposely non-manufacturable research standard-cell library. Do NOT treat generated layouts as tapeout-ready.</li>
      <li><strong>Educational DRC:</strong> Checks basic min-width, min-spacing, short, open, off-grid, and via-enclosure geometry only. It is NOT foundry sign-off DRC.</li>
      <li><strong>STA / Power / IR Scope:</strong> Single-clock DAG setup/hold timing with NLDM 2D LUT + Elmore RC, activity-based power estimation, and static resistive mesh IR drop. Multi-corner/OCV/EM sign-off is outside scope.</li>
      <li><strong>External Tools:</strong> OpenROAD and OpenSTA are unavailable natively on Windows (no WSL2); KLayout is optional. Synthesis via Yosys/ABC is explicitly tagged <code>[EXTERNAL: Yosys/ABC]</code>.</li>
    </ul>
    {notes_html}
  </div>

  <footer>EDA STUDIO v{VERSION} — Autonomous C++20/Python Physical Design Research Platform &nbsp;|&nbsp; Offline Self-Contained Report</footer>
</div>
<script>{_COMMON_JS}</script>
</body>
</html>
"""
    out = Path(out_path)
    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_text(doc, encoding="utf-8")
    return out


def generate_experiment_report_html(
    out_path: str | Path,
    records: Sequence[Dict[str, Any]],
    title: str = "EDA STUDIO — Batch Experiment Report",
    pareto_records: Optional[Sequence[Dict[str, Any]]] = None,
    pareto_axes: Optional[tuple[str, str]] = None,
    chart_paths: Optional[Sequence[str | Path]] = None,
    tool_versions: Optional[Dict[str, Any]] = None,
    default_theme: str = "dark",
) -> Path:
    """Write a self-contained HTML Experiment Report with embedded charts & Pareto table."""
    ts = datetime.now(timezone.utc).strftime("%Y-%m-%d %H:%M:%S UTC")
    total_runs = len(records)
    ok_runs = sum(1 for r in records if r.get("exit_status") in ("ok", "skipped_cached"))
    failed_runs = sum(1 for r in records if r.get("exit_status") == "failed")
    cached_runs = sum(1 for r in records if r.get("exit_status") == "skipped_cached")
    unique_designs = len({r.get("design") for r in records})
    unique_algos = len({r.get("algorithm") for r in records})

    kpi_html = "".join(
        f'<div class="kpi"><div class="label">{_esc(lbl)}</div><div class="val">{_esc(val)}</div><div class="sub">{_esc(sub)}</div></div>'
        for lbl, val, sub in [
            ("Total Jobs", str(total_runs), f"{unique_designs} designs × {unique_algos} configs"),
            ("Succeeded", str(ok_runs), f"Cached hits: {cached_runs}"),
            ("Failed", str(failed_runs), "See exit status & error col"),
            ("Pareto Optimal", str(len(pareto_records or [])), f"Axes: {pareto_axes[0]} vs {pareto_axes[1]}" if pareto_axes else "—"),
        ]
    )

    charts_html = ""
    for cp in (chart_paths or []):
        p = Path(cp)
        uri = _embed_image_data_uri(p)
        if uri:
            charts_html += f'<div class="chart-card"><div style="font-size:12px;color:var(--text-dim);margin-bottom:6px;">{_esc(p.name)}</div><img src="{uri}" alt="{_esc(p.name)}"/></div>'

    pareto_rows = ""
    for r in (pareto_records or []):
        pareto_rows += (
            f"<tr><td>{_esc(r.get('design'))}</td>"
            f"<td>{_esc(r.get('algorithm'))}</td>"
            f"<td>{_prov_badge(str(r.get('provenance', '[AUTONOMOUS]')))}</td>"
            f"<td class='num'>{_fmt_num(r.get('seed'), 0)}</td>"
            f"<td class='num'>{_fmt_num(r.get('hpwl_um'), 2)}</td>"
            f"<td class='num'>{_fmt_num(r.get('runtime_ms'), 2)}</td>"
            f"<td class='num'>{_fmt_num(r.get('routed_wl_um'), 2)}</td>"
            f"<td class='num'>{_fmt_num(r.get('wns_ns'), 4)}</td></tr>"
        )
    if not pareto_rows:
        pareto_rows = '<tr><td colspan="8" style="color:var(--text-dim);">No Pareto frontier computed.</td></tr>'

    table_rows = ""
    for r in records:
        table_rows += (
            f"<tr>"
            f"<td>{_esc(r.get('design'))}</td>"
            f"<td>{_esc(r.get('algorithm'))}</td>"
            f"<td>{_prov_badge(str(r.get('provenance', '[AUTONOMOUS]')))}</td>"
            f"<td>{_status_badge(str(r.get('exit_status', 'ok')))}</td>"
            f"<td class='num'>{_fmt_num(r.get('seed'), 0)}</td>"
            f"<td class='num'>{_fmt_num(r.get('hpwl_um'), 2)}</td>"
            f"<td class='num'>{_fmt_num(r.get('routed_wl_um'), 2)}</td>"
            f"<td class='num'>{_fmt_num(r.get('overflow'), 0)}</td>"
            f"<td class='num'>{_fmt_num(r.get('drc_violations'), 0)}</td>"
            f"<td class='num'>{_fmt_num(r.get('wns_ns'), 4)}</td>"
            f"<td class='num'>{_fmt_num(r.get('power_mw'), 4)}</td>"
            f"<td class='num'>{_fmt_num(r.get('runtime_ms'), 2)}</td>"
            f"<td class='num'>{_fmt_num(r.get('peak_rss_mb'), 1)}</td>"
            f"<td class='mono'>{_esc(str(r.get('job_key', ''))[:10])}</td>"
            f"</tr>"
        )

    tool_json = json.dumps(tool_versions or {}, indent=2)

    doc = f"""<!DOCTYPE html>
<html lang="en" data-theme="{_esc(default_theme)}">
<head>
<meta charset="utf-8"/>
<meta name="viewport" content="width=device-width, initial-scale=1"/>
<title>{_esc(title)}</title>
<style>{_COMMON_CSS}</style>
</head>
<body>
<div class="container">
  <header class="hero">
    <div>
      <h1>{_esc(title)}</h1>
      <div class="subtitle">EDA STUDIO v{VERSION} &nbsp;|&nbsp; Generated {ts} &nbsp;|&nbsp; Reproducible Content-Hashed Batch Run</div>
    </div>
    <div class="hero-meta">
      <span class="badge badge-info">BATCH EXPERIMENTS</span>
      <button id="themeBtn" class="theme-btn" onclick="toggleTheme()">{'Light Mode' if default_theme == 'dark' else 'Dark Mode'}</button>
    </div>
  </header>

  <div class="kpi-grid">{kpi_html}</div>

  {f'<section class="panel"><h2>Comparative Charts</h2><div class="chart-grid">{charts_html}</div></section>' if charts_html else ''}

  <section class="panel">
    <h2>Pareto Frontier</h2>
    <div class="table-wrap">
      <table>
        <thead><tr><th>Design</th><th>Algorithm</th><th>Provenance</th><th class="num">Seed</th><th class="num">HPWL (µm)</th><th class="num">Runtime (ms)</th><th class="num">Routed WL (µm)</th><th class="num">WNS (ns)</th></tr></thead>
        <tbody>{pareto_rows}</tbody>
      </table>
    </div>
  </section>

  <section class="panel">
    <h2>All Experiment Records</h2>
    <input id="expFilter" class="filter-input" type="text" placeholder="Filter by design, algorithm, status, provenance…" oninput="filterTable('expFilter', 'expTable')"/>
    <div class="table-wrap">
      <table id="expTable">
        <thead><tr><th>Design</th><th>Algorithm</th><th>Provenance</th><th>Status</th><th class="num">Seed</th><th class="num">HPWL (µm)</th><th class="num">Routed WL</th><th class="num">Overflow</th><th class="num">DRC (Edu)</th><th class="num">WNS (ns)</th><th class="num">Power (mW)</th><th class="num">Runtime (ms)</th><th class="num">RSS (MiB)</th><th>Hash</th></tr></thead>
        <tbody>{table_rows if table_rows else '<tr><td colspan="14">No experiment records.</td></tr>'}</tbody>
      </table>
    </div>
  </section>

  <section class="panel">
    <h2>Recorded Tool Versions</h2>
    <pre class="mono" style="overflow-x:auto;background:var(--bg-elev);padding:12px;border-radius:8px;border:1px solid var(--border);">{_esc(tool_json)}</pre>
  </section>

  <div class="disclaimer">
    <strong>Attribution &amp; Research Disclaimer</strong>
    <ul>
      <li>Every row explicitly distinguishes <code>[AUTONOMOUS]</code> EDA STUDIO algorithms from <code>[EXTERNAL: ...]</code> open-source tools (such as Yosys/ABC).</li>
      <li>Nangate45 is a non-manufacturable research PDK; Educational DRC is not foundry sign-off DRC.</li>
    </ul>
  </div>

  <footer>EDA STUDIO v{VERSION} — Experiment Manager Report &nbsp;|&nbsp; Offline Self-Contained HTML</footer>
</div>
<script>{_COMMON_JS}</script>
</body>
</html>
"""
    out = Path(out_path)
    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_text(doc, encoding="utf-8")
    return out


__all__ = [
    "generate_final_report",
    "generate_experiment_report_html",
]
