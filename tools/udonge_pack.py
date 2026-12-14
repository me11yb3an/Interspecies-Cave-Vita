#!/usr/bin/env python3
"""
udonge_pack - Udonge in Interspecies Cave -> PS Vita data pack converter.

Runs on the player's PC against their own Steam installation. It never
downloads anything and never writes the game's original files anywhere except
the derived pack it builds for the PS Vita build.

Usage:
    python tools/udonge_pack.py --game "C:/Program Files (x86)/Steam/steamapps/common/UdonGame" --out "Interspecies Cave"
    python tools/udonge_pack.py --game "D:/SteamLibrary/steamapps/common/UdonGame" --out "Interspecies Cave" --raw

`--game` accepts the Steam game folder, its `UdonGame_Data`, or a Steam library
folder to search.  `--raw` keeps every authored stage pixel instead of fitting
stages into the Vita texture budget; the always-resident actor bank stays fitted
(`--actor-vram-mb`), and a folder over 2 GiB fails the build (`--max-gb`).

The output folder is what gets copied to ux0:/data/Interspecies Cave/ on the Vita.
"""
from __future__ import annotations

import argparse
import json
import math
import os
import re
import struct
import subprocess
import sys
import io
import shutil
import time
from dataclasses import dataclass, field
from pathlib import Path

try:
    import UnityPy
except ImportError:
    sys.exit("UnityPy is missing. Run: pip install -r tools/requirements.txt")

try:
    from PIL import Image
    from PIL import ImageDraw
except ImportError:
    sys.exit("Pillow is missing. Run: pip install -r tools/requirements.txt")

try:
    from UnityPy.helpers.TypeTreeGenerator import TypeTreeGenerator
    from UnityPy.helpers.TypeTreeNode import TypeTreeNode
    HAVE_TYPETREE = True
except ImportError:
    HAVE_TYPETREE = False

MAGIC = b"UDPK"
VERSION = 4
MAX_TEXTURE = 2048          # VitaGPU / SGX543 safe texture limit
PPU_FALLBACK = 100.0

# Every polygon, box and one-way edge the Vita build collides with comes from
# the PC scene's authored Ground_Hit / Top_Hit / platform colliders.  No
# stage-specific collision is synthesized here.

STAGES = [
    ("stage1", "Stage 1", "level3", False),
    ("stage2", "Stage 2", "level5", False),
    ("stage3", "Stage 3", "level7", False),
    ("boss1", "Boss 1", "level4", True),
    ("boss2", "Boss 2", "level6", True),
    ("boss3", "Boss 3", "level8", True),
]

# Fallback mapping used when a prefab name does not carry an enemy id.
NAME_TO_ENEMY = [
    ("Boss1", 4), ("Boss2", 12), ("Boss3", 14),
    ("PenisEnemy", 7), ("Enemy7Core", 71), ("Enemy7", 7),
    ("Enemy8", 8), ("Enemy5", 5), ("Enemy3", 3), ("Enemy2", 2), ("Enemy1", 1),
    ("EmWhiteMon", 10), ("EmRedSlime", 9),
    # Stage 2 uses Japanese prefab names for its spiders and web barriers.
    ("蜘蛛の巣", 15), ("雑魚スパイダー", 11), ("蜘蛛", 11),
]
ENEMY_PREFIXES = ("Enemy", "Boss", "PenisEnemy", "EmWhiteMon", "EmRedSlime",
                  "蜘蛛の巣", "雑魚スパイダー", "蜘蛛", "Player")
BOSS_IDS = (4, 12, 14)
BOSS_SPRITES = {4: "boss_1", 12: "boss_2", 14: "boss_3"}
BOSS_MARKERS = {4: "Boss1", 12: "◆BossView◆", 14: "BossInPostion"}
MAX_STAGE_TEXTURE_BYTES = 68 * 1024 * 1024
# Stage 2's authored backdrops only reach a useful size above the Stage-1/3
# cap.  A physical-Vita test (2026-12-08) loaded the 128 MiB fit three
# times with the native e9/e10/e11 banks and both native projectile banks;
# a 136 MiB fit was not stable, and the native 136.1 MiB pack could not reload
# the effect sheets.  Stage 3's native stage art is 87.8 MiB; 88 MiB keeps all
# of it at native resolution.  The 4.5 MiB lean e13 bank and the 10.8 MiB
# five-clip fake-boss bank put the Stage-3 resident set at 103.1 MiB, inside
# the 224 MiB pool.  Stage 1 stays at the 68 MiB hardware-tested cap.
STAGE_TEXTURE_BYTES = {"stage2": 128 * 1024 * 1024,
                       "stage3": 88 * 1024 * 1024}


def stage_texture_budget(stage_id: str, override_mb=None) -> int:
    """Texture budget for one stage, or the explicit all-stage override."""
    if override_mb is not None:
        return int(override_mb * 1024 * 1024)
    return STAGE_TEXTURE_BYTES.get(stage_id, MAX_STAGE_TEXTURE_BYTES)
# The single fallback actor bank uploads all 702 drawings at load.  Authored
# per-monster gallery banks are resident for every visible species instead, so
# this bank is kept compact and only covers effects plus a temporary fallback.
MAX_ACTOR_TEXTURE_BYTES = 12 * 1024 * 1024
# Enemies whose authored pivot is a foot/base and which must start on the
# cave floor.  Sprite-centre spawning left several of these visibly hovering
# above their ledges; the PC rigidbody is settled on the ground at scene load.

# AudioClip names used by the title/stage music. Everything else is a SE.
BGM_CLIPS = {"0_Title", "Stage_1", "Stage_3", "1A", "BossBtl", "StageSelect", "WinBgm", "FuckBgm"}
# The default extraction is only what the title and options screens need.
MENU_BGM = {"0_Title", "StageSelect"}
MENU_SE = {"N_Shot", "N_Shot_S"}


@dataclass
class Quad:
    tex: int
    order: int
    cx: float
    cy: float
    w: float
    h: float
    angle: float
    u0: float
    v0: float
    u1: float
    v1: float
    r: int = 255
    g: int = 255
    b: int = 255
    a: int = 255


@dataclass
class StageData:
    quads: list[Quad] = field(default_factory=list)
    boxes: list[tuple[float, float, float, float]] = field(default_factory=list)
    polys: list[list[tuple[float, float]]] = field(default_factory=list)
    # SurinukeHit edge colliders are PlatformEffector2D one-way surfaces.  Keep
    # them in their own mask so the player passes through them from below and
    # from the side, and lands only on the top, exactly like the PC scene.
    oneway_segments: list[tuple[float, float, float, float]] = field(default_factory=list)
    # PC FlashGuadObject polygons.  A hypnosis flash only takes effect when the
    # player's body core is outside every path, so these must stay exact.
    covers: list[list[tuple[float, float]]] = field(default_factory=list)
    spawns: list[tuple[int, int, float, float, float, float]] = field(default_factory=list)
    bounds: tuple[float, float, float, float] = (-10.0, -10.0, 10.0, 10.0)
    textures: dict[str, "Image.Image"] = field(default_factory=dict)
    grid: bytes = b""
    grid_w: int = 0
    grid_h: int = 0
    grid_ox: float = 0.0
    grid_oy: float = 0.0
    cell: float = 0.01
    ground_box: tuple[float, float, float, float] | None = None
    chars: list[tuple[int, str, float, float]] = field(default_factory=list)
    char_pivots: dict[int, tuple[float, float]] = field(default_factory=dict)
    # Texture keys used by a StageBackImg object.  These are screen-space
    # camera children, not world cards, and must keep the authored backdrop
    # resolution (or at least screen height) instead of the detail-sheet pool.
    screen_textures: set[str] = field(default_factory=set)
    # name, fps, loop, [(texture key, world width, world height), ...]
    clips: list[tuple[str, float, int, list[tuple[str, float, float]]]] = field(default_factory=list)


# ----------------------------------------------------------------------------
# Unity helpers
# ----------------------------------------------------------------------------

def vec(v, default=(0.0, 0.0, 0.0)):
    if v is None:
        return default
    if hasattr(v, "x"):
        return (float(v.x), float(v.y), float(getattr(v, "z", 0.0)))
    if isinstance(v, dict):
        return (float(v.get("x", 0.0)), float(v.get("y", 0.0)), float(v.get("z", 0.0)))
    return default


def transform_matrix(tr, cache=None):
    """Return (x, y, angle_deg, sx, sy) in world space for a Transform reader."""
    if tr is None:
        return (0.0, 0.0, 0.0, 1.0, 1.0)
    key = getattr(getattr(tr, "m_GameObject", None), "path_id", id(tr))
    if cache is not None and key in cache:
        return cache[key]
    px, py, _ = vec(getattr(tr, "m_LocalPosition", None))
    rot = getattr(tr, "m_LocalRotation", None)
    angle = 0.0
    if rot is not None:
        # Unity quaternion -> Z rotation (2D)
        qz = float(getattr(rot, "z", getattr(rot, "Z", 0.0)))
        qw = float(getattr(rot, "w", getattr(rot, "W", 1.0)))
        angle = math.degrees(2.0 * math.atan2(qz, qw))
    sx, sy, _ = vec(getattr(tr, "m_LocalScale", None), (1.0, 1.0, 1.0))
    father = getattr(tr, "m_Father", None)
    if father is not None and getattr(father, "m_PathID", 0):
        try:
            fx, fy, fa, fsx, fsy = transform_matrix(father.read(), cache)
        except Exception:
            fx, fy, fa, fsx, fsy = (0.0, 0.0, 0.0, 1.0, 1.0)
        a = math.radians(fa)
        wx = fx + (px * fsx) * math.cos(a) - (py * fsy) * math.sin(a)
        wy = fy + (px * fsx) * math.sin(a) + (py * fsy) * math.cos(a)
        out = (wx, wy, fa + angle, fsx * sx, fsy * sy)
    else:
        out = (px, py, angle, sx, sy)
    if cache is not None:
        cache[key] = out
    return out


def sprite_image_and_quad(sprite):
    """Return (PIL image, local offset x/y in pixels, w/h, texrect, rect, ppu)."""
    rect = sprite.m_Rect             # full sprite rect in the atlas
    texrect = sprite.m_RD.textureRect
    pivot = sprite.m_Pivot
    ppu = float(sprite.m_PixelsToUnits) or PPU_FALLBACK
    img = sprite.image
    if img is None:
        return None
    W, H = float(rect.width), float(rect.height)
    px, py = float(pivot.x) * W, float(pivot.y) * H
    tx = float(texrect.x) - float(rect.x)
    ty = float(texrect.y) - float(rect.y)
    # local pixel offset of the trimmed image's bottom-left corner
    ox = tx - px
    oy = ty - py
    return img, ox, oy, float(texrect.width), float(texrect.height), ppu, W, H


def tex_name(sprite):
    try:
        t = sprite.m_RD.texture.read()
        if t is not None and t.m_Name:
            return t.m_Name
    except Exception:
        pass
    return sprite.m_Name or "tex"


def is_boss_wall(name):
    """BossWall and its scene-prefab duplicates (BossWall (1), ...)."""
    return name == "BossWall" or name.startswith("BossWall (")


def parent_names(go, limit=12):
    names = []
    tr = getattr(go, "m_Transform", None)
    seen = 0
    while tr is not None and seen < limit:
        try:
            t = tr.read()
            g = t.m_GameObject.read()
            names.append(g.m_Name or "")
            tr = t.m_Father
        except Exception:
            break
        seen += 1
    return names


def clear_black(image):
    """SpriteRenderer additive layers store black where nothing is drawn."""
    img = image.convert("RGBA")
    px = img.load()
    w, h = img.size
    for y in range(h):
        for x in range(w):
            r, g, b, a = px[x, y]
            if r < 8 and g < 8 and b < 8:
                px[x, y] = (0, 0, 0, 0)
    return img


def add_texture(stage: StageData, key: str, image):
    if key not in stage.textures:
        stage.textures[key] = image.convert("RGBA")
    return key


def split_quads(stage, key, img, ox, oy, w, h, ppu, world, order, flipx, flipy, color):
    """Emit one or more textured quads, splitting textures above MAX_TEXTURE."""
    wx, wy, ang, wsx, wsy = world
    # screen/world units
    sx = abs(wsx) if wsx else 1.0
    sy = abs(wsy) if wsy else 1.0
    ux = 1.0 / ppu
    if flipx:
        img = img.transpose(Image.Transpose.FLIP_LEFT_RIGHT)
        ox = -(ox + w)
    if flipy:
        img = img.transpose(Image.Transpose.FLIP_TOP_BOTTOM)
        oy = -(oy + h)

    tex_w, tex_h = img.size
    tiles_x = max(1, math.ceil(tex_w / MAX_TEXTURE))
    tiles_y = max(1, math.ceil(tex_h / MAX_TEXTURE))
    a = math.radians(ang)
    ca, sa = math.cos(a), math.sin(a)
    for ty in range(tiles_y):
        for tx in range(tiles_x):
            x0 = tx * MAX_TEXTURE
            y0 = ty * MAX_TEXTURE
            tw = min(MAX_TEXTURE, tex_w - x0)
            th = min(MAX_TEXTURE, tex_h - y0)
            if tw <= 0 or th <= 0:
                continue
            sub = img.crop((x0, y0, x0 + tw, y0 + th))
            subkey = key if (tiles_x == 1 and tiles_y == 1) else f"{key}_{tx}_{ty}"
            add_texture(stage, subkey, sub)
            tex_index = list(stage.textures).index(subkey)

            # position of this tile's bottom-left, in local sprite pixels
            lx = ox + x0
            ly = oy + (tex_h - (y0 + th))
            # local -> world
            lwx = lx * ux * sx
            lwy = ly * ux * sy
            wx0 = wx + lwx * ca - lwy * sa
            wy0 = wy + lwx * sa + lwy * ca
            ww = tw * ux * sx
            wh = th * ux * sy
            # store the world-space centre of the tile
            cw = ww * 0.5
            ch = wh * 0.5
            cx = wx0 + cw * ca - ch * sa
            cy = wy0 + cw * sa + ch * ca
            stage.quads.append(Quad(tex_index, order, cx, cy, ww, wh, ang,
                                    0.0, 0.0, 1.0, 1.0, *color))


def box_world(go_tr, size, offset):
    x, y, ang, sx, sy = go_tr
    ox, oy, _ = vec(offset)
    a = math.radians(ang)
    cx = x + (ox * sx) * math.cos(a) - (oy * sy) * math.sin(a)
    cy = y + (ox * sx) * math.sin(a) + (oy * sy) * math.cos(a)
    w = abs(float(size.x) * sx)
    h = abs(float(size.y) * sy)
    if abs(ang) % 180.0 > 1.0 and abs(ang) % 180.0 < 179.0:
        # rotated box: use its axis aligned extent
        wa = abs(w * math.cos(a)) + abs(h * math.sin(a))
        ha = abs(w * math.sin(a)) + abs(h * math.cos(a))
        w, h = wa, ha
    return (cx - w * 0.5, cy - h * 0.5, w, h)


def poly_points_world(points, world):
    x, y, ang, sx, sy = world
    a = math.radians(ang)
    out = []
    for p in points:
        pxx, pyy = (p[0], p[1]) if isinstance(p, (tuple, list)) else (p.x, p.y)
        px, py = float(pxx) * sx, float(pyy) * sy
        out.append((x + px * math.cos(a) - py * math.sin(a),
                    y + px * math.sin(a) + py * math.cos(a)))
    return out


def _fill_polygon_nonzero(draw, poly, ox, oy, cell, h):
    """Scanline fill using the nonzero winding rule.

    Ground_Hit is authored as one self-overlapping outline: the upper cave
    shelf is inside a second winding loop.  PIL's polygon fill is even-odd,
    so it leaves that shelf open and the player falls through the upper room
    into the unused lower pocket.  Unity's PolygonCollider2D fills with the
    nonzero rule, which is what the PC collides against.
    """
    n = len(poly)
    if n < 3:
        return
    ys = [p[1] for p in poly]
    yy0 = max(0, int(math.floor(h - (max(ys) - oy) / cell)) - 1)
    yy1 = min(h - 1, int(math.ceil(h - (min(ys) - oy) / cell)) + 1)
    for yy in range(yy0, yy1 + 1):
        wy = oy + (h - yy - 0.5) * cell
        crosses = []
        for i in range(n):
            x1, y1 = poly[i]
            x2, y2 = poly[(i + 1) % n]
            if (y1 <= wy) != (y2 <= wy):
                t = (wy - y1) / (y2 - y1)
                crosses.append((x1 + t * (x2 - x1), 1 if y2 > y1 else -1))
        if len(crosses) < 2:
            continue
        crosses.sort()
        wind = 0
        for i in range(len(crosses) - 1):
            wind += crosses[i][1]
            if wind != 0:
                xa = crosses[i][0]
                xb = crosses[i + 1][0]
                x0 = int(math.ceil((xa - ox) / cell - 0.5))
                x1 = int(math.floor((xb - ox) / cell - 0.5))
                if x1 >= x0:
                    draw.line([(x0, yy), (x1, yy)], fill=1)


