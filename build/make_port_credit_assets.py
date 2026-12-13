"""Build the VPK-only port credit assets.

The raw Steam data folder is left untouched.  Two package assets are produced:

  sce_sys/credits_ed_4.png     the ED credits page with the extra line baked in
  sce_sys/splash_port_credit.png  transparent "PORT BY ME11YBEAN" splash overlay

The ED credit line uses the game's own PixelMplus SDF face at 21.5 px, the
size that matches the authored `Project` word (73x22 px), with no extra bold
pass.  The developer card is the supplied PC reference at its native 943x526
size, placed at 0,0 on the 960x544 card.  Its MADE WITH and Unity lockup are
not redrawn, so the original sharp lettering and background are kept and no
reconstructed fill patch is needed.  The reference's baked port line is
removed with a median of its own background; the runtime overlay draws the
single black PORT BY ME11YBEAN credit.  The missing right and bottom margins
are mirrored from the reference's own edge pixels, so there is no seam.  The
splash PORT BY ME11YBEAN overlay uses Arial Bold at 13 px with 5 px tracking.
The ED credit line is unchanged because it belongs to the authored ED staff
list, not the Unity card.

Usage:
    python build/make_port_credit_assets.py
    python build/make_port_credit_assets.py --dev-splash-only
"""

import os
import shutil
import struct
import sys

from PIL import Image, ImageDraw, ImageFilter, ImageFont

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
import UnityPy
from UnityPy.helpers.TypeTreeGenerator import TypeTreeGenerator
from UnityPy.helpers.TypeTreeNode import TypeTreeNode

import tools.udonge_pack as pack

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DATA = os.path.join(ROOT, "UdonGame", "UdonGame_Data")
UI = os.path.join(ROOT, "dist", "Interspecies Cave", "ui")
OUT = os.path.join(ROOT, "vita", "sce_sys")
PREFIX = "PORT BY "
NAME = "ME11YBEAN"
TEXT = PREFIX + NAME
# The authored `Project` word on ed_4.png is 73x22 px.  The same face at this
# size reproduces that box; no extra bold pass.
CREDIT_SIZE = 21.5
SPLASH_SIZE = 13
SPLASH_TRACKING = 5.0
# A 0.4 px controlled stroke matches the reference's downscaled antialiased
# weight for the port overlay.
SPLASH_STROKE = 0.4
ARIAL_BOLD = os.path.join(os.environ.get("WINDIR", r"C:\Windows"),
                          "Fonts", "arialbd.ttf")
DEV_SPLASH = os.path.join(ROOT, "artwork", "intro", "splash_original.png")
DEV_REFERENCE = os.path.join(ROOT, "artwork", "intro", "splash_pc_reference.png")
VERSION_ASSET = os.path.join(OUT, "version.png")
# The supplied PC reference is 943x526.  Its content coordinates match the
# 960x544 card, so it is placed at 0,0 and its edge pixels are extended for
# the missing right/bottom margins.  This keeps the original background and
# the sharp Unity lockup without any reconstructed fill patch or edge seam.



def load_font(env):
    scripts = {}
    for obj in env.objects:
        if obj.type.name != "MonoScript":
            continue
        try:
            ms = obj.read()
            scripts[obj.path_id] = (ms.m_ClassName, ms.m_Namespace,
                                    ms.m_AssemblyName)
        except Exception:
            pass
    ttg = TypeTreeGenerator("2021.3.31f1")
    dll_dir = os.path.join(DATA, "Managed")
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
        p = os.path.join(dll_dir, dll)
        if os.path.isfile(p):
            try:
                ttg.load_dll(open(p, "rb").read())
            except Exception:
                pass
    for obj in env.objects:
        if obj.type.name != "MonoBehaviour":
            continue
        if obj.assets_file.name != "sharedassets0.assets":
            continue
        raw = obj.get_raw_data()
        _, spid = struct.unpack_from("<iq", raw, 16)
        cls, ns, asm = scripts.get(spid, ("", "", ""))
        if cls != "TMP_FontAsset":
            continue
        try:
            api = ttg.get_nodes(asm, ns + "." + cls if ns else cls)
            nodes = TypeTreeNode.from_list([
                TypeTreeNode(n.m_Level, n.m_Type, n.m_Name, 0, 0,
                             m_MetaFlag=n.m_MetaFlag) for n in api])
            d = obj.read_typetree(nodes)
        except Exception:
            continue
        if d.get("m_Name") != "PixelMplus12-Regular SDF_1":
            continue
        atlas_id = ((d.get("m_AtlasTextures") or [{}])[0].get("m_PathID", 0))
        for o2 in env.objects:
            if (o2.path_id == atlas_id and o2.type.name == "Texture2D"
                    and o2.assets_file.name == "sharedassets0.assets"):
                return d, o2.read().image
    raise SystemExit("PixelMplus TMP atlas not found")


def save_indexed(im, path):
    """Write an exact palette PNG; the Vita package rejects truecolour PNGs."""
    im = im.convert("RGBA")
    counts = im.getcolors(maxcolors=1 << 20)
    if counts is None or len(counts) > 256:
        raise SystemExit("too many colours for indexed PNG: %s" % path)
    colors = [c for _, c in counts]
    index = {c: i for i, c in enumerate(colors)}
    indexed = Image.new("P", im.size)
    indexed.putdata([index[p] for p in im.getdata()])
    # Pillow picks the smallest legal palette depth.  Pad the palette to 17
    # entries so the PNG is always 8-bit indexed, which the Vita installer
    # requires even when the image itself has only one or two colours.
    while len(colors) < 17:
        colors.append((0, 0, 0, 255))
    palette = []
    for r, g, b, _ in colors:
        palette.extend((r, g, b))
    indexed.putpalette(palette)
    indexed.info["transparency"] = bytes(a for _, _, _, a in colors)
    indexed.save(path, optimize=True)


