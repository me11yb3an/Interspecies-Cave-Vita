"""Build the self-contained resource embedded in the converter EXE.

The EXE extracts this zip to %LOCALAPPDATA% and runs the fixed converter from
there.  It contains only converter inputs, not game data or the VPK.
"""
import hashlib
import os
import zipfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(ROOT, "tools", "converter_bundle.zip")
FILES = [
    "tools/udonge_pack.py",
    "tools/opening_2.png",
    "tools/stage3_clear_fallback/clear_stage3_b.png",
    "tools/stage3_clear_fallback/clear_stage3_c.png",
    "tools/stage3_clear_fallback/clear_stage3_d.png",
    "tools/stage3_clear_fallback/clear_stage3_e.png",
    "tools/stage3_clear_fallback/clear_stage3_f.png",
    "tools/stage3_clear_fallback/clear_stage3_g.png",
    "tools/stage3_clear_fallback/clear_stage3_h.png",
    "artwork/intro/splash_original.png",
    "build/gen_gallery_ui.py",
    "build/gallery_scene11b.jsonl",
    "build/tex_ViewWin.png",
    "build/gallery_door_St_D.png",
    "build/tex_SelectWin.png",
    "build/pc_UISprite.png",
    "vita/source/game.c",
    "vita/sce_sys/fate_font.png",
]

missing = [rel for rel in FILES if not os.path.isfile(os.path.join(ROOT, rel))]
if missing:
    raise SystemExit("missing bundle inputs: " + ", ".join(missing))

with zipfile.ZipFile(OUT, "w", zipfile.ZIP_DEFLATED) as z:
    for rel in FILES:
        z.write(os.path.join(ROOT, rel), rel)

with open(OUT, "rb") as f:
    data = f.read()
print("bundle", os.path.getsize(OUT), hashlib.sha256(data).hexdigest())
with zipfile.ZipFile(OUT) as z:
    assert z.testzip() is None
    assert len(z.namelist()) == len(FILES)