def _pack_mask(mask: Image.Image) -> bytes:
    w, h = mask.size
    raw = bytearray((w * h + 7) // 8)
    px = mask.load()
    idx = 0
    for yy in range(h):
        for xx in range(w):
            if px[xx, yy]:
                raw[idx >> 3] |= 1 << (idx & 7)
            idx += 1
    return bytes(raw)


def rasterize(stage: StageData, cell: float = 0.01):
    """Rasterize the authored PC colliders into bit grids for cheap queries.

    The grid is at 0.01 world units (one PC pixel at 100 PPU) so the player's
    feet follow the authored slopes at native resolution instead of the old
    5-pixel staircase.  Solid terrain and SurinukeHit one-way edges are kept in
    separate grids; the former is a wall, the latter is a platform.
    """
    all_polys = stage.polys
    if not all_polys and not stage.boxes:
        return
    xs = [p[0] for poly in all_polys for p in poly]
    ys = [p[1] for poly in all_polys for p in poly]
    for b in stage.boxes:
        xs += [b[0], b[0] + b[2]]
        ys += [b[1], b[1] + b[3]]
    ox = min(xs) - cell
    oy = min(ys) - cell
    w = int(math.ceil((max(xs) + cell - ox) / cell))
    h = int(math.ceil((max(ys) + cell - oy) / cell))
    if w <= 0 or h <= 0 or w > 24000 or h > 6000:
        return
    mask = Image.new("1", (w, h), 0)
    draw = ImageDraw.Draw(mask)
    for poly in stage.polys:
        _fill_polygon_nonzero(draw, poly, ox, oy, cell, h)
    for bx, by, bw, bh in stage.boxes:
        x0 = (bx - ox) / cell
        y0 = h - (by + bh - oy) / cell
        x1 = (bx + bw - ox) / cell
        y1 = h - (by - oy) / cell
        draw.rectangle([x0, y0, x1, y1], fill=1)

    stage.grid_w, stage.grid_h = w, h
    stage.grid_ox, stage.grid_oy, stage.cell = ox, oy, cell
    stage.grid = _pack_mask(mask)


def _solid_at(stage: StageData, x: float, y: float) -> bool:
    if not stage.grid:
        return False
    top = stage.grid_oy + stage.grid_h * stage.cell
    gx = int(math.floor((x - stage.grid_ox) / stage.cell))
    gy = int(math.floor((top - y) / stage.cell))
    if gx < 0 or gy < 0 or gx >= stage.grid_w or gy >= stage.grid_h:
        return False
    idx = gy * stage.grid_w + gx
    return bool(stage.grid[idx >> 3] & (1 << (idx & 7)))


def _ground_at(stage: StageData, x: float, gy0: float, gy1: float):
    y = gy1 + 2.0
    for _ in range(int((gy1 - gy0 + 4.0) / 0.05) + 1):
        if _solid_at(stage, x, y):
            return y
        y -= 0.05
    return None


def _interior_floors(stage: StageData):
    """Find enclosed walkable floors (solid below, headroom and a ceiling above)."""
    gb = stage.ground_box
    if not stage.grid or gb is None:
        return []
    gx0, gy0, gx1, gy1 = gb
    floors = []
    x = gx0 + 0.25
    while x < gx1:
        y = gy1
        prev = False
        while y > gy0:
            s = _solid_at(stage, x, y)
            if s and not prev:
                surface = y + 0.05
                clearance = 0.0
                for j in range(1, 60):
                    if _solid_at(stage, x, surface + j * 0.2):
                        clearance = j * 0.2
                        break
                # enclosed: a ceiling exists within 11.8 units and at least a
                # standing-player height of open space above the surface
                if clearance >= 1.9:
                    floors.append((round(x, 3), round(surface, 3),
                                   round(clearance, 2)))
            prev = s
            y -= 0.05
        x += 0.25
    return floors


def floor_top_below(stage: StageData, x: float, y: float):
    """Top of the first solid platform under x, searched from y+2 down."""
    if not stage.grid or stage.grid_w <= 0 or stage.grid_h <= 0:
        return None
    gymax = stage.grid_oy + stage.grid_h * stage.cell
    gx = int((x - stage.grid_ox) / stage.cell)
    if gx < 0 or gx >= stage.grid_w:
        return None
    gy0 = max(0, int((gymax - (y + 2.0)) / stage.cell))
    gy1 = min(stage.grid_h - 1, int((gymax - (y - 8.0)) / stage.cell))
    for gy in range(gy0, gy1 + 1):
        idx = gy * stage.grid_w + gx
        if (stage.grid[idx >> 3] >> (idx & 7)) & 1:
            top = gymax - (gy + 1) * stage.cell
            clear = True
            for k in range(1, 6):
                iy = int((gymax - (top + k * 0.1)) / stage.cell)
                if 0 <= iy < stage.grid_h:
                    ii = iy * stage.grid_w + gx
                    if (stage.grid[ii >> 3] >> (ii & 7)) & 1:
                        clear = False
                        break
            if clear:
                return top
    return None


def fix_spawns(stage: StageData):
    """Keep every authored PC enemy transform; snap only the player safely.

    Enemy x/y comes directly from the PC scene.  The PC Player transform is
    parked left of the tunnel, so its centre is derived from the authored
    collision floor column under it.
    """
    gb = stage.ground_box
    if not stage.grid or gb is None:
        stage.spawns = list(stage.spawns)
        return
    floors = _interior_floors(stage)

    def nearest(x: float, y: float, min_clearance: float = 1.9):
        if not floors:
            return None
        candidates = [f for f in floors if f[2] >= min_clearance]
        if not candidates:
            candidates = floors
        return min(candidates, key=lambda f: abs(f[1] - y) + abs(f[0] - x) * 0.05)

    h_by_id = {c[0]: c[3] for c in stage.chars}
    w_by_id = {c[0]: c[2] for c in stage.chars}
    out = []
    for t, eid, x, y, sw, sh in stage.spawns:
        if t == 0:
            # Keep the exact PC Player x.  Only convert the authored feet Y to
            # the portable centre Y, using the first PC collision surface
            # directly under that column (never a floor from another room).
            floor = floor_top_below(stage, x, y + 1.0)
            if floor is None:
                f = nearest(x, y, 2.1)
                floor = f[1] if f is not None else None
            if floor is not None:
                y = floor + 0.45
        elif t == 1:
            # Store the sprite centre, not the authored pivot.  The old code
            # always added h/2, which ignores asymmetric/bottom pivots and
            # left Enemy7's 395 px body 1.7 units above its hitbox.
            if eid == 7:
                w, h = 1.42, 3.95
                px, py = 0.50, 0.07
            else:
                w = w_by_id.get(eid, 1.0)
                h = h_by_id.get(eid, 1.0)
                px, py = stage.char_pivots.get(eid, (0.5, 0.5))
            x += (0.5 - px) * w
            y += (0.5 - py) * h
            # Keep the authored PC sprite centre.  Gravity enemies settle on
            # the same authored Ground_Hit polygons at runtime; static hazards
            # never move.  Pre-snapping here was a guess that moved NPCs off
            # their PC meshes.
        out.append((t, eid, x, y, sw, sh))
    stage.spawns = out

def drop_embedded_spawns(stage: StageData):
    """No-op: retained for compatibility with older build scripts.

    PC has decorative/embedded enemies (for example Enemy1 at x=-7.97);
    deleting them made the Vita layout differ from the PC scene.

    Checked against level3 (Stage 1) on 2026-12-07: all three `Enemy1_触手`
    objects are root GameObjects with m_IsActive = true, an enabled
    SpriteRenderer (sprite `tentacle 0`), an Animator, a Rigidbody2D and an
    enabled PolygonCollider2D, and each stands on solid ground (the third at
    x=124.89, y=6.72 has floor at y≈6.43).  They share sorting layer/order with
    Enemy7 (order 1), so there is no sorting reason to hide one.  The third
    tentacle is therefore a real PC spawn even though it sits on the same ledge
    as the third Enemy7; do not delete it here.  If it looks wrong on hardware,
    fix runtime visibility/state parity instead.
    """
    return

def find_sprite_renderer(go, depth=0):
    if depth > 6:
        return None
    for comp in getattr(go, "m_Component", []):
        try:
            obj = comp.component.read()
        except Exception:
            continue
        if type(obj).__name__ == "SpriteRenderer" and getattr(obj, "m_Sprite", None):
            if getattr(obj.m_Sprite, "m_PathID", 0):
                return obj
    try:
        tr = go.m_Transform.read()
        for ch in getattr(tr, "m_Children", []) or []:
            try:
                cgo = ch.read().m_GameObject.read()
            except Exception:
                continue
            r = find_sprite_renderer(cgo, depth + 1)
            if r is not None:
                return r
    except Exception:
        pass
    return None


HELPER_WORDS = ("flash", "camera", "wall", "path", "event", "point",
                "range", "seach", "render", "tgt", "target", "start",
                "move", "postion", "position", "_hit", "hitbox", "explosion", "beam",
                "view", "whiteout", "bossview", "test", "debug")


def is_helper_name(name: str) -> bool:
    low = name.lower()
    return any(w in low for w in HELPER_WORDS)


def box_world_boxes(go, cache):
    """Return (cx, cy, w, h, is_trigger) for every BoxCollider2D on a GO."""
    out = []
    try:
        tx, ty, _ang, sx, sy = transform_matrix(go.m_Transform.read(), cache)
    except Exception:
        return out
    for comp in getattr(go, "m_Component", []):
        try:
            c = comp.component.read()
        except Exception:
            continue
        if type(c).__name__ != "BoxCollider2D":
            continue
        try:
            size, off = c.m_Size, c.m_Offset
            enabled = bool(getattr(c, "m_Enabled", True))
            trigger = bool(getattr(c, "m_IsTrigger", False))
        except Exception:
            continue
        if not enabled:
            continue
        out.append((tx + float(off.x) * sx, ty + float(off.y) * sy,
                    abs(float(size.x) * sx), abs(float(size.y) * sy), trigger))
    return out


def child_box_world_boxes(go, cache, prefix=""):
    """Return BoxCollider2D boxes on a named child (or any descendant)."""
    out = []

    def walk(tr):
        for cp in getattr(tr, "m_Children", []) or []:
            try:
                ct = cp.read()
                cgo = ct.m_GameObject.read()
            except Exception:
                continue
            if str(getattr(cgo, "m_Name", "")).startswith(prefix):
                out.extend(box_world_boxes(cgo, cache))
            walk(ct)

    try:
        walk(go.m_Transform.read())
    except Exception:
        pass
    return out


def enemy_id_from_name(name: str) -> int:
    for prefix, eid in NAME_TO_ENEMY:
        if name.startswith(prefix):
            return eid
    return 1


def _char_key(cid: int) -> str:
    return f"p{cid}" if cid == 0 else f"{cid}"


def build_stage(env, scene: str, stage_id: str, boss_scene: bool = False) -> tuple[StageData, dict]:
    stage = StageData()
    cache = {}
    objects = [o for o in env.objects if o.assets_file.name == scene]

    # index game objects and transforms for spawn detection
    gameobjects = []
    for o in objects:
        if o.type.name == "GameObject":
            try:
                gameobjects.append(o.read())
            except Exception:
                pass

    # StageBackImg is parented to the gameplay camera.  Keep its screen-space
    # offset (camera-local position) so the Vita can pin it to the camera with
    # the same framing instead of stretching the texture over the whole view.
    # Its child layers keep their relative SortingOrder (see the sort below).
    camera_world = None
    for go in gameobjects:
        if go.m_Name != "Main Camera":
            continue
        try:
            camera_world = transform_matrix(go.m_Transform.read(), cache)
        except Exception:
            pass
        break

    minx = miny = 1e9
    maxx = maxy = -1e9
    ground_box = None

    def grow(x, y, w, h):
        nonlocal minx, miny, maxx, maxy
        minx = min(minx, x)
        miny = min(miny, y)
        maxx = max(maxx, x + w)
        maxy = max(maxy, y + h)

    order_seq = 0
    for o in objects:
        t = o.type.name
        if t == "SpriteRenderer":
            try:
                sr = o.read()
            except Exception:
                continue
            if not getattr(sr, "m_Enabled", True):
                continue
            sprite = getattr(sr, "m_Sprite", None)
            if sprite is None or not getattr(sprite, "m_PathID", 0):
                continue
            try:
                go = sr.m_GameObject.read()
            except Exception:
                continue
            names = parent_names(go)
            if any(n.startswith("StageWall") for n in names):
                continue
            if any(n.startswith(ENEMY_PREFIXES) for n in names):
                continue
            # Stage3's fake boss is a live Stage3BossGimmick (type 9) and
            # RedFlashGimmick's RedBack is its dynamic flash.  Baking either
            # left a second eye-monster sprite in the background and a dead
            # screen-sized flash card.  The runtime owns both.
            if any(n.startswith("◆Stage上のBossView◆") or
                   n.startswith("赤フラッシュ：ギミック") for n in names):
                continue
            # The PC camera owns a StageBackImg child in every stage scene.
            # Identify it by hierarchy, not by texture name: stage 2's
            # backdrop is stageE_3 and was previously left as a world card.
            is_back_img = any(n == "StageBackImg" or n.startswith("StageBackImg (")
                              for n in names)
            try:
                sp = sprite.read()
                geom = sprite_image_and_quad(sp)
            except Exception:
                continue
            if geom is None:
                continue
            img, ox, oy, tw, th, ppu, W, H = geom
            try:
                tr = go.m_Transform.read()
                world = transform_matrix(tr, cache)
            except Exception:
                continue
            key = tex_name(sp)
            # Editor/test windows and full-screen effect overlays are not stage art.
            if is_helper_name(key) or key.lower() in ("red", "white", "black"):
                continue
            # Stage3's 判定 debug sheets are labels/hit boxes, never shipped art.
            norm_key = key.lower().replace("＿", "_")
            if "hantei" in norm_key or "hanntei" in norm_key or "地形判定" in key:
                continue
            # Save/heal pickups are live props, not baked terrain.  Baking
            # them left a ghost sprite after collection and ignored their PC
            # Character-layer sorting; draw_props() owns them at runtime.
            if norm_key in ("save", "kaihuku"):
                continue
            # Web layers are additive line art; black texels are empty space.
            if "stagee_3" in key.lower() or "web" in key.lower():
                img = clear_black(img)
            col = getattr(sr, "m_Color", None)
            color = (int(255 * float(getattr(col, "r", 1))),
                     int(255 * float(getattr(col, "g", 1))),
                     int(255 * float(getattr(col, "b", 1))),
                     int(255 * float(getattr(col, "a", 1))))
            # Unity sorts by SortingLayer first, then SortingOrder.  Encode
            # both so Ground_Top (layer 4) draws after Character (layer 2)
            # while Default/Ground_Btm stays behind the actors.
            layer = int(getattr(sr, "m_SortingLayer", 0))
            sort = layer * 10000 + int(getattr(sr, "m_SortingOrder", 0)) * 8 + (order_seq % 8)
            # StageBackImg is a screen-space backdrop, never world terrain.
            # Keep its children's relative PC order: Stage3's flat
            # stage3_haikei_3 is order -23, behind the BackStage2 (-21) and
            # BackStage1 (-20) cloud layers.  Collapsing all three to
            # -20000 made the opaque flat panel draw last and cover the
            # clouds, producing the empty pale area before the boss room.
            if is_back_img:
                sort = -30000 + layer * 1000 + int(getattr(sr, "m_SortingOrder", 0))
            quad_start = len(stage.quads)
            split_quads(stage, key, img, ox, oy, tw, th, ppu, world,
                        sort,
                        bool(getattr(sr, "m_FlipX", False)),
                        bool(getattr(sr, "m_FlipY", False)), color)
            if is_back_img:
                if camera_world:
                    for q in stage.quads[quad_start:]:
                        q.cx -= camera_world[0]
                        q.cy -= camera_world[1]
                tex_names = list(stage.textures)
                for q in stage.quads[quad_start:]:
                    if 0 <= q.tex < len(tex_names):
                        stage.screen_textures.add(tex_names[q.tex])
            order_seq += 1
            # grow bounds from the full sprite rect
            wx, wy, ang, wsx, wsy = world
            ww = (W / ppu) * abs(wsx)
            wh = (H / ppu) * abs(wsy)
            grow(wx - ww / 2, wy - wh / 2, ww, wh)
        elif t in ("BoxCollider2D", "PolygonCollider2D", "EdgeCollider2D"):
            try:
                c = o.read()
            except Exception:
                continue
            if not getattr(c, "m_Enabled", True) or getattr(c, "m_IsTrigger", False):
                continue
            try:
                go = c.m_GameObject.read()
                names = parent_names(go)
                if any(n.startswith("StageWall") for n in names):
                    continue
                # Every Stage*Boss.In() starts with bossWallObj inactive and
                # only enables it when BossStartEvent fires.  Baking its side
                # colliders into the static grid puts an invisible wall in
                # front of the arena before the fight ever starts.
                if any(is_boss_wall(n) for n in names):
                    continue
                low = " ".join(names).lower()
                # Player-only walls are children of Enemy7 and disappear when
                # its cores die.  The portable collision grid has no owner
                # identity, so baking them would make them block bullets and
                # enemies, survive the enemy, or punch holes in the floor when
                # cleared.  Leave them to the enemy, not static terrain.
                if "playerだけを通さない壁" in low:
                    continue
                if any(k in low for k in ("bodycollider", "headcol", "groundcol", "playerseach",
                                          "downplayer", "testplaywin", "body_hit", "attackhit")):
                    continue
                # Spider webs are live EmSpiderWeb enemies: their solid
                # collider is enabled in Wait and disabled by State_SpiderWeb_
                # Death.  Baking it into the static grid left an invisible
                # wall after the web was destroyed, so the runtime's WEB_SOLID
                # test owns it instead.  The 雑魚スパイダー body is the same
                # mistake: its baked collider stayed at x=-9.4..-8.8 in Stage
                # 2 after the first spider died, blocking the walkway.
                if any(n.startswith(("Enemy", "Boss", "PenisEnemy", "EmWhiteMon",
                                     "EmRedSlime", "蜘蛛", "EmSpiderWeb",
                                     "雑魚スパイダー"))
                       for n in names) and not any(("wall" in n.lower() or "壁" in n) for n in names):
                    continue
                tr = go.m_Transform.read()
                world = transform_matrix(tr, cache)
            except Exception:
                continue
            if t == "BoxCollider2D":
                try:
                    r = box_world(world, c.m_Size, c.m_Offset)
                except Exception:
                    continue
                if r[2] > 0.05 and r[3] > 0.05:
                    stage.boxes.append(tuple(round(v, 4) for v in r))
                    grow(*r)
            else:
                try:
                    offx = float(getattr(c.m_Offset, "x", 0.0))
                    offy = float(getattr(c.m_Offset, "y", 0.0))
                    if t == "EdgeCollider2D":
                        pts = [(float(p.x) + offx, float(p.y) + offy)
                               for p in c.m_Points]
                        paths = [pts] if pts else []
                    else:
                        raw_paths = c.m_Points.m_Paths
                        paths = [[(float(v.x) + offx, float(v.y) + offy)
                                  for v in path] for path in raw_paths]
                except Exception:
                    continue
                for path in paths:
                    wp = poly_points_world(path, world)
                    if t == "EdgeCollider2D":
                        # EdgeCollider2D is an open surface, never a filled
                        # polygon.  Keep the authored line as the TOP of the
                        # mask: a symmetric +-0.03 strip put the landing
                        # surface 3 px above the PC platform and made the
                        # player float.  The small downward skirt only gives
                        # the rasterizer cells to hit.
                        for k in range(len(wp) - 1):
                            (x0, y0), (x1, y1) = wp[k], wp[k + 1]
                            if math.hypot(x1 - x0, y1 - y0) < 0.0001:
                                continue
                            stage.oneway_segments.append((x0, y0, x1, y1))
                    elif len(wp) >= 3:
                        stage.polys.append(wp)
                if paths:
                    allx = [p[0] for path in paths for p in poly_points_world(path, world)]
                    ally = [p[1] for path in paths for p in poly_points_world(path, world)]
                    if allx:
                        grow(min(allx), min(ally), max(allx) - min(allx), max(ally) - min(ally))
                        if any("Ground_Hit" in n for n in names):
                            box = (min(allx), min(ally), max(allx), max(ally))
                            if ground_box is None or (box[2] - box[0]) > (ground_box[2] - ground_box[0]):
                                ground_box = box
        elif t == "GameObject":
            pass

    # spawns
    player_pos = None
    scene_move_x = None
    boss_index = {"boss1": 1, "boss2": 2, "boss3": 3}.get(stage_id, 0)
    for go in gameobjects:
        name = go.m_Name or ""
        try:
            tr = go.m_Transform.read()
            world = transform_matrix(tr, cache)
        except Exception:
            continue
        x, y, _, sx, sy = world
        if abs(sx) < 0.01 or abs(sy) < 0.01:
            continue
        if name == "Player":
            # the scene also contains an off-stage prefab template at 6840,4691
            if abs(x) < 5000 and abs(y) < 5000 and (player_pos is None or abs(x) < abs(player_pos[0])):
                player_pos = (x, y)
        elif name == "BossStartEvent":
            # PC Stage*Boss activates the fight when the player crosses this
            # thin vertical trigger.  Its collider is the source of truth.
            for bx, by, bw, bh, _trig in box_world_boxes(go, cache):
                stage.spawns.append((9, boss_index, bx, by, bw, bh))
        elif name == "BossCameraTgt":
            stage.spawns.append((8, boss_index, x, y, 0.0, 0.0))
        elif is_boss_wall(name):
            # Invisible BoxCollider2D walls enclose the boss arena.  They are
            # inactive until the fight starts, exactly like bossWallObj.
            for bx, by, bw, bh, trig in box_world_boxes(go, cache):
                if not trig:
                    stage.spawns.append((10, boss_index, bx, by, bw, bh))
        elif name in ("SceneMove", "moveScene"):
            # SceneMoveView.OnTriggerEnter2D tests the authored BoxCollider2D
            # on this object, not its transform.  Store the actual trigger box
            # so the port can require the same X/Y overlap as the PC gate.
            # On Stage 1 the transform is (154.62, 8.03) while the trigger is
            # x 154.12..155.89, y 5.11..8.53; using only the transform X made
            # the gate fire half a unit early and at any height.
            if abs(x) < 5000 and abs(y) < 5000:
                boxes = [b for b in box_world_boxes(go, cache) if b[4]]
                if boxes:
                    bx, by, bw, bh, _trig = boxes[0]
                    if scene_move_x is None or bx > scene_move_x:
                        scene_move_x = bx
                    stage.spawns.append((12, 0, bx, by, bw, bh))
                else:
                    if scene_move_x is None or x > scene_move_x:
                        scene_move_x = x
                    stage.spawns.append((12, 0, x, y, 0.0, 0.0))
        elif name.startswith(ENEMY_PREFIXES[:-1]):
            if name.startswith("Boss") and not boss_scene:
                continue
            if name.startswith("Boss") and name not in ("Boss", "Boss1", "Boss2", "Boss3"):
                continue
            if is_helper_name(name):
                continue
            # EnemyPopPoint is a bare marker, not an enemy.  Enemy7's cores and
            # PenisEnemy_3 tip are child drawings of the Enemy7 prefab; the
            # runtime draws them as one composite instead of spawning them as
            # independent, invisible enemies.
            if name.startswith("EnemyPopPoint") or name.startswith("EnemySearch"):
                continue
            comps = []
            for comp in getattr(go, "m_Component", []):
                try:
                    comps.append(comp.component.type.name)
                except Exception:
                    pass
            if "SpriteRenderer" not in comps:
                continue
            parents = parent_names(go)
            if any(p.startswith(ENEMY_PREFIXES[:-1]) for p in parents[1:]):
                continue
            if abs(x) < 5000 and abs(y) < 5000:
                eid = enemy_id_from_name(name)
                # Enemy15's prefab has three authored drawings.  Carry the
                # variant in the otherwise-unused spawn width so the runtime
                # can select e15/base, base_2 or base_3.
                variant = 0.0
                if eid == 15:
                    if "_2" in name:
                        variant = 2.0
                    elif "_3" in name:
                        variant = 3.0
                    else:
                        variant = 1.0
                stage.spawns.append((1, eid, x, y, variant, 0.0))
        elif name.startswith("回復アイテム"):
            if abs(x) < 5000 and abs(y) < 5000:
                stage.spawns.append((3, 0, x, y, 0.0, 0.0))
        elif name.startswith("セーブポイント"):
            if abs(x) < 5000 and abs(y) < 5000:
                stage.spawns.append((6, 0, x, y, 0.0, 0.0))
        elif name.startswith("StageWall"):
            if abs(x) < 5000 and abs(y) < 5000:
                # Serialized BoxCollider2D: size .263542 x 2.58 at the
                # transform, offset x .00188.  The sprite is a 32x258
                # stage3_wall_break card with a centred pivot.
                stage.spawns.append((4, 0, x, y, 0.26354217529296875,
                                     2.5799999237060547))
        elif name.startswith("UdongePopPoint"):
            if abs(x) < 5000 and abs(y) < 5000:
                # The prefab's PlayerSeach_Hit child trigger is the exact
                # 9.63 x 5.66 pop range (box_world_boxes only sees components
                # on the same GameObject, so walk to the named child).
                boxes = child_box_world_boxes(go, cache, "PlayerSeach")
                bw, bh = (max(boxes, key=lambda b: b[2] * b[3])[2:4]
                          if boxes else (0.0, 0.0))
                stage.spawns.append((5, 13, x, y, bw, bh))
        elif name.startswith("◆Stage上のBossView◆"):
            # Stage3BossGimmick: the scripted fake Boss 3 that flies to the
            # authored Boss2FlashPoint and runs the hypnosis set piece.
            if abs(x) < 5000 and abs(y) < 5000:
                stage.spawns.append((9, 0, x, y, 0.0, 0.0))
        elif name.startswith("赤フラッシュ：当たり判定用"):
            # RedFlashObject: a trigger box, not a world-space flash.  Keep the
            # authored 9.76x5.47 collider as its exact hypnosis range.
            boxes = [b for b in box_world_boxes(go, cache) if b[4]]
            if boxes:
                bx, by, bw, bh, _trig = max(boxes, key=lambda b: b[2] * b[3])
                stage.spawns.append((7, 0, bx, by, bw, bh))
    # Stage 3's three FlashGuadObject panels are the only authoring of the
    # hypnosis cover.  Identify the zero-field script by its exact MonoScript
    # path id in this build; names (stageA_2) are not unique enough.
    for go in gameobjects:
        is_cover = False
        for comp in getattr(go, "m_Component", []):
            try:
                co = comp.component.read()
            except Exception:
                continue
            if type(co).__name__ != "MonoBehaviour":
                continue
            raw = co.object_reader.get_raw_data()
            if len(raw) >= 32 and struct.unpack_from("<q", raw, 20)[0] == 272:
                is_cover = True
                break
        if not is_cover:
            continue
        try:
            world = transform_matrix(go.m_Transform.read(), cache)
        except Exception:
            continue
        for comp in getattr(go, "m_Component", []):
            try:
                c = comp.component.read()
            except Exception:
                continue
            if type(c).__name__ != "PolygonCollider2D":
                continue
            try:
                raw_paths = c.m_Points.m_Paths
            except Exception:
                continue
            for path in raw_paths:
                wp = poly_points_world([(float(v.x), float(v.y)) for v in path], world)
                if len(wp) >= 3:
                    stage.covers.append(wp)

    if player_pos:
        stage.spawns.insert(0, (0, 0, player_pos[0], player_pos[1] + 0.45, 0.0, 0.0))
    else:
        stage.spawns.insert(0, (0, 0, -20.0, 1.0, 0.0, 0.0))

    rasterize(stage)
    stage.ground_box = ground_box

    # character art (player + enemies) - first sprite renderer in each hierarchy
    for go in gameobjects:
        name = go.m_Name or ""
        cid = None
        if name == "Player":
            cid = 0
        elif name.startswith(("Enemy", "Boss", "PenisEnemy", "EmWhiteMon", "EmRedSlime",
                              "蜘蛛の巣", "雑魚スパイダー", "蜘蛛")):
            cid = enemy_id_from_name(name)
        elif name.startswith("回復アイテム"):
            cid = 100
        elif name.startswith("StageWall"):
            cid = 101
        if cid is None:
            continue
        if any(c[0] == cid for c in stage.chars):
            continue
        # Ignore helper objects (cameras, walls, effects) that merely share a
        # prefix, but keep the real breakable wall and heal-item art.
        if is_helper_name(name) and cid not in (100, 101):
            continue
        sr = find_sprite_renderer(go)
        if sr is None:
            continue
        try:
            sp = sr.m_Sprite.read()
            geom = sprite_image_and_quad(sp)
            if geom is None:
                continue
            stage.char_pivots[cid] = (float(sp.m_Pivot.x), float(sp.m_Pivot.y))
            img, ox, oy, tw, th, ppu, W, H = geom
            world = transform_matrix(go.m_Transform.read(), cache)
            wx, wy = world[0], world[1]
            if abs(wx) > 5000 or abs(wy) > 5000:
                continue
            sc = max(abs(world[3]), abs(world[4]))
            if sc < 0.01:
                continue
            if cid == 15:
                img = clear_black(img)
            add_texture(stage, f"char{_char_key(cid)}", img)
            # Every enemy SpriteRenderer in the stage scenes is DrawMode
            # Simple, so Unity ignores m_Size (a shared 2.68x2.30 default) and
            # draws the sprite rect at 100 ppu.  Using m_Size for Enemy8 made
            # the floor tentacle 2.2x too large while the tentacle monster kept
            # its 268x230 rect: exactly the mixed-up sizes seen in-game.
            cw, ch = W / ppu, H / ppu
            stage.chars.append((cid, f"char{_char_key(cid)}",
                                cw * sc, ch * sc))
        except Exception:
            continue

    # Bosses 2 and 3 are runtime prefabs, not scene objects: pull a body frame from
    # the shared assets and place it on the scene's boss marker.
    bid = {"boss1": 4, "boss2": 12, "boss3": 14}.get(stage_id)
    if boss_scene and bid is not None:
        if not any(c[0] == bid for c in stage.chars):
            prefix = BOSS_SPRITES[bid]
            chosen = None
            for o in env.objects:
                if o.type.name != "Sprite":
                    continue
                try:
                    sp = o.read()
                except Exception:
                    continue
                nm = sp.m_Name or ""
                if nm.startswith(prefix) and not any(x in nm.lower() for x in
                                                    ("gameover", "room", "flash", "web", "stage")):
                    if nm.endswith(" 0") or nm.endswith("_mouth 0"):
                        chosen = sp
                        break
                    if chosen is None:
                        chosen = sp
            if chosen is not None:
                geom = sprite_image_and_quad(chosen)
                if geom is not None:
                    img, _ox, _oy, _tw, _th, ppu, W, H = geom
                    add_texture(stage, f"char{_char_key(bid)}", img)
                    stage.chars.append((bid, f"char{_char_key(bid)}", W / ppu, H / ppu))
        if not any(s[0] == 1 and s[1] == bid for s in stage.spawns):
            marker = BOSS_MARKERS[bid]
            for go in gameobjects:
                if (go.m_Name or "") != marker:
                    continue
                try:
                    world = transform_matrix(go.m_Transform.read(), cache)
                except Exception:
                    continue
                if abs(world[0]) < 5000 and abs(world[1]) < 5000:
                    stage.spawns.append((1, bid, world[0], world[1], 0.0, 0.0))
                    break

    # Collision is the authored PC Ground_Hit/Top_Hit/platform geometry only.
    # Never invent a surface from the foreground art; player and gravity
    # enemies must stand on the same meshes as the PC scene.
    rasterize(stage)

    if stage.polys or stage.boxes:
        xs = [p[0] for poly in stage.polys for p in poly] + [b[0] for b in stage.boxes] + [b[0] + b[2] for b in stage.boxes]
        ys = [p[1] for poly in stage.polys for p in poly] + [b[1] for b in stage.boxes] + [b[1] + b[3] for b in stage.boxes]
        minx, maxx = min(minx, min(xs)), max(maxx, max(xs))
        miny, maxy = min(miny, min(ys)), max(maxy, max(ys))
    if minx > maxx:
        minx, miny, maxx, maxy = -20, -5, 20, 5
    stage.bounds = (minx - 1.0, miny - 1.0, maxx + 1.0, maxy + 1.0)
    fix_spawns(stage)
    drop_embedded_spawns(stage)

    # Boss scenes keep the Player transform authored in the scene.  The
    # generic safe-spawn snapping moved boss1's player from x=-8.25 to the
    # only rasterized floor column at x=+11.45, i.e. past the boss trigger and
    # outside the arena art.  On PC the player starts left of the arena and
    # walks into BossStartEvent.
    if boss_scene and player_pos is not None and stage.spawns:
        stage.spawns[0] = (0, 0, player_pos[0], player_pos[1] + 0.45, 0.0, 0.0)

    # goal: the scene's own SceneMove trigger when present, otherwise just
    # inside the right edge of the walkable floor.
    spawn_y = stage.spawns[0][3] if stage.spawns else 1.0
    floors = _interior_floors(stage)
    if scene_move_x is not None:
        goal_x = scene_move_x
    elif floors:
        goal_x = max(f[0] for f in floors) - 1.0
    elif stage.ground_box and stage.grid:
        gx0, gy0, gx1, gy1 = stage.ground_box
        goal_x = gx1 - 1.0
        for i in range(1, 80):
            x = gx1 - 1.0 - i * 0.25
            if x <= gx0:
                break
            if _ground_at(stage, x, gy0, gy1) is not None:
                goal_x = x
                break
    else:
        goal_x = stage.bounds[2] - 2.0
    stage.spawns.append((2, 0, goal_x, spawn_y, 0.0, 0.0))

    meta = {
        "id": stage_id,
        "quads": len(stage.quads),
        "colliders": len(stage.polys) + len(stage.boxes),
        "grid": f"{stage.grid_w}x{stage.grid_h}@{stage.cell}",
        "spawns": len(stage.spawns),
        "textures": len(stage.textures),
        "bounds": [round(v, 2) for v in stage.bounds],
    }
    return stage, meta


# ----------------------------------------------------------------------------
# Pack writing
# ----------------------------------------------------------------------------

# Gallery showcase drawings that must stay at their authored pixel size.
# The fallback actor bank is resampled to fit its compact budget.  Enemy 7's body and the two Tyakuti landing
# frames are single, small drawings that the character and monster galleries
# show 1:1, and the resample made them visibly soft.
NATIVE_GALLERY_TEXTURES = (
    "a/PenisEnemy_1_142x395_142x395",
    "a/udonge_jamp_4_84x270_84x270",
    "a/udonge_Stand_84x270_84x270",
)


def prepare_textures(stage: StageData, fit_memory: bool = True,
                     budget: int = MAX_STAGE_TEXTURE_BYTES):
    """Drop textures no quad/character uses, then fit the stage into Vita memory.

    Streamed H/gallery packs pass fit_memory=False: the Vita viewer uploads
    only a handful of frames at a time, so their authored pixels must stay
    untouched.
    """
    names = list(stage.textures.keys())
    used = {q.tex for q in stage.quads}
    for _cid, key, _w, _h in stage.chars:
        if key in names:
            used.add(names.index(key))
    for _name, _fps, _loop, frames in stage.clips:
        for key, _w, _h in frames:
            if key in names:
                used.add(names.index(key))
    keep = [i for i in range(len(names)) if i in used]
    remap = {old: new for new, old in enumerate(keep)}
    for q in stage.quads:
        q.tex = remap.get(q.tex, 0)
    stage.textures = {names[i]: stage.textures[names[i]] for i in keep}
    total = sum(im.width * im.height * 4 for im in stage.textures.values())
    if fit_memory and total > budget:
        # Keep the visible foreground/platform sheets and the authored stage
        # backdrops at their PC resolution.  These are the layers the player
        # stands on and the scenery the eye reads first.  Stage 1's StageBackImg
        # (stageA_3) and Stage 3's stage3_haikei_* sheets were previously in the
        # generic background pool, so every stage backdrop was resampled even
        # though the PC sources were packed at native size.  Spend memory on
        # those first and fit the remaining detail sheets into what is left.
        def is_foreground(key):
            low = key.lower().replace("＿", "_")
            return bool(re.match(r"stage[a-z]_1($|_)", low))

        def is_backdrop(key):
            low = key.lower().replace("＿", "_")
            # stageA_3 / stageE_3 / stageE_2 / stageG_2 and the stage3
            # haikei sheets are authored backgrounds.  stageF_1 is the large
            # foreground detail sheet (sortingOrder 40000, is_foreground);
            # stageF_2 is the dark rock layer behind it (sortingOrder -14),
            # so it belongs to the backdrop pool.  Without this it fell into
            # the exhausted rest pool, was scaled to a single texel and drew
            # as one flat colour across Stage 2's drop shaft.
            return (low.startswith("stagea_3") or "_haikei_" in low or
                    bool(re.match(r"stage[eg]_[23]($|_)", low)) or
                    low.startswith("stagef_2"))

        screen_total = sum(im.width * im.height * 4
                           for k, im in stage.textures.items()
                           if k in stage.screen_textures)
        back_total = sum(im.width * im.height * 4
                         for k, im in stage.textures.items()
                         if is_backdrop(k) and k not in stage.screen_textures)
        fore_total = sum(im.width * im.height * 4
                         for k, im in stage.textures.items()
                         if is_foreground(k) and k not in stage.screen_textures)
        rest_total = max(0, total - screen_total - back_total - fore_total)

        # A StageBackImg is pinned to the camera at 12.8x5.4 world units.  Keep
        # it native when it fits; otherwise never below 45% of the budget.
        screen_cap = budget * 0.45
        screen_scale = (min(1.0, math.sqrt(screen_cap / screen_total))
                        if screen_total > 0 else 1.0)
        screen_used = screen_total * screen_scale * screen_scale
        # Mid/far layers get a fifth of the budget so stage 2's stageE_2 /
        # stageG_2 still render above the Vita's 544-pixel screen height.
        back_cap = budget * 0.20
        back_scale = (min(1.0, math.sqrt(back_cap / back_total))
                      if back_total > 0 else 1.0)
        back_used = back_total * back_scale * back_scale
        # Terrain keeps every remaining byte; only effects get the leftovers.
        remaining = max(0.0, budget - screen_used - back_used)
        fore_scale = (min(1.0, math.sqrt(remaining / fore_total))
                      if fore_total > 0 else 1.0)
        fore_used = fore_total * fore_scale * fore_scale
        rest_scale = (min(1.0, math.sqrt(max(0.0, remaining - fore_used) / rest_total))
                      if rest_total > 0 else 1.0)
        for key, im in list(stage.textures.items()):
            if key in stage.screen_textures:
                use = screen_scale
            elif is_backdrop(key):
                use = back_scale
            elif is_foreground(key):
                use = fore_scale
            else:
                use = rest_scale
            if use < 0.999 and im.width > 64 and im.height > 64:
                nw = max(1, int(im.width * use))
                nh = max(1, int(im.height * use))
                if key not in NATIVE_GALLERY_TEXTURES and "spiderweb" not in key:
                    stage.textures[key] = im.resize((nw, nh), Image.NEAREST)
        # Texture memory may be reduced, but animation frame dimensions are
        # the authored PC world rects.  Scaling fw/fh here made the player
        # render at 0.89x1.10 instead of the PC 1.34x1.65 and compounds with
        # the enemy art fit.  Keep every clip's logical size untouched.
        total = sum(im.width * im.height * 4 for im in stage.textures.values())
    return total


def write_pack(path: str, stage: StageData, fit_memory: bool = True,
               budget: int = MAX_STAGE_TEXTURE_BYTES):
    tex_bytes = prepare_textures(stage, fit_memory, budget)
    names = list(stage.textures.keys())
    with open(path, "wb") as f:
        f.write(MAGIC)
        f.write(struct.pack("<I", VERSION))
        f.write(struct.pack("<I", len(names)))
        for n in names:
            img = stage.textures[n]
            buf = io.BytesIO()
            img.save(buf, format="PNG", optimize=True)
            data = buf.getvalue()
            nb = n.encode("utf-8")[:63]
            f.write(struct.pack("<B", len(nb)))
            f.write(nb)
            f.write(struct.pack("<II", img.width, img.height))
            f.write(struct.pack("<I", len(data)))
            f.write(data)
        names_idx = {n: i for i, n in enumerate(names)}
        f.write(struct.pack("<I", len(stage.chars)))
        for cid, key, w, h in stage.chars:
            f.write(struct.pack("<Hiff", cid, names_idx[key], w, h))
        # Animation clips.  Every frame names a texture in the same bank, so a
        # character can animate without shipping a separate Unity runtime.
        f.write(struct.pack("<I", len(stage.clips)))
        for name, fps, loop, frames in stage.clips:
            nb = name.encode("utf-8")[:39]
            f.write(struct.pack("<B", len(nb)))
            f.write(nb)
            f.write(struct.pack("<fII", fps, loop, len(frames)))
            for key, fw, fh in frames:
                if key not in names_idx:
                    continue
                f.write(struct.pack("<Iff", names_idx[key], fw, fh))
        f.write(struct.pack("<I", len(stage.quads)))
        for q in stage.quads:
            f.write(struct.pack("<Ii fffffffff BBBB",
                                q.tex, q.order, q.cx, q.cy, q.w, q.h, q.angle,
                                q.u0, q.v0, q.u1, q.v1, q.r, q.g, q.b, q.a))
        f.write(struct.pack("<f II ff I", stage.cell, stage.grid_w, stage.grid_h,
                            stage.grid_ox, stage.grid_oy, len(stage.grid)))
        f.write(stage.grid)
        f.write(struct.pack("<I", len(stage.spawns)))
        for t, eid, x, y, sw, sh in stage.spawns:
            f.write(struct.pack("<BHffff", t, eid, x, y, sw, sh))
        f.write(struct.pack("<ffff", *stage.bounds))
        # v4: one-way platform edges (SurinukeHit EdgeCollider2D).  Storing
        # the authored line segments is only a few hundred bytes and lets the
        # runtime use the exact slope height instead of a raster staircase.
        f.write(struct.pack("<I", len(stage.oneway_segments)))
        for seg in stage.oneway_segments:
            f.write(struct.pack("<ffff", *seg))

    # v5: derive the foreground-aligned floor from the sheet alpha.  Non-stage
    # packs (gallery/H) have no foreground quads and stay at v4.
    try:
        import foreground_floor
        fp = Path(path)
        packed = foreground_floor.read_pack(fp)
        floor = foreground_floor.build_floor(packed)
        if floor is not None:
            packed["covers"] = stage.covers
            foreground_floor.write_pack(fp, packed, floor)
    except Exception as exc:
        print(f"warning: foreground floor not written for {path}: {exc}")


def write_stats(path: str, game_data: dict, enemies: list[dict]):
    keep = ("ID", "Name", "HP", "Atk", "DmgFlame", "MutekiFlame",
            "PlKnockBack", "GameOverNo", "BossFlg", "OneDmgFlg")
    with open(path, "w", encoding="utf-8") as f:
        json.dump({"game": game_data, "enemies": [{k: e.get(k) for k in keep} for e in enemies]},
                  f, ensure_ascii=False, indent=1)


def _render_tmp_label(font: dict, atlas: Image.Image, text: str, size: float) -> Image.Image:
    """Rasterize a label from the game's own TMP SDF glyph atlas."""
    face = font.get("m_FaceInfo") or {}
    point = float(face.get("m_PointSize") or 36.0)
    scale = size / point if point > 0 else 1.0
    chars = {int(c.get("m_Unicode", 0)): c for c in (font.get("m_CharacterTable") or [])}
    glyphs = font.get("m_GlyphTable") or []
    by_index = {int(g.get("m_Index", -1)): g for g in glyphs}
    alpha_atlas = atlas.convert("RGBA").getchannel("A")

    max_bearing = 0.0
    has_descender = False
    for ch in text:
        c = chars.get(ord(ch))
        if not c:
            continue
        g = by_index.get(int(c.get("m_GlyphIndex", -1)))
        if not g:
            continue
        m = g.get("m_Metrics") or {}
        max_bearing = max(max_bearing, float(m.get("m_HorizontalBearingY", 0)) * scale)
        has_descender = has_descender or float(m.get("m_Height", 0)) * scale > max_bearing
    baseline = int(max_bearing + 3)
    canvas_w = max(16, int(sum(
        float((by_index.get(int(chars[ord(ch)].get("m_GlyphIndex", -1)), {}).get("m_Metrics") or {}).get("m_HorizontalAdvance", 0)) * scale
        for ch in text if ord(ch) in chars) + 8))
    canvas_h = baseline + 12
    out = Image.new("RGBA", (canvas_w, canvas_h), (255, 255, 255, 0))
    pen = 4.0
    for ch in text:
        c = chars.get(ord(ch))
        if not c:
            continue
        g = by_index.get(int(c.get("m_GlyphIndex", -1)))
        if not g:
            continue
        r = g.get("m_GlyphRect") or {}
        m = g.get("m_Metrics") or {}
        rw, rh = int(r.get("m_Width", 0)), int(r.get("m_Height", 0))
        if rw <= 0 or rh <= 0:
            pen += float(m.get("m_HorizontalAdvance", 0)) * scale
            continue
        # Unity texture rows and TMP glyph rects use opposite Y origins.
        y0 = alpha_atlas.height - int(r.get("m_Y", 0)) - rh
        crop = alpha_atlas.crop((int(r.get("m_X", 0)), y0,
                                 int(r.get("m_X", 0)) + rw, y0 + rh))
        nw = max(1, round(rw * scale))
        nh = max(1, round(rh * scale))
        crop = crop.resize((nw, nh), Image.BILINEAR)
        # Normalize the SDF threshold so glyph interiors are fully opaque;
        # otherwise the labels look washed out over the dark title art.
        crop = crop.point(lambda v: max(0, min(255, int(((v / 255.0) - 0.30) / 0.22 * 255))))
        gx = int(round(pen + float(m.get("m_HorizontalBearingX", 0)) * scale))
        gy = int(round(baseline - float(m.get("m_HorizontalBearingY", 0)) * scale))
        out.paste((255, 255, 255, 255), (gx, gy), crop)
        pen += float(m.get("m_HorizontalAdvance", 0)) * scale
    box = out.getchannel("A").getbbox()
    if box:
        out = out.crop(box)
    return out


def _solidify_label_right(im: Image.Image, columns: int = 1) -> Image.Image:
    """Make the final glyph's right edge fully opaque.

    The 12 px SDF downscale leaves the last column of the title `3`
    semi-transparent.  On the dark title screen that reads as a cut-off 3.
    Only the rightmost column is raised, so the open left side of the 3 and
    the rest of the font shape stay unchanged.  The pixels come from the PC
    font atlas; no glyph shape is invented.
    """
    out = im.copy()
    alpha = out.getchannel("A")
    px = alpha.load()
    w, h = out.size
    start = max(0, w - max(1, int(columns)))
    for y in range(h):
        for x in range(start, w):
            if px[x, y] > 0:
                px[x, y] = 255
    out.putalpha(alpha)
    return out


def _add_right_bearing(im: Image.Image, columns: int = 1) -> Image.Image:
    """Restore the final glyph's right side bearing from the TMP advance.

    `_render_tmp_label` crops to the ink bbox, which removes the small gap
    between the 3 and the right edge of the PC text box.  Putting it back
    keeps the text box at the PC corner while the 3 stays a little inside it.
    """
    out = Image.new("RGBA", (im.width + max(0, int(columns)), im.height),
                    (255, 255, 255, 0))
    out.alpha_composite(im, (0, 0))
    return out


def _pad_label(im: Image.Image, pad: int = 2) -> Image.Image:
    """Add transparent texels around a label.

    A label that ends exactly on the texture edge loses its last glyph column
    to edge sampling on the Vita.  The PC title `v1.03` is 29 px wide and its
    final `3` sits on that edge, so it needs this padding.
    """
    out = Image.new("RGBA", (im.width + pad * 2, im.height + pad * 2),
                    (255, 255, 255, 0))
    out.alpha_composite(im, (pad, pad))
    return out


def write_damage_digit_atlas(font: dict, atlas: Image.Image, ui_dir: str):
    """Bake the PC damage-number digits from their exact TMP font.

    The DamageNumber prefab uses PixelMplus12-Regular SDF_1 at font size 5
    with <size=-2.75>, i.e. a 2.25-unit glyph.  The atlas is rasterized at
    225 px / 36 pt so the runtime can draw it at 100 px per world unit.
    """
    cell_w, cell_h = 112, 180
    # One row avoids any texture-origin ambiguity on the Vita and keeps the
    # runtime UV mapping to a simple digit/10 slice.
    sheet = Image.new("RGBA", (cell_w * 10, cell_h), (255, 255, 255, 0))
    for i, ch in enumerate("0123456789"):
        img = _render_tmp_label(font, atlas, ch, 225.0)
        if img.width > cell_w or img.height > cell_h - 8:
            k = min((cell_w - 2) / img.width, (cell_h - 8) / img.height)
            img = img.resize((max(1, int(img.width * k)),
                              max(1, int(img.height * k))), Image.BILINEAR)
        # Keep every glyph on one baseline, with 4 px of bottom padding.
        sheet.paste((255, 255, 255, 255),
                    (i * cell_w, cell_h - 4 - img.height), img)
    os.makedirs(ui_dir, exist_ok=True)
    sheet.save(os.path.join(ui_dir, "damage_digits.png"))


def write_menu_labels(env, ui_dir: str, data_dir: str, emit: bool = True):
    """Render the Vita menu labels from the game's PixelMplus font atlas,
    so the menu uses the same letterforms as the PC build.

    emit=False only loads and returns (font, atlas) for callers that need the
    exact TMP metrics, such as the extra Stage 3 clear rows.  It writes nothing.
    """
    if not HAVE_TYPETREE:
        print("  note: TypeTreeGeneratorAPI missing; menu labels use the fallback font")
        return
    scripts = {}
    for o in env.objects:
        if o.type.name != "MonoScript":
            continue
        try:
            ms = o.read()
            scripts[o.path_id] = (ms.m_ClassName, ms.m_Namespace, ms.m_AssemblyName)
        except Exception:
            pass
    ttg = TypeTreeGenerator("2021.3.31f1")
    dll_dir = os.path.join(data_dir, "Managed")
    if not os.path.isdir(dll_dir):
        print("  note: Managed DLL folder missing; menu labels use the fallback font")
        return
    # TypeTreeGenerator resolves assembly references while generating the tree.
    # Load the Unity/.NET dependency closure in order; loading the whole folder
    # hit unresolved mscorlib/netstandard references before the game assemblies.
    for dll in ("mscorlib.dll", "System.dll", "System.Core.dll",
                "System.Runtime.dll", "netstandard.dll",
                "UnityEngine.CoreModule.dll",
                "UnityEngine.SharedInternalsModule.dll",
                "UnityEngine.UIModule.dll", "UnityEngine.UI.dll",
                "UnityEngine.TextRenderingModule.dll",
                "UnityEngine.TextCoreFontEngineModule.dll",
                "UnityEngine.TextCoreTextEngineModule.dll",
                "Unity.TextMeshPro.dll", "Unity.Localization.dll",
                "UnityEngine.Localization.dll",
                "Assembly-CSharp-firstpass.dll", "Assembly-CSharp.dll"):
        path = os.path.join(dll_dir, dll)
        if not os.path.isfile(path):
            continue
        try:
            ttg.load_dll(open(path, "rb").read())
        except Exception:
            pass

    def read_font(name: str):
        for o in env.objects:
            if o.assets_file.name != "sharedassets0.assets" or o.type.name != "MonoBehaviour":
                continue
            raw = o.get_raw_data()
            _, spid = struct.unpack_from("<iq", raw, 16)
            cls, ns, asm = scripts.get(spid, ("", "", ""))
            if cls != "TMP_FontAsset":
                continue
            try:
                api = ttg.get_nodes(asm, ns + "." + cls if ns else cls)
                nodes = TypeTreeNode.from_list([
                    TypeTreeNode(n.m_Level, n.m_Type, n.m_Name, 0, 0, m_MetaFlag=n.m_MetaFlag)
                    for n in api])
                d = o.read_typetree(nodes)
            except Exception:
                continue
            if d.get("m_Name") == name:
                return d, o
        return None, None

    font, fobj = read_font("PixelMplus12-Regular SDF_1")
    if not font:
        print("  WARNING: PixelMplus TMP font not found; menu labels use fallback font")
        return
    atlases = font.get("m_AtlasTextures") or []
    if not atlases:
        return
    atlas_id = atlases[0].get("m_PathID", 0)
    atlas_img = None
    for o in env.objects:
        if o.path_id == atlas_id and o.type.name == "Texture2D" and o.assets_file.name == "sharedassets0.assets":
            try:
                atlas_img = o.read().image
            except Exception:
                pass
            break
    if atlas_img is None:
        print("  WARNING: PixelMplus atlas not found; menu labels use fallback font")
        return
    if not emit:
        return font, atlas_img

    write_damage_digit_atlas(font, atlas_img, ui_dir)

    # Kanji in the stage-select scene come through TMP's font fallbacks.
    # Cubic_11 SDF_Han contains the complete set used by the three stage names
    # and the start prompt; use that atlas so the labels are the PC glyphs
    # rather than Latin transliterations.
    jp_font, jp_obj = read_font("Cubic_11 SDF_Han")
    jp_atlas = None
    jp_atlas_id = ((jp_font.get("m_AtlasTextures") or [{}])[0].get("m_PathID", 0)
                  if jp_font else 0)
    if jp_atlas_id:
        for o in env.objects:
            if o.path_id == jp_atlas_id and o.type.name == "Texture2D" and o.assets_file.name == "sharedassets0.assets":
                try:
                    jp_atlas = o.read().image
                except Exception:
                    pass
                break

    labels = [
        # PC Title.unity root バージョンテキスト: VersonTxtView sets
        # "v" + Application.version (1.03 in globalgamemanagers), TMP
        # PixelMplus12-Regular SDF at 12 px, white, right/bottom aligned.
        # The port label is v1.04 (owner request); the PC bundle stays 1.03.
        ("v1.04", "version.png", 12.0),
        ("Start", "menu_gamestart.png", 24.0),
        ("End", "menu_end.png", 24.0),
        ("Options", "menu_option.png", 24.0),
        # Main-menu Gallery entry, rendered from the same PC TMP font and
        # atlas as the other labels so its letterforms match exactly.
        ("Gallery", "menu_gallery.png", 24.0),
        # Options screen labels, taken from the same PC TMP font.
        ("Option", "option_title.png", 36.0),
        # These are the literal TMP strings in the PC StageSelect scene.
        ("触手洞窟", "stage_name_tentacle.png", 20.0),
        ("白惑湖", "stage_name_haku.png", 20.0),
        ("人塊平原", "stage_name_will.png", 20.0),
        ("決定キーで開始", "stage_go_start.png", 24.0),
        ("Audio", "option_audio.png", 24.0),
        ("KeyConfig(Vita)", "option_keyconfig_vita.png", 24.0),
        ("KeyConfig", "option_keyconfig.png", 24.0),
        ("English", "option_english.png", 24.0),
        ("Language", "option_language.png", 24.0),
        ("Back", "option_back.png", 24.0),
        ("BGM", "option_bgm.png", 24.0),
        ("SE", "option_se.png", 24.0),
        # Options -> Gallery action.  Locked shows the action that unlocks,
        # unlocked shows the action that restores progression gating.
        ("Gallery : Unlock", "option_gallery_unlock.png", 24.0),
        ("Gallery : Lock", "option_gallery_lock.png", 24.0),
        ("Jump", "key_jump.png", 24.0),
        ("Close Attack", "key_close.png", 20.0),
        ("Attack", "key_attack.png", 24.0),
        ("(Ok)", "key_ok.png", 18.0),
        ("(Cancel)", "key_cancel.png", 18.0),
        ("Fire", "key_fire.png", 24.0),
        ("Menu", "key_menu.png", 24.0),
        ("Circle", "value_circle.png", 24.0),
        ("Cross", "value_cross.png", 24.0),
        ("Start", "value_start.png", 24.0),
        ("R1 / R2", "value_fire.png", 24.0),
        ("Triangle", "value_triangle.png", 24.0),
        # In-game Start/pause menu.  PC SelectView uses PixelMplus at 24 px
        # (MenuTitle is 38 px) with the same letterforms as the title menu.
        ("Menu", "menu_header.png", 38.0),
        ("Option", "menu_pause_options.png", 24.0),
        ("Option", "menu_pause_option.png", 24.0),
        ("Select Stage", "menu_stage_select.png", 24.0),
        ("Stage Select", "stage_select_title.png", 24.0),
        ("Restart Level", "menu_restart.png", 24.0),
        ("Exit to Main Menu", "menu_exit.png", 24.0),
        ("Resume", "menu_resume.png", 24.0),
        ("Back to Title", "menu_back_title.png", 24.0),
        ("Close", "menu_close.png", 24.0),
        ("Back to the Stage Selection?", "menu_confirm_stage.png", 24.0),
        ("Back to the Title?", "menu_confirm_title.png", 24.0),
        ("Yes", "menu_yes.png", 24.0),
        ("No", "menu_no.png", 24.0),
    ]
    for text, filename, size in labels:
        try:
            use_font, use_atlas = font, atlas_img
            if any(ord(c) > 127 for c in text) and jp_font is not None and jp_atlas is not None:
                use_font, use_atlas = jp_font, jp_atlas
            im = _render_tmp_label(use_font, use_atlas, text, size)
            if filename == "version.png":
                im = _solidify_label_right(im, 1)
                im = _add_right_bearing(im, 1)
                im = _pad_label(im, 2)
            im.save(os.path.join(ui_dir, filename))
            print(f"  font label {text}: {im.width}x{im.height}")
        except Exception as e:
            print("  WARNING: could not render", text, e)
    return font, atlas_img


def write_audio(game_dir: str, out: str, full: bool = False):
    """Extract the game's AudioClips as WAV files for the native mixer.

    The converter now writes every stage/boss BGM and all sound effects by
    default; --no-audio skips this.  Files stay outside the VPK; no game audio
    is redistributed.
    """
    bundle = os.path.join(game_dir, "DLC", "_main_assets_all.bundle")
    if not os.path.isfile(bundle):
        for root, _dirs, files in os.walk(game_dir):
            if "_main_assets_all.bundle" in files:
                bundle = os.path.join(root, "_main_assets_all.bundle")
                break
    if not os.path.isfile(bundle):
        print("  note: DLC audio bundle not found; title music will be silent")
        return None

    audio_dir = os.path.join(out, "audio")
    bgm_dir = os.path.join(audio_dir, "bgm")
    se_dir = os.path.join(audio_dir, "se")
    os.makedirs(bgm_dir, exist_ok=True)
    os.makedirs(se_dir, exist_ok=True)
    print(f"audio: {bundle}")
    try:
        aenv = UnityPy.load(bundle)
    except Exception as e:
        print("  WARNING: could not read audio bundle:", e)
        return None

    bgm, se = [], []
    total = 0
    for o in aenv.objects:
        if o.type.name != "AudioClip":
            continue
        try:
            clip = o.read()
            samples = list(clip.samples.values())
            if not samples:
                continue
            raw = samples[0]
            name = str(clip.m_Name).replace("/", "_").replace("\\", "_")
            is_bgm = name in BGM_CLIPS
            if not full and not (name in MENU_BGM or name in MENU_SE):
                continue
            path = os.path.join(bgm_dir if is_bgm else se_dir, name + ".wav")
            with open(path, "wb") as f:
                f.write(raw)
            total += len(raw)
            (bgm if is_bgm else se).append(name)
        except Exception as e:
            print("  WARNING: audio clip", getattr(o, "path_id", "?"), e)

    bgm.sort()
    se.sort()
    with open(os.path.join(audio_dir, "index.txt"), "w", encoding="utf-8") as f:
        for name in bgm:
            f.write("BGM " + name + "\n")
        for name in se:
            f.write("SE " + name + "\n")
    print(f"  audio: {len(bgm)} BGM, {len(se)} SE, {total / 1024 / 1024:.1f} MiB"
          f" ({'full' if full else 'title/menu only; use --audio for all'})")
    return {"dir": "audio", "bgm": bgm, "se": se, "full": bool(full)}


# GameOverNo -> Godot/Unity controller name.  These are the exact H-scene
# controller names shipped in the game; the sprite groups keep the same
# names, so the native port can show the original animation frames.
H_SCENES = [
    (0, "gameover_others"),
    (1, "gameover_tentacles"),
    (2, "gameover_frog"),
    (3, "gameover_slime"),
    (4, "gameover_boss1"),
    (8, "gameover_RedSlime"),
    (10, "gameover_WhiteMon"),
    (11, "gameover_Spider"),
    (12, "gameover_Boss2"),
    (13, "gameover_udonge_kadasasi_1"),
    (14, "gameover_udonge_rinkan_1"),
    (15, "gameover_udonge_ryouana"),
    (16, "boss3_gameover"),
]
H_SCENE_IDS = [i for i, _name in H_SCENES]

# Only these drawings actually have the GAME OVER banner baked into them.
# The tentacle, frog and boss1 result drawings are pure character art; their
# result screen adds the banner separately.  Running the cream-pixel cleaner
# on them erased foreheads, ears and hair (the tentacle head was cut off).
H_BAKED_BANNER = {0, 3, 8, 10, 11, 12, 13, 14, 15, 16}

# The exact animator clips each GameOver prefab plays, in order.  The clips'
# SpriteRenderer curves give the real frame order and duration; grouping by
# sprite name alone can include unused drawings or run at the wrong speed.
GAMEOVER_CLIPS = {
    0: ["gameover_others_start", "gameover_others_loop"],
    1: ["gameover_tentacles_loop"],
    2: ["gameover_frog_loop"],
    3: ["gameover_slime_loop"],
    4: ["gameover_boss1_loop", "gameover_boss1_blink"],
    8: ["gameover_RedSlime_Loop"],
    10: ["gameover_WhiteMon_loop"],
    11: ["gameover_Spider_1"],
    12: ["gameover_Boss2_loop"],
    13: ["gameover_udonge_kadasasi_1_loop"],
    14: ["gameover_udonge_rinkan_1_loop"],
    15: ["gameover_udonge_ryouana_loop"],
    16: ["boss3_gameover_loop"],
}


def _clip_index(env):
    """Return {AnimationClip name: clip} for the whole data folder."""
    out = {}
    for o in env.objects:
        if o.type.name != "AnimationClip":
            continue
        try:
            a = o.read()
        except Exception:
            continue
        name = getattr(a, "m_Name", "")
        if name:
            out[name] = a
    return out


def _clip_sprite_list(clip):
    """Exact distinct sprite order and authored duration of one clip."""
    bc = getattr(clip, "m_ClipBindingConstant", None)
    mapping = getattr(bc, "pptrCurveMapping", None) if bc else None
    seen = set()
    sprites = []
    for p in mapping or []:
        pid = getattr(p, "m_PathID", 0)
        if pid in seen:
            continue
        seen.add(pid)
        try:
            sp = p.read()
        except Exception:
            continue
        if sp is not None and getattr(sp, "m_Name", ""):
            sprites.append(sp)
    try:
        stop = float(clip.m_MuscleClip.m_StopTime)
    except Exception:
        stop = 0.0
    return sprites, stop


def _remove_gameover_banner(images, grow=10, dark_grow=16):
    """Erase the baked GAME OVER logo from the gallery CG frames.

    The logo occupies a fixed top-corner region, but the drawing behind it
    moves.  A single fill plate frozen across all frames produced dead
    patches, so each frame is repaired independently: every masked pixel
    takes its colour from the nearest unmasked pixel *of the same drawing*,
    then the patch is lightly smoothed.  The repaired area therefore keeps
    the animation's motion, and a logo sitting over the character is
    replaced with that frame's surrounding skin/cloth instead of a fixed
    background patch.

    The logo's cream fill is the exact same 7414 pixels in every 604/644/
    957-wide result drawing (the PC build flattens one shared overlay into
    them).  Keying on that exact colour keeps the character's cream skin out
    of the mask; the old broad brightness threshold erased whole chests.
    A short dark dilation then catches the ink outline and its shadow.
    """
    import numpy as np
    from collections import deque

    rgb = [np.asarray(im.convert("RGB"), dtype=np.int16) for im in images]
    h, w, _ = rgb[0].shape
    stack = np.stack(rgb)
    # Wide enough for the whole GAME OVER banner (the wide 'others' scene
    # extends past 60% of the image width), but still the top corner where
    # the character never stands in these result drawings.
    xlim, ylim = int(w * 0.8), int(h * 0.35)
    reg = stack[:, :ylim, :xlim]
    mn = reg.min(axis=0)
    mx = reg.max(axis=0)
    base = reg[0]
    static = (mx - mn).max(axis=2) < 30
    # Exact cream of the shared GAME OVER lettering.
    cream = (np.abs(base - np.array([240, 208, 192])).max(axis=2) <= 10)
    mask = cream & static
    if int(mask.sum()) < 500:
        return images, 0

    full = np.zeros((h, w), dtype=bool)
    full[:ylim, :xlim] = mask
    # A short dilation covers the antialiased fringe of the letters.  The
    # per-frame fill reconstructs whatever lies underneath.
    for _ in range(grow):
        d = full.copy()
        d[1:, :] |= full[:-1, :]
        d[:-1, :] |= full[1:, :]
        d[:, 1:] |= full[:, :-1]
        d[:, :-1] |= full[:, 1:]
        full = d
    # The ink outline and drop shadow are static and dark.  Add only dark
    # pixels close to the cream fill, so brows, hair and clothing stay.
    dark = np.zeros((h, w), dtype=bool)
    dark[:ylim, :xlim] = (base.max(axis=2) < 95) & static
    near = full.copy()
    for _ in range(dark_grow - grow):
        d = near.copy()
        d[1:, :] |= near[:-1, :]
        d[:-1, :] |= near[1:, :]
        d[:, 1:] |= near[:, :-1]
        d[:, :-1] |= near[:, 1:]
        near = d
    full |= near & dark

    # Nearest unmasked source for every masked pixel, computed once.  The
    # source coordinates are reused for each frame, so the fill moves with
    # the drawing instead of freezing.
    src_y = np.full((h, w), -1, dtype=np.int32)
    src_x = np.full((h, w), -1, dtype=np.int32)
    q = deque()
    ys, xs = np.nonzero(full)
    for y, x in zip(ys.tolist(), xs.tolist()):
        found = False
        for dy, dx in ((1, 0), (-1, 0), (0, 1), (0, -1),
                       (1, 1), (1, -1), (-1, 1), (-1, -1)):
            ny, nx = y + dy, x + dx
            if 0 <= ny < h and 0 <= nx < w and not full[ny, nx]:
                src_y[y, x] = ny
                src_x[y, x] = nx
                q.append((y, x))
                found = True
                break
        if not found:
            continue
    while q:
        y, x = q.popleft()
        sy, sx = int(src_y[y, x]), int(src_x[y, x])
        for dy, dx in ((1, 0), (-1, 0), (0, 1), (0, -1),
                       (1, 1), (1, -1), (-1, 1), (-1, -1)):
            ny, nx = y + dy, x + dx
            if 0 <= ny < h and 0 <= nx < w and full[ny, nx] and src_y[ny, nx] < 0:
                src_y[ny, nx] = sy
                src_x[ny, nx] = sx
                q.append((ny, nx))

    cleaned = []
    fy = src_y[full]
    fx = src_x[full]
    for im in images:
        rgba = np.array(im.convert("RGBA"))
        arr = rgba[:, :, :3].astype(np.float32)
        arr[full] = arr[fy, fx]
        # Soften only the repaired pixels; their colours still come from
        # this frame, so nothing becomes static.
        for _ in range(3):
            p = np.pad(arr, ((1, 1), (1, 1), (0, 0)), mode="edge")
            sm = (p[:-2, 1:-1] + p[2:, 1:-1] + p[1:-1, :-2] +
                  p[1:-1, 2:] + p[1:-1, 1:-1]) / 5.0
            arr[full] = sm[full]
        rgba[:, :, :3] = np.clip(arr, 0, 255).astype(np.uint8)
        cleaned.append(Image.fromarray(rgba, "RGBA"))
    return cleaned, int(full.sum())


GAMEOVER_PREVIEW_RECTS = {
    # Mirrors gameover_rect_for() in vita/source/game.c: the GameOver prefab
    # rect, pivot and anchor used by the PC scene.
    0: (533.0, 473.0, 0.6135591, 0.4199757, 0.0, 0.0),
    1: (461.0, 485.0, 0.5524213, 0.6562452, 0.2580872, 0.3271122),
    2: (533.0, 473.0, 0.5, 0.5, 0.0, 0.0),
    3: (957.0, 533.0, 0.3155810, 0.4545504, 0.2350159, 0.4283085),
    4: (533.0, 473.0, 0.5220941, 0.4827638, 0.0, 0.0),
}
GAMEOVER_PREVIEW_DEFAULT = (644.0, 533.0, 0.4687106, 0.4508371, 0.0, 0.0)


def gameover_preview(img, gid: int, frame_path: str):
    """Compose the complete GameOver screen used by the gallery icon.

    The gallery pack removes the baked GAME OVER logo from the animation, so
    its first frame alone is not a preview of the result screen (it looked
    like a cropped character card).  Rebuild the scene exactly as the Vita
    renderer does: prefab rect/pivot, black canvas, then the TopWin cave
    frame with the GAME OVER logo.  The result is the full 960x540 screen,
    including the logo and cave opening, instead of the old cropped drawing.
    """
    w, h, px, py, ax, ay = GAMEOVER_PREVIEW_RECTS.get(
        gid, GAMEOVER_PREVIEW_DEFAULT)
    pivot_x = 303.0 + ax
    pivot_y = 293.0 - ay
    cx = pivot_x + w * (0.5 - px)
    cy = pivot_y + h * (py - 0.5)
    dw = 604.0 if gid == 8 else w
    scene = img.convert("RGBA").resize((max(1, int(round(dw))),
                                       max(1, int(round(h)))), Image.NEAREST)
    out = Image.new("RGBA", (960, 540), (0, 0, 0, 255))
    out.alpha_composite(scene, (int(round(cx - dw * 0.5)),
                                int(round(cy - h * 0.5))))
    try:
        frame = Image.open(frame_path).convert("RGBA")
        # TopWin is a Simple 957x540 Image with PreserveAspect off.  The saved
        # sprite is trimmed to 957x533, and the PC renderer stretches it back
        # to that rect; do the same here so the gallery icon matches the scene.
        frame = frame.resize((957, 540), Image.NEAREST)
        out.alpha_composite(frame, (2, 0))
    except Exception as e:
        print(f"  note: gameover frame missing for preview: {e}")
    return out


def _h_pack(frames, fps):
    """Build a single-clip native-resolution animation pack."""
    st = _make_anim_pack()
    refs = []
    for i, img in enumerate(frames):
        key = "a/frame_%d" % i
        add_texture(st, key, img)
        refs.append((key, img.width / PPU_FALLBACK, img.height / PPU_FALLBACK))
    if refs:
        st.clips.append(("h/base", fps, 1, refs))
    return st


def _collect_sprites(env):
    out = []
    for o in env.objects:
        if o.type.name != "Sprite":
            continue
        try:
            s = o.read()
            if s.m_Name:
                out.append(s)
        except Exception:
            pass
    return out


def _sprite_clip(stage: StageData, clip_name: str, sprites, fps: float,
                 max_side: int, loop: int = 1):
    """Append one clip and its frames to a standalone animation pack."""
    # Compose every frame onto one full sprite-rect canvas.  The source
    # drawings are trimmed individually; keeping their trimmed sizes made
    # limbs/mouths change the whole drawing's scale and made animations zoom
    # in game and in the gallery.  A shared canvas keeps the authored pivot
    # and size, adding transparent padding where the trim differs.
    items = []
    max_w = max_h = 0
    ppu = PPU_FALLBACK
    for sp in sprites:
        try:
            geom = sprite_image_and_quad(sp)
        except Exception:
            continue
        if geom is None:
            continue
        img, ox, oy, tw, th, sp_ppu, W, H = geom
        if tw < 1 or th < 1:
            continue
        items.append((sp, img, sp_ppu, W, H, ox, oy))
        max_w = max(max_w, int(round(W)))
        max_h = max(max_h, int(round(H)))
        ppu = sp_ppu
    if not items or max_w < 1 or max_h < 1:
        return

    # Most clips use one sprite rect for every frame.  A few (Tyakuti) switch
    # rect sizes; those need a pivot-centred canvas so the landing frames do
    # not slide by a couple of pixels when the rect origin changes.
    dims = {(int(round(it[3])), int(round(it[4]))) for it in items}
    pivot_mode = len(dims) > 1
    if pivot_mode:
        min_x = min(it[5] for it in items)
        max_x = max(it[5] + it[1].width for it in items)
        min_y = min(it[6] for it in items)
        max_y = max(it[6] + it[1].height for it in items)
        raw_w = int(2 * math.ceil(max(abs(min_x), abs(max_x))) + 2)
        raw_h = int(2 * math.ceil(max(abs(min_y), abs(max_y))) + 2)
    else:
        raw_w, raw_h = max_w, max_h
    cw, ch = raw_w, raw_h
    if max(cw, ch) > max_side:
        scale = max_side / float(max(cw, ch))
        cw = max(1, int(cw * scale))
        ch = max(1, int(ch * scale))
    frames = []
    for sp, img, sp_ppu, W, H, ox, oy in items:
        canvas = Image.new("RGBA", (raw_w, raw_h), (0, 0, 0, 0))
        if pivot_mode:
            x = int(round(raw_w * 0.5 + ox))
            y = int(round(raw_h * 0.5 - (oy + img.height)))
        else:
            rect = sp.m_Rect
            tr = sp.m_RD.textureRect
            x = int(round(float(tr.x) - float(rect.x)))
            y = int(round(raw_h - (float(tr.y) - float(rect.y)) - img.height))
        canvas.alpha_composite(img.convert("RGBA"), (x, y))
        if (cw, ch) != (raw_w, raw_h):
            canvas = canvas.resize((cw, ch), Image.NEAREST)
        key = "a/%s_%dx%d_%dx%d" % (
            re.sub(r"[^A-Za-z0-9_]+", "_", sp.m_Name.strip()),
            raw_w, raw_h, cw, ch)
        add_texture(stage, key, canvas)
        frames.append((key, cw / sp_ppu, ch / sp_ppu))
    if frames:
        stage.clips.append((clip_name, fps, loop, frames))


def _anim_clip_frames(env, clip_name):
    """Return the Sprite references used by a Unity AnimationClip.

    The game uses SpriteRenderer curves, so the clip's PPtr curve mapping is
    the exact frame order.  This is the source animation data, not a guess
    from sprite names.
    """
    for o in env.objects:
        if o.type.name != "AnimationClip":
            continue
        try:
            a = o.read()
            if getattr(a, "m_Name", "") != clip_name:
                continue
            bc = getattr(a, "m_ClipBindingConstant", None)
            mapping = getattr(bc, "pptrCurveMapping", None) if bc else None
            sprites = []
            seen = set()
            for p in mapping or []:
                pid = getattr(p, "m_PathID", 0)
                if pid in seen:
                    continue
                seen.add(pid)
                try:
                    sp = p.read()
                except Exception:
                    continue
                if sp is not None and getattr(sp, "m_Name", ""):
                    sprites.append(sp)
            if not sprites:
                return [], 12.0

            # H scenes serialize the same sprite list twice (two curves); the
            # second copy is not a second playback pass.  Keep the first
            # occurrence of each drawing only, so H_saimin is 8 drawings over
            # 0.8 s rather than 16-18 and red_H_loop is 56 over 7.03 s.
            # A few clips list the final pose first (Attack_2: 5,1,2,3,4);
            # rotate that lone out-of-order opener to the end.
            def frame_no(sp):
                m = re.search(r"(\d+)$", sp.m_Name)
                return int(m.group(1)) if m else 0
            nums = [frame_no(sp) for sp in sprites]
            if len(nums) > 2 and nums[0] > nums[1] and all(
                    nums[i] < nums[i + 1] for i in range(1, len(nums) - 1)):
                sprites = sprites[1:] + sprites[:1]
            # Play distinct keyframes across the authored clip duration.
            # This is the PC speed; the old fixed 60 fps made state
            # animations run several times too fast on Vita.
            stop = 0.0
            try:
                stop = float(a.m_MuscleClip.m_StopTime)
            except Exception:
                stop = 0.0
            if stop > 0.001:
                fps = len(sprites) / stop
                if fps < 1.0:
                    fps = 1.0
                if fps > 120.0:
                    fps = 120.0
                return sprites, fps
            return sprites, 60.0
        except Exception:
            continue
    return [], 12.0


def _make_anim_pack() -> StageData:
    st = StageData()
    st.grid = bytes(1)
    st.grid_w = st.grid_h = 1
    st.cell = 1.0
    st.bounds = (-10.0, -10.0, 10.0, 10.0)
    return st


def _pack_frame_image(path: str, clip_name: str):
    """Read the first PNG frame of one clip from an already-written pack."""
    with open(path, "rb") as f:
        b = f.read()
    if len(b) < 16 or b[:4] != MAGIC:
        return None
    off = 12
    ntex = struct.unpack_from("<I", b, 8)[0]
    texs = []
    for _ in range(ntex):
        nl = b[off]
        off += 1 + nl
        w, h, blen = struct.unpack_from("<III", b, off)
        off += 12
        texs.append((w, h, b[off:off + blen]))
        off += blen
    nch = struct.unpack_from("<I", b, off)[0]
    off += 4 + nch * 18
    ncl = struct.unpack_from("<I", b, off)[0]
    off += 4
    for _ in range(ncl):
        nl = b[off]
        off += 1
        name = b[off:off + nl].decode("utf-8", "replace")
        off += nl
        _fps, _loop, nf = struct.unpack_from("<fII", b, off)
        off += 12
        frames = []
        for _f in range(nf):
            frames.append(struct.unpack_from("<Iff", b, off))
            off += 12
        if name == clip_name and frames:
            idx = frames[0][0]
            if 0 <= idx < len(texs):
                _w, _h, png = texs[idx]
                return Image.open(io.BytesIO(png)).convert("RGBA")
    return None


def write_gallery_thumbs(gal_dir: str, ui_dir: str):
    """Native-resolution monster thumbnails for the gallery grid.

    The grid used to sample the 12 MiB fallback actor sheet, so its monsters
    were the only visibly soft art in the gallery.  Crop the transparent
    authored canvas and keep the drawing at its native pixels in a small UI
    texture.
    """
    os.makedirs(ui_dir, exist_ok=True)
    for eid in range(1, 10):
        img = _pack_frame_image(os.path.join(gal_dir, f"e{eid}.udp"),
                                f"e{eid}/base")
        if img is None:
            continue
        box = img.getbbox()
        if box:
            img = img.crop(box)
        # Small UI texture; preserve every authored pixel up to 256 px.
        if max(img.width, img.height) > 256:
            k = 256.0 / max(img.width, img.height)
            img = img.resize((max(1, int(img.width * k)),
                              max(1, int(img.height * k))), Image.NEAREST)
        img.save(os.path.join(ui_dir, f"gallery_mon_{eid}.png"))


def add_boss2_down(st: StageData, env) -> bool:
    """Append boss_2_down (the authored collapsed pose) to an e12 bank.

    Stage2Boss.BossEndEffect calls Boss2View.PlayAnime("down") at the big
    explosion.  gallery/e12.udp is owner-protected gallery art and its MON7
    motion list never plays the death pose, so the stage-only e12 bank carries
    the same authored clips plus this one; the NPC loader uses it for e12
    while the gallery keeps its original pack byte for byte.
    """
    if any(name == "e12/boss_2_down" for name, _, _, _ in st.clips):
        return False
    frames, fps = _anim_clip_frames(env, "boss_2_down")
    if not frames:
        return False
    _sprite_clip(st, "e12/boss_2_down", frames, fps, 560)
    return True


def write_stage2_shots(env, out: str) -> str:
    """Write the Stage-2 enemy projectile drawings at native resolution.

    The 12 MiB actor bank resamples WhiteMonBullet to 89x37 and the spider
    thread to 37x33.  Stage 2 draws those frames larger than the thumbnails,
    so keep the authored pixels in a small stage-only bank, cropped around the
    original canvas centre so the PC sprite offset is unchanged.  RedSlimeBullet
    has its own e9_ball.udp.
    """
    st = _make_anim_pack()
    sprites = _collect_sprites(env)

    def group(pattern):
        rx = re.compile(pattern)

        def frame_no(s):
            m = re.search(r"(\d+)$", s.m_Name)
            return int(m.group(1)) if m else 0

        return sorted((s for s in sprites if rx.match(s.m_Name or "")),
                      key=frame_no)

    # Use the authored AnimationClips, not numbered sprite groups.  The
    # WhiteMon bullet clips are one-shot drawings (shot .16 s, zannyo .56 s,
    # air .24 s, tyakudan .48 s); looping them made the mouth and air shots
    # restart every few frames instead of holding their final pose.
    for source_name, clip_name, max_side in (
            ("WhiteMonBullet_shot", "e10/shot", 512),
            ("WhiteMonBullet_zannyo", "e10/shot_zannyo", 512),
            ("WhiteMonBullet_Air_air", "e10/shot_air", 512),
            ("WhiteMonBullet_Air_tyakudan", "e10/shot_air_ground", 512),
            ("WhiteMonBullet_ZAir_air", "e10/shot_air_zannyo", 512),
            ("WhiteMonBullet_ZAir_tyakudan", "e10/shot_air_zannyo_ground", 512)):
        frames, fps = _anim_clip_frames(env, source_name)
        if frames:
            _sprite_clip(st, clip_name, frames, fps, max_side, loop=0)
    # Boss2Bullet and Boss2HobakuBullet are single authored drawings.
    _sprite_clip(st, "e11/thread", group(r"^spider_ito2$"), 1.0, 512,
                 loop=0)
    _sprite_clip(st, "e12/hobaku", group(r"^boss_web$"), 1.0, 512,
                 loop=0)

    # The authored 416x172 canvases are mostly transparent padding (the
    # WhiteMon bullet itself is about 58x28).  Crop every clip around the
    # original canvas centre so the sprite keeps its PC offset from the
    # transform, but drop the empty padding instead of uploading it.
    def crop_clip(clip_name):
        for i, (name, fps, loop, frames) in enumerate(st.clips):
            if name != clip_name or not frames:
                continue
            images = [st.textures[k] for k, _fw, _fh in frames]
            boxes = [im.getbbox() for im in images if im.getbbox()]
            if not boxes:
                return
            minx = min(b[0] for b in boxes)
            miny = min(b[1] for b in boxes)
            maxx = max(b[2] for b in boxes)
            maxy = max(b[3] for b in boxes)
            w, h = images[0].size
            cx, cy = w * 0.5, h * 0.5
            half_w = min(max(cx - minx, maxx - cx) + 2, cx, w - cx)
            half_h = min(max(cy - miny, maxy - cy) + 2, cy, h - cy)
            left, right = int(round(cx - half_w)), int(round(cx + half_w))
            top, bottom = int(round(cy - half_h)), int(round(cy + half_h))
            for key, _fw, _fh in frames:
                st.textures[key] = st.textures[key].crop(
                    (left, top, right, bottom))
            new_frames = [(key, (right - left) / 100.0,
                           (bottom - top) / 100.0)
                          for key, _fw, _fh in frames]
            st.clips[i] = (name, fps, loop, new_frames)
            return

    for clip_name in ("e10/shot", "e10/shot_zannyo", "e10/shot_air",
                      "e10/shot_air_ground", "e10/shot_air_zannyo",
                      "e10/shot_air_zannyo_ground", "e11/thread",
                      "e12/hobaku"):
        crop_clip(clip_name)
    path = os.path.join(out, "stage2_shot.udp")
    write_pack(path, st, fit_memory=False)
    vram = sum(im.width * im.height * 4 for im in st.textures.values())
    print(f"  stage2_shot: {len(st.clips)} clips, "
          f"{vram / (1024 * 1024):.2f} MiB VRAM, "
          f"{os.path.getsize(path) / (1024 * 1024):.2f} MiB file")
    return path


def write_actor_animation(env, out: str, fit_memory: bool = True,
                          budget: int = MAX_ACTOR_TEXTURE_BYTES):
    """Extract player, enemy and boss animation frames into one pack.

    The original scenes use several AnimatorControllers per character.  The
    sprite names are stable and numbered; grouping those names gives the exact
    drawings in the exact order, without needing the Unity runtime.
    """
    sprites = _collect_sprites(env)
    by_name = {s.m_Name: s for s in sprites if s.m_Name}
    st = _make_anim_pack()

    def group(pattern):
        rx = re.compile(pattern)
        def frame_no(s):
            m = re.search(r"(\d+)$", s.m_Name)
            return int(m.group(1)) if m else 0
        return sorted((s for n, s in by_name.items() if rx.match(n)), key=frame_no)

    # The player also has authored Unity clips.  Use those exact drawing
    # sequences and authored durations instead of grouping every numbered
    # sprite at a guessed fps.
    # loop=1 for held/idle cycles; loop=0 for one-shot actions so the last
    # authored pose is held instead of the animation restarting.
    player_clips = [
        ("Stand", "pl/stand", 1),
        ("Stand", "pl/stand_pose", 1),
        ("Run", "pl/run", 1),
        ("Crouch_down", "pl/crouch", 0),
        ("Crouch_up", "pl/crouch_up", 0),
        ("Jump_Up", "pl/jump_up", 0),
        ("Jump_Top", "pl/jump", 1),
        ("Jump_Btm", "pl/jump_btm", 0),
        ("Tyakuti", "pl/tyakuti", 0),
        ("Attack_Shot_Stand", "pl/shot_stand", 0),
        ("Attack_Shot_Air", "pl/shot_air", 0),
        ("Attack_1", "pl/attack1", 0),
        ("Attack_2", "pl/attack2", 0),
        ("Jump_Atk", "pl/jump_attack", 0),
        ("Down_1", "pl/down", 0),
        ("Down_2", "pl/down2", 0),
        ("udonge_run_kougeki_1", "pl/run_attack1", 0),
        ("udonge_run_kougeki2", "pl/run_attack2", 0),
    ]
    for source_name, clip_name, loop in player_clips:
        frames, fps = _anim_clip_frames(env, source_name)
        if frames:
            _sprite_clip(st, clip_name, frames, fps, 420, loop)

    # The sleeping/captured drawing is a single held sprite in the PC scene.
    _sprite_clip(st, "pl/saimin", group(r"^udonge_saimin_0$"), 1.0, 420)

    # The captured player animation that plays in the H scene before the
    # game-over CG.  It is a real eight-frame clip (not the static saimin
    # drawing), so the gallery can show the authored motion.
    frames, fps = _anim_clip_frames(env, "udonge_H_saimin")
    if frames:
        _sprite_clip(st, "pl/H_saimin", frames, fps, 420)

    # Projectile art from the same source atlases.  These replace the
    # coloured rectangles the early port drew for shots and webs.
    for name, pattern, fps, max_side in [
            ("bullet/udonge", r"^udonge_bullet$", 1.0, 64),
            ("bullet/white", r"^WhiteMonBullet \d+$", 24.0, 320),
            ("bullet/white_air", r"^WhiteMonBullet_Air \d+$", 24.0, 160),
            ("bullet/red", r"^Slime_red_ball \d+$", 20.0, 160),
            ("bullet/thread", r"^spider_ito2$", 1.0, 160),
            ("bullet/web", r"^spiderweb_\d+$", 8.0, 380)]:
        _sprite_clip(st, name, group(pattern), fps, max_side)

    # Red-slime H uses a separate player controller.  These are the exact
    # H0/H1.1/H2/H3/H4/H5/H6 source clips used by State_Pl_RedSlime_*.
    for source_name, clip_name in [
            ("Udonge_RedSlime_H0", "pl/red_H0"),
            ("Udonge_RedSlime_H1", "pl/red_H1"),
            ("Udonge_RedSlime_H1.1", "pl/red_H1_1"),
            ("Udonge_RedSlime_H2", "pl/red_H2"),
            ("Udonge_RedSlime_H3", "pl/red_H3"),
            ("Udonge_RedSlime_H4", "pl/red_H4"),
            ("Udonge_RedSlime_H4.1", "pl/red_H4_1"),
            ("Udonge_RedSlime_H5", "pl/red_H5"),
            ("Udonge_RedSlime_H6", "pl/red_H6"),
            ("Udonge_RedSlime_Loop", "pl/red_H_loop")]:
        frames, fps = _anim_clip_frames(env, source_name)
        if frames:
            _sprite_clip(st, clip_name, frames, fps, 420)

    # EnemyDatas ID -> sprite prefix.  IDs follow gssDataBase.json exactly.
    enemy_groups = [
        (1, "tentacle", 340),
        (2, "frog", 440),
        (3, "Slime_Blue", 360),
        (4, "boss_1_mouth", 560),
        (5, "leech", 340),
        (6, "leech", 340),
        (7, "PenisEnemy", 440),
        (8, "tentacle_floor", 360),
        (9, "RedSlime", 460),
        (10, "WhiteMon", 520),
        (11, "spider", 500),
        (12, "boss_2", 560),
        (13, "udonge_enemy", 460),
        (14, "boss_3", 600),
        (16, "stage3_wall_break", 360),
        (41, "boss1_tentacle", 440),
    ]
    max_side_by_id = {}
    for eid, prefix, max_side in enemy_groups:
        rx = r"^%s[ _]\d+$" % re.escape(prefix)
        _sprite_clip(st, "e%d/base" % eid, group(rx), 12.0, max_side)
        max_side_by_id[eid] = max_side

    # Spider web (Enemy 15) has no AnimationClip: EmSpiderWebView is a single
    # SpriteRenderer using spiderweb_1/2/3.  The old boss_web prefix matched
    # nothing in the stage scenes, so all ~20 webs in Stage 2 spawned with no
    # drawing at all while their 3.3x2.7 solid barrier still blocked the path.
    # Stage 2 authors three web variants: 蜘蛛の巣 (spiderweb_2), _2 Variant
    # (spiderweb_1) and _3 Variant (spiderweb_3).  Keep all three native so
    # each spawn draws its own authored size instead of one common card.
    for sprite_name, clip_name in (("spiderweb_2", "e15/base"),
                                   ("spiderweb_1", "e15/base_2"),
                                   ("spiderweb_3", "e15/base_3")):
        web_sprite = by_name.get(sprite_name)
        if web_sprite is not None:
            _sprite_clip(st, clip_name, [web_sprite], 12.0, 520, loop=1)

    # Enemy 7 has no authored frame AnimationClip.  Its PC counterpart is a
    # DOTween bob: Enemy7Core moves up 1.275 units over 2 s and back with an
    # InOutQuart ease.  Keep the authored body and eye drawings here; the
    # gallery adds the eye blink and that exact vertical motion at draw time.
    penis_body = by_name.get("PenisEnemy_1")
    penis_core = by_name.get("PenisEnemy_weakpoint_1")
    penis_tip = by_name.get("PenisEnemy_3")
    penis_eye = next((s for s in sprites
                      if s.m_Name == "PenisEnemy_2" and
                      round(s.m_Rect.width) == 21 and
                      round(s.m_Rect.height) == 21), None)
    if penis_body:
        _sprite_clip(st, "e7/stand", [penis_body], 12.0, 440, loop=1)
    if penis_core:
        _sprite_clip(st, "e7/core", [penis_core], 12.0, 440, loop=1)
    if penis_tip:
        _sprite_clip(st, "e7/tip", [penis_tip], 12.0, 440, loop=1)
    if penis_eye:
        _sprite_clip(st, "e7/eye", [penis_eye], 12.0, 440, loop=1)

    # Real state clips, taken from the animation clips' SpriteRenderer PPtr
    # curves.  The numbered-base grouping above remains the fallback; these
    # allow the renderer to choose idle, attack, jump, hurt and H drawings.
    enemy_clip_sources = [
        (1, ["tentacle_loop", "tentacle_stand", "tentacle_attack",
             "tentacle_orgasm_1", "tentacle_orgasm_2",
             "tentacle_orgasm_3_loop", "tentacle_botu"]),
        (2, ["frog_stand", "frog_jump_1", "frog_jump_2", "frog_jump_3",
             "frog_sex_loop", "frog_sex_2", "frog_ejaculation"]),
        (3, ["Slime_Blue_stand", "Slime_Blue_attack", "Slime_Blue_H_loop"]),
        (4, ["boss_1_mouth_loop", "boss_1_mouth_attack"]),
        (5, ["leech_stand", "leech_walk", "leech_spawn"]),
        (6, ["leech_stand", "leech_walk"]),
        (8, ["tentacle_floor_loop"]),
        (9, ["RedSlime_stand", "RedSlime_attack", "RedSlime_jamp",
             "RedSlime_jamp_down"]),
        (10, ["WhiteMon_wait", "WhiteMon_shot", "WhiteMon_Fuck",
              "WhiteMon_FuckEnd"]),
        (11, ["spider_wait", "spider_walk", "spider_fall",
              "spider_sex1", "spider_sex2", "spider_syasei1",
              "spider_syasei2"]),
        (12, ["boss_2_N", "boss_2_A1", "boss_2_A2", "boss_2_A3",
              "boss_2_J", "boss_2_fall", "boss_2_tyakuti",
              "boss_2_hobaku", "boss_2_yobi_hobaku",
              "boss_2_h_H", "boss_2_h_success", "boss_2_h_syasei"]),
        (13, ["udonge_enemy_Wait", "udonge_enemy_Dash", "udonge_enemy_Jump",
              "udonge_enemy_Fall", "udonge_enemy_Down",
              "udonge_enemy_H1", "udonge_enemy_H1_1", "udonge_enemy_H1_2",
              "udonge_enemy_H1_3", "udonge_enemy_H2", "udonge_enemy_H2_1",
              "udonge_enemy_H2_2", "udonge_enemy_H3", "udonge_enemy_H3_1",
              "udonge_enemy_H3_2", "udonge_enemy_H3_3", "udonge_enemy_H4",
              "udonge_enemy_H4_1", "udonge_enemy_H5", "udonge_enemy_H5_1",
              "udonge_enemy_H6", "udonge_enemy_H6_1"]),
        (14, ["boss_3_float", "boss_3_chage", "boss_3_chage_kaisi",
              "boss_3_attack", "boss_3_attack_chage", "boss_3_attack_oku",
              "boss_3_hurimuki", "boss_3_gekiha"]),
        (41, ["boss1_tentacle_loop"]),
    ]
    for eid, names in enemy_clip_sources:
        max_side = max_side_by_id.get(eid, 520)
        for source_name in names:
            frames, fps = _anim_clip_frames(env, source_name)
            if frames:
                # The RedSlime controller marks jamp/jamp_down loop=false:
                # hold their final authored pose instead of replaying them.
                loop = 0 if source_name in ("RedSlime_jamp",
                                             "RedSlime_jamp_down") else 1
                _sprite_clip(st, "e%d/%s" % (eid, source_name),
                             frames, fps, max_side, loop=loop)

    # Native-resolution gallery banks, one per gallery entry.  The gameplay
    # bank is resampled to fit Vita texture memory, which is fine at stage
    # scale but visibly soft when the gallery enlarges a sprite 2-4x.  Each
    # entry pack holds only that character/monster's drawings, so the viewer
    # can keep every pixel authored while loading just 0.3-18 MiB at a time.
    gal_dir = os.path.join(out, "gallery")
    os.makedirs(gal_dir, exist_ok=True)
    gal_total = 0.0
    # Extra enemy banks (10..16, 41) are not gallery entries but keep the
    # gameplay NPCs at authored resolution too; the stage loader only opens
    # the ids that stage actually spawns.
    for prefix in ["pl"] + ["e%d" % i for i in range(1, 17)] + ["e41"]:
        # e15 is the Stage 2 spider web.  Its single native 360x303 drawing is
        # kept in actors.udp; a separate gallery entry would add a new file to
        # the owner-protected gallery pack tree for a monster that has no
        # gallery entry.  The stage NPC loader uses the actor bank for it.
        if prefix == "e15":
            continue
        gal = _make_anim_pack()
        gal_keys = set()
        for name, fps, loop, frames in st.clips:
            if not name.startswith(prefix + "/"):
                continue
            gal.clips.append((name, fps, loop, frames))
            for key, _fw, _fh in frames:
                if key in st.textures and key not in gal_keys:
                    gal_keys.add(key)
                    gal.textures[key] = st.textures[key]
        if not gal.clips:
            continue
        gal_path = os.path.join(gal_dir, prefix + ".udp")
        write_pack(gal_path, gal, fit_memory=False)
        gmb = os.path.getsize(gal_path) / (1024 * 1024)
        gal_total += gmb
        print(f"  gallery/{prefix}: {len(gal.clips)} clips, {gmb:.1f} MiB")
        if prefix == "e13":
            # Stage 3's fifteen fake-Udonge props need native art, but the
            # full 20.6 MiB gallery bank cannot fit beside the 68 MiB stage.
            # Ship only the authored movement clips (the first 32 drawings,
            # 4.5 MiB) as a separate stage bank; H streams h/fake13.udp.
            e13_stage = _make_anim_pack()
            e13_stage_keys = set()
            e13_move = {"Wait", "Dash", "Jump", "Fall", "Down"}
            for name, fps, loop, frames in gal.clips:
                short = name.rsplit("/", 1)[-1].replace("udonge_enemy_", "")
                if short not in e13_move:
                    continue
                e13_stage.clips.append((name, fps, loop, frames))
                for key, _fw, _fh in frames:
                    if key in gal.textures and key not in e13_stage_keys:
                        e13_stage_keys.add(key)
                        e13_stage.textures[key] = gal.textures[key]
            if e13_stage.clips:
                # game.c loads this lean bank from the data root, not gallery.
                e13_path = os.path.join(out, "e13_stage.udp")
                write_pack(e13_path, e13_stage, fit_memory=False)
                print(f"  e13_stage: {len(e13_stage.clips)} clips, "
                      f"{os.path.getsize(e13_path) / (1024 * 1024):.1f} MiB")
        if prefix == "e14":
            # Stage3BossGimmick draws the authored fake Boss 3 with the same
            # two animation states the script probes.  Ship only those draws
            # instead of the 15.6 MiB full Boss 3 gallery bank.
            fake = _make_anim_pack()
            fake_keys = set()
            fake_keep = {"boss_3_float", "boss_3_hurimuki", "boss_3_chage",
                         "boss_3_chage_kaisi", "boss_3_attack_oku"}
            for name, fps, loop, frames in gal.clips:
                short = name.rsplit("/", 1)[-1]
                if short not in fake_keep:
                    continue
                fake.clips.append((name, fps, loop, frames))
                for key, _fw, _fh in frames:
                    if key in gal.textures and key not in fake_keys:
                        fake_keys.add(key)
                        fake.textures[key] = gal.textures[key]
            if fake.clips:
                fake_path = os.path.join(out, "e14_stage.udp")
                write_pack(fake_path, fake, fit_memory=False)
                print(f"  e14_stage: {len(fake.clips)} clips, "
                      f"{os.path.getsize(fake_path) / (1024 * 1024):.1f} MiB")
    # Stage-only e12 bank (see add_boss2_down): the authored e12 clips plus
    # the boss's death pose.  tools/build_e12_stage.py rebuilds the same file
    # from the shipped gallery/e12.udp.
    e12_stage = _make_anim_pack()
    e12_keys = set()
    for name, fps, loop, frames in st.clips:
        if not name.startswith("e12/"):
            continue
        copied = []
        for key, fw, fh in frames:
            if key in st.textures and key not in e12_keys:
                e12_keys.add(key)
                e12_stage.textures[key] = st.textures[key]
            copied.append((key, fw, fh))
        e12_stage.clips.append((name, fps, loop, copied))
    if add_boss2_down(e12_stage, env):
        e12_path = os.path.join(out, "e12_stage.udp")
        write_pack(e12_path, e12_stage, fit_memory=False)
        print(f"  e12_stage: {len(e12_stage.clips)} clips, "
              f"{os.path.getsize(e12_path) / (1024 * 1024):.2f} MiB")

    # Native red-slime projectile frames.  The resident actor bank resamples
    # Slime_red_ball to 44x43 while its 160x155 frame is drawn about 102 px
    # wide, so the Stage-2 ball was a 2.3x upscale of a thumbnail.  160 px
    # gives 3.6x the linear resolution at the same logical size, and costs
    # 1.6 MiB next to the 68 MiB stage.
    ball = _make_anim_pack()
    ball_frames = group(r"^Slime_red_ball \d+$")
    if ball_frames:
        ball_ground, ball_ground_fps = _anim_clip_frames(
            env, "Slime_red_ball_ground")
        ball_miss, ball_miss_fps = _anim_clip_frames(
            env, "Slime_red_ball_miss")
        if ball_ground:
            _sprite_clip(ball, "e9/ball_ground", ball_ground,
                         ball_ground_fps, 160)
        if ball_miss:
            _sprite_clip(ball, "e9/ball_miss", ball_miss, ball_miss_fps, 160)
        # 160 px keeps the authored 1.6x1.55 world frame the gameplay bank
        # uses (the same max_side as bullet/red) at ~1:1 for the ~102 px the
        # ball is drawn at.
        _sprite_clip(ball, "e9/ball", ball_frames, 20.0, 160)
        # Not under gallery/: that tree is owner-protected gallery art.
        ball_path = os.path.join(out, "e9_ball.udp")
        write_pack(ball_path, ball, fit_memory=False)
        print(f"  e9_ball: {len(ball.clips)} clips, "
              f"{os.path.getsize(ball_path) / (1024 * 1024):.2f} MiB")
    write_stage2_shots(env, out)

    # Other1/Tatie is not an enemy prefix, so it needs its own pack.  Without
    # it the PC thumbnail opens a black viewer in the last gallery row.  These
    # are the exact GameUiView clips used by GalleryBtnView: tatie_1,
    # tatie_1.1, tatie_2, tatie_3, tatie_saimin and tatie_damege.
    tatie_sources = [
        ("stand", "tatie_1"),
        ("stand_70", "tatie_2"),
        ("stand_40", "tatie_3"),
        ("saimin", "tatie_saimin"),
        ("damage", "tatie_damege"),
    ]
    gal = _make_anim_pack()
    for clip_name, source_name in tatie_sources:
        frames, fps = _anim_clip_frames(env, source_name)
        if frames:
            _sprite_clip(gal, "tatie/%s" % clip_name, frames, fps, 700)
    if gal.clips:
        gal_path = os.path.join(gal_dir, "tatie.udp")
        write_pack(gal_path, gal, fit_memory=False)
        gmb = os.path.getsize(gal_path) / (1024 * 1024)
        gal_total += gmb
        print(f"  gallery/tatie: {len(gal.clips)} clips, {gmb:.1f} MiB")
    print(f"  gallery: {gal_total:.1f} MiB total")

    # Fake Udonge's in-world H pack.  The gameplay actor bank carries the same
    # 22 clips resampled to 68x42; State_NUdonge_Fuck runs at a 1.35 close-up,
    # so stream only these authored 242x152 drawings (about 2 MiB) while the
    # stage stays resident.  gallery/e13.udp is 20 MiB because it also carries
    # every walk/dash drawing and the full-size gallery frames.
    h_dir = os.path.join(out, "h")
    os.makedirs(h_dir, exist_ok=True)
    fake_h = _make_anim_pack()
    fake_keys = set()
    # Only the clips State_NUdonge_Fuck actually plays.  H1_3/H2_2/H3_2/H3_3
    # are gallery-only drawings and would add unused frames to the stream.
    fake_used = {"H1", "H1_1", "H1_2", "H2", "H2_1", "H3", "H3_1",
                 "H4", "H4_1", "H5", "H5_1", "H6", "H6_1"}
    for name, fps, loop, frames in st.clips:
        short = name.rsplit("/", 1)[-1].replace("udonge_enemy_", "")
        if not name.startswith("e13/udonge_enemy_H") or short not in fake_used:
            continue
        fake_h.clips.append((name, fps, loop, frames))
        for key, _fw, _fh in frames:
            if key in st.textures and key not in fake_keys:
                fake_keys.add(key)
                fake_h.textures[key] = st.textures[key]
    if fake_h.clips:
        fake_path = os.path.join(h_dir, "fake13.udp")
        write_pack(fake_path, fake_h, fit_memory=False)
        print(f"  h/fake13: {len(fake_h.clips)} clips, "
              f"{os.path.getsize(fake_path) / (1024 * 1024):.1f} MiB")
    write_gallery_thumbs(gal_dir, os.path.join(out, "ui"))

    path = os.path.join(out, "actors.udp")
    write_pack(path, st, fit_memory=fit_memory, budget=budget)
    mb = os.path.getsize(path) / (1024 * 1024)
    print(f"  actors: {len(st.clips)} clips, {mb:.1f} MiB")
    return {"file": "actors.udp", "clips": len(st.clips)}


def write_h_scenes(env, out: str, ui_dir: str | None = None, only_ids=None):
    """Write the native H/game-over animation packs.

    h/<id>.udp   - real game-over scenes, complete with the GAME OVER banner.
    hg/<id>.udp  - gallery copies with the banner removed.

    Frames stay at their authored resolution; the Vita viewer uploads only
    the few frames it is showing, so an 84-frame 604x533 scene still fits in
    texture memory.  Timing comes from the clips' authored durations.
    """
    clips = _clip_index(env)
    sprites = _collect_sprites(env)
    by_name = {s.m_Name: s for s in sprites if s.m_Name}
    hdir = os.path.join(out, "h")
    gdir = os.path.join(out, "hg")
    os.makedirs(hdir, exist_ok=True)
    os.makedirs(gdir, exist_ok=True)
    for gid, prefix in H_SCENES:
        if only_ids is not None and gid not in only_ids:
            continue
        names = GAMEOVER_CLIPS.get(gid, [])
        chosen = []
        total_time = 0.0
        for name in names:
            clip = clips.get(name)
            if clip is None:
                continue
            seq, stop = _clip_sprite_list(clip)
            chosen.extend(seq)
            total_time += stop
        if not chosen:
            # Fallback for variants whose clip names differ: numbered sprites.
            rx = re.compile(r"^%s[ _](\d+)$" % re.escape(prefix))
            numbered = []
            for n, s in by_name.items():
                m = rx.match(n)
                if m:
                    numbered.append((int(m.group(1)), s))
            chosen = [s for _i, s in sorted(numbered, key=lambda p: p[0])]
            total_time = len(chosen) / 12.0
        # PC game-over flipbooks are authored at 12 fps.  Deriving a single
        # fps from (frames / summed clip stops) made the combined start+loop
        # packs (especially boss1) play at 3-6 fps or too fast.  Every H and
        # gallery pack uses the authored 12 fps cadence instead.
        fps = 12.0

        # Rebuild every drawing on its original Sprite rect canvas so frames
        # with different trim bounds still align exactly (the PC renderer
        # positions the full rect, not the trimmed pixels).
        geoms = []
        cw = ch = 0
        for sp in chosen:
            try:
                geom = sprite_image_and_quad(sp)
            except Exception:
                continue
            if geom is not None and geom[3] >= 1 and geom[4] >= 1:
                rect = sp.m_Rect
                tr = sp.m_RD.textureRect
                # Bottom-left position of the trimmed drawing inside its
                # full Sprite rect, exactly as the PC SpriteRenderer uses it.
                tx = float(tr.x) - float(rect.x)
                ty = float(tr.y) - float(rect.y)
                geoms.append((geom, tx, ty))
                cw = max(cw, int(round(rect.width)))
                ch = max(ch, int(round(rect.height)))
        images = []
        for geom, tx, ty in geoms:
            img = geom[0]
            canvas = Image.new("RGBA", (cw, ch), (0, 0, 0, 0))
            canvas.alpha_composite(img.convert("RGBA"),
                                   (int(round(tx)),
                                    int(round(ch - ty - img.height))))
            images.append(canvas)
        if not images:
            print(f"  WARNING: no frames for H {gid}")
            continue

        if gid == 8 and total_time > 0.001:
            # gameover_RedSlime_Loop is 84 authored drawings with an 8.43 s
            # stop time (507 samples at 60 fps).  The generic 12 fps cadence
            # ran it 1.43 s short and put the 6.283 s SyaseiSePlay at 90% of
            # the loop instead of 74.5%.  Use the authored average cadence
            # so the drawing and sound share the PC loop duration.
            fps = len(images) / total_time

        # Real game-over pack keeps the banner.
        path = os.path.join(hdir, "%d.udp" % gid)
        write_pack(path, _h_pack(images, fps), fit_memory=False)

        # Gallery pack removes the GAME OVER banner, which only belongs to
        # an actual game over.  Three drawings never had it baked in; cleaning
        # those erased the character instead of a logo.
        if gid in H_BAKED_BANNER:
            cleaned, removed = _remove_gameover_banner(images)
        else:
            cleaned, removed = images, 0
        gpath = os.path.join(gdir, "%d.udp" % gid)
        write_pack(gpath, _h_pack(cleaned, fps), fit_memory=False)

        if ui_dir and cleaned:
            try:
                # Use the actual result screen, not the banner-less gallery
                # animation frame: a loss icon must preview the full GameOver
                # composition (prefab art + cave TopWin + GAME OVER logo).
                img = gameover_preview(cleaned[0], gid,
                                       os.path.join(ui_dir, "gameover_frame.png"))
                thumb = img.copy()
                thumb.thumbnail((280, 280), Image.NEAREST)
                thumb.save(os.path.join(ui_dir, f"gallery_{gid}.png"))
                img.save(os.path.join(ui_dir, f"galleryfull_{gid}.png"))
            except Exception as e:
                print(f"  note: gallery thumbnail {gid}: {e}")
        print(f"  H {gid:2d} {prefix}: {len(images)} frames, {fps:.1f} fps, "
              f"banner {removed}px removed, "
              f"{os.path.getsize(gpath) / (1024 * 1024):.1f} MiB")


def write_title_vignette(ui_dir: str):
    """Generate the soft 2D-light falloff the PC title uses on its right side.

    The original title is lit by a 2D point light near the character; the
    unlit Title_Base texture is noticeably brighter on the cave/menu side.
    A small generated alpha mask restores that contrast without shipping any
    screenshot or extra original asset.
    """
    w, h = 960, 540
    im = Image.new("RGBA", (w, h), (0, 0, 0, 0))
    px = im.load()
    cx, cy = 170, 270
    for y in range(h):
        for x in range(w):
            d = math.hypot(x - cx, (y - cy) * 1.12)
            t = max(0.0, min(1.0, (d - 360.0) / 500.0))
            t = t * t * (3.0 - 2.0 * t)
            extra = (max(0.0, min(1.0, (x - 600) / 360.0)) *
                     max(0.0, min(1.0, (300 - y) / 300.0)) * 0.18)
            a = max(0, min(235, int(round(225 * (t + extra)))))
            px[x, y] = (0, 0, 0, a)
    im.save(os.path.join(ui_dir, "title_vignette.png"))


def write_result_ui(data_dir: str, ui_dir: str):
    """Extract the PC StageClear/Gallery/OP-ED artwork.

    These live in sharedassets10/11, not the title's sharedassets0, and were
    missing from the Vita port: the clear screen, gallery background and the
    ending were previously replaced by text overlays.
    """
    exported = 0
    for fn, items in (
        ("sharedassets10.assets", (
            ("result_haikei", "clear_bg.png"),
            ("result_door", "clear_door.png"),
            ("result_clear", "clear_title.png"),
            ("result_clear_2", "clear_rays.png"),
            ("udon_result", "clear_udonge.png"),
            ("udon_result_2", "clear_udonge_shadow.png"),
            ("BackWhite", "clear_white.png"),
            ("result_enemy_A", "clear_stage1_a.png"),
            ("result_enemy_B", "clear_stage1_b.png"),
            ("result_enemy_C", "clear_stage1_c.png"),
            ("result_spider", "clear_stage2_a.png"),
            ("result_whiteMon", "clear_stage2_b.png"),
            ("result_redSlime", "clear_stage2_c.png"),
            ("result_niseUdonge", "clear_stage3_a.png"),
        )),
        ("sharedassets11.assets", (
            ("GalleryBack", "gallery_bg.png"),
            ("Gallery_Btn_Select", "gallery_select.png"),
            ("SelectWin", "gallery_win.png"),
            ("ED_2 1", "ed_2.png"),
            ("OP_1 1", "opening_1.png"),
        )),
    ):
        path = os.path.join(data_dir, fn)
        if not os.path.isfile(path):
            print(f"  note: {fn} missing; result-screen art skipped")
            continue
        try:
            renv = UnityPy.load(path)
        except Exception as e:
            print(f"  WARNING: {fn}: {e}")
            continue
        by_name = {}
        for o in renv.objects:
            if o.type.name != "Texture2D":
                continue
            try:
                img = o.read()
                by_name[img.m_Name] = img.image
            except Exception:
                continue
        for name, filename in items:
            img = by_name.get(name)
            if img is None:
                print(f"  WARNING: missing result texture {name}")
                continue
            img.convert("RGBA").save(os.path.join(ui_dir, filename))
            exported += 1

    # StageClear replaces each base ObjectTable row with the locale sprite
    # `result_*_en`.  These are Sprites (icon + English name + embedded
    # "Gallery" line), not Texture2Ds, and live in the English localization
    # bundle.  Without this override a clean conversion silently ships the
    # Japanese rows even though the rest of the UI is English.
    game_dir = os.path.dirname(data_dir)
    # GallaryImage's floor sign lives in sharedassets2 as Sprite/Texture2D
    # "St_D".  Extract the Sprite so the hand + Gallery lettering keep their
    # authored pivot/trim instead of the full padded texture.
    try:
        senv = UnityPy.load(os.path.join(data_dir, "sharedassets2.assets"))
        for o in senv.objects:
            if o.type.name != "Sprite":
                continue
            spr = o.read()
            if spr.m_Name == "St_D":
                spr.image.convert("RGBA").save(
                    os.path.join(ui_dir, "gallery_sign.png"))
                exported += 1
                break
    except Exception as e:
        print(f"  WARNING: Gallery sign sprite: {e}")

    loc_path = os.path.join(game_dir, "DLC",
                            "localization-assets-english_assets_all.bundle")
    localized_rows = (
        ("result_enemy_A_en", "clear_stage1_a.png"),
        ("result_enemy_B_en", "clear_stage1_b.png"),
        ("result_enemy_C_en", "clear_stage1_c.png"),
        ("result_spider_en", "clear_stage2_a.png"),
        ("result_whiteMon_en", "clear_stage2_b.png"),
        ("result_redSlime_en", "clear_stage2_c.png"),
        ("result_niseUdonge_en", "clear_stage3_a.png"),
    )
    if os.path.isfile(loc_path):
        try:
            lenv = UnityPy.load(loc_path)
            loc = {}
            for o in lenv.objects:
                if o.type.name != "Sprite":
                    continue
                try:
                    spr = o.read()
                    loc[spr.m_Name] = spr.image
                except Exception:
                    continue
            for name, filename in localized_rows:
                img = loc.get(name)
                if img is None:
                    print(f"  WARNING: missing localized result sprite {name}")
                    continue
                img.convert("RGBA").save(os.path.join(ui_dir, filename))
                exported += 1
        except Exception as e:
            print(f"  WARNING: English result sprites: {e}")

    # The OP/ED pages are Addressables in _main_assets_all.bundle, not in the
    # sharedassets files: two opening pages and four ending pages, each a
    # full 960x540 drawing.  OPBasePhase shows one page at a time with its
    # TextTable paragraph on the right.
    game_dir = os.path.dirname(data_dir)
    dlc = os.path.join(game_dir, "DLC", "_main_assets_all.bundle")
    if os.path.isfile(dlc):
        try:
            denv = UnityPy.load(dlc)
            dtex = {}
            for o in denv.objects:
                if o.type.name != "Texture2D":
                    continue
                try:
                    img = o.read()
                    dtex[img.m_Name] = img.image
                except Exception:
                    continue
            for name, filename in (("OP_1", "op_1.png"), ("OP_2", "op_2.png"),
                                   ("ED_1", "ed_1.png"), ("ED_2", "ed_2.png"),
                                   ("ED_3", "ed_3.png"), ("ED_4", "ed_4.png")):
                img = dtex.get(name)
                if img is None:
                    print(f"  WARNING: missing OP/ED texture {name}")
                    continue
                img.convert("RGBA").save(os.path.join(ui_dir, filename))
                exported += 1
        except Exception as e:
            print(f"  WARNING: OP/ED bundle: {e}")
    print(f"  result screens: {exported} image(s)")


def _find_ui_asset(env, name: str, kind: str = "Texture2D"):
    for o in env.objects:
        if o.type.name != kind:
            continue
        try:
            r = o.read()
        except Exception:
            continue
        if getattr(r, "m_Name", "") == name:
            return r
    return None


def _sprite_full_canvas(sprite) -> Image.Image:
    """Rebuild a sprite's full authored rect; UnityPy trims transparent edges."""
    rect = sprite.m_Rect
    tr = sprite.m_RD.textureRect
    width, height = int(round(rect.width)), int(round(rect.height))
    canvas = Image.new("RGBA", (width, height), (0, 0, 0, 0))
    img = sprite.image.convert("RGBA")
    canvas.alpha_composite(img, (int(round(tr.x - rect.x)),
                                 int(round(height - (tr.y - rect.y) - img.height))))
    return canvas


def write_combat_ui(env, ui_dir: str) -> list[str]:
    """Write the four PC combat-effect sheets the runtime loads from ui/.

    minifire/attack_effect are the shot-hit and close-attack drawings; the
    green and purple atlases are the recovery and Enemy7 effects.  These are
    separate from the eight ui/effect_* sheets.  A clean conversion used to
    miss them, so the runtime skipped each effect because its optional texture
    was absent; it worked only on a developer's older data folder.
    """
    saved = []
    for tex_name, filename in (
            ("fire_pixel_red", "minifire.png"),
            ("atlas_big_green", "recovery_effect.png"),
            ("atlas_big_purple", "enemy7_orb.png")):
        obj = _find_ui_asset(env, tex_name)
        if obj is None or obj.image is None:
            print(f"  WARNING: combat effect texture {tex_name} not found")
            continue
        obj.image.convert("RGBA").save(os.path.join(ui_dir, filename))
        saved.append(filename)

    # UdongeAttack's authored Attackeffect_0..6 are seven 247x244 frames.
    # The runtime samples them as one horizontal 7-column strip.
    frames = []
    for i in range(7):
        obj = _find_ui_asset(env, f"Attackeffect_{i}", "Sprite")
        if obj is None or obj.image is None:
            print(f"  WARNING: combat effect sprite Attackeffect_{i} not found")
            frames = []
            break
        frames.append(_sprite_full_canvas(obj))
    if frames:
        width = max(f.width for f in frames)
        height = max(f.height for f in frames)
        strip = Image.new("RGBA", (width * len(frames), height), (0, 0, 0, 0))
        for i, frame in enumerate(frames):
            strip.alpha_composite(frame, (i * width, 0))
        strip.save(os.path.join(ui_dir, "attack_effect.png"))
        saved.append("attack_effect.png")
    print(f"  combat effects: {', '.join(saved) if saved else 'none found'}")
    return saved


def write_ui(env, out: str, data_dir: str):
    """Extract the exact title-screen and splash-screen art from the game.

    The Vita build has no Unity runtime, so these sprites are copied as PNGs
    into the split data folder.  They are game-derived assets and must not be
    redistributed with the VPK.
    """
    ui_dir = os.path.join(out, "ui")
    os.makedirs(ui_dir, exist_ok=True)

    def find(name: str, kind: str = "Texture2D"):
        for o in env.objects:
            if o.type.name != kind:
                continue
            try:
                r = o.read()
            except Exception:
                continue
            if getattr(r, "m_Name", "") == name:
                return r
        return None

    saved = []
    for name, filename, kind in (
        ("Title_Base", "title_base.png", "Sprite"),
        ("Title_1_en", "title_logo_udon.png", "Sprite"),
        ("Title_2_en", "title_logo_cave.png", "Sprite"),
        ("Title_1_en", "title_layer_udon.png", "Texture2D"),
        ("Title_2_en", "title_layer_cave.png", "Texture2D"),
        ("UnityWatermark-small", "unity_watermark.png", "Texture2D"),
        ("OP_1 1", "opening_1.png", "Texture2D"),
        ("stage_select_A_2", "stage1_panel.png", "Sprite"),
        ("stage_select_B_2", "stage2_panel.png", "Sprite"),
        ("stage_select_C_2", "stage3_panel.png", "Sprite"),
        # Full Sprite rects (107x74, 95x81, 91x79), not UnityPy's trimmed
        # sprite.image.  The stage-select renderer draws the authored rect at
        # 100 px/unit; a trimmed 97x63 Stage1 image was being stretched to
        # 107x74 and made that stand visibly larger than the other two.
        ("stage_select_A", "stage1_stand.png", "Texture2D"),
        ("stage_select_B", "stage2_stand.png", "Texture2D"),
        ("stage_select_C", "stage3_stand.png", "Texture2D"),
        ("stage_select_KEEPOUT", "stage_keepout.png", "Sprite"),
        ("udonge_Stand", "stage_udonge.png", "Sprite"),
        # GameUIView art (sharedassets2): purple side panel, default tatie
        # portrait, and the three 230x66 HP-bar sprites.
        ("back", "hud_back.png", "Sprite"),
        ("tatie 0", "hud_tatie.png", "Sprite"),
        # First frames of the HP-state clips in GameUiView: tatie_2 (HP<=70%),
        # tatie_3 (HP<=40%), tatie_saimin, tatie_damege.  These keep the same
        # 513x637 rect and bottom edge as tatie_1, only the trimmed bounds
        # differ.
        ("tatie 20", "hud_tatie_hurt.png", "Sprite"),
        ("tatie 28", "hud_tatie_low.png", "Sprite"),
        ("tatie 38", "hud_tatie_saimin.png", "Sprite"),
        ("tatie 45", "hud_tatie_damage.png", "Sprite"),
        ("HPUI_background", "hud_hp_bg.png", "Sprite"),
        ("HPUI_Lifebar", "hud_hp_life.png", "Sprite"),
        ("HPUI_frame", "hud_hp_frame.png", "Sprite"),
        # Exact PC LevarGachaView (down/hypnosis/capture escape) art.
        ("Escape_GageBase", "escape_gage_base.png", "Texture2D"),
        ("Escape_GageBar", "escape_gage_bar.png", "Texture2D"),
        ("Kye_Base", "escape_key_base.png", "Texture2D"),
        ("Kye_LDown", "escape_key_left.png", "Texture2D"),
        ("Key_RDown", "escape_key_right.png", "Texture2D"),
        ("save", "save_point.png", "Sprite"),
        # Pause-menu arrow (PC SelectView) and the static blink portrait
        # fallback used when the animated tatie frames are unavailable.
        ("Option_Select", "menu_selecter.png", "Texture2D"),
        ("tatie 1", "hud_tatie_blink.png", "Sprite"),
        # Exact PC GameOver result sheets.  Each id is the FuckingEnemyId used
        # by GameOverSceneBase (GO0, GO1, ...).  The PC prefab animates these
        # as gameover_*_loop flipbooks; the port keeps the first sheet as its
        # static result art, which is the drawing the PC shows on entry.
        ("gameover_others 0", "go_0.png", "Sprite"),
        ("gameover_tentacles 0", "go_1.png", "Sprite"),
        ("gameover_frog 0", "go_2.png", "Sprite"),
        ("gameover_slime 0", "go_3.png", "Sprite"),
        ("gameover_boss1 0", "go_4.png", "Sprite"),
        ("gameover_RedSlime 0", "go_8.png", "Sprite"),
        ("gameover_WhiteMon 0", "go_10.png", "Sprite"),
        ("gameover_Spider 0", "go_11.png", "Sprite"),
        ("gameover_Boss2 0", "go_12.png", "Sprite"),
        ("gameover_udonge_kadasasi_1 0", "go_13.png", "Sprite"),
        ("gameover_udonge_rinkan_1 0", "go_14.png", "Sprite"),
        ("gameover_udonge_ryouana 0", "go_15.png", "Sprite"),
        ("boss3_gameover 0", "go_16.png", "Sprite"),
        # TopWin in the GameOver scene: the cave vignette with the baked
        # GAME OVER logo and a transparent centre.
        ("gameover", "gameover_frame.png", "Sprite"),
        # GamePhaseView.effectRedSprite, the 960x540 authored vignette shown
        # while FunbariFlame is counting down after a downed hit.
        ("Red", "effect_red.png", "Sprite"),
    ):
        obj = find(name, kind)
        if obj is None or obj.image is None:
            print(f"  WARNING: missing UI texture {name}")
            continue
        obj.image.convert("RGBA").save(os.path.join(ui_dir, filename))
        saved.append(filename)

    # Player/SpiderWebMode is a Boss 2 world overlay, not UI.  Its sprite is
    # 121x119 with a 0.5/0.5 pivot; UnityPy trims the transparent border, so
    # rebuild the full authored rect before saving it for the runtime.
    boss_web = find("boss_web", "Sprite")
    if boss_web is not None and boss_web.image is not None:
        try:
            rect = boss_web.m_Rect
            tr = boss_web.m_RD.textureRect
            W, H = int(round(rect.width)), int(round(rect.height))
            canvas = Image.new("RGBA", (W, H), (0, 0, 0, 0))
            img = boss_web.image.convert("RGBA")
            canvas.alpha_composite(img, (int(round(tr.x - rect.x)),
                                         int(round(H - (tr.y - rect.y) -
                                                      img.height))))
            canvas.save(os.path.join(ui_dir, "boss_web.png"))
            saved.append("boss_web.png")
        except Exception as e:
            print(f"  WARNING: could not extract boss_web: {e}")
    else:
        print("  WARNING: Player/SpiderWebMode sprite boss_web not found")

    # GameUiView/TatieImage/Zamen_Effect uses this 228x529 Image.  Keep the
    # authored RectTransform canvas: UnityPy trims the transparent border, so
    # the runtime must receive the splatter at its exact offset.
    zamen = find("udonge_za-men", "Sprite")
    if zamen is not None and zamen.image is not None:
        try:
            rect = zamen.m_Rect
            tr = zamen.m_RD.textureRect
            W, H = int(round(rect.width)), int(round(rect.height))
            canvas = Image.new("RGBA", (W, H), (0, 0, 0, 0))
            img = zamen.image.convert("RGBA")
            canvas.alpha_composite(img, (int(round(tr.x - rect.x)),
                                         int(round(H - (tr.y - rect.y) -
                                                      img.height))))
            canvas.save(os.path.join(ui_dir, "zamen_effect.png"))
            saved.append("zamen_effect.png")
        except Exception as e:
            print(f"  WARNING: could not extract zamen_effect: {e}")
    else:
        print("  WARNING: GameUiView zamen sprite udonge_za-men not found")

    # GameUiView's tatie Animator has 47 authored drawings.  The static
    # hud_tatie*.png files above are fallbacks; these numbered frames drive the
    # PC breathing/blink/hurt/low/saimin portrait loops.
    for i in range(47):
        obj = find(f"tatie {i}", "Sprite")
        if obj is None or obj.image is None:
            print(f"  WARNING: missing portrait frame tatie {i}")
            continue
        filename = f"hud_tatie_{i:02d}.png"
        obj.image.convert("RGBA").save(os.path.join(ui_dir, filename))
        saved.append(filename)

    # The developer's Unity card is data-only: the VPK must never contain it,
    # but the runtime still reads ui/splash_original.png from the raw Steam
    # data folder.  Copy the approved PC card here so a clean conversion also
    # produces the file instead of relying on a hand-placed copy.
    dev_splash = os.path.join(os.path.dirname(os.path.dirname(__file__)),
                              "artwork", "intro", "splash_original.png")
    if os.path.isfile(dev_splash):
        shutil.copyfile(dev_splash, os.path.join(ui_dir, "splash_original.png"))
        saved.append("splash_original.png")
    else:
        print("  WARNING: developer splash card artwork/intro/"
              "splash_original.png missing")

    write_title_vignette(ui_dir)
    saved.append("title_vignette.png")
    # The second prologue page is a reference-matched cutscene card; keep it
    # in the converter so a clean output folder always has both pages.
    page2 = os.path.join(os.path.dirname(__file__), "opening_2.png")
    if os.path.isfile(page2):
        shutil.copyfile(page2, os.path.join(ui_dir, "opening_2.png"))
        if "opening_2.png" not in saved:
            saved.append("opening_2.png")
    else:
        print("  WARNING: opening_2.png reference card missing")
    # EnemyBreak and 死ぬ前光 use the game's 3x3 fire_pixel flipbooks with the
    # exact additive pixel-fire texture.  Ring keeps its full authored 4x4
    # flipbook; both smoke prefabs use row 3 of atlas_big, exported as an
    # 8-column strip so the Vita does not need the whole 1024x1024 sheet.
    for tex_name, filename, crop in (
            ("fire_pixel_modular", "effect_enemy_break.png", None),
            ("fire_pixel_purple", "effect_boss_prelight.png", None),
            ("atlas_big_purple", "effect_intro_purple.png", None),
            ("atlas_big_modular", "effect_modular.png", None),
            ("glow", "effect_glow.png", None),
            ("atlas_ring_modular", "effect_ring.png", None),
            ("atlas_big_modular", "effect_smoke.png", ("row", 8, 8, 3)),
            # SavePoint effect prefab's root/BigStar renderer material.
            ("atlas_big_blue", "save_effect_blue.png", None)):
        obj = find(tex_name)
        if obj is not None and obj.image is not None:
            image = obj.image.convert("RGBA")
            if crop is not None:
                if crop[0] == "row":
                    _, tiles_x, tiles_y, row = crop
                    cell_h = image.height // tiles_y
                    image = image.crop((0, row * cell_h,
                                        image.width, (row + 1) * cell_h))
                else:
                    tiles_x, tiles_y, index = crop
                    cell_w = image.width // tiles_x
                    cell_h = image.height // tiles_y
                    col = index % tiles_x
                    row = index // tiles_x
                    image = image.crop((col * cell_w, row * cell_h,
                                        (col + 1) * cell_w,
                                        (row + 1) * cell_h))
            image.save(os.path.join(ui_dir, filename))
            saved.append(filename)
        else:
            print(f"  WARNING: effect texture {tex_name} not found")
    saved.extend(write_combat_ui(env, ui_dir))
    write_menu_labels(env, ui_dir, data_dir)
    write_result_ui(data_dir, ui_dir)
    print(f"  UI: {', '.join(saved) if saved else 'none found'}")


def write_stage3_clear_rows(env, data_dir: str, ui_dir: str):
    """Bake the seven extra Stage 3 clear rows for every conversion mode.

    PC level10 has one Stage 3 row.  The port shows all eight entries whose
    openClearNo is 3.  The seven added rows use the game's own gallery
    thumbnail, the exact PixelMplus TMP font at the authored row size, and the
    authored second line copied from clear_stage3_a.png (including the pink
    "Gallery" word).

    A raw conversion previously kept only clear_stage3_a.png, so its clear
    screen showed only Fake Udonge.  The compact build happened to receive
    these rows from a developer script.  Run the same bake in both modes.
    """
    rows = (
        ("b", "gallery_btn_mon09.png", "Hypnosis Mode"),
        ("c", "gallery_btn_go10.png", "Fake Udonge"),
        ("d", "gallery_btn_go11.png", "Fake Udonge A"),
        ("e", "gallery_btn_go12.png", "Fake Udonge B"),
        ("f", "gallery_btn_go13.png", "Boss 3"),
        ("g", "gallery_btn_oth01.png", "Tatie"),
        ("h", "gallery_btn_oth03.png", "Ending"),
    )
    authored_path = os.path.join(ui_dir, "clear_stage3_a.png")
    if not os.path.isfile(authored_path):
        print("  note: clear_stage3_a.png missing; extra Stage 3 rows skipped")
        return

    # A clean converter install may not include the developer gallery inputs
    # (gen_gallery_ui.py, its scene dump and the gallery_btn_* files).  Keep a
    # small baked copy of the seven extra rows so those conversions still get
    # all eight Stage 3 entries.  These files go only into the data folder.
    fallback_dir = os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                "stage3_clear_fallback")

    def copy_fallback(reason: str) -> bool:
        missing_fallback = [
            "clear_stage3_%s.png" % suffix for suffix in "bcdefgh"
            if not os.path.isfile(os.path.join(fallback_dir,
                                               "clear_stage3_%s.png" % suffix))]
        if missing_fallback:
            print("  WARNING: Stage 3 clear rows incomplete: " + reason
                  + "; fallback missing " + ", ".join(missing_fallback))
            return False
        for suffix in "bcdefgh":
            name = "clear_stage3_%s.png" % suffix
            shutil.copyfile(os.path.join(fallback_dir, name),
                            os.path.join(ui_dir, name))
        print("  clear rows: copied baked fallback (%s)" % reason)
        return True

    missing = [name for _suffix, name, _text in rows
               if not os.path.isfile(os.path.join(ui_dir, name))]
    if missing:
        copy_fallback("gallery icons missing")
        return
    loaded = write_menu_labels(env, ui_dir, data_dir, emit=False)
    if not loaded:
        copy_fallback("PixelMplus TMP font unavailable")
        return
    font, atlas = loaded

    authored = Image.open(authored_path).convert("RGBA")
    # The icon occupies x=0..31 for the full 32 px height.  Copy only the
    # text half of the second line, or the authored Fake Udonge icon bleeds
    # through under every new row's icon.
    line2 = authored.crop((32, 16, 220, 32))

    for suffix, icon_name, name in rows:
        row = Image.new("RGBA", (220, 32), (255, 255, 255, 0))
        icon = Image.open(os.path.join(ui_dir, icon_name)).convert("RGBA")
        icon = icon.resize((32, 32), Image.LANCZOS)
        row.alpha_composite(icon, (0, 0))

        # The baked row text is 11 px tall, which is PixelMplus TMP at 13 px
        # (18 px would be 18 px tall and 40% too wide).
        label = _render_tmp_label(font, atlas, '"%s"' % name, 13.0)
        # The SDF downscale leaves grey edge pixels that read as blur at 1:1.
        # PixelMplus is a bitmap face, so keep a hard 1-bit edge like the row.
        label.putalpha(label.getchannel("A").point(
            lambda v: 255 if v >= 128 else 0))
        row.alpha_composite(label, (47, 5))
        row.alpha_composite(line2, (32, 16))
        row.save(os.path.join(ui_dir, "clear_stage3_%s.png" % suffix))
        print("  clear row %s: %s" % (suffix, name))


