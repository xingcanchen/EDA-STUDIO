"""Generate EDA STUDIO original geometric vector logo and raster brand assets.

Outputs:
  - python/edastudio/assets/edastudio_logo.svg
  - python/edastudio/assets/edastudio_logo.png   (512x512)
  - python/edastudio/assets/edastudio_icon.png   (256x256)
  - python/edastudio/assets/edastudio_banner.png (1600x420)
"""
from __future__ import annotations

import math
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw, ImageFilter, ImageFont


REPO_ROOT = Path(__file__).resolve().parents[1]
ASSETS_DIR = REPO_ROOT / "python" / "edastudio" / "assets"


def _load_font(candidates: list[str], size: int) -> ImageFont.FreeTypeFont | ImageFont.ImageFont:
    win_fonts = Path(r"C:\Windows\Fonts")
    for name in candidates:
        p = win_fonts / name
        if p.exists():
            try:
                return ImageFont.truetype(str(p), size)
            except OSError:
                continue
    return ImageFont.load_default()


def _iso_diamond(cx: float, cy: float, rx: float, ry: float) -> list[tuple[float, float]]:
    return [
        (cx, cy - ry),
        (cx + rx, cy),
        (cx, cy + ry),
        (cx - rx, cy),
    ]


def _svg_poly(pts: list[tuple[float, float]], fill: str, stroke: str = "none", sw: float = 0.0, opacity: float = 1.0) -> str:
    p = " ".join(f"{x:.2f},{y:.2f}" for x, y in pts)
    op = f' opacity="{opacity:.3f}"' if opacity < 0.999 else ""
    st = f' stroke="{stroke}" stroke-width="{sw:.2f}" stroke-linejoin="round"' if stroke != "none" and sw > 0 else ""
    return f'<polygon points="{p}" fill="{fill}"{st}{op}/>'


