#!/usr/bin/env python3
"""Sanity-check a generated Udonge Vita stage pack and dump a collision preview."""
import argparse
import struct
import sys
from pathlib import Path

try:
    from PIL import Image
except ImportError:
    sys.exit("Pillow required")
try:
    import UnityPy  # noqa: F401
except ImportError:
    pass


def read_pack(path):
    d = Path(path).read_bytes()
    if d[:4] != b"UDPK":
        raise SystemExit("bad magic")
    off = 4
    ver, = struct.unpack_from("<I", d, off); off += 4
    ntex, = struct.unpack_from("<I", d, off); off += 4
    textures = []
    for _ in range(ntex):
        nl = d[off]; off += 1
        name = d[off:off + nl].decode("utf-8", "replace"); off += nl
        w, h = struct.unpack_from("<II", d, off); off += 8
        blen, = struct.unpack_from("<I", d, off); off += 4
        blob = d[off:off + blen]; off += blen
        textures.append((name, w, h, blob))
    nch, = struct.unpack_from("<I", d, off); off += 4
    chars = []
    for _ in range(nch):
        cid, ctex, cw, chh = struct.unpack_from("<Hiff", d, off); off += 2 + 4 + 8
        chars.append((cid, ctex, cw, chh))
    ncl, = struct.unpack_from("<I", d, off); off += 4
    clips = []
    for _ in range(ncl):
        nl = d[off]; off += 1 + nl
        fps, loop, nfr = struct.unpack_from("<fII", d, off); off += 12
        frames = []
        for _ in range(nfr):
            tex, fw, fh = struct.unpack_from("<Iff", d, off); off += 12
            frames.append((tex, fw, fh))
        clips.append((fps, loop, frames))
    nq, = struct.unpack_from("<I", d, off); off += 4
    quads = []
    for _ in range(nq):
        tex, order, cx, cy, w, h, ang, u0, v0, u1, v1, r, g, b, a = struct.unpack_from(
            "<Ii fffffffff BBBB", d, off)
        off += 4 + 4 + 36 + 4
        quads.append((tex, order, cx, cy, w, h, ang, r, g, b, a))
    cell, gw, gh, ox, oy, blen = struct.unpack_from("<f II ff I", d, off); off += 4 + 8 + 8 + 4
    grid = d[off:off + blen]; off += blen
    nsp, = struct.unpack_from("<I", d, off); off += 4
    spawns = []
    for _ in range(nsp):
        # v4/v6 spawns carry the full authored box after x/y.
        t, eid, x, y, sw, sh = struct.unpack_from("<BHffff", d, off)
        off += 1 + 2 + 16
        spawns.append((t, eid, x, y, sw, sh))
    bounds = struct.unpack_from("<ffff", d, off); off += 16
    oneway = []
    if ver >= 4:
        nseg, = struct.unpack_from("<I", d, off); off += 4
        for _ in range(nseg):
            oneway.append(struct.unpack_from("<ffff", d, off)); off += 16
    if ver >= 5:
        off += 8
        nfg, = struct.unpack_from("<I", d, off); off += 4
        off += nfg * 4
    ncover = 0
    if ver >= 6:
        ncover, = struct.unpack_from("<I", d, off); off += 4
        counts = []
        for _ in range(ncover):
            nvert, = struct.unpack_from("<I", d, off); off += 4
            counts.append(nvert)
        off += sum(counts) * 8
    return dict(ver=ver, textures=textures, chars=chars, clips=clips,
                quads=quads, cell=cell, gw=gw, gh=gh, ox=ox, oy=oy, grid=grid,
                spawns=spawns, bounds=bounds, oneway=oneway, ncover=ncover)


def solid(p, x, y):
    gx = int((x - p["ox"]) / p["cell"])
    gy = int((p["gy_max"] - y) / p["cell"])
    if gx < 0 or gy < 0 or gx >= p["gw"] or gy >= p["gh"]:
        return False
    idx = gy * p["gw"] + gx
    return bool(p["grid"][idx >> 3] & (1 << (idx & 7)))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("pack")
    ap.add_argument("--preview", default=None)
    args = ap.parse_args()
    p = read_pack(args.pack)
    # grid is stored top row first in image space, but world y grows up; oy is the
    # bottom edge of the grid.
    p["gy_max"] = p["oy"] + p["gh"] * p["cell"]
    print(f"{args.pack}: v{p['ver']} {len(p['textures'])} textures, {len(p['chars'])} chars, "
          f"{len(p['clips'])} clips, {len(p['quads'])} quads, {len(p['spawns'])} spawns, "
          f"{len(p['oneway'])} oneway, {p['ncover']} covers, "
          f"grid {p['gw']}x{p['gh']} cell {p['cell']} origin ({p['ox']:.1f},{p['oy']:.1f})")
    print(f"  bounds {tuple(round(v, 2) for v in p['bounds'])}")
    for t, eid, x, y, sw, sh in p["spawns"][:8]:
        below = [y - i * 0.05 for i in range(80)]
        ground = next((yy for yy in below if solid(p, x, yy)), None)
        print(f"  spawn type={t} id={eid} at ({x:.2f},{y:.2f}) "
              f"box={sw:.2f}x{sh:.2f} "
              f"ground={'%.2f' % ground if ground is not None else 'NONE'}")
    if args.preview:
        img = Image.new("RGB", (p["gw"], p["gh"]), (16, 16, 24))
        px = img.load()
        for yy in range(p["gh"]):
            row = yy * p["gw"]
            for xx in range(p["gw"]):
                idx = row + xx
                if p["grid"][idx >> 3] & (1 << (idx & 7)):
                    px[xx, yy] = (220, 220, 220)
        for t, eid, x, y, sw, sh in p["spawns"]:
            gx = int((x - p["ox"]) / p["cell"])
            gy = int((p["gy_max"] - y) / p["cell"])
            for dy in range(-3, 3):
                for dx in range(-3, 3):
                    if 0 <= gx + dx < p["gw"] and 0 <= gy + dy < p["gh"]:
                        px[gx + dx, gy + dy] = (255, 60, 60) if t == 0 else (60, 255, 60)
        img.save(args.preview)
        print("  preview ->", args.preview)


if __name__ == "__main__":
    main()