def write_story(game_dir: str, out: str):
    """Extract the opening story paragraphs from the game's localization table."""
    bundle = os.path.join(game_dir, "DLC", "localization-string-tables-english_assets_all.bundle")
    if not os.path.isfile(bundle):
        print("  note: English localization bundle missing; story text skipped")
        return
    try:
        env = UnityPy.load(bundle)
    except Exception as e:
        print("  WARNING: story localization", e)
        return
    table = {}
    for o in env.objects:
        if o.type.name != "MonoBehaviour":
            continue
        try:
            d = o.read_typetree()
        except Exception:
            continue
        for entry in d.get("m_TableData", []):
            table[int(entry.get("m_Id", 0))] = entry.get("m_Localized", "")
    story_dir = os.path.join(out, "story")
    os.makedirs(story_dir, exist_ok=True)
    pages = ((2678862856203, "opening.txt"), (2678862856204, "cave.txt"),
             (2678862856205, "ed_1.txt"), (2678862856206, "ed_2.txt"),
             (2678862856207, "ed_3.txt"))
    found = 0
    for ident, filename in pages:
        text = table.get(ident)
        if not text:
            continue
        with open(os.path.join(story_dir, filename), "w", encoding="utf-8", newline="") as f:
            f.write(text.replace("\r\n", "\n").replace("\r", "\n"))
        found += 1
    print(f"  story: {found} opening page(s)")

    # GameOverSceneBase types the TextTable entry "GO" + FuckingEnemyId.  Copy
    # every possible fate paragraph next to the game-over result sheets so the
    # native port can show the exact PC text, including its original line
    # breaks.  Key names live in the shared StringTable asset.
    shared_path = os.path.join(game_dir, "DLC", "localization-assets-shared_assets_all.bundle")
    if not os.path.isfile(shared_path):
        print("  note: shared localization bundle missing; game-over fate text skipped")
        return
    try:
        shared_env = UnityPy.load(shared_path)
        keys = {}
        for o in shared_env.objects:
            if o.type.name != "MonoBehaviour":
                continue
            try:
                d = o.read_typetree()
            except Exception:
                continue
            if d.get("m_Name") != "TextTable Shared Data":
                continue
            for e in d.get("m_Entries", []):
                keys[e.get("m_Key")] = e.get("m_Id")
        ui_dir = os.path.join(out, "ui")
        os.makedirs(ui_dir, exist_ok=True)
        written = 0
        for key, ident in keys.items():
            if not isinstance(key, str) or not key.startswith("GO"):
                continue
            text = table.get(int(ident))
            if not text:
                continue
            suffix = key[2:]
            if not suffix.isdigit():
                continue
            with open(os.path.join(ui_dir, f"go_{suffix}.txt"), "w",
                      encoding="utf-8", newline="") as f:
                f.write(text.replace("\r\n", "\n").replace("\r", "\n"))
            written += 1
        print(f"  game-over fate texts: {written}")
    except Exception as e:
        print("  WARNING: game-over localization", e)


