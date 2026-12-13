"""Bake the PC gallery's exact UI pieces for the Vita port.

The gallery scene (level11) does not use a made-up grid.  It instantiates 66x66
SelectWin buttons inside layout groups and clips a separate InImage drawing to a
62.116x62.352 RectMask2D.  This script reads those authored rects/sprites and
bakes the same thumbnail each button shows, then renders the static labels from
the game's PixelMplus TMP font atlas.
"""
import io
import json
import os
import struct
import sys

from PIL import Image

sys.path.insert(0, os.path.join(os.path.dirname(__file__), ".."))
import UnityPy
from UnityPy.helpers.TypeTreeGenerator import TypeTreeGenerator
from UnityPy.helpers.TypeTreeNode import TypeTreeNode

import tools.udonge_pack as pack

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DATA = os.environ.get("UDONGE_GAME_DATA",
                      os.path.join(ROOT, "UdonGame", "UdonGame_Data"))
UI = os.environ.get("UDONGE_UI_DIR",
                    os.path.join(ROOT, "dist", "Interspecies Cave", "ui"))
SCENE = os.path.join(ROOT, "build", "gallery_scene11b.jsonl")
SHARED = os.path.join(DATA, "sharedassets0.assets")
STORY = os.environ.get(
    "UDONGE_STORY_DIR",
    os.path.join(ROOT, "dist", "Interspecies Cave", "story"))


def read_rows(path):
    return [json.loads(line) for line in open(path, encoding="utf-8")
            if line.startswith("{")]