def build_logo_svg() -> str:
    """Build crisp 512x512 geometric vector SVG logo: isometric multi-layer silicon die + monogram."""
    cx, cy = 256.0, 212.0
    rx, ry = 148.0, 74.0

    # Die thickness slabs (bottom substrate -> M1 -> M2 -> M3 glass stack)
    def slab_polygons(y_off: float, rx_s: float, ry_s: float, h: float):
        top = _iso_diamond(cx, cy + y_off, rx_s, ry_s)
        left_face = [top[3], top[2], (top[2][0], top[2][1] + h), (top[3][0], top[3][1] + h)]
        right_face = [top[2], top[1], (top[1][0], top[1][1] + h), (top[2][0], top[2][1] + h)]
        return top, left_face, right_face

    sub_top, sub_l, sub_r = slab_polygons(76, 150, 75, 28)
    pkg_top, pkg_l, pkg_r = slab_polygons(46, 134, 67, 14)
    m1_top = _iso_diamond(cx, cy + 16, 120, 60)
    m2_top = _iso_diamond(cx, cy - 16, 114, 57)
    m3_top = _iso_diamond(cx, cy - 48, 108, 54)

    def iso_pt(u: float, v: float, y_off: float, scale: float = 104.0) -> tuple[float, float]:
        # u, v in [-1, 1] inside isometric diamond plane
        x = cx + (u - v) * scale * 0.5
        y = (cy + y_off) + (u + v) * (scale * 0.25)
        return (x, y)

    def svg_trace(pts: list[tuple[float, float]], color: str, sw: float, glow: bool = True) -> str:
        d = "M " + " L ".join(f"{x:.2f} {y:.2f}" for x, y in pts)
        filt = ' filter="url(#glowSoft)"' if glow else ""
        return (
            f'<path d="{d}" fill="none" stroke="{color}" stroke-width="{sw:.2f}" '
            f'stroke-linecap="round" stroke-linejoin="round"{filt}/>'
        )

    # Multi-layer routing traces projected cleanly in iso plane
    traces_m1 = [
        [iso_pt(-0.82, -0.45, 16), iso_pt(0.05, -0.45, 16), iso_pt(0.05, 0.35, 16), iso_pt(0.75, 0.35, 16)],
        [iso_pt(-0.70, 0.15, 16), iso_pt(-0.10, 0.15, 16), iso_pt(-0.10, 0.72, 16)],
        [iso_pt(0.32, -0.78, 16), iso_pt(0.32, -0.10, 16), iso_pt(0.84, -0.10, 16)],
    ]
    traces_m2 = [
        [iso_pt(-0.62, -0.68, -16), iso_pt(-0.62, 0.22, -16), iso_pt(0.45, 0.22, -16), iso_pt(0.45, 0.72, -16)],
        [iso_pt(-0.22, -0.72, -16), iso_pt(0.65, -0.72, -16), iso_pt(0.65, 0.02, -16)],
        [iso_pt(-0.78, 0.45, -16), iso_pt(0.08, 0.45, -16)],
    ]
    # Stylized top-layer geometric "E" / H-tree clock spine on M3
    traces_m3 = [
        [iso_pt(-0.55, -0.50, -48), iso_pt(-0.55, 0.50, -48)],
        [iso_pt(-0.55, -0.50, -48), iso_pt(0.55, -0.50, -48)],
        [iso_pt(-0.55, 0.00, -48), iso_pt(0.28, 0.00, -48)],
        [iso_pt(-0.55, 0.50, -48), iso_pt(0.55, 0.50, -48)],
        [iso_pt(0.55, -0.50, -48), iso_pt(0.55, -0.18, -48)],
        [iso_pt(0.55, 0.50, -48), iso_pt(0.55, 0.18, -48)],
    ]

    # Via pillars connecting layers
    via_coords = [
        (0.05, -0.45, -16, 16, "#FBBF24"),
        (0.45, 0.22, -48, -16, "#22D3EE"),
        (-0.55, -0.50, -48, -16, "#22D3EE"),
        (-0.55, 0.50, -48, 16, "#34D399"),
        (0.55, -0.50, -48, -16, "#FBBF24"),
        (0.55, 0.50, -48, 16, "#34D399"),
        (-0.10, 0.15, -16, 16, "#818CF8"),
        (0.32, -0.10, -16, 16, "#818CF8"),
    ]
    vias_svg = []
    for u, v, y0, y1, col in via_coords:
        x0, py0 = iso_pt(u, v, y0)
        x1, py1 = iso_pt(u, v, y1)
        vias_svg.append(
            f'<line x1="{x0:.2f}" y1="{py0:.2f}" x2="{x1:.2f}" y2="{py1:.2f}" '
            f'stroke="{col}" stroke-width="2.6" stroke-linecap="round" opacity="0.88"/>'
        )
        vias_svg.append(
            f'<circle cx="{x0:.2f}" cy="{py0:.2f}" r="4.2" fill="#0B0E14" stroke="{col}" stroke-width="2.0"/>'
        )
        vias_svg.append(
            f'<circle cx="{x1:.2f}" cy="{py1:.2f}" r="3.0" fill="{col}" opacity="0.95"/>'
        )

    # Outer precision octagon ring with chamfer corners
    oct_pts = []
    for i in range(8):
        ang = math.radians(22.5 + i * 45.0)
        oct_pts.append((256 + 224 * math.cos(ang), 256 + 224 * math.sin(ang)))

    # Corner tick marks around perimeter (wafer reticle aesthetic)
    pin_lines = []
    for k in range(-3, 4):
        t = k * 0.22
        pa = (cx + (t - 1.0) * 75, cy + 76 + (t + 1.0) * 37.5 + 28)
        pb = (pa[0] - 0, pa[1] + 10)
        pin_lines.append(
            f'<line x1="{pa[0]:.1f}" y1="{pa[1]:.1f}" x2="{pb[0]:.1f}" y2="{pb[1]:.1f}" '
            f'stroke="#38BDF8" stroke-width="2.5" stroke-linecap="round" opacity="0.6"/>'
        )

    svg = f"""<?xml version="1.0" encoding="UTF-8"?>
<svg xmlns="http://www.w3.org/2000/svg" width="512" height="512" viewBox="0 0 512 512">
  <defs>
    <radialGradient id="bgGrad" cx="50%" cy="38%" r="70%">
      <stop offset="0%" stop-color="#172033"/>
      <stop offset="65%" stop-color="#0C111B"/>
      <stop offset="100%" stop-color="#070A10"/>
    </radialGradient>
    <linearGradient id="rimGrad" x1="0%" y1="0%" x2="100%" y2="100%">
      <stop offset="0%" stop-color="#22D3EE" stop-opacity="0.9"/>
      <stop offset="50%" stop-color="#6366F1" stop-opacity="0.7"/>
      <stop offset="100%" stop-color="#10B981" stop-opacity="0.85"/>
    </linearGradient>
    <linearGradient id="subTopGrad" x1="0%" y1="0%" x2="100%" y2="100%">
      <stop offset="0%" stop-color="#1E293B"/>
      <stop offset="100%" stop-color="#0F172A"/>
    </linearGradient>
    <linearGradient id="dieGlass1" x1="0%" y1="0%" x2="100%" y2="100%">
      <stop offset="0%" stop-color="#0EA5E9" stop-opacity="0.22"/>
      <stop offset="100%" stop-color="#312E81" stop-opacity="0.34"/>
    </linearGradient>
    <linearGradient id="dieGlass2" x1="0%" y1="0%" x2="100%" y2="100%">
      <stop offset="0%" stop-color="#6366F1" stop-opacity="0.24"/>
      <stop offset="100%" stop-color="#0F766E" stop-opacity="0.28"/>
    </linearGradient>
    <linearGradient id="dieGlass3" x1="0%" y1="0%" x2="100%" y2="100%">
      <stop offset="0%" stop-color="#22D3EE" stop-opacity="0.26"/>
      <stop offset="55%" stop-color="#1E293B" stop-opacity="0.58"/>
      <stop offset="100%" stop-color="#0F172A" stop-opacity="0.72"/>
    </linearGradient>
    <linearGradient id="wordGrad" x1="0%" y1="0%" x2="100%" y2="0%">
      <stop offset="0%" stop-color="#F8FAFC"/>
      <stop offset="65%" stop-color="#E2E8F0"/>
      <stop offset="100%" stop-color="#67E8F9"/>
    </linearGradient>
    <filter id="glowSoft" x="-30%" y="-30%" width="160%" height="160%">
      <feGaussianBlur stdDeviation="3.2" result="blur"/>
      <feMerge>
        <feMergeNode in="blur"/>
        <feMergeNode in="SourceGraphic"/>
      </feMerge>
    </filter>
    <radialGradient id="coreHalo" cx="50%" cy="40%" r="42%">
      <stop offset="0%" stop-color="#22D3EE" stop-opacity="0.22"/>
      <stop offset="60%" stop-color="#6366F1" stop-opacity="0.08"/>
      <stop offset="100%" stop-color="#000000" stop-opacity="0"/>
    </radialGradient>
  </defs>

  <!-- Rounded Squircle Chassis -->
  <rect x="10" y="10" width="492" height="492" rx="92" fill="url(#bgGrad)" stroke="#1E293B" stroke-width="2.5"/>
  <rect x="18" y="18" width="476" height="476" rx="84" fill="none" stroke="url(#rimGrad)" stroke-width="1.6" opacity="0.55"/>

  <!-- Subtle Radial Glow -->
  <circle cx="256" cy="200" r="210" fill="url(#coreHalo)"/>

  <!-- Precision Reticle Grid -->
  <g stroke="#334155" stroke-width="0.8" opacity="0.32">
    <line x1="60" y1="212" x2="452" y2="212"/>
    <line x1="256" y1="48" x2="256" y2="372"/>
    <line x1="120" y1="90" x2="392" y2="334"/>
    <line x1="392" y1="90" x2="120" y2="334"/>
  </g>
  {_svg_poly(oct_pts, "none", "#38BDF8", 1.1, opacity=0.22)}

  <!-- Substrate Slab -->
  {_svg_poly(sub_l, "#0F172A", "#334155", 1.4)}
  {_svg_poly(sub_r, "#182235", "#334155", 1.4)}
  {_svg_poly(sub_top, "url(#subTopGrad)", "#475569", 1.6)}

  <!-- Package Copper Interposer -->
  {_svg_poly(pkg_l, "#162032", "#475569", 1.2)}
  {_svg_poly(pkg_r, "#1F2D45", "#475569", 1.2)}
  {_svg_poly(pkg_top, "#111A2B", "#64748B", 1.2)}
  {"".join(pin_lines)}

  <!-- Metal 1 Plane + Traces (Emerald/Cyan) -->
  {_svg_poly(m1_top, "url(#dieGlass1)", "#38BDF8", 1.4, opacity=0.92)}
  {"".join(svg_trace(t, "#34D399", 4.0) for t in traces_m1)}

  <!-- Metal 2 Plane + Traces (Indigo/Violet) -->
  {_svg_poly(m2_top, "url(#dieGlass2)", "#818CF8", 1.4, opacity=0.92)}
  {"".join(svg_trace(t, "#818CF8", 4.4) for t in traces_m2)}

  <!-- Vertical Via Pillars -->
  <g>
    {"".join(vias_svg)}
  </g>

  <!-- Metal 3 Top Active Die + Geometric 'E' Clock Spine -->
  {_svg_poly(m3_top, "url(#dieGlass3)", "#22D3EE", 2.1, opacity=0.97)}
  {"".join(svg_trace(t, "#22D3EE", 5.8) for t in traces_m3)}
  {"".join(svg_trace(t, "#E0F2FE", 1.9, glow=False) for t in traces_m3)}

  <!-- Gold Corner Anchor Pads -->
  <circle cx="{m3_top[0][0]:.1f}" cy="{m3_top[0][1]:.1f}" r="4.2" fill="#FBBF24"/>
  <circle cx="{m3_top[1][0]:.1f}" cy="{m3_top[1][1]:.1f}" r="4.2" fill="#22D3EE"/>
  <circle cx="{m3_top[2][0]:.1f}" cy="{m3_top[2][1]:.1f}" r="4.2" fill="#34D399"/>
  <circle cx="{m3_top[3][0]:.1f}" cy="{m3_top[3][1]:.1f}" r="4.2" fill="#818CF8"/>

  <!-- Clean Geometric Wordmark -->
  <text x="256" y="408" text-anchor="middle" font-family="Segoe UI Variable, Bahnschrift, Segoe UI, sans-serif"
        font-size="48" font-weight="700" letter-spacing="8" fill="url(#wordGrad)">EDA STUDIO</text>
  <line x1="114" y1="426" x2="398" y2="426" stroke="url(#rimGrad)" stroke-width="1.5" opacity="0.65"/>
  <text x="256" y="452" text-anchor="middle" font-family="Consolas, Segoe UI, monospace"
        font-size="13.5" font-weight="600" letter-spacing="3.2" fill="#7DD3FC" opacity="0.9">RTL → PHYSICAL INTELLIGENCE</text>
</svg>
"""
    return svg


