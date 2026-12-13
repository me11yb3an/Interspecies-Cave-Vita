#!/usr/bin/env python3
"""Add the foreground-aligned floor line to a stage pack.

The PC stage art paints the foreground as a continuous floor mass plus
overhanging roots, giant cut-outs and tunnel openings.  The gameplay floor
behind that art should sit exactly 5 pc pixels below the foreground lip, not
below the tall decorative pieces.  For each foreground sheet this tool:

  * starts at the bottom edge and walks up through the contiguous opaque mass
    until the first transparent pixel (the foreground lip),
  * drops everything above that first gap (overhangs/tunnels),
  * keeps a lip only where the authored level has a walkable surface in that
    column, so foreground bumps the player walks behind and tunnel edges do
    not move the floor line,
  * writes the retained lip minus exactly 0.05 world units (5 px at the PC
    100 px/unit scale) into a version-5 pack section.

Usage:
  python tools/foreground_floor.py PACK.udp [PACK.udp ...]

The pack is rewritten in place, preserving the version-4 data.  The runtime
uses the line only where it is close to the authored floor, so platforms,
stands, pits and non-foreground areas keep their existing collision.
"""
import io
import math
import struct
import sys
from pathlib import Path

from PIL import Image

FG_ORDER_MIN = 40000
FG_ORDER_MAX = 50000
FG_FLOOR_OFFSET = 0.05       # 5 px at 100 px/world-unit
SAMPLE_STEP = 0.05
ALPHA_CUTOFF = 8


def read_pack(path):
    d = path.read_bytes()
    if d[:4] != b"UDPK":
        raise SystemExit(f"{path}: bad magic")
    off = 4
    version, ntex = struct.unpack_from("<II", d, off)
    off += 8
    textures = []
    for _ in range(ntex):
        nl = d[off]
        off += 1
        name = d[off:off + nl].decode("utf-8", "replace")
        off += nl
        w, h, blen = struct.unpack_from("<III", d, off)
        off += 12
        blob = d[off:off + blen]
        off += blen
        textures.append((name, w, h, blob))
    nch, = struct.unpack_from("<I", d, off)
    off += 4 + nch * 14
    nclips, = struct.unpack_from("<I", d, off)
    off += 4
    for _ in range(nclips):
        nl = d[off]
        off += 1 + nl
        _fps, _loop, nf = struct.unpack_from("<fII", d, off)
        off += 12 + nf * 12
    nq, = struct.unpack_from("<I", d, off)
    off += 4
    quads = []
    for _ in range(nq):
        vals = struct.unpack_from("<IifffffffffBBBB", d, off)
        off += 48
        quads.append(vals)
    cell, gw, gh, ox, oy, gb = struct.unpack_from("<fIIffI", d, off)
    off += 4 + 8 + 8 + 4
    grid = d[off:off + gb]
    off += gb
    nsp, = struct.unpack_from("<I", d, off)
    off += 4
    spawns = []
    for _ in range(nsp):
        stype, eid, sx, sy, sw, sh = struct.unpack_from("<BHffff", d, off)
        off += 19
        spawns.append((stype, eid, sx, sy, sw, sh))
    bounds = struct.unpack_from("<ffff", d, off)
    off += 16
    nseg, = struct.unpack_from("<I", d, off)
    off += 4
    oneway = [struct.unpack_from("<ffff", d, off + i * 16) for i in range(nseg)]
    off += nseg * 16
    fg = None
    if version >= 5:
        fg_x0, fg_step, nfg = struct.unpack_from("<ffI", d, off)
        off += 12
        values = struct.unpack_from("<" + "f" * nfg, d, off)
        off += nfg * 4
        fg = (fg_x0, fg_step, values)
    covers = []
    if version >= 6:
        ncover, = struct.unpack_from("<I", d, off)
        off += 4
        counts = []
        for _ in range(ncover):
            nvert, = struct.unpack_from("<I", d, off)
            off += 4
            counts.append(nvert)
        for nvert in counts:
            pts = [struct.unpack_from("<ff", d, off + i * 8)
                   for i in range(nvert)]
            off += nvert * 8
            covers.append(pts)
    if off != len(d):
        raise SystemExit(f"{path}: v{version} has {len(d)-off} trailing bytes")
    return dict(version=version, textures=textures, quads=quads,
                cell=cell, gw=gw, gh=gh, ox=ox, oy=oy, grid=grid,
                bounds=bounds, spawns=spawns, oneway=oneway, fg=fg,
                covers=covers, raw=d)


