#!/usr/bin/env python3
"""Rebuild `e12_stage.udp`, the Stage 2 boss bank used by the game loader.

`gallery/e12.udp` is owner-protected gallery art (see docs/protected_manifest.json)
and its MON7 motion list never plays the death pose, so the gameplay copy lives
in a separate, unprotected `e12_stage.udp` next to `actors.udp`:

  * every clip and texture of the protected `gallery/e12.udp`, byte for byte,
  * plus `e12/boss_2_down`, decoded from the authored `boss_2` controller's
    clip 7 (sharedassets6, the single `boss_2 33` collapsed pose).

Stage2Boss.BossEndEffect calls `Boss2View.PlayAnime("down")` at the 2.7 s
explosion; `vita/source/game.c` (enemy 12) plays `e12/boss_2_down` from then
on.  `tools/udonge_pack.py` writes the same file during a full data build.

Usage:
    python tools/build_e12_stage.py [--data "dist/Interspecies Cave"]
"""
import argparse
import io
import os
import sys
from pathlib import Path

from PIL import Image

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools"))
import udonge_pack as up  # noqa: E402

DATA_DEFAULT = ROOT / "dist" / "Interspecies Cave"


def read_pack(path):
    """Decode the UDPK header this tool reads back (textures and clips)."""
    import struct

    d = Path(path).read_bytes()
    if d[:4] != b"UDPK":
        raise SystemExit(f"not a UDPK pack: {path}")
    off = 4
    _, = struct.unpack_from("<I", d, off); off += 4
    ntex, = struct.unpack_from("<I", d, off); off += 4
    tex = []
    for _ in range(ntex):
        nl = d[off]; off += 1
        name = d[off:off + nl].decode("utf-8", "replace"); off += nl
        w, h = struct.unpack_from("<II", d, off); off += 8
        blen, = struct.unpack_from("<I", d, off); off += 4
        blob = d[off:off + blen]; off += blen
        tex.append((name, Image.open(io.BytesIO(blob)).convert("RGBA"), w, h))
    nch, = struct.unpack_from("<I", d, off); off += 4
    off += nch * 18
    nclips, = struct.unpack_from("<I", d, off); off += 4
    clips = []
    for _ in range(nclips):
        nl = d[off]; off += 1
        name = d[off:off + nl].decode("utf-8", "replace"); off += nl
        fps, loop, nf = struct.unpack_from("<fII", d, off); off += 12
        frames = []
        for _ in range(nf):
            ti, fw, fh = struct.unpack_from("<Iff", d, off); off += 12
            frames.append((tex[ti][0], fw, fh))
        clips.append((name, fps, loop, frames))
    return tex, clips


def stage_from_pack(path):
    tex, clips = read_pack(path)
    st = up.StageData()
    st.grid = bytes(1)
    st.grid_w = st.grid_h = 1
    st.cell = 1.0
    for name, img, _, _ in tex:
        st.textures[name] = img
    st.clips.extend(clips)
    return st, tex, clips


def signature(clips):
    return [(name, round(fps, 6), loop,
             [(key, round(w, 6), round(h, 6)) for key, w, h in frames])
            for name, fps, loop, frames in clips]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--data", default=str(DATA_DEFAULT),
                    help="converted data folder (default: dist/Interspecies Cave)")
    ap.add_argument("--game-data", default=str(ROOT / "UdonGame" / "UdonGame_Data"),
                    help="UdonGame_Data folder holding sharedassets6.assets")
    args = ap.parse_args()

    src = Path(args.data) / "gallery" / "e12.udp"
    dst = Path(args.data) / "e12_stage.udp"
    st, tex, clips = stage_from_pack(src)
    if any(name == "e12/boss_2_down" for name, _, _, _ in clips):
        raise SystemExit("gallery/e12.udp already carries boss_2_down")

    # Same construction as the full data build: clips keep the gallery's order
    # and the death pose is appended last, so the output is byte-stable.
    import UnityPy
    env = UnityPy.load(str(Path(args.game_data) / "sharedassets6.assets"))
    if not up.add_boss2_down(st, env):
        raise SystemExit("boss_2_down clip not found in sharedassets6")
    up.write_pack(str(dst), st, fit_memory=False)

    new_tex, new_clips = read_pack(dst)
    out_tex_names = [t[0] for t in new_tex]
    in_tex_names = [t[0] for t in tex]
    assert signature(new_clips)[:len(clips)] == signature(clips), \
        "existing e12 clips changed"
    assert new_clips[-1][0] == "e12/boss_2_down", "death pose not appended"
    assert out_tex_names == in_tex_names, "texture list changed"
    print(f"wrote {dst}: {len(new_clips)} clips "
          f"({len(clips)} preserved + e12/boss_2_down), "
          f"{len(out_tex_names)} textures, {dst.stat().st_size} bytes")


if __name__ == "__main__":
    main()
