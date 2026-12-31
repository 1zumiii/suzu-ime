#!/usr/bin/env python3
"""
Generate cross-platform Suzu branding icon assets from SVG source masters.
Zero external dependencies (Python 3 standard library only).

Outputs:
  assets/branding/windows/{app.ico, tray-dark.ico, tray-light.ico, tray-en-dark.ico, tray-en-light.ico}
  assets/branding/macos/AppIcon.appiconset/{Contents.json, icon_*.png}
  assets/branding/macos/MenuBarIcon.pdf
  assets/branding/android/{ic_launcher_foreground.xml, ic_launcher_background.xml, ic_launcher_monochrome.xml}
"""

from __future__ import annotations

import json
import math
import struct
import xml.etree.ElementTree as ET
import zlib
from pathlib import Path

BRANDING_DIR = Path(__file__).resolve().parent
SOURCE_DIR = BRANDING_DIR / "source"
WIN_DIR = BRANDING_DIR / "windows"
MAC_ICONSET_DIR = BRANDING_DIR / "macos" / "AppIcon.appiconset"
MAC_DIR = BRANDING_DIR / "macos"
ANDROID_DIR = BRANDING_DIR / "android"


# ---------------------------------------------------------------------------
# Color & SVG parsing
# ---------------------------------------------------------------------------

def parse_hex_color(hex_str: str) -> tuple[int, int, int, int]:
    s = hex_str.strip().lstrip("#")
    if len(s) == 6:
        return (int(s[0:2], 16), int(s[2:4], 16), int(s[4:6], 16), 255)
    if len(s) == 8:
        return (int(s[0:2], 16), int(s[2:4], 16), int(s[4:6], 16), int(s[6:8], 16))
    raise ValueError(f"Unsupported color: {hex_str}")


def parse_points(pts_str: str) -> list[tuple[float, float]]:
    pts: list[tuple[float, float]] = []
    for token in pts_str.replace(",", " ").split():
        pts.append(float(token))  # type: ignore[arg-type]
    return [(pts[i], pts[i + 1]) for i in range(0, len(pts), 2)]  # type: ignore[index]


def load_svg_shapes(
    svg_path: Path, color_map: dict[str, str] | None = None
) -> tuple[float, float, list[dict]]:
    """Parse <rect> and <polygon> primitives from our pure-path SVG masters."""
    tree = ET.parse(svg_path)
    root = tree.getroot()
    vb = [float(x) for x in root.attrib["viewBox"].split()]
    vw, vh = vb[2], vb[3]

    def map_col(c: str | None) -> str | None:
        if not c or c == "none":
            return None
        c_up = c.strip().upper()
        if color_map and c_up in color_map:
            return color_map[c_up]
        return c

    shapes: list[dict] = []

    def walk(elem: ET.Element, inherited_fill: str | None) -> None:
        tag = elem.tag.split("}")[-1]
        fill = map_col(elem.attrib.get("fill")) or inherited_fill
        stroke = map_col(elem.attrib.get("stroke"))
        stroke_w = float(elem.attrib.get("stroke-width", "0"))

        if tag == "rect":
            x = float(elem.attrib.get("x", "0"))
            y = float(elem.attrib.get("y", "0"))
            w = float(elem.attrib["width"])
            h = float(elem.attrib["height"])
            rx = float(elem.attrib.get("rx", "0"))
            shapes.append({
                "kind": "rect",
                "x": x, "y": y, "w": w, "h": h, "rx": rx,
                "fill": parse_hex_color(fill) if fill else None,
                "stroke": parse_hex_color(stroke) if stroke else None,
                "stroke_w": stroke_w,
            })
        elif tag == "polygon":
            pts = parse_points(elem.attrib["points"])
            shapes.append({
                "kind": "polygon",
                "pts": pts,
                "fill": parse_hex_color(fill) if fill else None,
            })
        elif tag in ("svg", "g"):
            for child in elem:
                walk(child, fill)

    walk(root, None)
    return vw, vh, shapes