def build_credits(font, atlas):
    # The old 17.52 px line plus a one-pixel dilation made the port credit
    # thicker than the authored text.
    line = pack._render_tmp_label(font, atlas, TEXT, CREDIT_SIZE)
    page = Image.open(os.path.join(UI, "ed_4.png")).convert("RGBA")
    # The last staff line is at x=155, top y=292; the staff rows advance 29 px.
    page.alpha_composite(line, (155, 321))
    out = os.path.join(OUT, "credits_ed_4.png")
    save_indexed(page, out)
    print("credits:", out, "line", line.size, "at", (155, 321))


def load_arial_face():
    # The reference card uses Arial Bold 13.  The bare names let Pillow find
    # the same face through the system font path on another build machine.
    # Never fall back to the regular face: that silently changes the weight.
    for path in (ARIAL_BOLD, "arialbd.ttf", "Arial Bold.ttf"):
        try:
            return ImageFont.truetype(path, SPLASH_SIZE)
        except OSError:
            pass
    raise SystemExit("Arial Bold not found: %s" % ARIAL_BOLD)


def render_arial_line(face, text):
    widths = [face.getlength(c) for c in text]
    width = int(round(sum(widths) + SPLASH_TRACKING * (len(text) - 1))) + 4
    im = Image.new("L", (width, 20), 0)
    draw = ImageDraw.Draw(im)
    pen = 2.0
    for c, adv in zip(text, widths):
        draw.text((pen, 0), c, font=face, fill=255,
                  stroke_width=SPLASH_STROKE, stroke_fill=255)
        pen += adv + SPLASH_TRACKING
    return im.crop(im.getbbox())


def build_dev_splash():
    """Use the supplied PC reference for the whole developer lockup area.

    The reference already has the sharp MADE WITH and Unity lockup on the
    original background, so no text or lockup is redrawn and no fill patch is
    needed.  Only its baked port line is replaced with clean background; the
    runtime black port overlay remains the single port credit.
    """
    if not os.path.isfile(DEV_REFERENCE):
        raise SystemExit("PC splash reference missing: %s" % DEV_REFERENCE)
    ref = Image.open(DEV_REFERENCE).convert("RGB")
    im = Image.new("RGB", (960, 544))
    im.paste(ref, (0, 0))
    # The reference is a 943x526 crop of the same 960x544 card.  Mirror its
    # own edge pixels into the missing right and bottom margins.  Repeating a
    # single edge row/column leaves a flat band; a mirror continues the blurred
    # background and has no seam at the join.
    rw, rh = 960 - ref.width, 544 - ref.height
    right = ref.crop((ref.width - rw, 0, ref.width, ref.height))
    right = right.transpose(Image.FLIP_LEFT_RIGHT)
    im.paste(right, (ref.width, 0))
    bottom = ref.crop((0, ref.height - rh, ref.width, ref.height))
    bottom = bottom.transpose(Image.FLIP_TOP_BOTTOM)
    im.paste(bottom, (0, ref.height))
    corner = ref.crop((ref.width - rw, ref.height - rh,
                       ref.width, ref.height))
    corner = corner.transpose(Image.FLIP_LEFT_RIGHT).transpose(Image.FLIP_TOP_BOTTOM)
    im.paste(corner, (ref.width, ref.height))
    # Remove the reference's baked port line with a median of its own
    # background.  The runtime overlay draws the black credit at y=430.  Using
    # the reference background avoids a colour band or a rectangular patch.
    port_clean = ref.crop((300, 420, 650, 445)).filter(ImageFilter.MedianFilter(21))
    im.paste(port_clean, (300, 420))
    # PC version label: the converter bakes `v1.03` from the game's
    # PixelMplus12-Regular SDF at 12 px.  The title uses it white; the splash
    # bottom is light, so use the same glyphs in black, centred at the bottom.
    if not os.path.isfile(VERSION_ASSET):
        raise SystemExit("version label missing: %s" % VERSION_ASSET)
    version = Image.open(VERSION_ASSET).convert("RGBA")
    vx = (960 - version.width) // 2
    vy = 544 - version.height - 12
    im.paste((0, 0, 0), (vx, vy), version.getchannel("A"))
    im.save(DEV_SPLASH)
    os.makedirs(UI, exist_ok=True)
    shutil.copyfile(DEV_SPLASH, os.path.join(UI, "splash_original.png"))
    print("developer splash:", DEV_SPLASH, "reference at 0,0; port area cleaned")


def build_splash(face):
    # Match the PC Unity card: Arial Bold 13 with 5 px tracking, all black.
    # Do not threshold or dilate it; the old extra black-name pass made the
    # credit look like a different font.
    label = render_arial_line(face, TEXT)
    rgba = Image.new("RGBA", label.size, (0, 0, 0, 0))
    rgba.putalpha(label)
    out = os.path.join(OUT, "splash_port_credit.png")
    save_indexed(rgba, out)
    print("splash:", out, "text", rgba.size)


def main():
    os.makedirs(OUT, exist_ok=True)
    if "--dev-splash-only" in sys.argv:
        build_dev_splash()
        return
    face = load_arial_face()
    env = UnityPy.load(DATA)
    font, atlas = load_font(env)
    build_credits(font, atlas)
    build_dev_splash()
    build_splash(face)


if __name__ == "__main__":
    main()
