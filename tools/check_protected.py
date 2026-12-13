#!/usr/bin/env python3
"""Verify the four owner-approved systems: splash, title/menu, gallery, hub.

The Vita port keeps all of them inside the monolithic vita/source/game.c, so a
whole-file hash cannot work while gameplay code changes.  This tool hashes:

  * protected functions in game.c (brace-balanced bodies),
  * protected menu regions inside update_menus(),
  * the splash/title/menu/gallery/hub art and gallery actor packs.

Usage:
    python tools/check_protected.py --write   # regenerate the manifest
    python tools/check_protected.py           # verify (exit 1 on any change)

Run the verify form after every major build.  A mismatch means a locked system
changed; restore it from checkpoints/vpk splash/ or obtain
explicit owner approval before updating the manifest.  The current approved
checkpoint is checkpoints/vpk splash/.
"""

import hashlib
import json
import re
import sys
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
GAME = ROOT / "vita" / "source" / "game.c"
GFX = ROOT / "vita" / "source" / "gfx.c"
MANIFEST = ROOT / "docs" / "protected_manifest.json"

# The boot splash pool is owned by the VPK.  INTRO_SLICE is the filename table;
# check_intro_packaging() keeps every loadable image in the package and keeps
# the shipped bytes unquantised.
INTRO_DIR = ROOT / "vita" / "sce_sys" / "intro"
CMAKE = ROOT / "vita" / "CMakeLists.txt"
INTRO_SLICE = (
    "intro_splashes",
    "static const char *const INTRO_SPLASHES",
    "};",
)

# Locked systems, section 1 of the master directive.
PROTECTED_FUNCTIONS = [
    # Splash screens.
    "intro_file",
    "intro_shuffle_valid",
    "intro_shuffle_refill",
    "intro_shuffle_read",
    "intro_shuffle_write",
    "intro_seed",
    "pick_intro_splash",
    "load_intro_assets",
    "update_intro",
    "draw_intro",
    "fade_file",
    # Title screen and main menu.
    "title_music",
    "draw_title",
    "draw_option",
    "update_option",
    # Gallery.
    "actor_frame_gallery",
    "gallery_actor_pack",
    "free_gallery_anim",
    "load_gallery_actor_pack",
    "load_gallery_assets",
    "enter_gallery_ex",
    "enter_gallery",
    "gallery_available",
    "gallery_first_visible",
    "gallery_motion_segments",
    "gallery_motion_frame",
    "gallery_clip_sample",
    "gallery_all_clip_time",
    "gallery_all_sample",
    "gallery_all_se_tick",
    "gallery_clip_pivot",
    "gallery_clip_se_tick",
    "gallery_motion_se_tick",
    "gallery_entry_for",
    "gallery_cycle_item",
    "gallery_open_rank",
    "gallery_button_pos",
    "gallery_actor_canvas",
    "gallery_actor_fit",
    "gallery_play_all_available",
    "gallery_scroll_max",
    "gallery_ensure_visible",
    "gallery_nav",
    "gallery_hide_viewer",
    "gallery_close_viewer",
    "open_gallery_item",
    "gallery_select_exit",
    "gallery_oped_text",
    "gallery_oped_pages",
    "gallery_oped_image_alpha",
    "draw_gallery_png_a",
    "draw_gallery_png",
    "draw_gallery_room_title",
    "gallery_motion_label_index",
    "draw_gallery_white_button",
    "draw_gallery_exit_hint",
    "draw_gallery_grid",
    "draw_gallery",
    # Stage hub / stage selection.
    "enter_stage_select",
    "select_reset_shots",
    "select_action_active",
    "select_start_shot",
    "select_start_melee",
    "select_spawn_shot",
    "select_update_action",
    "select_update_shots",
    "draw_select_shots",
    "draw_select",
]

# Menu input/layout branches inside update_menus().  Gameplay work must not
# touch these; hashing the exact source span catches accidental edits.
PROTECTED_REGIONS = [
    (
        "title_menu",
        "    if (G.state == ST_TITLE) {",
        "    } else if (G.state == ST_SELECT) {",
    ),
    (
        "stage_hub_menu",
        "    } else if (G.state == ST_SELECT) {",
        "/* PC TitleSceneBase.GameStartCol",
    ),
    (
        "gallery_menu",
        "    if (G.state == ST_GALLERY) {",
        "    if (G.state == ST_GAMEOVER) {",
    ),
]