# ---------------------------------------------------------------------------
# Pure-Python 4x4 Supersampled Anti-Aliased Rasterizer
# ---------------------------------------------------------------------------

def point_in_rounded_rect(px: float, py: float, x: float, y: float, w: float, h: float, rx: float) -> bool:
    if px < x or px > x + w or py < y or py > y + h:
        return False
    if rx <= 0.0:
        return True
    r = min(rx, w * 0.5, h * 0.5)
    dx = max(x + r - px, 0.0, px - (x + w - r))
    dy = max(y + r - py, 0.0, py - (y + h - r))
    return (dx * dx + dy * dy) <= (r * r)


def point_in_polygon(px: float, py: float, pts: list[tuple[float, float]]) -> bool:
    inside = False
    n = len(pts)
    j = n - 1
    for i in range(n):
        xi, yi = pts[i]
        xj, yj = pts[j]
        if ((yi > py) != (yj > py)) and (px < (xj - xi) * (py - yi) / (yj - yi) + xi):
            inside = not inside
        j = i
    return inside


def rasterize_svg(
    vw: float, vh: float, shapes: list[dict], size: int, ss: int = 4
) -> bytearray:
    """Rasterize parsed shapes to size x size RGBA bytearray with ss x ss supersampling."""
    buf = bytearray(size * size * 4)

    # Pre-expand strokes on rects into outer + inner filled rounded rects for crisp edges
    layers: list[dict] = []
    for sh in shapes:
        if sh["kind"] == "rect":
            if sh["stroke"] and sh["stroke_w"] > 0:
                hw = sh["stroke_w"] * 0.5
                layers.append({
                    "kind": "rect",
                    "x": sh["x"] - hw, "y": sh["y"] - hw,
                    "w": sh["w"] + sh["stroke_w"], "h": sh["h"] + sh["stroke_w"],
                    "rx": sh["rx"] + hw,
                    "color": sh["stroke"],
                })
                if sh["fill"]:
                    layers.append({
                        "kind": "rect",
                        "x": sh["x"] + hw, "y": sh["y"] + hw,
                        "w": sh["w"] - sh["stroke_w"], "h": sh["h"] - sh["stroke_w"],
                        "rx": max(0.0, sh["rx"] - hw),
                        "color": sh["fill"],
                    })
            elif sh["fill"]:
                layers.append({
                    "kind": "rect",
                    "x": sh["x"], "y": sh["y"], "w": sh["w"], "h": sh["h"], "rx": sh["rx"],
                    "color": sh["fill"],
                })
        elif sh["kind"] == "polygon" and sh["fill"]:
            xs = [p[0] for p in sh["pts"]]
            ys = [p[1] for p in sh["pts"]]
            layers.append({
                "kind": "polygon",
                "pts": sh["pts"],
                "bbox": (min(xs), min(ys), max(xs), max(ys)),
                "color": sh["fill"],
            })

    inv_ss2 = 1.0 / (ss * ss)
    offsets = [(i + 0.5) / ss for i in range(ss)]
    sx = vw / size
    sy = vh / size

    for py in range(size):
        row_off = py * size * 4
        sample_ys = [(py + oy) * sy for oy in offsets]
        for px in range(size):
            sample_xs = [(px + ox) * sx for ox in offsets]
            acc_r = acc_g = acc_b = acc_a = 0.0
            for sy_p in sample_ys:
                for sx_p in sample_xs:
                    # Find topmost opaque layer hit (all master colors are opaque)
                    hit_col = None
                    for layer in reversed(layers):
                        if layer["kind"] == "rect":
                            if point_in_rounded_rect(sx_p, sy_p, layer["x"], layer["y"], layer["w"], layer["h"], layer["rx"]):
                                hit_col = layer["color"]
                                break
                        else:
                            x0, y0, x1, y1 = layer["bbox"]
                            if x0 <= sx_p <= x1 and y0 <= sy_p <= y1 and point_in_polygon(sx_p, sy_p, layer["pts"]):
                                hit_col = layer["color"]
                                break
                    if hit_col is not None:
                        acc_r += hit_col[0]
                        acc_g += hit_col[1]
                        acc_b += hit_col[2]
                        acc_a += hit_col[3]
            if acc_a > 0.0:
                a_out = round(acc_a * inv_ss2)
                # Un-premultiply RGB by actual covered sample weight for clean edge alpha
                cov = acc_a / 255.0
                r_out = min(255, round(acc_r / cov))
                g_out = min(255, round(acc_g / cov))
                b_out = min(255, round(acc_b / cov))
                idx = row_off + px * 4
                buf[idx] = r_out
                buf[idx + 1] = g_out
                buf[idx + 2] = b_out
                buf[idx + 3] = a_out
    return buf