def foreground_lip_rows(blob):
    """Top of the contiguous foreground mass touching the texture bottom.

    A column whose bottom pixel is transparent is a real tunnel/opening; it
    contributes no floor sample, so the line is interpolated across it.
    """
    im = Image.open(io.BytesIO(blob)).convert("RGBA")
    w, h = im.size
    alpha = im.getchannel("A").tobytes()
    rows = [None] * w
    for x in range(w):
        y = h - 1
        if alpha[y * w + x] <= ALPHA_CUTOFF:
            continue
        while y > 0 and alpha[(y - 1) * w + x] > ALPHA_CUTOFF:
            y -= 1
        rows[x] = y
    return w, h, rows


def walkable_tops(stage):
    """Authored walkable surfaces per collision column.

    A foreground lip is only the player's floor when the authored level has a
    walkable surface in that column.  Any other lip is an overhang, a tunnel
    edge or decorative foreground and must not move the floor line.
    """
    cell = stage["cell"]
    gw, gh = stage["gw"], stage["gh"]
    ox, oy = stage["ox"], stage["oy"]
    grid = stage["grid"]
    gy_max = oy + gh * cell
    tops = [[] for _ in range(gw)]

    def solid(gx, gy):
        idx = gy * gw + gx
        return (idx >> 3) < len(grid) and ((grid[idx >> 3] >> (idx & 7)) & 1)

    for gx in range(gw):
        for gy in range(gh):
            if not solid(gx, gy):
                continue
            if gy > 0 and solid(gx, gy - 1):
                continue  # interior of a solid mass, not a surface
            tops[gx].append(gy_max - gy * cell)

    for ax, ay, bx, by in stage["oneway"]:
        lo, hi = min(ax, bx), max(ax, bx)
        for gx in range(gw):
            x = ox + (gx + 0.5) * cell
            if x < lo or x > hi:
                continue
            top = ay if abs(bx - ax) < 1e-6 else ay + (by - ay) * (x - ax) / (bx - ax)
            if abs(bx - ax) < 1e-6:
                top = max(ay, by)
            tops[gx].append(top)
    return tops, ox, cell, gw


