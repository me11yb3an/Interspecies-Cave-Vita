#!/usr/bin/env python3
"""Retired Stage-2 bulb-atlas helper.

The PC level5 scene has 86 small white Light2D point lights under
``マップ用ライト``.  The yellow bulb clusters are already part of the authored
stage art.  An earlier port baked crops of that same art into an overlay at
order 60000+, which drew every bulb twice, clipped the 72 px crops and made
the bulbs vanish under the player light.

The runtime now draws the stage once and adds only the 86 authored map lights.
``add_to_pack`` removes the old atlas/quads from an existing pack so a rebuild
or a hand-run cleanup leaves no stale copy behind.
"""
from __future__ import annotations

import io
import struct
import sys
from pathlib import Path

from PIL import Image

# Pack layout written by tools/udonge_pack.py.
QUAD_STRUCT = "<Ii fffffffff BBBB"
TILE_PX = 72
CELL_PX = 80
COLS = 8
LIGHT_TEXTURE = "stage2_bulb_light"
LIGHT_ORDER_BASE = 60000


def _parse_pack(path: Path):
    d = path.read_bytes()
    magic = d[:4]
    o = 4
    version, = struct.unpack_from("<I", d, o); o += 4
    ntex, = struct.unpack_from("<I", d, o); o += 4
    textures = []
    for _ in range(ntex):
        nl = d[o]; o += 1
        name = d[o:o + nl].decode("utf-8", "replace"); o += nl
        w, h, blen = struct.unpack_from("<III", d, o); o += 12
        blob = d[o:o + blen]; o += blen
        textures.append((name, w, h, blob))
    nch, = struct.unpack_from("<I", d, o); o += 4
    chars = d[o:o + nch * 14]; o += nch * 14
    nclips, = struct.unpack_from("<I", d, o); o += 4
    clips = []
    for _ in range(nclips):
        nl = d[o]; o += 1
        name = d[o:o + nl].decode("utf-8", "replace"); o += nl
        fps, loop, nf = struct.unpack_from("<fII", d, o); o += 12
        frames = d[o:o + nf * 12]; o += nf * 12
        clips.append((name, fps, loop, frames))
    nq, = struct.unpack_from("<I", d, o); o += 4
    quads = []
    for _ in range(nq):
        q = list(struct.unpack_from(QUAD_STRUCT, d, o)); o += 48
        quads.append(q)
    tail = d[o:]
    return magic, version, textures, chars, clips, quads, tail