def main():
    os.makedirs(UI, exist_ok=True)
    rows = read_rows(SCENE)
    # One folder load gives every external Sprite/Texture bank that level11's
    # gallery buttons reference (tentacle is in sharedassets3, tatie in
    # sharedassets2, game-over cards in sharedassets1, and so on).
    env = UnityPy.load(DATA)
    sprites = {}
    for obj in env.objects:
        if obj.type.name != "Sprite":
            continue
        try:
            sp = obj.read()
        except Exception:
            continue
        if sp.m_Name and sp.m_Name not in sprites:
            try:
                # Rebuild the full authored Sprite rect.  Image components
                # stretch that full rect; the trimmed texture must sit at
                # textureRectOffset inside it or the thumbnail shows the
                # wrong part of the drawing.
                trim = sp.image.convert("RGBA")
                width = max(1, int(round(sp.m_Rect.width)))
                height = max(1, int(round(sp.m_Rect.height)))
                offset = sp.m_RD.textureRectOffset
                full = Image.new("RGBA", (width, height), (0, 0, 0, 0))
                ox = int(round(float(offset.x)))
                oy = int(round(float(offset.y)))
                full.alpha_composite(trim, (ox, height - oy - trim.height))
                sprites[sp.m_Name] = (full,
                                      float(sp.m_PixelsToUnits or 100.0))
            except Exception:
                pass

    def bake_thumb(button_row):
        """Rasterize InImage through the button's authored RectMask2D."""
        path = button_row["path"]
        in_rows = [r for r in rows if r["path"].startswith(path + "/MaskImg/InImage")]
        if not in_rows:
            return None
        r = in_rows[0]
        image = next((c for c in r["components"] if c.get("script") == "Image"), None)
        if not image:
            return None
        sprite_name = image.get("m_Sprite")
        if sprite_name not in sprites:
            print("  missing sprite", sprite_name, "for", path)
            return None
        source = sprites[sprite_name][0]
        rect = r["rect"]
        ax, ay = rect["anchored"]
        rw, rh = rect["size"]
        sx, sy = rect["scale"][0], rect["scale"][1]
        # Button-local screen coordinates (top-left origin).  MaskImg sits at
        # (-0.164, +0.042) from the 66 px button centre.
        mask_cx, mask_cy = 33.0 - 0.164, 33.0 - 0.042
        mask_w, mask_h = 62.352, 62.116
        cx = mask_cx + ax
        cy = mask_cy - ay
        dw = max(1, int(round(abs(rw * sx))))
        dh = max(1, int(round(abs(rh * sy))))
        drawing = source.resize((dw, dh), Image.LANCZOS)
        if sx < 0:
            drawing = drawing.transpose(Image.FLIP_LEFT_RIGHT)
        if sy < 0:
            drawing = drawing.transpose(Image.FLIP_TOP_BOTTOM)

        out = Image.new("RGBA", (66, 66), (0, 0, 0, 0))
        x0, y0 = int(round(cx - dw * 0.5)), int(round(cy - dh * 0.5))
        out.alpha_composite(drawing, (x0, y0))
        # The MaskImg itself is opaque black.  Clear everything outside the
        # authored rounded mask; SelectWin supplies the visible button frame.
        left = int(round(mask_cx - mask_w * 0.5))
        top = int(round(mask_cy - mask_h * 0.5))
        right = int(round(mask_cx + mask_w * 0.5))
        bottom = int(round(mask_cy + mask_h * 0.5))
        clipped = Image.new("RGBA", (66, 66), (0, 0, 0, 0))
        clipped.paste(out.crop((left, top, right, bottom)), (left, top))
        base = Image.new("RGBA", (66, 66), (0, 0, 0, 0))
        base.alpha_composite(Image.new("RGBA", (right - left, bottom - top),
                                      (0, 0, 0, 255)), (left, top))
        base.alpha_composite(clipped)
        return base

    # Keep the PC layout's exact row/entry order.  These names are the buttons
    # authored in the level11 hierarchy.
    button_order = (
        [("mon%02d" % i, "Canvas/SelectPhaseView/モンスターBtns/MonsterBtn%d" % i)
         for i in range(1, 10)] +
        [("go%02d" % i, "Canvas/SelectPhaseView/ゲームオーバーBtns/%s/GameOverBtn%d"
          % ("1列目" if i <= 10 else "2列目", i)) for i in range(1, 14)] +
        [("oth%02d" % i, "Canvas/SelectPhaseView/その他Btns/OtherBtn%d" % i)
         for i in range(1, 4)]
    )
    for tag, path in button_order:
        row = next((r for r in rows if r["path"] == path), None)
        if not row:
            print("  missing button", path)
            continue
        thumb = bake_thumb(row)
        if thumb is None:
            print("  no thumbnail", path)
            continue
        name = "gallery_btn_%s.png" % tag
        thumb.save(os.path.join(UI, name))
        print("  thumbnail", name)

    # ---- PixelMplus static labels ---------------------------------------
    # This is the same font loader as write_menu_labels().  It uses the game's
    # own SDF atlas, so the gallery lettering is the PC typeface rather than
    # the Vita system font.
    shared_env = env
    scripts = {}
    for obj in shared_env.objects:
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

    def read_font(name):
        shared = shared_env
        for obj in shared.objects:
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
            if d.get("m_Name") == name:
                atlas_id = ((d.get("m_AtlasTextures") or [{}])[0]
                            .get("m_PathID", 0))
                atlas = None
                for o2 in shared.objects:
                    if (o2.path_id == atlas_id and o2.type.name == "Texture2D"
                            and o2.assets_file.name == "sharedassets0.assets"):
                        atlas = o2.read().image
                        break
                return d, atlas
        return None, None

    font, atlas = read_font("PixelMplus12-Regular SDF_1")
    if not font or atlas is None:
        raise SystemExit("PixelMplus TMP atlas not found")

    labels = [
        ("Gallery Room", "gallery_room.png", 43.9),
        ("Monsters", "gallery_hdr_monsters.png", 24.0),
        ("Game Over", "gallery_hdr_gameover.png", 24.0),
        ("Others", "gallery_hdr_others.png", 24.0),
        ("(Cancel Key to go Back)", "gallery_cancel.png", 24.0),
        ("■ Select Motion", "gallery_motion_title.png", 27.34),
        ("x1", "gallery_x1.png", 18.0),
        ("x2", "gallery_x2.png", 18.0),
    ]
    for text, name, size in labels:
        im = pack._render_tmp_label(font, atlas, text, size)
        im.save(os.path.join(UI, name))
        print("  label %-22s %2dx%2d %s" % (text, im.width, im.height, name))

    # The viewer's motion rows are dynamic in-game, so bake every distinct
    # TextTable string at the authored 18 px size.  Drawing these at 1:1
    # avoids nearest-scaling the 24 px fate_font atlas by 0.75, which dropped
    # whole glyph rows and made the list look muddy on Vita.
    motion_labels = [
        "Standing", "Attack", "Fuck", "Ejaculation", "Jump", "Move",
        "Face clinging", "Intrusion", "Excretion",
        "Post-excretion standby", "Shooting", "Capture attack",
        "Capture & Fuck", "Back1", "Back2", "Back: Ejaculation",
        "Fellation", "Fellation: Ejaculation", "Missionary",
        "Missionary Ejaculation", "Standing Missionary",
        "Standing Missionary Ej", "Handjob", "Handjob Ejaculation",
        "3P", "3P Ejaculation", "Hypnosis", "Standing(70%)",
        "Standing(40%)", "Damage", "Hypnosis Mode",
    ]
    for i, text in enumerate(motion_labels):
        name = "gallery_motion_%02d.png" % i
        im = pack._render_tmp_label(font, atlas, text, 18.0)
        im.save(os.path.join(UI, name))
        print("  motion %-30s %3dx%2d %s" % (text, im.width, im.height, name))

    # ---- OP/ED prose ----------------------------------------------------
    # OPEDText is PixelMplus at an effective 17.52 px (24 * 0.73).  The PC
    # scene uses TMP proportional advances and Bold, so the runtime's 10x24
    # monospaced atlas cannot match it.  Bake each authored page as white
    # TMP text plus a per-character cursor table; the runtime clips that image
    # to reproduce OPBasePhase's one-character-per-three-frames typewriter.
    face = font.get("m_FaceInfo") or {}
    point = float(face.get("m_PointSize") or 36.0)
    scale = 17.52 / point
    line_h = int(round(float(face.get("m_LineHeight") or 39.024) * scale))
    ascent = float(face.get("m_AscentLine") or 31.824) * scale
    chars = {int(c.get("m_Unicode", 0)): c for c in (font.get("m_CharacterTable") or [])}
    by_index = {int(g.get("m_Index", -1)): g for g in (font.get("m_GlyphTable") or [])}
    alpha_atlas = atlas.convert("RGBA").getchannel("A")
    oped_width = 883
    pages = [
        ("OP_1", "opening.txt", "oped_op_1.png"),
        ("OP_2", "cave.txt", "oped_op_2.png"),
        ("ED_1", "ed_1.txt", "oped_ed_1.png"),
        ("ED_2", "ed_2.txt", "oped_ed_2.png"),
        ("ED_3", "ed_3.txt", "oped_ed_3.png"),
        ("ED_4", "ed_4.txt", "oped_ed_4.png"),
    ]
    cursor_arrays = []
    for tag, txt_name, png_name in pages:
        path = os.path.join(STORY, txt_name)
        # ed_4 is the blank fourth ending card, not a text page.
        if txt_name != "ed_4.txt" and not os.path.isfile(path):
            raise SystemExit("missing story page: " + path)
        text = ""
        if os.path.isfile(path):
            text = open(path, encoding="utf-8").read().replace("\r", "\n")
        def metrics(ch):
            c = chars.get(ord(ch))
            if not c:
                return None, 0.0
            g = by_index.get(int(c.get("m_GlyphIndex", -1)))
            if not g:
                return None, 0.0
            return g, float((g.get("m_Metrics") or {}).get("m_HorizontalAdvance", 0)) * scale

        # Lay out with TMP's proportional advances and authored word wrapping.
        # positions[i] is the pen origin for text[i]; a wrapped space stays at
        # the end of its old visual line, exactly as TMP leaves it.
        positions = []
        line = 0
        pen = 0.0
        i = 0
        while i < len(text):
            ch = text[i]
            if ch == "\n":
                positions.append((line, pen))
                line += 1
                pen = 0.0
                i += 1
                continue
            if ch == " ":
                positions.append((line, pen))
                _, adv = metrics(ch)
                pen += adv
                i += 1
                continue
            j = i
            while j < len(text) and text[j] not in " \n":
                j += 1
            word = text[i:j]
            word_w = sum(metrics(w)[1] for w in word)
            if pen > 0.0 and pen + word_w > oped_width:
                line += 1
                pen = 0.0
            for k in range(i, j):
                _, adv = metrics(text[k])
                if pen + adv > oped_width and pen > 0.0:
                    line += 1
                    pen = 0.0
                positions.append((line, pen))
                pen += adv
            i = j
        out = Image.new("RGBA", (oped_width, max(1, (line + 1) * line_h + 4)),
                        (255, 255, 255, 0))
        cursors = []
        for i, ch in enumerate(text):
            g, adv = metrics(ch)
            pos_line, pos_pen = positions[i]
            if g is not None:
                r = g.get("m_GlyphRect") or {}
                m = g.get("m_Metrics") or {}
                rw, rh = int(r.get("m_Width", 0)), int(r.get("m_Height", 0))
                if rw > 0 and rh > 0:
                    y0 = alpha_atlas.height - int(r.get("m_Y", 0)) - rh
                    crop = alpha_atlas.crop((int(r.get("m_X", 0)), y0,
                                             int(r.get("m_X", 0)) + rw, y0 + rh))
                    nw = max(1, round(rw * scale))
                    nh = max(1, round(rh * scale))
                    crop = crop.resize((nw, nh), Image.BILINEAR)
                    crop = crop.point(lambda v: max(0, min(255, int(((v / 255.0) - 0.30) / 0.22 * 255))))
                    gx = int(round(pos_pen + float(m.get("m_HorizontalBearingX", 0)) * scale))
                    gy = int(round(pos_line * line_h + ascent -
                                   float(m.get("m_HorizontalBearingY", 0)) * scale))
                    glyph = Image.new("RGBA", (nw, nh), (255, 255, 255, 255))
                    glyph.putalpha(crop)
                    out.alpha_composite(glyph, (gx, gy))
                    # TMP Bold's simulated weight is a one-pixel horizontal
                    # dilation; this keeps the authored proportional advances.
                    out.alpha_composite(glyph, (gx + 1, gy))
            cursors.append((int(round(pos_pen + (0.0 if ch == "\n" else adv))), pos_line))
        out.save(os.path.join(UI, png_name))
        cursor_arrays.append((tag, cursors))
        print("  oped %-4s %3dx%3d %s" % (tag, out.width, out.height, png_name))

    header = ["/* Generated by build/gen_gallery_ui.py. */",
              "#ifndef OPED_TEXT_DATA_H", "#define OPED_TEXT_DATA_H",
              "typedef struct { unsigned short x; unsigned char line; } OpedCursor;",
              "#define OPED_TEXT_X 41", "#define OPED_TEXT_Y 44",
              "#define OPED_TEXT_W 883", "#define OPED_LINE_H %d" % line_h]
    for tag, cursors in cursor_arrays:
        if not cursors:
            header.append("static const OpedCursor OPED_CUR_%s[] = {{0, 0}};" % tag)
            header.append("#define OPED_CUR_%s_N 0" % tag)
            continue
        header.append("static const OpedCursor OPED_CUR_%s[] = {" % tag)
        for i in range(0, len(cursors), 8):
            chunk = ", ".join("{%d, %d}" % c for c in cursors[i:i + 8])
            header.append("    " + chunk + ",")
        header.append("};")
        header.append("#define OPED_CUR_%s_N %d" % (tag, len(cursors)))
    header.append("#endif")
    header_path = os.environ.get(
        "UDONGE_OPED_HEADER",
        os.path.join(ROOT, "vita", "source", "oped_text_data.h"))
    os.makedirs(os.path.dirname(header_path), exist_ok=True)
    with open(header_path, "w", encoding="utf-8") as hf:
        hf.write("\n".join(header) + "\n")

    # Viewer frame and the stage-select Gallery sign, at native 1:1 pixels.
    for src, dst in (
            (os.path.join(ROOT, "build", "tex_ViewWin.png"), "gallery_view_bg.png"),
            (os.path.join(ROOT, "build", "gallery_door_St_D.png"), "gallery_sign.png"),
            (os.path.join(ROOT, "build", "tex_SelectWin.png"), "gallery_button_frame.png"),
            (os.path.join(ROOT, "build", "pc_UISprite.png"), "gallery_whitebtn.png")):
        im = Image.open(src).convert("RGBA")
        im.save(os.path.join(UI, dst))
        print("  copied", dst, im.size)


if __name__ == "__main__":
    main()
