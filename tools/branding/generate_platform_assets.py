#!/usr/bin/env python3
"""Generate deterministic PNG, ICO, and ICNS branding assets from the Fury3D SVGs."""

import io
import math
import re
import struct
import xml.etree.ElementTree as ET
from pathlib import Path

from PIL import Image, ImageChops, ImageDraw

HERE = Path(__file__).resolve().parent
SVG_NS = "{http://www.w3.org/2000/svg}"
SS = 4

TOKEN_RE = re.compile(r"[A-Za-z]|[-+]?(?:\d*\.\d+|\d+\.?)(?:[eE][-+]?\d+)?")
NUM_RE = re.compile(r"[-+]?(?:\d*\.\d+|\d+\.?)(?:[eE][-+]?\d+)?")


def parse_transform(text):
    tx = ty = 0.0
    sx = sy = 1.0
    if text:
        for fn, args in re.findall(r"(\w+)\s*\(([^)]*)\)", text):
            nums = [float(n) for n in NUM_RE.findall(args)]
            if fn == "translate":
                tx += nums[0]
                ty += nums[1] if len(nums) > 1 else 0.0
            elif fn == "scale":
                sx *= nums[0]
                sy *= nums[1] if len(nums) > 1 else nums[0]
    return sx, sy, tx, ty


def apply_xf(point, xf):
    sx, sy, tx, ty = xf
    return (point[0] * sx + tx, point[1] * sy + ty)


def flatten_cubic(p0, p1, p2, p3, steps=16):
    out = []
    for i in range(1, steps + 1):
        t = i / steps
        u = 1.0 - t
        out.append((
            u * u * u * p0[0] + 3 * u * u * t * p1[0] + 3 * u * t * t * p2[0] + t * t * t * p3[0],
            u * u * u * p0[1] + 3 * u * u * t * p1[1] + 3 * u * t * t * p2[1] + t * t * t * p3[1],
        ))
    return out


def flatten_quad(p0, p1, p2, steps=16):
    out = []
    for i in range(1, steps + 1):
        t = i / steps
        u = 1.0 - t
        out.append((
            u * u * p0[0] + 2 * u * t * p1[0] + t * t * p2[0],
            u * u * p0[1] + 2 * u * t * p1[1] + t * t * p2[1],
        ))
    return out


def parse_subpaths(d):
    tokens = TOKEN_RE.findall(d)
    pos = 0
    subpaths = []
    current = []
    cmd = None

    def nums(count):
        nonlocal pos
        values = [float(t) for t in tokens[pos:pos + count]]
        pos += count
        return values

    while pos < len(tokens):
        token = tokens[pos]
        if token.isalpha():
            cmd = token
            pos += 1
        if cmd in ("M", "m"):
            x, y = nums(2)
            if cmd == "m" and current:
                last = current[-1]
                x, y = last[0] + x, last[1] + y
            if current:
                subpaths.append((current, False))
            current = [(x, y)]
            cmd = "L" if cmd == "M" else "l"
        elif cmd in ("L", "l"):
            x, y = nums(2)
            if cmd == "l":
                x += current[-1][0]
                y += current[-1][1]
            current.append((x, y))
        elif cmd in ("H", "h"):
            (x,) = nums(1)
            current.append((x if cmd == "H" else current[-1][0] + x, current[-1][1]))
        elif cmd in ("V", "v"):
            (y,) = nums(1)
            current.append((current[-1][0], y if cmd == "V" else current[-1][1] + y))
        elif cmd in ("Q", "q"):
            x1, y1, x, y = nums(4)
            if cmd == "q":
                px, py = current[-1]
                x1, y1, x, y = px + x1, py + y1, px + x, py + y
            current.extend(flatten_quad(current[-1], (x1, y1), (x, y)))
        elif cmd in ("C", "c"):
            x1, y1, x2, y2, x, y = nums(6)
            if cmd == "c":
                px, py = current[-1]
                x1, y1, x2, y2, x, y = px + x1, py + y1, px + x2, py + y2, px + x, py + y
            current.extend(flatten_cubic(current[-1], (x1, y1), (x2, y2), (x, y)))
        elif cmd in ("Z", "z"):
            subpaths.append((current, True))
            current = []
            cmd = None
        else:
            raise ValueError(f"Unsupported SVG path command {cmd!r}")
    if current:
        subpaths.append((current, False))
    return subpaths


def draw_stroke(target, d, color, width, xf):
    scale_xf = (xf[0] * SS, xf[1] * SS, xf[2] * SS, xf[3] * SS)
    mask = Image.new("L", target.size, 0)
    draw = ImageDraw.Draw(mask)
    sw = max(1, int(round(width * abs(scale_xf[0]))))
    radius = sw / 2.0
    for points, closed in parse_subpaths(d):
        pts = [apply_xf(p, scale_xf) for p in points]
        if closed and len(pts) > 2 and pts[0] != pts[-1]:
            pts.append(pts[0])
        if len(pts) < 2:
            continue
        draw.line(pts, fill=255, width=sw, joint="curve")
        for x, y in pts:
            draw.ellipse((x - radius, y - radius, x + radius, y + radius), fill=255)
    solid = Image.new("RGBA", target.size, color)
    target.paste(solid, (0, 0), mask)