# File-scope tables that control the locked screens.  Hashing the function
# bodies alone would miss a changed stage-stand position, splash list, fade
# tile or gallery timing table.
PROTECTED_SLICES = [
    (
        "stage_stand_layout",
        "static const float STAGE_STAND_CX",
        "#define STAGE_EDGE_R(i) (STAGE_STAND_CX[i] + 44.972f)",
    ),
    ("fade_tiles", "static const unsigned char fade_tiles", "};")
,
    INTRO_SLICE,
    ("player_gallery_clips", "static const char *PLAYER_GALLERY_CLIPS[]", "};")
,
    ("gallery_pivots", "static const GalleryClipPivot GALLERY_PIVOTS[]", "};")
,
    ("gallery_clip_se_events",
     "static const GalleryClipSeEvent gallery_clip_se_events[]", "};")
,
    ("gallery_named_se_events",
     "static const GalleryNamedSeEvent gallery_named_se_events[]", "};")
,
]

# The red-slime Play All timeline is assembled from these macros and the red
# row's authored clips.  Its sampler and SE helper are protected functions
# above; the values they consume must be locked too.
PROTECTED_SLICES += [
    ("red_play_all_timing", "#define RED_H0_END", "static const GalleryMotion MON4_MOTIONS"),
    ("gallery_release_gate", "#define GALLERY_TEST_UNLOCK", "\n"),
    ("gallery_layout_constants", "#define GALLERY_MONSTER_COUNT",
     "static const int GALLERY_GAMEOVER_NO"),
    ("gallery_motion_label_count", "#define GALLERY_MOTION_LABEL_COUNT", "\n"),
    ("gallery_layout_metrics", "#define GALLERY_ART_H", "#define GLYPH_SQUARE_DY"),
    ("gallery_room_title_width", "#define GALLERY_ROOM_TITLE_W", "\n"),
    ("gallery_all_timing", "#define GALLERY_ALL_H_300", "static int gallery_clip_sample"),
    ("gallery_availability", "static const int GALLERY_MONSTER_OPEN",
     "/* The baked PC InImage crops"),
    ("gallery_gameover_no", "static const int GALLERY_GAMEOVER_NO", "};"),
    ("gallery_btn_files", "static const char *GALLERY_BTN_FILES[GALLERY_COUNT]", "};"),
    ("gallery_motion_label_files",
     "static const char *GALLERY_MOTION_LABEL_FILES", "};"),
    ("gallery_motion_label_text",
     "static const char *GALLERY_MOTION_LABEL_TEXT", "};"),
    ("gallery_motion_tables", "static const GalleryMotion MON1_MOTIONS[]",
     "static const GalleryEntry GALLERY_MONSTERS"),
    ("gallery_monsters",
     "static const GalleryEntry GALLERY_MONSTERS[GALLERY_MONSTER_COUNT]", "};"),
    ("gallery_tatie", "static const GalleryEntry GALLERY_TATIE = {", "};"),
    ("gallery_oped_cursors",
     "static const OpedCursor *const GALLERY_OPED_CURSORS[6]", "};"),
    ("gallery_oped_cursor_n", "static const int GALLERY_OPED_CURSOR_N[6]", "};"),
]

# The Play All triangle is a custom glyph in the font atlas, not game.c.  Hash
# only its declaration so unrelated gfx.c work does not trip the gallery lock.
PROTECTED_GFX_SLICES = [
    ("triangle_glyph", "static const unsigned char glyph_triangle[8] = {", "};"),
]

# Protected art/data trees.  Patterns are relative to each tree root; "**/*"
# means every file.  Gameplay HUD/sprite assets are deliberately not listed.
PROTECTED_TREES = {
    "vita/sce_sys/intro": ["**/*"],
    "vita/sce_sys/livearea": ["**/*"],
    "artwork/intro": ["**/*"],
    "artwork/livearea": ["**/*"],
    "artwork/fade": ["**/*"],
    "dist/Interspecies Cave/gallery": ["*.udp"],
    "dist/Interspecies Cave/ui": [
        "title_*",
        "menu_*",
        "option_*",
        "gallery*",
        "op_*",
        "oped_*",
        "stage*_panel.png",
        "stage*_stand.png",
        "stage_name_*",
        "stage_select_title.png",
        "stage_udonge.png",
        "stage_go_start.png",
        "stage_keepout.png",
        "value_*",
        "key_*",
    ],
}