def _render_die_on_canvas(
    size: tuple[int, int],
    cx: float,
    cy: float,
    scale: float,
    with_background: bool = True,
    with_wordmark: bool = True,
) -> Image.Image:
    """Supersampled anti-aliased Pillow renderer for razor-sharp PNG assets."""
    ss = 2
    W, H = size[0] * ss, size[1] * ss
    scx, scy = cx * ss, cy * ss
    ssc = scale * ss

    img = Image.new("RGBA", (W, H), (0, 0, 0, 0))
    if with_background:
        # Smooth radial dark slate backdrop
        yy, xx = np.mgrid[0:H, 0:W].astype(np.float32)
        dx = (xx - scx) / (W * 0.65)
        dy = (yy - scy * 0.88) / (H * 0.65)
        r = np.clip(np.sqrt(dx * dx + dy * dy), 0.0, 1.4)
        t = np.clip(r / 1.15, 0.0, 1.0)
        bg = np.zeros((H, W, 4), dtype=np.uint8)
        bg[..., 0] = np.clip(24 * (1 - t) + 8 * t, 0, 255).astype(np.uint8)
        bg[..., 1] = np.clip(34 * (1 - t) + 11 * t, 0, 255).astype(np.uint8)
        bg[..., 2] = np.clip(54 * (1 - t) + 17 * t, 0, 255).astype(np.uint8)
        bg[..., 3] = 255

        # Subtle cyan halo behind die
        halo_r = np.exp(-((xx - scx) ** 2 + (yy - scy * 0.92) ** 2) / (2 * (ssc * 1.15) ** 2))
        bg[..., 0] = np.clip(bg[..., 0] + halo_r * 16, 0, 255).astype(np.uint8)
        bg[..., 1] = np.clip(bg[..., 1] + halo_r * 52, 0, 255).astype(np.uint8)
        bg[..., 2] = np.clip(bg[..., 2] + halo_r * 68, 0, 255).astype(np.uint8)
        img = Image.fromarray(bg, "RGBA")

    draw = ImageDraw.Draw(img, "RGBA")
    if with_background and size[0] == size[1]:
        # Rounded squircle mask
        mask = Image.new("L", (W, H), 0)
        md = ImageDraw.Draw(mask)
        rad = int(W * 0.18)
        pad = int(W * 0.02)
        md.rounded_rectangle([pad, pad, W - pad, H - pad], radius=rad, fill=255)
        img.putalpha(mask)
        draw = ImageDraw.Draw(img, "RGBA")
        draw.rounded_rectangle([pad, pad, W - pad, H - pad], radius=rad, outline=(34, 211, 238, 125), width=max(2, int(2.2 * ss)))
        draw.rounded_rectangle([pad + 6 * ss, pad + 6 * ss, W - pad - 6 * ss, H - pad - 6 * ss], radius=rad - 5 * ss, outline=(99, 102, 241, 75), width=max(1, int(1.2 * ss)))

    def _draw_overlay(fn) -> None:
        nonlocal img
        ov = Image.new("RGBA", (W, H), (0, 0, 0, 0))
        od = ImageDraw.Draw(ov, "RGBA")
        fn(od)
        img = Image.alpha_composite(img, ov)

    # Reticle crosshairs
    def _reticle(od):
        grid_col = (100, 116, 139, 44)
        od.line([(scx - ssc * 1.35, scy), (scx + ssc * 1.35, scy)], fill=grid_col, width=max(1, ss))
        od.line([(scx, scy - ssc * 1.05), (scx, scy + ssc * 0.92)], fill=grid_col, width=max(1, ss))
    _draw_overlay(_reticle)

    def iso_pt(u: float, v: float, y_off: float, s: float = 1.0) -> tuple[float, float]:
        x = scx + (u - v) * ssc * 0.50 * s
        y = (scy + y_off * ssc) + (u + v) * ssc * 0.25 * s
        return (x, y)

    def diamond(y_off: float, s: float) -> list[tuple[float, float]]:
        return [iso_pt(-1, -1, y_off, s), iso_pt(1, -1, y_off, s), iso_pt(1, 1, y_off, s), iso_pt(-1, 1, y_off, s)]

    def draw_slab(y_off: float, s: float, h: float, top_c, left_c, right_c, edge_c):
        top = diamond(y_off, s)
        dh = h * ssc
        lf = [top[3], top[2], (top[2][0], top[2][1] + dh), (top[3][0], top[3][1] + dh)]
        rf = [top[2], top[1], (top[1][0], top[1][1] + dh), (top[2][0], top[2][1] + dh)]
        def _p(od):
            od.polygon(lf, fill=left_c)
            od.polygon(rf, fill=right_c)
            od.polygon(top, fill=top_c)
            od.line(lf + [lf[0]], fill=edge_c, width=max(1, int(1.2 * ss)))
            od.line(rf + [rf[0]], fill=edge_c, width=max(1, int(1.2 * ss)))
            od.line(top + [top[0]], fill=edge_c, width=max(1, int(1.6 * ss)))
        _draw_overlay(_p)

    # Glow buffer for luminous traces
    glow_layer = Image.new("RGBA", (W, H), (0, 0, 0, 0))
    gdraw = ImageDraw.Draw(glow_layer, "RGBA")
    trace_layer = Image.new("RGBA", (W, H), (0, 0, 0, 0))
    tdraw = ImageDraw.Draw(trace_layer, "RGBA")

    def draw_trace(pts: list[tuple[float, float]], col: tuple[int, int, int], width_f: float, glow_alpha: int = 160, layer_draw=None):
        w = max(2, int(width_f * ss))
        gdraw.line(pts, fill=(*col, glow_alpha), width=w * 2, joint="curve")
        (layer_draw or tdraw).line(pts, fill=(*col, 245), width=w, joint="curve")

    # Substrate + Interposer
    draw_slab(0.49, 1.00, 0.18, (24, 34, 52, 255), (12, 18, 30, 255), (20, 30, 48, 255), (71, 85, 105, 220))
    draw_slab(0.29, 0.88, 0.09, (18, 27, 44, 255), (15, 23, 38, 255), (26, 39, 62, 255), (100, 116, 139, 195))

    # Underside IO pins
    def _pins(od):
        for k in range(-3, 4):
            p0 = iso_pt(k * 0.25, 1.00, 0.67)
            p1 = (p0[0], p0[1] + 0.075 * ssc)
            od.line([p0, p1], fill=(56, 189, 248, 175), width=max(2, int(2.2 * ss)))
            p2 = iso_pt(1.00, k * 0.25, 0.67)
            p3 = (p2[0], p2[1] + 0.075 * ssc)
            od.line([p2, p3], fill=(129, 140, 248, 175), width=max(2, int(2.2 * ss)))
    _draw_overlay(_pins)

    # Metal 1 (Emerald glass)
    m1 = diamond(0.09, 0.80)
    def _m1(od):
        od.polygon(m1, fill=(14, 116, 144, 58))
        od.line(m1 + [m1[0]], fill=(52, 211, 153, 195), width=max(1, int(1.6 * ss)))
        for tr in [
            [iso_pt(-0.64, -0.34, 0.09), iso_pt(0.04, -0.34, 0.09), iso_pt(0.04, 0.26, 0.09), iso_pt(0.60, 0.26, 0.09)],
            [iso_pt(-0.54, 0.14, 0.09), iso_pt(-0.08, 0.14, 0.09), iso_pt(-0.08, 0.56, 0.09)],
            [iso_pt(0.24, -0.60, 0.09), iso_pt(0.24, -0.08, 0.09), iso_pt(0.66, -0.08, 0.09)],
        ]:
            draw_trace(tr, (52, 211, 153), 3.6 * (scale / 145.0), 120, od)
    _draw_overlay(_m1)

    # Metal 2 (Indigo glass)
    m2 = diamond(-0.13, 0.76)
    def _m2(od):
        od.polygon(m2, fill=(67, 56, 202, 62))
        od.line(m2 + [m2[0]], fill=(129, 140, 248, 210), width=max(1, int(1.7 * ss)))
        for tr in [
            [iso_pt(-0.48, -0.54, -0.13), iso_pt(-0.48, 0.18, -0.13), iso_pt(0.36, 0.18, -0.13), iso_pt(0.36, 0.56, -0.13)],
            [iso_pt(-0.18, -0.56, -0.13), iso_pt(0.50, -0.56, -0.13), iso_pt(0.50, 0.02, -0.13)],
            [iso_pt(-0.60, 0.34, -0.13), iso_pt(0.08, 0.34, -0.13)],
        ]:
            draw_trace(tr, (129, 140, 248), 4.0 * (scale / 145.0), 130, od)
    _draw_overlay(_m2)

    # Vertical Vias
    via_defs = [
        (0.04, -0.34, -0.13, 0.09, (251, 191, 36)),
        (0.36, 0.18, -0.35, -0.13, (34, 211, 238)),
        (-0.42, -0.38, -0.35, -0.13, (34, 211, 238)),
        (-0.42, 0.38, -0.35, 0.09, (52, 211, 153)),
        (0.42, -0.38, -0.35, -0.13, (251, 191, 36)),
        (0.42, 0.38, -0.35, 0.09, (52, 211, 153)),
    ]
    def _vias(od):
        for u, v, y0, y1, col in via_defs:
            p0 = iso_pt(u, v, y0)
            p1 = iso_pt(u, v, y1)
            od.line([p0, p1], fill=(*col, 225), width=max(2, int(2.6 * ss * (scale / 145.0))))
            r0 = max(3, 4.2 * ss * (scale / 145.0))
            od.ellipse([p0[0] - r0, p0[1] - r0, p0[0] + r0, p0[1] + r0], fill=(11, 14, 20, 255), outline=(*col, 255), width=max(2, int(1.8 * ss)))
    _draw_overlay(_vias)

    # Metal 3 Top Active Die + Geometric 'E' Monogram Spine
    m3 = diamond(-0.35, 0.72)
    def _m3(od):
        od.polygon(m3, fill=(13, 21, 38, 175))
        od.polygon(m3, fill=(34, 211, 238, 32))
        od.line(m3 + [m3[0]], fill=(34, 211, 238, 240), width=max(2, int(2.2 * ss)))
        e_traces = [
            [iso_pt(-0.42, -0.38, -0.35), iso_pt(-0.42, 0.38, -0.35)],
            [iso_pt(-0.42, -0.38, -0.35), iso_pt(0.42, -0.38, -0.35)],
            [iso_pt(-0.42, 0.00, -0.35), iso_pt(0.24, 0.00, -0.35)],
            [iso_pt(-0.42, 0.38, -0.35), iso_pt(0.42, 0.38, -0.35)],
            [iso_pt(0.42, -0.38, -0.35), iso_pt(0.42, -0.14, -0.35)],
            [iso_pt(0.42, 0.38, -0.35), iso_pt(0.42, 0.14, -0.35)],
        ]
        for tr in e_traces:
            draw_trace(tr, (34, 211, 238), 5.8 * (scale / 145.0), 190, od)
            od.line(tr, fill=(224, 242, 254, 250), width=max(1, int(1.9 * ss * (scale / 145.0))), joint="curve")
        pad_colors = [(251, 191, 36), (34, 211, 238), (52, 211, 153), (129, 140, 248)]
        for pt, col in zip(m3, pad_colors):
            pr = max(3, 4.5 * ss * (scale / 145.0))
            od.ellipse([pt[0] - pr, pt[1] - pr, pt[0] + pr, pt[1] + pr], fill=(*col, 255))
    _draw_overlay(_m3)

    # Subtle additive glow strictly on traces
    glow_blur = glow_layer.filter(ImageFilter.GaussianBlur(radius=5.5 * ss * (scale / 145.0)))
    arr_base = np.array(img, dtype=np.float32)
    arr_glow = np.array(glow_blur, dtype=np.float32)
    alpha_g = arr_glow[..., 3:4] / 255.0
    rgb = np.clip(arr_base[..., :3] + arr_glow[..., :3] * alpha_g * 0.38, 0, 255)
    out = np.concatenate([rgb, arr_base[..., 3:4]], axis=-1).astype(np.uint8)
    img = Image.fromarray(out, "RGBA")

    # Apply rounded squircle mask last so glow never bleeds past borders
    if with_background and size[0] == size[1]:
        mask = Image.new("L", (W, H), 0)
        md = ImageDraw.Draw(mask)
        rad = int(W * 0.18)
        pad = int(W * 0.02)
        md.rounded_rectangle([pad, pad, W - pad, H - pad], radius=rad, fill=255)
        img.putalpha(mask)
        def _rim(od):
            od.rounded_rectangle([pad, pad, W - pad, H - pad], radius=rad, outline=(34, 211, 238, 130), width=max(2, int(2.2 * ss)))
            od.rounded_rectangle([pad + 6 * ss, pad + 6 * ss, W - pad - 6 * ss, H - pad - 6 * ss], radius=rad - 5 * ss, outline=(99, 102, 241, 75), width=max(1, int(1.2 * ss)))
        _draw_overlay(_rim)

    if with_wordmark:
        def _wm(od):
            f_title = _load_font(["bahnschrift.ttf", "segoeuib.ttf", "segoeui.ttf"], int(44 * ss * (size[0] / 512.0)))
            f_sub = _load_font(["consolab.ttf", "consola.ttf", "segoeui.ttf"], int(13 * ss * (size[0] / 512.0)))
            title = "EDA STUDIO"
            bbox = od.textbbox((0, 0), title, font=f_title)
            tw = bbox[2] - bbox[0]
            tx = scx - tw / 2
            ty = int(H * 0.755)
            od.text((tx, ty), title, font=f_title, fill=(241, 245, 249, 255))
            ly = ty + (bbox[3] - bbox[1]) + int(10 * ss)
            lx0, lx1 = int(W * 0.22), int(W * 0.78)
            od.line([(lx0, ly), (lx1, ly)], fill=(34, 211, 238, 185), width=max(1, int(1.6 * ss)))
            sub = "RTL  →  PHYSICAL INTELLIGENCE"
            sb = od.textbbox((0, 0), sub, font=f_sub)
            sw = sb[2] - sb[0]
            od.text((scx - sw / 2, ly + int(10 * ss)), sub, font=f_sub, fill=(125, 211, 252, 235))
        _draw_overlay(_wm)

    return img.resize(size, Image.Resampling.LANCZOS)