def build_floor(stage):
    # Sample on the same 0.05 grid that is stored in the pack.  Sampling at
    # 0.02 and nearest-resampling later left a few stored samples one step
    # below their actual foreground lip.
    dense_step = SAMPLE_STEP
    xs = [q[2] - q[4] / 2 for q in stage["quads"]
          if FG_ORDER_MIN <= q[1] < FG_ORDER_MAX]
    xe = [q[2] + q[4] / 2 for q in stage["quads"]
          if FG_ORDER_MIN <= q[1] < FG_ORDER_MAX]
    if not xs:
        return None
    x0 = math.floor(min(xs) / dense_step) * dense_step
    x1 = math.ceil(max(xe) / dense_step) * dense_step
    n = int(round((x1 - x0) / dense_step)) + 1
    prof = [None] * n
    lip_cache = {}

    # SortingOrder is the PC draw order: later (higher) sheets cover earlier.
    for tex_i, order, cx, cy, w, h, ang, u0, v0, u1, v1, *_rest in sorted(
            stage["quads"], key=lambda q: q[1]):
        if not (FG_ORDER_MIN <= order < FG_ORDER_MAX):
            continue
        if abs(ang) > 1e-4 or w <= 0 or h <= 0:
            continue
        if tex_i < 0 or tex_i >= len(stage["textures"]):
            continue
        if tex_i not in lip_cache:
            lip_cache[tex_i] = foreground_lip_rows(stage["textures"][tex_i][3])
        tw, th, rows = lip_cache[tex_i]
        if tw <= 0 or th <= 0:
            continue
        for i in range(n):
            wx = x0 + i * dense_step
            if wx < cx - w / 2 or wx >= cx + w / 2:
                continue
            u = (wx - (cx - w / 2)) / w
            px = int((u0 + u * (u1 - u0)) * tw)
            if px < 0 or px >= tw or rows[px] is None:
                continue
            v = (v0 + ((rows[px] + 0.5) / th) * (v1 - v0))
            prof[i] = (cy + h / 2) - v * h

    # Keep only lips that belong to a column with an authored walkable floor.
    # The allowed band covers the lip sitting slightly above or below the
    # authored surface; a decorative bump is much higher, a tunnel lip much
    # lower.  Retained samples keep the lip exactly, so subtracting 0.05 is
    # truly five pixels below the foreground everywhere the line exists.
    tops, ox, cell, gw = walkable_tops(stage)
    smooth = [None] * n
    for i, lip in enumerate(prof):
        if lip is None:
            continue
        wx = x0 + i * dense_step
        gx = int(math.floor((wx - ox) / cell))
        if gx < 0 or gx >= gw:
            continue
        if any(f - 0.85 <= lip <= f + 0.20 for f in tops[gx]):
            smooth[i] = lip

    # Fill short tunnel gaps from the nearest valid both sides, but leave the
    # ends and genuinely open areas as no-floor.
    valid = [i for i, v in enumerate(smooth) if v is not None]
    if not valid:
        return None
    filled = list(smooth)
    for a, b in zip(valid, valid[1:]):
        gap = b - a
        if gap <= 1:
            continue
        max_gap = int(round(3.0 / dense_step))
        if gap > max_gap:
            continue
        for i in range(a + 1, b):
            t = (i - a) / float(b - a)
            filled[i] = filled[a] + (filled[b] - filled[a]) * t

    # Resample to the compact pack grid.
    first = int(math.floor(x0 / SAMPLE_STEP)) * SAMPLE_STEP
    last = int(math.ceil(x1 / SAMPLE_STEP)) * SAMPLE_STEP
    count = int(round((last - first) / SAMPLE_STEP)) + 1
    out = []
    retained = 0
    for i in range(count):
        wx = first + i * SAMPLE_STEP
        j = int(round((wx - x0) / dense_step))
        val = filled[j] if 0 <= j < n else None
        if val is not None:
            retained += 1
        out.append(val - FG_FLOOR_OFFSET if val is not None else -10000.0)
    if retained:
        print(f"    retained {retained} foreground-floor samples")
    return first, count, out


def write_pack(path, stage, floor):
    first, count, values = floor
    data = bytearray(stage["raw"])
    struct.pack_into("<I", data, 4, 6)
    data += struct.pack("<ffI", first, SAMPLE_STEP, count)
    data += struct.pack("<" + "f" * count, *values)
    covers = stage.get("covers", [])
    data += struct.pack("<I", len(covers))
    for path_pts in covers:
        data += struct.pack("<I", len(path_pts))
    for path_pts in covers:
        for x, y in path_pts:
            data += struct.pack("<ff", x, y)
    path.write_bytes(data)


def main():
    if len(sys.argv) < 2:
        raise SystemExit(__doc__)
    for arg in sys.argv[1:]:
        path = Path(arg)
        st = read_pack(path)
        if st["version"] >= 6:
            print(f"{path}: already v{st['version']}, skipped")
            continue
        floor = build_floor(st)
        if floor is None:
            print(f"{path}: no foreground sheets, not upgraded")
            continue
        first, count, values = floor
        write_pack(path, st, floor)
        valid = [v for v in values if v > -1000]
        print(f"{path}: v5 foreground floor x0={first:.2f} n={count} "
              f"y=[{min(valid):.3f},{max(valid):.3f}]")


if __name__ == "__main__":
    main()