def write_gallery_ui_assets(data_dir: str, out: str):
    """Bake the extracted gallery/OP-ED sprite layer into any output folder.

    The gameplay packs are built from Unity scenes, but the gallery UI is a
    flat native layer of authored sprites and labels.  Keep it reproducible
    for a clean conversion instead of relying on a developer's dist folder.
    """
    root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    script = os.path.join(root, "build", "gen_gallery_ui.py")
    scene = os.path.join(root, "build", "gallery_scene11b.jsonl")
    if not os.path.isfile(script) or not os.path.isfile(scene):
        print("  note: gallery UI generator inputs missing; gallery art skipped")
        return
    ui_dir = os.path.join(out, "ui")
    os.makedirs(ui_dir, exist_ok=True)
    print("  gallery UI ...", end="", flush=True)
    child_env = os.environ.copy()
    child_env["UDONGE_GAME_DATA"] = data_dir
    child_env["UDONGE_UI_DIR"] = ui_dir
    # The converter must feed the gallery its own freshly extracted story,
    # not a developer dist folder.  Keep the generated header out of the
    # source tree too; the data folder is the converter's only output.
    child_env["UDONGE_STORY_DIR"] = os.path.join(out, "story")
    child_env["UDONGE_OPED_HEADER"] = os.path.join(out, "oped_text_data.h")
    try:
        subprocess.run([sys.executable, script], check=True, env=child_env)
    except Exception as e:
        print(f" WARNING: {e}")
    else:
        print(" baked")


