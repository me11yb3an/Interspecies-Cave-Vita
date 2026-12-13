#!/usr/bin/env python3
"""Generate the LiveArea assets from the supplied app icon and splash art.

The Vita's package installer rejects RGBA PNGs in sce_sys with 0x8010113D.
Every LiveArea image here is written as an 8-bit indexed PNG (color type 3),
which is the format the LiveArea validator requires.  The boot splash pool is
the exception: it is opaque, so it ships as lossless RGB (see main()).
"""
import struct
import zlib
from pathlib import Path

from PIL import Image, ImageOps

ROOT = Path(__file__).resolve().parent.parent
LIVE = ROOT / "vita" / "sce_sys"
ART = ROOT / "artwork" / "livearea"


def chunk(tag, data):
    return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", zlib.crc32(tag + data) & 0xFFFFFFFF)


def write_indexed_png(img, path, transparent=False):
    """Write an 8-bit palette PNG (color type 3, bit depth 8).

    LiveArea accepts indexed PNGs; when transparent is set, reserve palette
    entry 255 for fully transparent pixels and emit a tRNS chunk so the start
    logo has no box around it.
    """
    rgba = img.convert("RGBA")
    rgb = Image.new("RGB", img.size, (0, 0, 0))
    rgb.paste(rgba.convert("RGB"))
    colors = 255 if transparent else 256
    pal = rgb.quantize(colors=colors, method=Image.Quantize.MEDIANCUT)
    palette = list(pal.getpalette() or [])
    if len(palette) < 768:
        palette += [0] * (768 - len(palette))
    palette = palette[:768]
    indices = bytearray(pal.tobytes())
    w, h = img.size
    trns = None
    if transparent:
        alpha = rgba.getchannel("A").tobytes()
        for i, a in enumerate(alpha):
            if a < 128:
                indices[i] = 255
        palette[255 * 3:255 * 3 + 3] = [0, 0, 0]
        trns = bytes([255] * 255 + [0])
    raw = b"".join(b"\x00" + bytes(indices[y * w:(y + 1) * w]) for y in range(h))
    data = b"\x89PNG\r\n\x1a\n"
    data += chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 3, 0, 0, 0))
    data += chunk(b"PLTE", bytes(palette))
    if trns is not None:
        data += chunk(b"tRNS", trns)
    data += chunk(b"IDAT", zlib.compress(raw, 9))
    data += chunk(b"IEND", b"")
    path.write_bytes(data)
    assert data[24] == 8 and data[25] == 3, (path, data[24], data[25])


def write_exact_indexed_png(img, path):
    """Write an 8-bit palette PNG that holds every distinct source colour.

    Lossless for images with at most 256 distinct RGBA values (the font atlas
    has 57).  The installer rejects truecolour PNGs with 0x8010113D, so assets
    that must stay byte-identical are stored this way rather than quantised.
    """
    rgba = img.convert("RGBA")
    w, h = rgba.size
    px = list(rgba.getdata())
    order, index = [], {}
    for c in px:
        if c not in index:
            index[c] = len(order)
            order.append(c)
    if len(order) > 256:
        raise SystemExit(f"{path.name}: too many colours for an indexed PNG")
    palette = bytearray(768)
    trns = bytearray([255] * 256)
    for i, (r, g, b, a) in enumerate(order):
        palette[i * 3:i * 3 + 3] = bytes((r, g, b))
        trns[i] = a
    rows = b"".join(b"\x00" + bytes(index[px[y * w + x]] for x in range(w))
                    for y in range(h))
    data = b"\x89PNG\r\n\x1a\n"
    data += chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 3, 0, 0, 0))
    data += chunk(b"PLTE", bytes(palette))
    data += chunk(b"tRNS", bytes(trns))
    data += chunk(b"IDAT", zlib.compress(rows, 9))
    data += chunk(b"IEND", b"")
    path.write_bytes(data)