def _write_pack(path: Path, magic, version, textures, chars, clips, quads, tail):
    with open(path, "wb") as f:
        f.write(magic)
        f.write(struct.pack("<I", version))
        f.write(struct.pack("<I", len(textures)))
        for name, w, h, blob in textures:
            nb = name.encode("utf-8")[:63]
            f.write(struct.pack("<B", len(nb)))
            f.write(nb)
            f.write(struct.pack("<III", w, h, len(blob)))
            f.write(blob)
        f.write(struct.pack("<I", len(chars) // 14))
        f.write(chars)
        f.write(struct.pack("<I", len(clips)))
        for name, fps, loop, frames in clips:
            nb = name.encode("utf-8")[:39]
            f.write(struct.pack("<B", len(nb)))
            f.write(nb)
            f.write(struct.pack("<fII", fps, loop, len(frames) // 12))
            f.write(frames)
        f.write(struct.pack("<I", len(quads)))
        for q in quads:
            f.write(struct.pack(QUAD_STRUCT, *q))
        f.write(tail)


def _extract_lights(env, data_dir: str):
    """Return (x, y) world points for level5's 86 small map lights."""
    import UnityPy  # noqa: F401  (env is already loaded by the caller)
    from UnityPy.helpers.TypeTreeGenerator import TypeTreeGenerator
    from UnityPy.helpers.TypeTreeNode import TypeTreeNode

    scripts = {}
    for o in env.objects:
        if o.type.name == "MonoScript":
            try:
                ms = o.read()
                scripts[o.path_id] = (ms.m_ClassName, ms.m_Namespace,
                                      ms.m_AssemblyName)
            except Exception:
                pass

    ttg = TypeTreeGenerator("2021.3.31f1")
    for dll in ("mscorlib.dll", "System.dll", "netstandard.dll",
                "UnityEngine.CoreModule.dll",
                "Unity.RenderPipelines.Core.Runtime.dll",
                "Unity.RenderPipelines.Universal.Runtime.dll",
                "Assembly-CSharp.dll"):
        p = Path(data_dir) / "Managed" / dll
        if p.is_file():
            try:
                ttg.load_dll(p.read_bytes())
            except Exception:
                pass

    by_id = {o.path_id: o for o in env.objects
             if o.assets_file.name == "level5"}
    trans = {}
    for o in env.objects:
        if o.type.name == "Transform" and o.assets_file.name == "level5":
            try:
                trans[o.path_id] = o.read()
            except Exception:
                pass

    def world(pid, depth=0):
        t = trans.get(pid)
        if t is None or depth > 32:
            return 0.0, 0.0, 1.0, 1.0
        lp = t.m_LocalPosition
        ls = t.m_LocalScale
        if t.m_Father:
            px, py, psx, psy = world(t.m_Father.path_id, depth + 1)
        else:
            px = py = 0.0
            psx = psy = 1.0
        return (px + lp.x * psx, py + lp.y * psy,
                psx * ls.x, psy * ls.y)

    lights = []
    for o in env.objects:
        if o.type.name != "MonoBehaviour" or o.assets_file.name != "level5":
            continue
        raw = o.get_raw_data()
        if len(raw) < 32:
            continue
        spid = struct.unpack_from("<q", raw, 20)[0]
        cls, ns, asm = scripts.get(spid, ("", "", ""))
        if cls != "Light2D":
            continue
        try:
            api = ttg.get_nodes(asm, ns + "." + cls)
            nodes = TypeTreeNode.from_list([
                TypeTreeNode(n.m_Level, n.m_Type, n.m_Name, 0, 0,
                             m_MetaFlag=n.m_MetaFlag) for n in api])
            d = o.read_typetree(nodes)
        except Exception:
            continue
        outer = float(d.get("m_PointLightOuterRadius", 0.0) or 0.0)
        inner = float(d.get("m_PointLightInnerRadius", 0.0) or 0.0)
        if int(d.get("m_LightType", 0) or 0) != 3:
            continue
        if not (0.30 <= outer <= 0.36 and inner <= 0.01):
            continue
        go_ref = d.get("m_GameObject", {})
        go = by_id.get(go_ref.get("m_PathID", 0))
        if not go:
            continue
        g = go.read()
        if not getattr(g, "m_IsActive", 1):
            continue
        tpid = 0
        for comp in g.m_Component:
            if comp.component.type.name == "Transform":
                tpid = comp.component.path_id
                break
        if not tpid:
            continue
        x, y, _sx, _sy = world(tpid)
        if -25.0 <= x <= 114.0 and -20.0 <= y <= 10.0:
            lights.append((x, y))
    lights.sort(key=lambda p: (p[0], p[1]))
    return lights


def _render_crops(quads, textures, lights):
    decoded = []

    def tex(i):
        while len(decoded) <= i:
            decoded.append(None)
        if decoded[i] is None:
            decoded[i] = Image.open(io.BytesIO(textures[i][3])).convert("RGBA")
        return decoded[i]

    tiles = []
    for wx, wy in lights:
        x0 = wx * 100.0 - TILE_PX / 2.0
        y0 = -wy * 100.0 - TILE_PX / 2.0
        img = Image.new("RGBA", (TILE_PX, TILE_PX), (0, 0, 0, 0))
        for q in sorted(quads, key=lambda q: q[1]):
            tex_i, order, cx, cy, w, h, ang, u0, v0, u1, v1, r, g, b, a = q
            if order <= -10000 or a == 0 or tex_i < 0 or tex_i >= len(textures):
                continue
            if ang:
                # No authored Stage-2 world quad is rotated.  Skip one if a
                # future bank introduces it rather than baking a wrong crop.
                continue
            src = tex(tex_i)
            tw, th = src.size
            box = (int(round(u0 * tw)), int(round((1 - v1) * th)),
                   int(round(u1 * tw)), int(round((1 - v0) * th)))
            tile = src.crop(box)
            qw = max(1, int(round(w * 100)))
            qh = max(1, int(round(h * 100)))
            if tile.size != (qw, qh):
                tile = tile.resize((qw, qh), Image.NEAREST)
            qx = cx * 100.0 - qw / 2.0
            qy = -cy * 100.0 - qh / 2.0
            l = max(x0, qx)
            t = max(y0, qy)
            rgt = min(x0 + TILE_PX, qx + qw)
            bot = min(y0 + TILE_PX, qy + qh)
            if l >= rgt or t >= bot:
                continue
            part = tile.crop((int(round(l - qx)), int(round(t - qy)),
                              int(round(rgt - qx)), int(round(bot - qy))))
            if r != 255 or g != 255 or b != 255 or a != 255:
                px = part.load()
                for yy in range(part.height):
                    for xx in range(part.width):
                        pr, pg, pb, pa = px[xx, yy]
                        px[xx, yy] = (pr * r // 255, pg * g // 255,
                                      pb * b // 255, pa * a // 255)
            img.alpha_composite(part, (int(round(l - x0)), int(round(t - y0))))

        # The PC frame keeps the floor around a bulb dark; only the warm bulb
        # and its baked glow read.  A full 0.33-unit light disc would paint a
        # large purple pool that the reference does not have.  Keep warm pixels
        # near the authored light centre and fade them over a tight halo.
        px = img.load()
        mask = Image.new("L", (TILE_PX, TILE_PX), 0)
        mp = mask.load()
        c = TILE_PX / 2.0
        # A map light can sit on a beige foreground lip with no bulb at all.
        # Require a bright yellow/white core near the centre before keeping
        # the tile; this drops those lights instead of painting a beige blob.
        has_core = False
        for yy in range(int(c - 10), int(c + 10)):
            for xx in range(int(c - 10), int(c + 10)):
                r, g, b, a = px[xx, yy]
                if a < 32:
                    continue
                if ((r > 220 and g > 190 and b < 175) or
                        (r > 240 and g > 240 and b > 240)):
                    has_core = True
                    break
            if has_core:
                break
        if not has_core:
            tiles.append(Image.new("RGBA", (TILE_PX, TILE_PX), (0, 0, 0, 0)))
            continue
        yellow_px = [[False] * TILE_PX for _ in range(TILE_PX)]
        for yy in range(TILE_PX):
            for xx in range(TILE_PX):
                r, g, b, a = px[xx, yy]
                if a >= 16 and r > 150 and g > 120 and b < 170 and r >= g * 0.90:
                    yellow_px[yy][xx] = True
        for yy in range(TILE_PX):
            for xx in range(TILE_PX):
                dx = (xx + 0.5) - c
                dy = (yy + 0.5) - c
                d = (dx * dx + dy * dy) ** 0.5
                if d > 22.0:
                    continue
                r, g, b, a = px[xx, yy]
                if a < 16:
                    continue
                # Yellow/white bulb art.  Purple floor, grey webs and the
                # pale beige foreground lip fail this test; the bulb's white
                # core still passes it.  The tight radius keeps a neighbouring
                # bulb out of this light's tile.
                yellow = (r > 150 and g > 120 and b < 170 and r >= g * 0.90)
                white = (r > 235 and g > 235 and b > 235)
                if white and not yellow:
                    # A white spider web can cross a map light.  Keep only a
                    # white core that touches the bulb's yellow body.
                    near_yellow = False
                    for oy in range(max(0, yy - 3), min(TILE_PX, yy + 4)):
                        for ox in range(max(0, xx - 3), min(TILE_PX, xx + 4)):
                            if yellow_px[oy][ox]:
                                near_yellow = True
                                break
                        if near_yellow:
                            break
                    if not near_yellow:
                        continue
                if not (yellow or white):
                    continue
                if d <= 12.0:
                    v = 1.0
                else:
                    v = (22.0 - d) / 10.0
                mp[xx, yy] = min(255, int(round(a * v)))
        img.putalpha(mask)

        # The PC frame's 0.33-unit white point light spills a soft pale-purple
        # halo onto the floor around each bulb.  The atlas keeps only the bulb
        # pixels, so the bulbs read as hard cut-outs.  Composite the halo under
        # the authored bulb art; the normal-alpha runtime pass then gives the
        # same soft glow as the PC light without painting a large floor disc.
        glow = Image.new("RGBA", (TILE_PX, TILE_PX), (0, 0, 0, 0))
        gp = glow.load()
        for yy in range(TILE_PX):
            for xx in range(TILE_PX):
                d = ((xx + 0.5 - c) ** 2 + (yy + 0.5 - c) ** 2) ** 0.5
                if d >= 33.0:
                    continue
                f = 1.0 - d / 33.0
                a = int(round(0.55 * 255.0 * f ** 1.3))
                if a <= 0:
                    continue
                gp[xx, yy] = (255, 242, 255, a)
        glow.alpha_composite(img)
        img = glow
        tiles.append(img)
    return tiles


def add_to_pack(pack_path: str, data_dir: str, env=None,
                write_evidence: bool = False) -> int:
    """Remove the retired baked-bulb overlay from a stage pack."""
    path = Path(pack_path)
    magic, version, textures, chars, clips, quads, tail = _parse_pack(path)
    tex_index = -1
    for i, t in enumerate(textures):
        if t[0] == LIGHT_TEXTURE:
            tex_index = i
            break
    high = [q for q in quads if q[1] >= LIGHT_ORDER_BASE]
    if tex_index < 0:
        if high:
            raise RuntimeError("high-order quads without the bulb atlas")
        print("  stage2 bulbs: no baked atlas present")
        return 0
    if any(q[1] < LIGHT_ORDER_BASE and q[0] == tex_index for q in quads):
        raise RuntimeError("bulb texture is used by non-bulb quads")
    if any(q[0] != tex_index for q in high):
        raise RuntimeError("non-bulb quads use the retired bulb order")
    textures.pop(tex_index)
    kept = []
    for q in quads:
        if q[0] == tex_index and q[1] >= LIGHT_ORDER_BASE:
            continue
        if q[0] > tex_index:
            q = list(q)
            q[0] -= 1
        kept.append(q)
    _write_pack(path, magic, version, textures, chars, clips, kept, tail)
    print(f"  stage2 bulbs: removed {len(quads) - len(kept)} baked quads"
          f" and atlas texture={tex_index}")
    return len(quads) - len(kept)


if __name__ == "__main__":
    import argparse

    ap = argparse.ArgumentParser()
    ap.add_argument("--pack", default="dist/Interspecies Cave/stages/stage2.udp")
    args = ap.parse_args()
    add_to_pack(args.pack, "", None)