def build_banner_png(out_path: Path) -> None:
    """Build 1600x420 wide architectural hero banner for README/Reports/Splash."""
    W, H = 1600, 420
    yy, xx = np.mgrid[0:H, 0:W].astype(np.float32)
    t = xx / float(W)
    bg = np.zeros((H, W, 4), dtype=np.uint8)
    bg[..., 0] = np.clip(9 + 14 * (1 - t) + 6 * np.sin(t * math.pi), 0, 255).astype(np.uint8)
    bg[..., 1] = np.clip(13 + 22 * (1 - t) + 12 * np.sin(t * math.pi), 0, 255).astype(np.uint8)
    bg[..., 2] = np.clip(22 + 38 * (1 - t) + 22 * np.sin(t * math.pi), 0, 255).astype(np.uint8)
    bg[..., 3] = 255

    # Soft cyan spotlight behind die emblem
    g1 = np.exp(-((xx - 290) ** 2 + (yy - 210) ** 2) / (2 * 240.0 ** 2))
    g2 = np.exp(-((xx - 1350) ** 2 + (yy - 110) ** 2) / (2 * 300.0 ** 2))
    bg[..., 0] = np.clip(bg[..., 0] + g1 * 12 + g2 * 24, 0, 255).astype(np.uint8)
    bg[..., 1] = np.clip(bg[..., 1] + g1 * 48 + g2 * 20, 0, 255).astype(np.uint8)
    bg[..., 2] = np.clip(bg[..., 2] + g1 * 64 + g2 * 65, 0, 255).astype(np.uint8)

    img = Image.fromarray(bg, "RGBA")

    # Subtle circuit-grid background lines composited with proper alpha
    grid_ov = Image.new("RGBA", (W, H), (0, 0, 0, 0))
    gd = ImageDraw.Draw(grid_ov, "RGBA")
    for gx in range(0, W, 48):
        alpha = 15 if gx % 192 != 0 else 30
        gd.line([(gx, 0), (gx, H)], fill=(56, 189, 248, alpha), width=1)
    for gy in range(0, H, 48):
        alpha = 15 if gy % 192 != 0 else 28
        gd.line([(0, gy), (W, gy)], fill=(99, 102, 241, alpha), width=1)
    img = Image.alpha_composite(img, grid_ov)

    # Decorative multi-layer schematic Manhattan traces on far right (clear of text)
    tr_ov = Image.new("RGBA", (W, H), (0, 0, 0, 0))
    td = ImageDraw.Draw(tr_ov, "RGBA")
    rng_traces = [
        ([(1180, 92), (1320, 92), (1368, 140), (1590, 140)], (34, 211, 238, 130), 2),
        ([(1190, 290), (1350, 290), (1395, 245), (1590, 245)], (129, 140, 248, 120), 2),
        ([(1220, 355), (1390, 355), (1430, 315), (1590, 315)], (52, 211, 153, 115), 2),
        ([(1210, 48), (1385, 48), (1425, 88), (1590, 88)], (251, 191, 36, 95), 2),
    ]
    for pts, col, w in rng_traces:
        td.line(pts, fill=col, width=w)
        for px, py in pts[1:-1]:
            td.ellipse([px - 5, py - 5, px + 5, py + 5], fill=(11, 14, 22, 255), outline=col, width=2)
    img = Image.alpha_composite(img, tr_ov)

    # Composite emblem
    emblem = _render_die_on_canvas((360, 360), 180, 180, 128, with_background=False, with_wordmark=False)
    img.alpha_composite(emblem, dest=(100, 30))

    # Typography + translucent pills
    txt_ov = Image.new("RGBA", (W, H), (0, 0, 0, 0))
    draw = ImageDraw.Draw(txt_ov, "RGBA")
    f_kicker = _load_font(["consolab.ttf", "consola.ttf"], 15)
    f_title = _load_font(["bahnschrift.ttf", "segoeuib.ttf"], 88)
    f_tag = _load_font(["seguisb.ttf", "segoeui.ttf"], 26)
    f_pill = _load_font(["consolab.ttf", "consola.ttf"], 14)

    tx = 496
    draw.text((tx, 76), "PHYSICAL DESIGN  •  C++20 / OPENMP  •  PYTORCH CUDA  •  NANGATE45", font=f_kicker, fill=(56, 189, 248, 225))
    draw.text((tx, 108), "EDA STUDIO", font=f_title, fill=(248, 250, 252, 255))
    draw.line([(tx, 214), (tx + 540, 214)], fill=(34, 211, 238, 195), width=3)
    draw.text((tx, 236), "From RTL to Physical Intelligence", font=f_tag, fill=(148, 163, 184, 245))

    pills = [
        ("AUTONOMOUS ENGINE", (16, 185, 129)),
        ("EXTERNAL: YOSYS + ABC", (245, 158, 11)),
        ("1M-CELL LOD VIEW", (34, 211, 238)),
        ("3D METAL STACK", (129, 140, 248)),
    ]
    px = tx
    py = 304
    for label, rgb in pills:
        bb = draw.textbbox((0, 0), label, font=f_pill)
        pw = (bb[2] - bb[0]) + 28
        ph = 32
        draw.rounded_rectangle([px, py, px + pw, py + ph], radius=16, fill=(*rgb, 34), outline=(*rgb, 180), width=2)
        draw.text((px + 14, py + 8), label, font=f_pill, fill=(*rgb, 255))
        px += pw + 14

    draw.rectangle([1, 1, W - 2, H - 2], outline=(30, 41, 59, 255), width=2)
    img = Image.alpha_composite(img, txt_ov)
    img.save(out_path, "PNG")


def main() -> None:
    ASSETS_DIR.mkdir(parents=True, exist_ok=True)
    svg_path = ASSETS_DIR / "edastudio_logo.svg"
    logo_path = ASSETS_DIR / "edastudio_logo.png"
    icon_path = ASSETS_DIR / "edastudio_icon.png"
    banner_path = ASSETS_DIR / "edastudio_banner.png"

    svg_path.write_text(build_logo_svg(), encoding="utf-8")
    _render_die_on_canvas((512, 512), 256, 192, 134, with_background=True, with_wordmark=True).save(logo_path, "PNG")
    _render_die_on_canvas((256, 256), 128, 130, 96, with_background=True, with_wordmark=False).save(icon_path, "PNG")
    build_banner_png(banner_path)

    for p in (svg_path, logo_path, icon_path, banner_path):
        print(f"Generated {p} ({p.stat().st_size:,} bytes)")


if __name__ == "__main__":
    main()
