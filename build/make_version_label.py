"""Bake the PC title version label from the exact PC TMP font.

Title.unity root バージョンテキスト uses VersonTxtView:
    text.text = "v" + Application.version;
globalgamemanagers stores bundleVersion 1.03.  The TMP component is
PixelMplus12-Regular SDF at 12 px, white, right/bottom aligned.
"""
import os
import sys

import UnityPy

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tools"))
import udonge_pack as up
from make_port_credit_assets import save_indexed

DATA = os.path.join(ROOT, "UdonGame", "UdonGame_Data")
OUTS = [
    os.path.join(ROOT, "vita", "sce_sys", "version.png"),
    os.path.join(ROOT, "dist", "Interspecies Cave", "ui", "version.png"),
    os.path.join(ROOT, "dist", "Interspecies Cave (raw)", "ui", "version.png"),
    os.path.join(ROOT, "dist", "Vita Test Package", "Interspecies Cave", "ui",
                 "version.png"),
]

env = UnityPy.load(DATA)
font, atlas = up.write_menu_labels(env, os.path.join(ROOT, "build", "version_tmp"),
                                   DATA, emit=False)
if not font or atlas is None:
    raise SystemExit("PixelMplus TMP font unavailable")
im = up._render_tmp_label(font, atlas, "v1.04", 12.0)
# Keep the last glyph's right column fully opaque.  The 12 px SDF downscale
# leaves it semi-transparent, which reads as a cut-off glyph on the dark
# title screen.
im = up._solidify_label_right(im, 1)
# Restore the 1 px right side bearing from the PC text advance.  The text box
# stays in the corner while the 3 stays a little inside it, as on PC.
im = up._add_right_bearing(im, 1)
# Still pad the texture so edge sampling cannot cut the glyphs.
im = up._pad_label(im, 2)
print("version label", im.size, "font", font.get("m_Name"))
for path in OUTS:
    os.makedirs(os.path.dirname(path), exist_ok=True)
    save_indexed(im, path)
    print("wrote", path)
