#!/usr/bin/env python3
"""Generates a crisp multi-resolution Windows .ico file for Key4Blocker."""
import os
import struct
import zlib
import math


def make_png(width, height, rgba_bytes):
    """Encode raw RGBA bytes into a valid PNG image."""
    raw = bytearray()
    stride = width * 4
    for y in range(height):
        raw.append(0)  # filter type 0 (None)
        raw.extend(rgba_bytes[y * stride : (y + 1) * stride])

    def chunk(tag, data):
        crc = zlib.crc32(tag + data) & 0xFFFFFFFF
        return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", crc)

    ihdr = struct.pack(">IIBBBBB", width, height, 8, 6, 0, 0, 0)
    png = b"\x89PNG\r\n\x1a\n"
    png += chunk(b"IHDR", ihdr)
    png += chunk(b"IDAT", zlib.compress(bytes(raw), 9))
    png += chunk(b"IEND", b"")
    return png


def blend(dst, src):
    """Alpha-blend src (r,g,b,a 0..255) over dst (r,g,b,a 0..255)."""
    sa = src[3] / 255.0
    da = dst[3] / 255.0
    oa = sa + da * (1.0 - sa)
    if oa <= 0.0:
        return (0, 0, 0, 0)
    r = (src[0] * sa + dst[0] * da * (1.0 - sa)) / oa
    g = (src[1] * sa + dst[1] * da * (1.0 - sa)) / oa
    b = (src[2] * sa + dst[2] * da * (1.0 - sa)) / oa
    return (int(round(r)), int(round(g)), int(round(b)), int(round(oa * 255.0)))


def rounded_rect_sdf(px, py, x0, y0, x1, y1, r):
    cx = (x0 + x1) * 0.5
    cy = (y0 + y1) * 0.5
    hx = (x1 - x0) * 0.5 - r
    hy = (y1 - y0) * 0.5 - r
    dx = abs(px - cx) - hx
    dy = abs(py - cy) - hy
    return math.hypot(max(dx, 0.0), max(dy, 0.0)) + min(max(dx, dy), 0.0) - r


def seg_dist(px, py, x1, y1, x2, y2):
    vx, vy = x2 - x1, y2 - y1
    wx, wy = px - x1, py - y1
    c1 = vx * wx + vy * wy
    if c1 <= 0:
        return math.hypot(px - x1, py - y1)
    c2 = vx * vx + vy * vy
    if c2 <= c1:
        return math.hypot(px - x2, py - y2)
    t = c1 / c2
    return math.hypot(px - (x1 + t * vx), py - (y1 + t * vy))


def render_icon(size, active=True):
    """Render a clean Windows 11-style keycap '4' with a slash/block indicator."""
    buf = bytearray(size * size * 4)
    # Supersample 2x2 for crisp anti-aliasing
    samples = [(-0.25, -0.25), (0.25, -0.25), (-0.25, 0.25), (0.25, 0.25)]

    # Colors
    if active:
        top_col = (24, 100, 210)
        bot_col = (14, 68, 160)
        border_col = (10, 48, 120)
        badge_col = (220, 48, 48)
    else:
        top_col = (110, 118, 130)
        bot_col = (78, 84, 94)
        border_col = (55, 60, 68)
        badge_col = (150, 155, 162)

    for y in range(size):
        for x in range(size):
            ar = ag = ab = aa = 0.0
            for ox, oy in samples:
                u = (x + 0.5 + ox) / size
                v = (y + 0.5 + oy) / size

                col = (0, 0, 0, 0)

                # Keycap outer body
                d_key = rounded_rect_sdf(u, v, 0.06, 0.06, 0.94, 0.94, 0.18)
                if d_key <= 0.0:
                    t = max(0.0, min(1.0, (v - 0.06) / 0.88))
                    r = int(top_col[0] * (1 - t) + bot_col[0] * t)
                    g = int(top_col[1] * (1 - t) + bot_col[1] * t)
                    b = int(top_col[2] * (1 - t) + bot_col[2] * t)
                    if d_key > -0.045:
                        r, g, b = border_col
                    col = (r, g, b, 255)

                    # Subtle top highlight
                    d_hi = rounded_rect_sdf(u, v, 0.11, 0.10, 0.89, 0.86, 0.13)
                    if d_hi <= 0.0 and v < 0.22:
                        col = blend(col, (255, 255, 255, 32))

                # Draw bold digit "4" in white
                stroke = 0.065
                d_diag = seg_dist(u, v, 0.54, 0.23, 0.27, 0.58)
                d_horiz = seg_dist(u, v, 0.26, 0.58, 0.72, 0.58)
                d_vert = seg_dist(u, v, 0.55, 0.23, 0.55, 0.77)
                if min(d_diag, d_horiz, d_vert) <= stroke:
                    col = blend(col, (255, 255, 255, 255))

                # Red prohibition circle + slash badge in bottom-right corner
                bx, by, br = 0.74, 0.74, 0.21
                dist_b = math.hypot(u - bx, v - by)
                if dist_b <= br + 0.035:
                    # White halo ring
                    col = blend(col, (255, 255, 255, 240))
                if dist_b <= br:
                    col = blend(col, (badge_col[0], badge_col[1], badge_col[2], 255))
                    # Diagonal white slash inside badge
                    d_slash = seg_dist(
                        u, v, bx - br * 0.55, by - br * 0.55, bx + br * 0.55, by + br * 0.55
                    )
                    if d_slash <= 0.038:
                        col = blend(col, (255, 255, 255, 255))

                ar += col[0]
                ag += col[1]
                ab += col[2]
                aa += col[3]

            idx = (y * size + x) * 4
            buf[idx] = int(round(ar / 4.0))
            buf[idx + 1] = int(round(ag / 4.0))
            buf[idx + 2] = int(round(ab / 4.0))
            buf[idx + 3] = int(round(aa / 4.0))

    return make_png(size, size, bytes(buf))


def write_ico(path, active=True):
    sizes = [16, 24, 32, 48, 256]
    images = [(s, render_icon(s, active=active)) for s in sizes]

    header = struct.pack("<HHH", 0, 1, len(images))
    entries = bytearray()
    offset = 6 + 16 * len(images)
    payload = bytearray()

    for s, png in images:
        w = 0 if s == 256 else s
        h = 0 if s == 256 else s
        entries.extend(struct.pack("<BBBBHHII", w, h, 0, 0, 1, 32, len(png), offset))
        payload.extend(png)
        offset += len(png)

    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "wb") as f:
        f.write(header)
        f.write(entries)
        f.write(payload)


if __name__ == "__main__":
    out_dir = os.path.join(os.path.dirname(__file__), "..", "res")
    write_ico(os.path.join(out_dir, "app_active.ico"), active=True)
    write_ico(os.path.join(out_dir, "app_paused.ico"), active=False)
    print("Generated app_active.ico and app_paused.ico")