# ---------------------------------------------------------------------------
# PNG & Windows ICO Encoders (pure Python)
# ---------------------------------------------------------------------------

def encode_png(rgba: bytearray, width: int, height: int) -> bytes:
    def chunk(ctype: bytes, data: bytes) -> bytes:
        crc = zlib.crc32(ctype + data) & 0xFFFFFFFF
        return struct.pack(">I", len(data)) + ctype + data + struct.pack(">I", crc)

    raw = bytearray()
    stride = width * 4
    for y in range(height):
        raw.append(0)  # filter type 0 (None)
        raw.extend(rgba[y * stride : (y + 1) * stride])

    ihdr = struct.pack(">IIBBBBB", width, height, 8, 6, 0, 0, 0)
    return (
        b"\x89PNG\r\n\x1a\n"
        + chunk(b"IHDR", ihdr)
        + chunk(b"IDAT", zlib.compress(bytes(raw), level=9))
        + chunk(b"IEND", b"")
    )


def encode_ico_dib(rgba: bytearray, size: int) -> bytes:
    """Encode 32-bit BGRA BITMAPINFOHEADER + XOR pixels (bottom-up) + 1bpp AND mask."""
    # BITMAPINFOHEADER (40 bytes): height is doubled (XOR + AND)
    hdr = struct.pack(
        "<IiiHHIIiiII",
        40, size, size * 2, 1, 32, 0, size * size * 4, 0, 0, 0, 0,
    )
    xor_bits = bytearray(size * size * 4)
    dst = 0
    for y in range(size - 1, -1, -1):
        row = y * size * 4
        for x in range(size):
            i = row + x * 4
            xor_bits[dst] = rgba[i + 2]      # B
            xor_bits[dst + 1] = rgba[i + 1]  # G
            xor_bits[dst + 2] = rgba[i]      # R
            xor_bits[dst + 3] = rgba[i + 3]  # A
            dst += 4

    # 1bpp AND mask (rows padded to 4-byte boundary, bottom-up)
    mask_row_bytes = ((size + 31) // 32) * 4
    and_mask = bytearray(mask_row_bytes * size)
    for y in range(size - 1, -1, -1):
        out_y = size - 1 - y
        row = y * size * 4
        for x in range(size):
            if rgba[row + x * 4 + 3] == 0:
                and_mask[out_y * mask_row_bytes + (x >> 3)] |= 0x80 >> (x & 7)
    return hdr + bytes(xor_bits) + bytes(and_mask)


def write_ico(path: Path, frames: list[tuple[int, bytearray]]) -> None:
    """Write multi-size Windows .ico (DIB for <=48px, PNG for >=64px)."""
    blobs: list[tuple[int, bytes]] = []
    for size, rgba in frames:
        blob = encode_ico_dib(rgba, size) if size <= 48 else encode_png(rgba, size, size)
        blobs.append((size, blob))

    count = len(blobs)
    header = struct.pack("<HHH", 0, 1, count)
    entries = bytearray()
    offset = 6 + 16 * count
    for size, blob in blobs:
        w_byte = 0 if size >= 256 else size
        h_byte = 0 if size >= 256 else size
        entries.extend(struct.pack("<BBBBHHII", w_byte, h_byte, 0, 0, 1, 32, len(blob), offset))
        offset += len(blob)

    path.parent.mkdir(parents=True, exist_ok=True)
    with path.open("wb") as f:
        f.write(header)
        f.write(entries)
        for _, blob in blobs:
            f.write(blob)


# ---------------------------------------------------------------------------
# macOS Vector PDF & AppIcon.appiconset
# ---------------------------------------------------------------------------

def write_vector_pdf(pdf_path: Path, vw: float, vh: float, shapes: list[dict], pt_size: float = 18.0) -> None:
    """Write a clean, valid PDF 1.4 vector template icon directly from polygon/rect paths."""
    scale = pt_size / vw
    cmds = ["0 0 0 rg"]
    for sh in shapes:
        if sh["kind"] == "rect":
            x = sh["x"] * scale
            y = (vh - (sh["y"] + sh["h"])) * scale
            w = sh["w"] * scale
            h = sh["h"] * scale
            cmds.append(f"{x:.3f} {y:.3f} {w:.3f} {h:.3f} re f")
        elif sh["kind"] == "polygon":
            pts = sh["pts"]
            x0, y0 = pts[0][0] * scale, (vh - pts[0][1]) * scale
            segs = [f"{x0:.3f} {y0:.3f} m"]
            for px, py in pts[1:]:
                segs.append(f"{px * scale:.3f} {(vh - py) * scale:.3f} l")
            segs.append("h f")
            cmds.append(" ".join(segs))

    stream_bytes = ("\n".join(cmds) + "\n").encode("ascii")

    objs = [
        b"1 0 obj\n<< /Type /Catalog /Pages 2 0 R >>\nendobj\n",
        b"2 0 obj\n<< /Type /Pages /Kids [3 0 R] /Count 1 >>\nendobj\n",
        f"3 0 obj\n<< /Type /Page /Parent 2 0 R /MediaBox [0 0 {pt_size:.2f} {pt_size:.2f}] /Contents 4 0 R >>\nendobj\n".encode("ascii"),
        f"4 0 obj\n<< /Length {len(stream_bytes)} >>\nstream\n".encode("ascii") + stream_bytes + b"endstream\nendobj\n",
    ]

    out = bytearray(b"%PDF-1.4\n%\xe2\xe3\xcf\xd3\n")
    offsets = [0]
    for obj in objs:
        offsets.append(len(out))
        out.extend(obj)
    xref_pos = len(out)
    out.extend(f"xref\n0 {len(objs) + 1}\n0000000000 65535 f \n".encode("ascii"))
    for off in offsets[1:]:
        out.extend(f"{off:010d} 00000 n \n".encode("ascii"))
    out.extend(
        f"trailer\n<< /Size {len(objs) + 1} /Root 1 0 R >>\nstartxref\n{xref_pos}\n%%EOF\n".encode("ascii")
    )

    pdf_path.parent.mkdir(parents=True, exist_ok=True)
    pdf_path.write_bytes(bytes(out))


def write_macos_appiconset(vw: float, vh: float, shapes: list[dict]) -> None:
    MAC_ICONSET_DIR.mkdir(parents=True, exist_ok=True)
    specs = [
        ("16x16", "1x", 16), ("16x16", "2x", 32),
        ("32x32", "1x", 32), ("32x32", "2x", 64),
        ("128x128", "1x", 128), ("128x128", "2x", 256),
        ("256x256", "1x", 256), ("256x256", "2x", 512),
        ("512x512", "1x", 512), ("512x512", "2x", 1024),
    ]
    rendered: dict[int, bytes] = {}
    images_json = []
    for size_str, scale_str, px in specs:
        fname = f"icon_{size_str}@{scale_str}.png"
        if px not in rendered:
            # Use 2x supersampling for >=512px to stay super fast while crisp
            ss = 2 if px >= 512 else 4
            rgba = rasterize_svg(vw, vh, shapes, px, ss=ss)
            rendered[px] = encode_png(rgba, px, px)
        (MAC_ICONSET_DIR / fname).write_bytes(rendered[px])
        images_json.append({
            "filename": fname,
            "idiom": "mac",
            "scale": scale_str,
            "size": size_str,
        })

    contents = {"images": images_json, "info": {"author": "suzu-generate-icons", "version": 1}}
    (MAC_ICONSET_DIR / "Contents.json").write_text(json.dumps(contents, indent=2) + "\n", encoding="utf-8")


# ---------------------------------------------------------------------------
# Android Adaptive Icon Vector Drawables (108x108dp, 66dp safe zone)
# ---------------------------------------------------------------------------

def shape_to_android_path(sh: dict, scale: float, tx: float, ty: float) -> str:
    if sh["kind"] == "rect":
        x, y, w, h = sh["x"] * scale + tx, sh["y"] * scale + ty, sh["w"] * scale, sh["h"] * scale
        return f"M{x:.2f},{y:.2f}h{w:.2f}v{h:.2f}h{-w:.2f}Z"
    pts = sh["pts"]
    parts = [f"M{pts[0][0] * scale + tx:.2f},{pts[0][1] * scale + ty:.2f}"]
    for px, py in pts[1:]:
        parts.append(f"L{px * scale + tx:.2f},{py * scale + ty:.2f}")
    parts.append("Z")
    return " ".join(parts)


def write_android_drawables(app_shapes: list[dict], mono_shapes: list[dict]) -> None:
    ANDROID_DIR.mkdir(parents=True, exist_ok=True)

    # Background: solid warm paper #F3F1EB
    bg_xml = """<vector xmlns:android="http://schemas.android.com/apk/res/android"
    android:width="108dp"
    android:height="108dp"
    android:viewportWidth="108"
    android:viewportHeight="108">
    <path
        android:fillColor="#F3F1EB"
        android:pathData="M0,0h108v108h-108z" />
</vector>
"""
    (ANDROID_DIR / "ic_launcher_background.xml").write_text(bg_xml, encoding="utf-8")

    # Foreground: 64x64 glyph mapped into 68x68 safe zone centered in 108x108 (offset 20,20)
    fg_scale = 68.0 / 64.0
    fg_offset = 20.0
    fg_paths = []
    for sh in app_shapes:
        if sh["kind"] == "rect":
            continue  # background is separate layer
        r, g, b, _ = sh["fill"]
        color_hex = f"#{r:02X}{g:02X}{b:02X}"
        d = shape_to_android_path(sh, fg_scale, fg_offset, fg_offset)
        fg_paths.append(f'    <path\n        android:fillColor="{color_hex}"\n        android:pathData="{d}" />')

    fg_xml = (
        '<vector xmlns:android="http://schemas.android.com/apk/res/android"\n'
        '    android:width="108dp"\n'
        '    android:height="108dp"\n'
        '    android:viewportWidth="108"\n'
        '    android:viewportHeight="108">\n'
        + "\n".join(fg_paths)
        + "\n</vector>\n"
    )
    (ANDROID_DIR / "ic_launcher_foreground.xml").write_text(fg_xml, encoding="utf-8")

    # Monochrome (Android 13+ themed icon): 24x24 mono master mapped into 56x56 centered in 108x108
    m_scale = 56.0 / 24.0
    m_offset = 26.0
    m_paths = [
        f'    <path\n        android:fillColor="#000000"\n        android:pathData="{shape_to_android_path(sh, m_scale, m_offset, m_offset)}" />'
        for sh in mono_shapes
    ]
    mono_xml = (
        '<vector xmlns:android="http://schemas.android.com/apk/res/android"\n'
        '    android:width="108dp"\n'
        '    android:height="108dp"\n'
        '    android:viewportWidth="108"\n'
        '    android:viewportHeight="108">\n'
        + "\n".join(m_paths)
        + "\n</vector>\n"
    )
    (ANDROID_DIR / "ic_launcher_monochrome.xml").write_text(mono_xml, encoding="utf-8")


# ---------------------------------------------------------------------------
# Main entry
# ---------------------------------------------------------------------------

def write_tray_icons() -> None:
    """Tray icons: 铃 while typing Chinese, 音 while typing English."""
    dark = {"#222634": "#ECEAE4", "#7C5CFA": "#A78BFA"}
    for source, name in (("logo-small.svg", "tray"), ("logo-small-en.svg", "tray-en")):
        for theme, color_map in (("dark", dark), ("light", None)):
            vw, vh, shapes = load_svg_shapes(SOURCE_DIR / source, color_map=color_map)
            write_ico(
                WIN_DIR / f"{name}-{theme}.ico",
                [(sz, rasterize_svg(vw, vh, shapes, sz, ss=4)) for sz in (16, 20, 24, 28, 32, 48)],
            )


def main() -> None:
    app_vw, app_vh, app_shapes = load_svg_shapes(SOURCE_DIR / "app-icon.svg")
    small_vw, small_vh, small_light_shapes = load_svg_shapes(SOURCE_DIR / "logo-small.svg")
    mono_vw, mono_vh, mono_shapes = load_svg_shapes(SOURCE_DIR / "logo-monochrome.svg")

    # 16px app icon frame: warm-paper card + bold small-size glyph with solid diamond
    app_16_shapes = [
        {
            "kind": "rect", "x": 0.75, "y": 0.75, "w": 22.5, "h": 22.5, "rx": 5.0,
            "fill": parse_hex_color("#F3F1EB"),
            "stroke": parse_hex_color("#DFDCD2"),
            "stroke_w": 0.9,
        }
    ]
    for sh in small_light_shapes:
        if sh["kind"] == "rect":
            app_16_shapes.append({
                "kind": "rect",
                "x": sh["x"] * 0.78 + 2.64, "y": sh["y"] * 0.78 + 2.64,
                "w": sh["w"] * 0.78, "h": sh["h"] * 0.78, "rx": 0.0,
                "fill": sh["fill"], "stroke": None, "stroke_w": 0.0,
            })
        elif sh["kind"] == "polygon":
            app_16_shapes.append({
                "kind": "polygon",
                "pts": [(x * 0.78 + 2.64, y * 0.78 + 2.64) for x, y in sh["pts"]],
                "fill": sh["fill"],
            })

    # 1. Windows ICOs
    print("Generating Windows ICOs...")
    app_frames: list[tuple[int, bytearray]] = [
        (16, rasterize_svg(small_vw, small_vh, app_16_shapes, 16, ss=4)),
    ]
    for sz in (24, 32, 48, 64, 128, 256):
        ss = 2 if sz >= 256 else 4
        app_frames.append((sz, rasterize_svg(app_vw, app_vh, app_shapes, sz, ss=ss)))
    write_ico(WIN_DIR / "app.ico", app_frames)

    write_tray_icons()

    # 2. macOS AppIcon.appiconset + MenuBarIcon.pdf
    print("Generating macOS AppIcon.appiconset & MenuBarIcon.pdf...")
    write_macos_appiconset(app_vw, app_vh, app_shapes)
    write_vector_pdf(MAC_DIR / "MenuBarIcon.pdf", mono_vw, mono_vh, mono_shapes, pt_size=18.0)

    # 3. Android Adaptive Icon XMLs
    print("Generating Android Adaptive Icon XMLs...")
    write_android_drawables(app_shapes, mono_shapes)

    # 4. Sync legacy windows/assets/suzu.{ico,png} used by SuzuSettings & MSI
    win_legacy_dir = BRANDING_DIR.parent.parent / "windows" / "assets"
    if win_legacy_dir.is_dir():
        (win_legacy_dir / "suzu.ico").write_bytes((WIN_DIR / "app.ico").read_bytes())
        (win_legacy_dir / "suzu.png").write_bytes((MAC_ICONSET_DIR / "icon_128x128@2x.png").read_bytes())

    print("All Suzu branding icons generated successfully.")


if __name__ == "__main__":
    main()