def resolve_game(path: str, data_override: str | None = None) -> tuple[str, str]:
    """Find the Steam game folder and its UdonGame_Data.

    Accepts the game folder itself, the UdonGame_Data folder, or any parent
    such as `steamapps/common` or a whole Steam library, so a raw Steam copy
    can be passed without knowing the internal folder name.
    """
    if data_override:
        return os.path.abspath(path), os.path.abspath(data_override)
    root = os.path.abspath(path)
    if not os.path.isdir(root):
        sys.exit(f"not a folder: {root}")
    if os.path.basename(root) == "UdonGame_Data":
        return os.path.dirname(root), root
    direct = os.path.join(root, "UdonGame_Data")
    if os.path.isdir(direct):
        return root, direct
    base = os.path.normpath(root).count(os.sep)
    hits: list[str] = []
    for cur, dirs, _files in os.walk(root):
        # Test the directory before pruning, so a Steam library root finds
        # steamapps/common/<game>/UdonGame_Data three levels down.
        if "UdonGame_Data" in dirs:
            hits.append(os.path.join(cur, "UdonGame_Data"))
            dirs[:] = [d for d in dirs if d != "UdonGame_Data"]
            if len(hits) > 1:
                break
            continue
        if cur.count(os.sep) - base >= 3:
            dirs[:] = []
    if len(hits) == 1:
        return os.path.dirname(hits[0]), hits[0]
    if hits:
        sys.exit("several UdonGame_Data folders found; pass one game folder:\n  "
                 + "\n  ".join(hits))
    sys.exit(f"no UdonGame_Data folder under {root}; pass the folder that contains it")