def draw_fill(target, d, color, xf):
    scale_xf = (xf[0] * SS, xf[1] * SS, xf[2] * SS, xf[3] * SS)
    glyph_mask = Image.new("1", target.size, 0)
    for points, _closed in parse_subpaths(d):
        pts = [apply_xf(p, scale_xf) for p in points]
        if len(pts) < 3:
            continue
        contour = Image.new("1", target.size, 0)
        ImageDraw.Draw(contour).polygon(pts, fill=1)
        glyph_mask = ImageChops.logical_xor(glyph_mask, contour)
    solid = Image.new("RGBA", target.size, color)
    target.paste(solid, (0, 0), glyph_mask.convert("L"))


def compose_xf(a, b):
    asx, asy, atx, aty = a
    bsx, bsy, btx, bty = b
    return (asx * bsx, asy * bsy, asx * btx + atx, asy * bty + aty)


def render_svg(path, size):
    root = ET.parse(path).getroot()
    canvas = Image.new("RGBA", (512 * SS, 512 * SS), (0, 0, 0, 0))

    def walk(el, xf, fill_color, stroke_color, stroke_width):
        local = compose_xf(xf, parse_transform(el.attrib.get("transform")))
        if el.tag == f"{SVG_NS}rect":
            rect_color = parse_hex_color(el.attrib.get("fill", "#000000"))
            ImageDraw.Draw(canvas).rectangle((0, 0, canvas.size[0], canvas.size[1]), fill=rect_color)
            return
        fc = el.attrib.get("fill", fill_color)
        sc = el.attrib.get("stroke", stroke_color)
        sw = float(el.attrib.get("stroke-width", stroke_width))
        if el.tag == f"{SVG_NS}path":
            if sc not in (None, "none") and fc in (None, "none"):
                draw_stroke(canvas, el.attrib["d"], parse_hex_color(sc), sw, local)
            elif fc not in (None, "none"):
                draw_fill(canvas, el.attrib["d"], parse_hex_color(fc), local)
            return
        for child in el:
            walk(child, local, fc, sc, sw)

    walk(root, (1.0, 1.0, 0.0, 0.0), None, None, 0.0)
    return canvas.resize((size, size), Image.Resampling.LANCZOS)


def parse_hex_color(value):
    value = value.lstrip("#")
    return (int(value[0:2], 16), int(value[2:4], 16), int(value[4:6], 16), 255)


def make_icon_png(mark):
    bbox = mark.getbbox()
    cropped = mark.crop(bbox)
    side = int(math.ceil(max(cropped.size) * 1.12))
    square = Image.new("RGBA", (side, side), (0, 0, 0, 0))
    square.paste(cropped, ((side - cropped.size[0]) // 2, (side - cropped.size[1]) // 2))
    return square.resize((256, 256), Image.Resampling.LANCZOS)


def png_bytes(image, size):
    buffer = io.BytesIO()
    resized = image if image.size == size else image.resize(size, Image.Resampling.LANCZOS)
    resized.save(buffer, format="PNG", optimize=False, compress_level=9)
    return buffer.getvalue()


def write_ico(path, icon, small_icon):
    entries = []
    images = []
    # Frames up to 48 px come from the small-size mark: the regular
    # mark's strokes drop below one pixel at those sizes.
    frames = [(size, small_icon) for size in (16, 24, 32, 48)]
    frames += [(size, icon) for size in (64, 128, 256)]
    for size, source in frames:
        data = png_bytes(source, (size, size))
        dim = 0 if size == 256 else size
        entries.append(struct.pack("<BBBBHHII", dim, dim, 0, 0, 1, 32, len(data), 0))
        images.append(data)
    offset = 6 + 16 * len(entries)
    header_entries = []
    for entry, data in zip(entries, images):
        item = bytearray(entry)
        struct.pack_into("<I", item, 12, offset)
        header_entries.append(bytes(item))
        offset += len(data)
    path.write_bytes(struct.pack("<HHH", 0, 1, len(entries)) + b"".join(header_entries) + b"".join(images))


def write_icns(path, icon):
    chunks = []
    for kind, pixels in (("ic07", 128), ("ic08", 256), ("ic09", 512), ("ic10", 1024)):
        data = png_bytes(icon, (pixels, pixels))
        kind_bytes = kind.encode("ascii")
        chunks.append(kind_bytes + struct.pack(">I", len(data) + 8) + data)
    body = b"".join(chunks)
    path.write_bytes(b"icns" + struct.pack(">I", len(body) + 8) + body)


def main():
    logo = render_svg(HERE / "fury3d-logo-transparent-on-dark.svg", 512)
    mark = render_svg(HERE / "fury3d-mark-transparent.svg", 1024)
    icon = make_icon_png(mark)
    small_icon = make_icon_png(render_svg(HERE / "fury3d-mark-small.svg", 1024))
    (HERE / "fury3d-logo-splash.png").write_bytes(png_bytes(logo, (512, 512)))
    (HERE / "fury3d-mark-icon.png").write_bytes(png_bytes(icon, (256, 256)))
    for size in (16, 24, 32, 48):
        (HERE / f"fury3d-mark-icon-{size}.png").write_bytes(png_bytes(small_icon, (size, size)))
    write_ico(HERE / "fury3d.ico", icon, small_icon)
    write_icns(HERE / "fury3d.icns", icon)
    print("Generated Fury3D platform branding assets in", HERE)


if __name__ == "__main__":
    main()