# Single files belonging to a locked system that live outside a protected
# tree.  The cross-fade mask is lock material: without this it could be swapped
# for different art and the check would still pass.
PROTECTED_FILES = [
    "vita/sce_sys/fade.rgb",
    "PLUGINS.txt",
    # The lean native fake-Udonge movement bank lives at the data root because
    # game.c loads it there, not beside the protected gallery e13.udp.
    "dist/Interspecies Cave/e13_stage.udp",
    # The downloadable test package is a second shipping tree.  Keep its two
    # recently moved/rebuilt banks byte-identical to the main data folder.
    "dist/Vita Test Package/Interspecies Cave/gallery/e9.udp",
    "dist/Vita Test Package/Interspecies Cave/e13_stage.udp",
]


def sha(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def read_game() -> str:
    return GAME.read_bytes().replace(b"\r\n", b"\n").decode("utf-8")


def read_gfx() -> str:
    return GFX.read_bytes().replace(b"\r\n", b"\n").decode("utf-8")


def function_body(text: str, name: str) -> str:
    """Return the brace-balanced body of a static function definition."""
    match = re.search(
        r"^static [^\n;{}]*\b" + re.escape(name) + r"\s*\([^;{}]*\)\s*\{",
        text,
        re.MULTILINE,
    )
    if not match:
        raise SystemExit(f"protected function not found: {name}")
    start = match.end() - 1
    depth = 0
    for i in range(start, len(text)):
        if text[i] == "{":
            depth += 1
        elif text[i] == "}":
            depth -= 1
            if depth == 0:
                return text[start : i + 1]
    raise SystemExit(f"unbalanced braces in protected function: {name}")


def slice_body(text: str, start_marker: str, end_marker: str) -> str:
    start = text.find(start_marker)
    if start < 0:
        raise SystemExit(f"protected slice start not found: {start_marker!r}")
    end = text.find(end_marker, start + len(start_marker))
    if end < 0:
        raise SystemExit(f"protected slice end not found: {end_marker!r}")
    end += len(end_marker)
    return text[start:end]


def region_body(text: str, start_marker: str, end_marker: str) -> str:
    start = text.find(start_marker)
    if start < 0:
        raise SystemExit(f"protected region start not found: {start_marker!r}")
    end = text.find(end_marker, start + len(start_marker))
    if end < 0:
        raise SystemExit(f"protected region end not found: {end_marker!r}")
    return text[start:end]


def check_intro_packaging(text: str) -> list:
    """Every image the locked splash systems load must ship in the VPK.

    The pool and the cross-fade mask are read from app0: (the VPK mount) and
    nowhere else, so a missing, re-quantised or stale package asset would change
    the approved splash sequence with nothing else noticing.
    """
    names = set(re.findall(r'intro_file\(\s*"([^"]+)"', text))
    names |= set(re.findall(r'"([^"]+\.(?:png|rgb))"',
                           slice_body(text, INTRO_SLICE[1], INTRO_SLICE[2])))
    assets = [(INTRO_DIR, "sce_sys/intro", name) for name in sorted(names)]
    assets.append((ROOT / "vita" / "sce_sys", "sce_sys", "fade.rgb"))

    cmake = CMAKE.read_text(encoding="utf-8", errors="replace")
    problems = []
    blobs = {}
    for folder, entry_dir, name in assets:
        path = folder / name
        if not path.is_file():
            problems.append("splash asset missing from "
                            f"{path.relative_to(ROOT).as_posix()}")
            continue
        blob = path.read_bytes()
        entry = f"{entry_dir}/{name}"
        blobs[entry] = blob
        if entry not in cmake:
            problems.append(f"splash asset not listed in the VPK: {entry}")
        if name.endswith(".rgb"):
            # Raw RGB1 blob: the installer never parses it, so the exact art
            # ships without giving the PNG validator anything to reject.
            if blob[:4] != b"RGB1":
                problems.append(f"splash asset is not an RGB1 blob: {entry}")
            elif len(blob) >= 12:
                w = blob[4] | (blob[5] << 8)
                h = blob[6] | (blob[7] << 8)
                if w <= 0 or h <= 0 or len(blob) != 12 + w * h * 3:
                    problems.append(f"splash asset has a bad RGB1 length: {entry}")
        elif len(blob) < 26 or blob[12:16] != b"IHDR":
            problems.append(f"splash asset is not a PNG: {entry}")
        elif blob[25] != 3:
            problems.append("splash PNG is not indexed (PNG colour type "
                            f"{blob[25]}); the Vita installer rejects it: {entry}")

    # The Vita installer only accepts 8-bit indexed PNGs, so no PNG anywhere
    # in the package tree may be truecolour.
    for png in sorted((ROOT / "vita" / "sce_sys").rglob("*.png")):
        head = png.read_bytes()[:26]
        if len(head) >= 26 and head[12:16] == b"IHDR" and head[25] != 3:
            problems.append("package tree holds a non-indexed PNG: "
                            f"{png.relative_to(ROOT).as_posix()}")

    # A stale package would ship art the manifest no longer describes, so the
    # built VPK must carry exactly the protected bytes.
    vpk = ROOT / "dist" / "UDONGCAVE.vpk"
    if not vpk.is_file():
        print("WARNING: dist/UDONGCAVE.vpk not built; "
              "packaged splash art is unverified")
        return problems
    try:
        package = zipfile.ZipFile(vpk)
        entries = set(package.namelist())
        for entry, blob in sorted(blobs.items()):
            if entry not in entries:
                problems.append(f"splash asset missing from UDONGCAVE.vpk: {entry}")
                continue
            try:
                shipped = package.read(entry)
            except (zipfile.BadZipFile, OSError) as exc:
                problems.append("UDONGCAVE.vpk entry unreadable: "
                                f"{entry} ({exc})")
                continue
            if hashlib.sha256(shipped).digest() != hashlib.sha256(blob).digest():
                problems.append(f"UDONGCAVE.vpk ships stale art: {entry}")
        # The installer rule applies to the package, not the source tree: every
        # PNG that actually ships must be 8-bit indexed and match its source.
        if len(entries) != len(package.infolist()):
            problems.append("UDONGCAVE.vpk holds duplicate entries")
        for entry in sorted(entries):
            if not entry.lower().endswith(".png"):
                continue
            data = package.read(entry)
            if len(data) < 26 or data[12:16] != b"IHDR":
                problems.append(f"UDONGCAVE.vpk holds a broken PNG: {entry}")
                continue
            if data[24] != 8 or data[25] != 3:
                problems.append("UDONGCAVE.vpk ships a non-indexed PNG "
                                f"(depth {data[24]}, colour type {data[25]}): {entry}")
            src = ROOT / "vita" / entry
            if not src.is_file():
                problems.append(f"UDONGCAVE.vpk ships an untracked PNG: {entry}")
            elif src.read_bytes() != data:
                problems.append(f"UDONGCAVE.vpk ships a stale PNG: {entry}")
        # PLUGINS.txt has one source at the repository root.  The build copies
        # that file into the VPK at sce_sys/PLUGINS.txt, and the app copies it
        # into the data folder, so a stale package must fail here.
        plugins_src = ROOT / "PLUGINS.txt"
        entry = "sce_sys/PLUGINS.txt"
        if not plugins_src.is_file():
            problems.append("PLUGINS.txt is missing from the repository root")
        elif entry not in entries:
            problems.append("UDONGCAVE.vpk is missing " + entry)
        elif package.read(entry) != plugins_src.read_bytes():
            problems.append("UDONGCAVE.vpk ships a stale " + entry)
    except (zipfile.BadZipFile, OSError) as exc:
        problems.append(f"UDONGCAVE.vpk is unreadable: {exc}")
    return problems


def collect(text: str) -> dict:
    functions = {name: sha(function_body(text, name).encode()) for name in PROTECTED_FUNCTIONS}
    regions = {
        name: sha(region_body(text, start, end).encode())
        for name, start, end in PROTECTED_REGIONS
    }
    slices = {
        name: sha(slice_body(text, start, end).encode())
        for name, start, end in PROTECTED_SLICES
    }
    gfx_text = read_gfx()
    for name, start, end in PROTECTED_GFX_SLICES:
        slices[name] = sha(slice_body(gfx_text, start, end).encode())

    files = {}
    for tree, patterns in PROTECTED_TREES.items():
        base = ROOT / tree
        if not base.is_dir():
            print(f"WARNING: protected tree missing: {tree}")
            continue
        seen = set()
        for pattern in patterns:
            for path in base.glob(pattern):
                if not path.is_file():
                    continue
                rel = path.relative_to(ROOT).as_posix()
                if rel in seen:
                    continue
                seen.add(rel)
                files[rel] = sha(path.read_bytes())
    for rel in PROTECTED_FILES:
        path = ROOT / rel
        if not path.is_file():
            print(f"WARNING: protected file missing: {rel}")
            continue
        files[rel] = sha(path.read_bytes())
    return {"game_c": sha(GAME.read_bytes()), "functions": functions,
            "regions": regions, "slices": slices, "files": files}


def main() -> int:
    text = read_game()
    data = collect(text)
    packaging = check_intro_packaging(text)
    if packaging:
        print("PROTECTED SYSTEM CHECK FAILED")
        for item in packaging:
            print("  -", item)
        if "--write" in sys.argv:
            print("  (manifest not written: fix the VPK intro packaging first)")
        return 1
    # The downloadable test package must ship the same binary as dist/, or a
    # removed asset can keep shipping from a stale copy.
    release = ROOT / "dist" / "UDONGCAVE.vpk"
    shipped = ROOT / "dist" / "Vita Test Package" / "UDONGCAVE.vpk"
    if release.is_file() and shipped.is_file() and \
            release.read_bytes() != shipped.read_bytes():
        print("PROTECTED SYSTEM CHECK FAILED")
        print("  - dist/Vita Test Package/UDONGCAVE.vpk is stale; "
              "copy dist/UDONGCAVE.vpk over it")
        return 1
    if "--write" in sys.argv:
        MANIFEST.parent.mkdir(parents=True, exist_ok=True)
        MANIFEST.write_text(json.dumps(data, indent=2, sort_keys=True) + "\n",
                            encoding="utf-8", newline="\n")
        print(f"wrote {MANIFEST.relative_to(ROOT)}: "
              f"{len(data['functions'])} functions, {len(data['regions'])} regions, "
              f"{len(data['slices'])} tables, {len(data['files'])} files")
        return 0

    if not MANIFEST.exists():
        print(f"no manifest at {MANIFEST.relative_to(ROOT)}; run --write first")
        return 1
    expected = json.loads(MANIFEST.read_text(encoding="utf-8"))
    failures = []

    for name, want in expected.get("functions", {}).items():
        got = data["functions"].get(name)
        if got != want:
            failures.append(f"function changed: {name}")
    for name, want in expected.get("regions", {}).items():
        got = data["regions"].get(name)
        if got != want:
            failures.append(f"menu region changed: {name}")
    for name, want in expected.get("slices", {}).items():
        got = data["slices"].get(name)
        if got != want:
            failures.append(f"locked table changed: {name}")
    for rel, want in expected.get("files", {}).items():
        got = data["files"].get(rel, "MISSING")
        if got != want:
            failures.append(f"asset changed: {rel}")
    for rel in sorted(set(data["files"]) - set(expected.get("files", {}))):
        failures.append(f"new protected asset not in manifest: {rel}")

    if failures:
        print("PROTECTED SYSTEM CHECK FAILED")
        for item in failures:
            print("  -", item)
        return 1
    print("PROTECTED SYSTEM CHECK PASSED")
    print(f"  {len(expected.get('functions', {}))} functions, "
          f"{len(expected.get('regions', {}))} menu regions, "
          f"{len(expected.get('slices', {}))} locked tables, "
          f"{len(expected.get('files', {}))} assets unchanged")
    print(f"  game.c sha256: {data['game_c']}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