def pack_texture_bytes(path: str) -> int:
    """RGBA bytes a pack will upload to VRAM, read from its headers only."""
    total = 0
    with open(path, "rb") as f:
        if f.read(4) != MAGIC:
            return 0
        _version, count = struct.unpack("<II", f.read(8))
        for _ in range(count):
            name_len = struct.unpack("<B", f.read(1))[0]
            f.read(name_len)
            w, h = struct.unpack("<II", f.read(8))
            size = struct.unpack("<I", f.read(4))[0]
            f.seek(size, 1)
            total += w * h * 4
    return total


def folder_bytes(path: str) -> int:
    total = 0
    for cur, _dirs, files in os.walk(path):
        for name in files:
            try:
                total += os.path.getsize(os.path.join(cur, name))
            except OSError:
                pass
    return total


def format_size(n: int) -> str:
    if n >= 1024 ** 3:
        return f"{n / (1024 ** 3):.2f} GiB"
    return f"{n / (1024 ** 2):.1f} MiB"


RUNTIME_SOURCE = os.path.join(
    os.path.dirname(os.path.dirname(os.path.abspath(__file__))),
    "vita", "source", "game.c")


def verify_runtime_assets(out: str, check_audio: bool = True) -> list[str]:
    """Check every asset the native runtime opens was written.

    The converter uses curated extraction tables, so a new file name in
    game.c or a skipped writer could otherwise leave a missing effect, menu,
    portrait, story page or H scene while the conversion still says success.
    This check turns that into a failed conversion with a coverage.txt report.
    """
    text = ""
    if os.path.isfile(RUNTIME_SOURCE):
        text = open(RUNTIME_SOURCE, encoding="utf-8", errors="replace").read()
        text = re.sub(r"/\*.*?\*/", "", text, flags=re.S)
        text = re.sub(r"//[^\n]*", "", text)
    else:
        print("  coverage: vita/source/game.c not found; UI/audio list skipped")
    package_pngs = {"icon0.png", "pic0.png", "bg0.png", "startup.png"}
    missing = []
    checked = 0

    def need(rel: str):
        nonlocal checked
        checked += 1
        if not os.path.isfile(os.path.join(out, rel)):
            missing.append(rel)

    for value in sorted(set(re.findall(r'"([^"\n]+\.png)"', text))):
        if "/" in value or "%" in value or value in package_pngs:
            continue
        if value == "fate_font.png":
            # The package copy is the approved fallback; either is fine.
            package = os.path.join(os.path.dirname(RUNTIME_SOURCE),
                                   "..", "sce_sys", value)
            checked += 1
            if not (os.path.isfile(os.path.join(out, "ui", value)) or
                    os.path.isfile(os.path.normpath(package))):
                missing.append("ui/" + value)
            continue
        need(os.path.join("ui", value))
    if check_audio:
        for value in sorted(set(re.findall(r'"([^"\n]+\.wav)"', text))):
            if "/" in value or "%" in value:
                continue
            checked += 1
            if not any(os.path.isfile(os.path.join(out, "audio", sub, value))
                       for sub in ("se", "bgm")):
                missing.append("audio/" + value)
        for name in sorted(set(re.findall(r'audio_(?:se|bgm)\("([^"]+)"\)',
                                          text))):
            checked += 1
            if not any(os.path.isfile(os.path.join(out, "audio", sub,
                                                   name + ".wav"))
                       for sub in ("se", "bgm")):
                missing.append("audio/" + name + ".wav")

    # Required output the UI/audio name scan cannot infer.
    need("manifest.json")
    for i in range(47):
        need("ui/hud_tatie_%02d.png" % i)
    for suffix in "bcdefgh":
        need("ui/clear_stage3_%s.png" % suffix)
    for page in ("opening.txt", "cave.txt", "ed_1.txt", "ed_2.txt",
                 "ed_3.txt"):
        need(os.path.join("story", page))
    need("stats.dat")
    need("actors.udp")
    for gid in H_SCENE_IDS:
        need("h/%d.udp" % gid)
        need("hg/%d.udp" % gid)
    manifest_path = os.path.join(out, "manifest.json")
    if os.path.isfile(manifest_path):
        try:
            with open(manifest_path, encoding="utf-8") as f:
                manifest = json.load(f)
            for stage in manifest.get("stages", []):
                rel = stage.get("file")
                if rel:
                    need(rel)
        except Exception as exc:
            print("  WARNING: cannot read manifest.json:", exc)
            missing.append("manifest.json (unreadable)")
    with open(os.path.join(out, "coverage.txt"), "w", encoding="utf-8") as f:
        f.write("Interspecies Cave - runtime asset coverage\n\n")
        f.write("checked: %d\nmissing: %d\n" % (checked, len(missing)))
        f.write("audio checked: %s\n" % ("yes" if check_audio else "no"))
        for item in missing:
            f.write("  MISSING %s\n" % item)
    if missing:
        print("  coverage: %d runtime asset(s) missing -> coverage.txt"
              % len(missing))
    else:
        if check_audio:
            print("  coverage: all %d runtime assets present" % checked)
        else:
            print("  coverage: all %d checked runtime assets present "
                  "(audio not checked)" % checked)
    return missing


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--game", required=True,
                    help="Steam game folder (contains UdonGame_Data), its "
                         "UdonGame_Data, or a Steam library folder to search")
    ap.add_argument("--out", default="Interspecies Cave", help="output data folder")
    ap.add_argument("--data", default=None, help="override path to UdonGame_Data")
    ap.add_argument("--skip", default="", help="comma separated stage ids to skip")
    ap.add_argument("--raw", action="store_true",
                    help="raw Steam build: keep every authored stage pixel "
                         "instead of fitting stages into the Vita texture "
                         "budget (the resident actor bank stays fitted)")
    ap.add_argument("--max-gb", type=float, default=None,
                    help="fail if the data folder exceeds this size "
                         "(default: 2 with --raw, unlimited otherwise)")
    ap.add_argument("--stage-vram-mb", type=float, default=None,
                                          help="fit every stage into this much texture memory. "
                         "Without this option Stage 1 uses the approved 68 MiB, "
                         "Stage 2 the hardware-tested 128 MiB, and Stage 3 "
                         "88 MiB (its 87.8 MiB native stage art at 1:1)");
    ap.add_argument("--actor-vram-mb", type=float, default=None,
                    help="fit the always-resident actor bank to this much "
                         "texture memory (default: 12). Native actor art is "
                         "152 MiB, more than the device's 128 MiB")
    ap.add_argument("--audio", action="store_true",
                    help="extract all stage/boss BGM and SE (the default; kept for compatibility)")
    ap.add_argument("--no-audio", action="store_true", help="do not extract any audio")
    args = ap.parse_args()

    game_dir, data_dir = resolve_game(args.game, args.data)
    if not os.path.isdir(data_dir):
        sys.exit(f"not a UdonGame data folder: {data_dir}")
    max_gb = args.max_gb if args.max_gb is not None else (2.0 if args.raw else None)
    # Raw keeps native pixels.  Passing --stage-vram-mb still fits each stage to
    # that texture budget, which is what keeps a native build loadable.
    stage_fit = (not args.raw) or args.stage_vram_mb is not None
    stage_budget = (int(args.stage_vram_mb * 1024 * 1024)
                    if args.stage_vram_mb else MAX_STAGE_TEXTURE_BYTES)
    # The actor bank is loaded for the whole session, so it is always fitted
    # unless the caller deliberately raises its budget.  Native is 152 MiB,
    # far beyond the device's texture memory, so it is never the default.
    actor_budget_mb = (args.actor_vram_mb if args.actor_vram_mb is not None
                       else MAX_ACTOR_TEXTURE_BYTES / 1048576)
    actor_budget = int(actor_budget_mb * 1024 * 1024)
    print(f"mode: {'raw (native stage pixels)' if args.raw else 'compact'}; "
          f"source {game_dir}")
    if max_gb:
        print(f"budget: {max_gb:g} GiB")

    out = args.out
    os.makedirs(os.path.join(out, "stages"), exist_ok=True)
    os.makedirs(os.path.join(out, "audio"), exist_ok=True)

    print(f"loading {data_dir} ...")
    env = UnityPy.load(data_dir)

    stats = None
    for o in env.objects:
        if o.type.name == "TextAsset" and o.assets_file.name == "resources.assets":
            d = o.read_typetree()
            if d.get("m_Name") == "gssDataBase":
                s = d["m_Script"]
                if isinstance(s, bytes):
                    s = s.decode("utf-8", "replace")
                stats = json.loads(s.replace("\r", ""))
                break
    if stats is None:
        sys.exit("gssDataBase not found - is this the right game version?")
    game_data = stats.get("GameData", {})
    enemies = stats.get("EnemyDatas", [])
    write_stats(os.path.join(out, "stats.json"), game_data, enemies)
    with open(os.path.join(out, "stats.dat"), "w", encoding="utf-8") as f:
        f.write("UDST 1\n")
        f.write(f"P {game_data.get('PlayerHP', 100)} {game_data.get('Player近接攻撃Dmg', 15)} "
                f"{game_data.get('Player弾攻撃Dmg', 10)} {game_data.get('PlayerDownCount', 5)}\n")
        for e in enemies:
            eid = int(e.get("ID", 1))
            f.write("E {ID} {HP} {Atk} {DmgFlame} {MutekiFlame} {PlKnockBack:.0f} {boss} {gameover}\n".format(
                ID=eid, HP=int(e.get("HP", 10)), Atk=int(e.get("Atk", 10)),
                DmgFlame=int(e.get("DmgFlame", 30)), MutekiFlame=int(e.get("MutekiFlame", 90)),
                PlKnockBack=float(e.get("PlKnockBack", 100)),
                boss=1 if eid in BOSS_IDS else 0,
                gameover=int(e.get("GameOverNo", 0) or 0)))
    print(f"stats: player HP {game_data.get('PlayerHP')} enemies {len(enemies)}")
    write_ui(env, out, data_dir)
    write_story(game_dir, out)
    if args.no_audio:
        audio_info = None
        print("  audio: skipped by --no-audio")
    else:
        audio_info = write_audio(game_dir, out, full=True)
        if audio_info is None:
            sys.exit("audio extraction failed; rerun with --no-audio "
                     "for a silent build")
    actor_info = write_actor_animation(env, out, fit_memory=True,
                                       budget=actor_budget)
    actor_vram = pack_texture_bytes(os.path.join(out, "actors.udp")) / 1048576
    write_h_scenes(env, out, os.path.join(out, "ui"))
    write_gallery_ui_assets(data_dir, out)
    write_stage3_clear_rows(env, data_dir, os.path.join(out, "ui"))

    manifest = {
        "format": VERSION,
        "title": "Interspecies Cave",
        "ppu": PPU_FALLBACK,
        "ui": "ui",
        "audio": audio_info,
        "actors": actor_info,
        "h": [{"id": i, "file": f"h/{i}.udp"} for i in H_SCENE_IDS],
        "stages": [],
    }
    skip = {s.strip() for s in args.skip.split(",") if s.strip()}
    stage_vram = {}
    stage_budgets = {}
    for sid, title, scene, boss in STAGES:
        if sid in skip:
            continue
        print(f"  {sid} ({scene}) ...", end="", flush=True)
        stage, meta = build_stage(env, scene, sid, boss)
        this_budget = stage_texture_budget(sid, args.stage_vram_mb)
        path = os.path.join(out, "stages", sid + ".udp")
        write_pack(path, stage, fit_memory=stage_fit, budget=this_budget)
        # Stage-2 bulbs are authored stage art.  Do not bake and re-draw
        # them: the extra atlas duplicated every bulb and clipped its glow.
        # The runtime draws the 86 authored map lights only.
        stage_budgets[sid] = this_budget
        size = os.path.getsize(path) / (1024 * 1024)
        vram = pack_texture_bytes(path) / (1024 * 1024)
        stage_vram[sid] = vram
        print(f" {size:5.1f} MiB  vram={vram:6.1f} MiB  quads={meta['quads']} "
              f"colliders={meta['colliders']} grid={meta['grid']} "
              f"spawns={meta['spawns']} bounds={meta['bounds']}")
        manifest["stages"].append({
            "id": sid, "title": title, "boss": boss,
            "file": f"stages/{sid}.udp",
            "bounds": meta["bounds"],
        })

    missing_stages = [sid for sid, _title, _scene, _boss in STAGES
                      if sid not in {s["id"] for s in manifest["stages"]}]
    if missing_stages:
        print("WARNING: incomplete stage set: " + ", ".join(missing_stages))

    with open(os.path.join(out, "manifest.json"), "w", encoding="utf-8") as f:
        json.dump(manifest, f, indent=1)

    missing_assets = verify_runtime_assets(out, check_audio=audio_info is not None)

    total = folder_bytes(out)
    breakdown = []
    for name in sorted(os.listdir(out)):
        sub = os.path.join(out, name)
        if os.path.isdir(sub):
            breakdown.append(f"  {name}/ {format_size(folder_bytes(sub))}")
    over = sorted((v, s) for s, v in stage_vram.items()
                  if v > stage_budgets[s] / 1048576)
    stage_lines = [f"  {s:8} {v:6.1f} MiB / {stage_budgets[s] / 1048576:.0f} MiB"
                   for s, v in sorted(stage_vram.items())]
    warning = ""
    if missing_stages:
        warning += (
            "\nWARNING: incomplete stage set: " + ", ".join(missing_stages) +
            "\nThis data folder cannot play every stage.\n"
        )
    if over:
        warning += (
            "\nWARNING: these stages exceed their per-stage texture budget "
            "and may not load on hardware:\n"
            + "\n".join(f"  {s} {v:.1f} MiB "
                        f"(budget {stage_budgets[s] / 1048576:.0f} MiB)"
                        for v, s in over)
            + "\nRebuild without --stage-vram-mb for the tested defaults, or "
              "test a higher cap on the device.\n"
        )
    info = (
        "Interspecies Cave - build info\n"
        "==============================\n\n"
        f"mode: {'raw (native stage pixels)' if args.raw else 'compact (Vita texture budget)'}, "
        f"{'full audio' if audio_info else 'no audio'}\n"
        f"source: {game_dir}\n"
        f"built: {time.strftime('%Y-%m-%d %H:%M:%S')}\n"
        f"size: {format_size(total)} ({total} bytes)\n"
        f"budget: {f'{max_gb:g} GiB' if max_gb else 'none'}\n"
        f"stage texture budget: "
        + (f"{format_size(stage_budget)} (explicit, all stages)"
           if args.stage_vram_mb is not None else
           "68 MiB default; Stage 2 128 MiB, Stage 3 88 MiB (native 87.8)")
        + f"{' (native)' if not stage_fit else ''}\n"
        f"actor bank: {actor_vram:.1f} MiB resident "
        f"(budget {actor_budget_mb:g} MiB)\n\n"
        "stage texture memory:\n" + "\n".join(stage_lines) + "\n"
        + warning
        + "\nfolders:\n" + "\n".join(breakdown) + "\n"
    )
    with open(os.path.join(out, "build-info.txt"), "w", encoding="utf-8") as f:
        f.write(info)
    print(info)

    readme = (
        "Interspecies Cave - PS Vita data\n"
        "================================\n\n"
        "This folder was generated from your own Steam copy of\n"
        "'Udonge in Interspecies Cave'. It contains no executables.\n\n"
        "Copy the whole folder to your PS Vita as:\n"
        "  ux0:/data/Interspecies Cave/\n\n"
        "Required: manifest.json, stats.dat, actors.udp, e12_stage.udp,\n"
        "e13_stage.udp, e14_stage.udp, stage2_shot.udp, e9_ball.udp,\n"
        "gallery/pl.udp, gallery/e*.udp, h/*.udp, hg/*.udp, story/*,\n"
        "stages/*.udp, ui/*.png, audio/**/*.wav.  e12_stage.udp is\n"
        "the Stage 2 boss bank (gallery/e12.udp plus its death pose).\n"
        "gallery/pl.udp is the native player bank; e13_stage.udp and\n"
        "e14_stage.udp are the native Stage 3 enemy banks.  The audio\n"
        "folder contains every BGM and SE, including the H-scene sounds;\n"
        "actors.udp and h/ contain source animation frames.\n"
        "Do not redistribute this folder: it contains derived game assets.\n"
    )
    with open(os.path.join(out, "README.txt"), "w", encoding="utf-8") as f:
        f.write(readme)
    print("done ->", os.path.abspath(out))
    if max_gb and total > max_gb * 1024 ** 3:
        sys.exit(f"data folder is {format_size(total)}, over the {max_gb:g} GiB budget")
    if missing_assets:
        sys.exit(f"{len(missing_assets)} runtime asset(s) missing; see coverage.txt")
    return 0


if __name__ == "__main__":
    main()