def load_rgba(name, size, fit=False):
    img = Image.open(ART / name).convert("RGB")
    if fit:
        img = ImageOps.fit(img, size, Image.Resampling.LANCZOS, centering=(0.5, 0.5))
    else:
        img = img.resize(size, Image.Resampling.LANCZOS)
    return img.convert("RGBA")


def main():
    contents = LIVE / "livearea" / "contents"
    contents.mkdir(parents=True, exist_ok=True)
    # The splash pool ships in the VPK in a format the installer never parses.
    # The Vita package installer validates PNG assets and rejects truecolour
    # ones with 0x8010113D, and no 256-colour palette can hold this art, so the
    # pool is stored as raw RGB instead: "RGB1", u16 width, u16 height, u32
    # zero, then width*height*3 bytes.  pack_load_rgb_file() reads it on device.
    intro = LIVE / "intro"
    intro.mkdir(parents=True, exist_ok=True)
    # The developer's "Made with Unity" card is deliberately excluded: it is
    # not ours to redistribute, so only our own splash art ships.
    splash_names = ["splash_port.png"]
    splash_names += [f"splash_pool_{i}.png" for i in range(1, 9)]
    for name in splash_names:
        src = Image.open(ART.parent / "intro" / name)
        if "A" in src.mode and src.getchannel("A").getextrema()[0] != 255:
            raise SystemExit(f"{name}: splash art must be fully opaque")
        img = src.convert("RGB")
        width, height = img.size
        (intro / (Path(name).stem + ".rgb")).write_bytes(
            b"RGB1" + struct.pack("<HHI", width, height, 0) + img.tobytes())
        stale = intro / name
        if stale.exists():
            stale.unlink()  # superseded by the .rgb blob
    stale = intro / "splash_original.rgb"
    if stale.exists():
        stale.unlink()  # developer/Unity card: no longer packaged
    # 8-bit grayscale RGB mask; the fade shader reads its red channel.  Stored
    # as an RGB1 blob for the same reason as the pool.
    fade_src = ART.parent / "fade" / "TileFade.png"
    fade = Image.open(fade_src).convert("RGB")
    fade_w, fade_h = fade.size
    (LIVE / "fade.rgb").write_bytes(
        b"RGB1" + struct.pack("<HHI", fade_w, fade_h, 0) + fade.tobytes())
    if (LIVE / "fade.png").exists():
        (LIVE / "fade.png").unlink()

    # The package may not contain a truecolour PNG (0x8010113D).  The font atlas
    # has only 57 distinct colours, so it is stored in an exact palette and the
    # rewrite is idempotent.
    font_path = LIVE / "fate_font.png"
    if font_path.is_file():
        write_exact_indexed_png(Image.open(font_path), font_path)

    # The 128x128 bubble icon appears both on the home screen and in LiveArea.
    icon = load_rgba("icon.png", (128, 128))
    write_indexed_png(icon, LIVE / "icon0.png")
    write_indexed_png(icon, contents / "icon0.png")

    # ad0 template: 840x500 banner, with startup.png shown at (147,97) as
    # 456x217.  The supplied logo has transparency; composite it onto that
    # exact banner crop so the opaque indexed PNG sits seamlessly in the frame.
    banner = load_rgba("banner.png", (840, 500))
    write_indexed_png(banner, contents / "bg0.png")
    logo = Image.open(ART / "logo.png").convert("RGBA")
    if logo.size != (456, 217):
        logo = ImageOps.fit(logo, (456, 217), Image.Resampling.LANCZOS)
    # The LiveArea start button is the supplied logo itself: transparent
    # background, no banner crop, so it reads as a borderless icon.
    write_indexed_png(logo, contents / "startup.png", transparent=True)

    # pic0.png is the full-screen image shown while the app loads.
    splash = load_rgba("pic0_neutral.png", (960, 544), fit=True)
    write_indexed_png(splash, LIVE / "pic0.png")

    # The supplied layout is the single source of truth.  Keep its bytes so
    # the checked-in template and the packaged one cannot drift apart.
    (contents / "template.xml").write_bytes((ART / "template.xml").read_bytes())
    print("livearea assets written to", LIVE)


if __name__ == "__main__":
    main()
