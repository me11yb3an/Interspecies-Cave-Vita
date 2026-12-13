# Interspecies Cave — PS Vita native port (v1.03.1)

A split build of **Udonge in Interspecies Cave** for PS Vita. The VPK contains
**no playable game data**: the player must convert their own Steam copy on a PC
and copy the result to the Vita. No Unity runtime and no Unity Player are
redistributed, and the developer's "Made with Unity" splash is not packaged.

## Repository contents

- `vita/` — native Vita source, CMake build and package assets.
- `tools/` — the PC data converter (`udonge_pack.py`) and its requirements.
- `build/make_port_credit_assets.py` — splash and credit asset builder.
- `build/make_version_label.py` — exact PC TMP title label builder.
- `dist/UDONGCAVE.vpk` — installable v1.03.1 package.
- `README.md` and `PLUGINS.txt` — description, install and plugin notes.

This repository does **not** include the original `UdonGame` data, checkpoints,
converted data folders, build outputs or Vita3K files. Supply your own Steam
copy to the converter.

* App package / title ID: `UDONGCAVE`
* Release version: `v1.03.1` (Vita `APP_VER` stays `01.03`)
* Data folder: `ux0:/data/Interspecies Cave/`
* LiveArea title: `Interspecies Cave`
* Native Vita resolution: 960×544 (the PC game's 960×540 canvas, full screen)
* Split build: the VPK carries the launch splash pool, the LiveArea art, the
  scene fade mask and the text atlas; `dist/Interspecies Cave/` is derived from
  your own copy and **must not be shared or redistributed**. The fade mask and
  the PixelMplus text atlas are the game-derived textures in the package (kept
  so stage fades and text match the PC); drop the mask and the port falls back
  to its own 8×8 tile fade.

## Requirements

* A PS Vita with HENkaku/Enso and VitaShell.
* `libshacccg.suprx` extracted to `ur0:/data/libshacccg.suprx` (required by
  vitaGL; without it the renderer cannot start). See the vitaGL prerequisite
  guide: https://samilops2.gitbook.io/vita-troubleshooting-guide/shader-compiler/extract-libshacccg.suprx
* The PC Steam release of *Udonge in Interspecies Cave* (app `2640560`).
* DMR (Dynamic Memory Reclaim) by GrapheneCt, installed as
  `ur0:tai/DMR.skprx` under `*KERNEL` in `ur0:tai/config.txt`. The port needs
  it for its memory setup. See https://github.com/GrapheneCt/DMR.
* Python 3.10+ on the PC, plus `pip install -r tools/requirements.txt`.
* Optional, for rebuilding the VPK: [VitaSDK](https://vitasdk.org/) and CMake + Ninja.

## Performance plugins (DMR required)

The VPK and data folder contain **no plugin files**. DMR is required; install
it before launch. The other plugins are optional community plugins; install
them only if you want the extra headroom. Do not run two always-on overclock
plugins (for example PSVshell and LOLIcon) together; `path_oc` is designed to
coexist with PSVshell. Overclocking raises heat and battery use.

The canonical plugin table, installation notes and measured memory limits live in
[`PLUGINS.txt`](PLUGINS.txt). The app copies that exact file from the VPK into
`ux0:/data/Interspecies Cave/PLUGINS.txt` on launch, so the README and the
in-game copy cannot drift. A per-launch `plugin-status.txt` report (requested
vs. actual clocks, memory grow and 4th-core result) is written beside it. If
the memory grow is reported as not granted, close background apps and relaunch;
DMR can only grow what the system makes available.

## Player installation

1. Build the data on your PC:

   ```bash
   pip install -r tools/requirements.txt
   python tools/udonge_pack.py --game "C:/Program Files (x86)/Steam/steamapps/common/Udonge in Interspecies Cave" --out "Interspecies Cave"
   ```

   `--game` must point at the folder that contains `UdonGame_Data`. The
   converter reads your installed copy and writes only derived packs.

   The Windows converter EXE is in the v1.03.1 GitHub release. It carries
   the fixed converter tools, gallery inputs, and GUI font, so it runs from
   any folder. It still needs Python 3.10+ with UnityPy and Pillow installed.

2. Copy the generated `Interspecies Cave` folder to the Vita so you end up with:

   ```
   ux0:/data/Interspecies Cave/manifest.json
   ux0:/data/Interspecies Cave/stats.dat
   ux0:/data/Interspecies Cave/ui/*.png
   ux0:/data/Interspecies Cave/audio/bgm/0_Title.wav
   ux0:/data/Interspecies Cave/audio/se/*.wav
   ux0:/data/Interspecies Cave/actors.udp
   ux0:/data/Interspecies Cave/gallery/*.udp
   ux0:/data/Interspecies Cave/h/*.udp
   ux0:/data/Interspecies Cave/stages/stage1.udp
   ...
   ```

3. Install `UDONGCAVE.vpk` with VitaShell and start **Interspecies Cave**.

If the game starts without the data folder it creates
`ux0:/data/Interspecies Cave/` for you, writes `README-FIRST.txt` and
`PLUGINS.txt` inside it, then plays the normal launch splash and fade-out
before showing a popup card that explains where the converted files go (Cross
exits). The splash pool and the popup font ship inside the VPK, so the launch
sequence is the same with or without game data. It never downloads
or contains the original files. Do not redistribute the converted data folder:
that would distribute the game's assets.

When the data folder exists (it is created on first start) every launch writes
`ux0:/data/Interspecies Cave/boot.log`: the packaged assets the build could open
through `app0:`, and the splash, font and fade state it reached before the title
loads. It is overwritten on each start, and a Vita3K launch writes the same
file, so the two can be compared line for line.

## Raw Steam build (up to 2 GiB of data)

The converter can build straight from the raw Steam folder at full fidelity:

```bash
python tools/udonge_pack.py --game "D:/SteamLibrary/steamapps/common/UdonGame" \
    --out "Interspecies Cave (raw)" --raw
```

`--game` accepts the game folder (the one containing `UdonGame_Data`), the
`UdonGame_Data` folder itself, or a Steam library folder to search, so the raw
install can be passed directly. `--raw` keeps every authored stage pixel, and the
folder fails the build if it exceeds 2 GiB (`--max-gb N`); `build-info.txt`
records the mode, source, per-folder sizes, total and the texture memory of every
stage and of the actor bank.

The actor bank is loaded for the whole session, and native it is 152 MiB — more
than the device's 128 MiB — so it stays fitted to the 12 MiB budget this project
has used (`--actor-vram-mb` to change it). Gallery and H packs were already
native before this mode existed.

**Disk size is not the runtime limit — texture memory is.** A stage uploads every
texture in its pack when it loads. Measured from the raw build:

| Stage | Native texture memory | Shipping texture use |
|---|---:|---:|
| stage1 | 93.4 MiB | 68.0 MiB (68 MiB budget) |
| stage2 | 136.1 MiB | 101.6 MiB (128 MiB budget) |
| stage3 | 87.8 MiB | 68.0 MiB (68 MiB budget) |
| boss1 / boss2 / boss3 | 14.6 / 16.4 / 24.5 MiB | unchanged |

A hardware test loaded the native stage 1 pack into a 240 MiB-pool test build.
The stage itself loaded, but immediately afterward the general pool had only
0.03 MiB free (4.97 MiB PHY, 2.59 MiB total budget), and it did not reach native
enemy-bank preload within 100 seconds. Requesting 240 MiB did not increase usable
startup headroom over 224 MiB (163.11 MiB free after init in both cases), and a
256 MiB pool with a 64 MiB heap did not boot. The largest usable split tested is
therefore 224 MiB; native stage packs do not fit alongside the actor bank, UI,
and native enemy banks, so compact stage packs remain the shipping path. Full
logs and the exact split are recorded in `docs/VITA_PERFORMANCE.md`.
The default build fits Stage 1 and Stage 3 to 68 MiB and Stage 2 to 128 MiB.
`--stage-vram-mb N` overrides every stage to one texture budget instead:

```bash
python tools/udonge_pack.py --game "<Steam folder>" --out "<out>" --raw --stage-vram-mb 128
```

The 128 MiB Stage 2 budget is a measured value, not a guess. On 2026-12-08 a
physical Vita loaded the fitted 128 MiB pack in three separate 55 s runs with
the native e9/e10/e11 enemy banks, `e9_ball.udp` and `stage2_shot.udp` resident;
each run kept the effect sheets loaded and advanced 1,800 heartbeat frames at
60 Hz.  These were preview 49 harness runs; the release eboot has the same
gameplay code without the preview logging and heartbeat.

The fitted pack uses 101.6 MiB because the existing 20% backdrop cap still
leaves 26.4 MiB unused.  Spending that unused space on the backdrop pool was not
tested and is not claimed.

A fitted 136 MiB pack (103.2 MiB used) passed once but hung during a repeat load,
and the native 136.1 MiB pack could not reload the effect sheets and ran at about
30 fps. Those two are not load-safe with the native banks. The 128 MiB pack is
therefore the highest tested value that remains stable.

## Controls (PS Vita)

| Action | PS Vita |
| --- | --- |
| Move | Left stick / D-pad |
| Jump / confirm | Cross |
| Shoot (standing / running / air) | R shoulder (R1 / R2) |
| Close attack (ground combo / jump attack) | L shoulder (L1 / L2) |
| Menu / pause | Start |
| Cancel / back (menus, gallery, game-over) | Circle |
| Gallery (Stage Select hub) / viewer x1-x2 | Square |

The original PC walk-in gallery trigger still works at the left of Stage
Select and is entered with Cross after any stage clear; its old bottom-left
sign is replaced by the top legend. Cross jumps elsewhere in the hub and
starts the selected stage from its stand. L1/L2 is the close attack;
Square opens the gallery from anywhere in Stage Select, and Circle returns
from the hub to the main menu. The top of the screen shows "Gallery
(square)  Main Menu (circle)" in approved yellow text with white glyphs. In
the gallery, L/R or D-pad left/right cycles items (in the grid, viewer,
gallery game-over scenes and the OP/ED pages; a loss-scene switch uses the
TileFade cover, the authored hold and its 0.5 s reveal, and returning to a
monster keeps its stored x1/x2 size). Cycling never falls back to the select
grid: a monster/Tatie viewer stays open while the item changes, and a loss
scene keeps the current CG under its tile cover. OP/ED opens its own
full-screen page. Cross confirms, D-pad up/down changes the selected
animation sequence, and Square swaps x1/x2 for monster entries. Tatie has
only the x1 view (her x2 option is removed) and is always drawn at the
fitted x1 size;
her 637 px closeup is clipped to the authored ViewWin interior so the white
frame stays in front of it. Boss 2's oversized x2
frames are clipped the same way, and every other viewer entry keeps its
existing framing. The gallery's top caption is the authored "Gallery" crop
with "Room" omitted. Hub and gallery control hints use matching one-pixel
Circle/Square glyphs, with the square nudged one pixel down to sit on the
text baseline. While any viewer frame is open, the footer shows "Change
size with (square)" to the right of "Press (circle) to exit."; the size
hint is removed again when the frame closes. Red-slime viewer motions follow
the PC `Udonge_RedSlime` controller exactly: Face clinging H0→H1, Intrusion
H1.1→H2, Move H3, Excretion H4→H4.1→H5, and Post-excretion standby H6; H5
fires `Syasei_0` at 0.05 s on each loop. The viewer timeline follows wall
time, so the H5 0.92 s loop and its sound do not stretch on a slow
renderer. The red-slime Game Over tile keeps the authored 8.43 s CG loop
and fires `Syasei_0` at 6.283 s each loop. Circle closes the viewer
back to the icon grid; a second Circle backs out to the screen that opened
the gallery. A gallery opened from the title returns to the title menu; one
opened from Stage Select returns to Stage Select. The approved release uses
the authored gallery gating (`GALLERY_TEST_UNLOCK 0` in
`vita/source/game.c`); set it to 1 only while the gallery is being reviewed.

## Rebuilding the VPK

```bash
VITASDK=/path/to/vitasdk bash build.sh
```

The result is `dist/UDONGCAVE.vpk`. The build script also regenerates the
LiveArea artwork from `tools/make_livearea.py` (original shapes only).

## Rollback snapshot

The approved build immediately before the red-slime gallery parity pass is
saved in `rollbacks/2026-12-05_pre-redslime-gallery/`. It includes the old VPK,
its matching `eboot.bin`, `INSTALL.txt`, and the pre-change 7.00 s
`h/8.udp` and `hg/8.udp` data packs. Restore the data packs with the old
executable; the VPK/eboot alone would still load the newer 8.43 s packs.
`SHA256.txt` in that folder covers all four files.

The current checkpoint is `checkpoints/pre-release-0.85-pre-converter/` —
**pre release 0.85 (pre converter build)**. It holds the VPK, its matching
`eboot.bin`, the source snapshot, a `SHA256SUMS.txt`, and a
`DIST_MANIFEST.sha256` for the matching `dist/Interspecies Cave/` data folder.
The data folder has no save file. Install that data folder and the checkpoint
VPK to start a new game.

The earlier approved splash package remains at `checkpoints/vpk splash/`: the
launch splash pool and its fade, the centred missing-data popup, and the
package-asset reads through `app0:`. It was approved on a physical Vita on
2026-12-07.

## What is emulated

The engine is a purpose-built C renderer/physics runtime using vitaGL. It reads
packs produced from the installed Unity data:

* Per-stage background/foreground sprite quads, with sorting order, colour tint,
  flips and rotations.
* Collision rasterized from the game's `Ground_Hit`, `SurinukeHit` and wall
  colliders into a 0.05-unit grid, queried with swept AABBs for the player,
  enemies and bullets.
* Player constants extracted from the game's own `gssDataBase`: 100 HP, 15 melee
  damage, 10 bullet damage, 2 initial down-mashes, 4 units/s walk speed, 6-unit jump
  velocity, 3x player gravity scale, 90-frame invulnerability.
* Enemy HP/attack values and boss HP from the same data table.
* Stage 1–3, three bosses, stage select, pause, clear/game-over, and a save file
  for unlocked stages.
* Native audio: all 8 BGM and 47 SE clips are extracted from the DLC bundle and
  mixed at 48 kHz by the Vita audio port, including shot/hit/melee, footsteps,
  jumps, damage, healing, boss and H-scene sounds. The title menu, stage select
  and stages switch BGM at the same points as the PC build.
* Stage 2 keeps the native WhiteMon bullet, air-shot and spider-thread
  drawings in `stage2_shot.udp` (4.10 MiB VRAM, cropped around the PC canvas
  centre) and the native red-slime ball in `e9_ball.udp`.  These bypass the
  12 MiB actor bank's 89x37 / 44x18 / 37x33 resamples; if the bank cannot
  upload, the actor frames remain the fallback.  Both packs were resident in
  the three passing 128 MiB hardware runs above.
* Source animation frames for the player, every enemy/boss and every H scene are
  packed by `actors.udp` and `h/<GameOverNo>.udp`. Player state clips (standing,
  running, crouching, jumping, all five attacks, damage/down) and enemy/boss idle,
  attack, jump and hurt-chain source clips are extracted from the game's
  SpriteRenderer animation curves; the renderer selects the matching clip for
  each AI state. H scenes play their original CG frames; red-slime H uses the
  exact `H0`/`H1.1`/`H2`/`H3`/`H4`/`H5`/`H6` player clips on its own timeline.
* Combat controls: R fires the standing shot (three bullets at
  0.233/0.367/0.500 s) plus the muzzle hit, the running shot (two at
  0.233/0.417), or the air shot (three at 0.133/0.267/0.400) while hovering.
  L1/L2 is the close attack: the two-hit ground combo, or the jump attack in
  the air.  The right shoulder fires, so a melee press never also shoots.
  Attack animations and hit windows use the original event times.
* Down/H flow: two initial recovery presses (each future down adds five), HP is
  restored to 1, enemy grabs start the family-specific H scene, normal H breaks
  at 450 frames then waits 1,200 frames, spider/white/fake Udonge use their 5 s
  game-over path, Boss 2 capture drains 3 HP per cycle, and Boss 3's HP-zero hit
  is GameOver 16 with no H. Red-slime H follows the source state machine: 180
  frames H0 face, H1.1 in-body (300 invulnerability frames), H2/H3 movement at
  20% speed, H4, one H5 loop per hit draining floor(MaxHp/6), then H6 for 3 s;
  it is survivable and resumes in the damage state.
* A working title/options flow matching the PC screen: the title logos slide
  in and the background fades up behind them; the title menu has Start, a
  Gallery shortcut and Options; Options shows Audio (BGM/SE volume), a
  `Gallery : Unlock` / `Gallery : Lock` action and Back on the left,
  with the fixed Vita control mapping in the same black KeyConfig card on the
  right. BGM/SE settings and the gallery action persist in `save.dat`.  Before the title, one of
  nine splash images is dealt from a shuffled deck and shown for 2.4 seconds,
  then fades to black over 0.45 s. The developer's "Made with Unity" card is
  not packaged (not ours to redistribute); the deck reshuffles after all nine
  have appeared.
* Rendering targets 60 Hz at 960×544 through vsync; frame rate on hardware has
  not been measured. Stage backdrops and the foreground/platform sheets keep
  their PC resolution; the remaining detail sheets are downscaled only when a
  stage would otherwise exceed the Vita's texture memory budget.

## Known gaps (not 1:1)

This is a source-data-driven reimplementation, not the Unity build, and the
following are **not** implemented faithfully:

* The two-page opening prologue, H scenes, categorized gallery, game-over
  viewer and OP/ED playback are implemented; the PC's in-engine gallery is
  reproduced with extracted sprites and native phase code.
* Boss fights use the original sprites, HP, contact damage, H rules and the
  phase timings above, and attack/jump clips come from the source animation
  curves, but the exact per-frame state-machine branches are still a compact
  reimplementation rather than the Unity Animator graph. Boss 2's web-slow
  branch after a shot is implemented from the decompiled `State_Boss2_Move`
  (hop at ±2/8 units/s, gravity 19.62, 20-frame landing wait), and the
  fake-Udonge H14/H15 path is a chained-grab approximation of the PC
  `NUdongeFuckCnt`/`NearFuck` modes.
  Non-red-slime H scenes still show their game-over CG during the H scene
  rather than the stage-level player/enemy animations.
* Enemies use the original sprites, stats, H rules and the main state patterns
  (tentacle lash, frog/slime/red-slime movement, worm spawning, pillar shots,
  white charge, spider drop, fake-Udonge dash, Boss 1/2/3 attacks). Stage 3's
  `UdongePopPoint` encounters and `StageWall` breakables are extracted and
  playable, but minor sub-state timings remain approximated.
* No Steam achievements, cloud saves, or Steam Input rebinding UI.
* Game-over count and `NoDeathFlgs` are not persisted; the Vita save keeps
  cleared stages, gallery/H bits, OP/ED flags, audio volumes and the runtime
  gallery unlock switch (UDS6, backward compatible with UDS5).
* Gallery unlocks follow the PC `openClearNo`/`ed_seen` rules by default, with
  one requested exception: the ending entry is available after the Stage 3
  clear, without waiting for the ED to finish. PC additionally waits for
  `EdBrowsingFlg`. The title Gallery shortcut stays available but does not
  bypass the stage gates. Options can switch to the fully unlocked gallery,
  and the action text always names what the next press will do (`Unlock` or
  `Lock`).
* A Stage 3 clear lists all eight entries it unlocks above the continue prompt:
  the two Stage-3 monster entries, four game-over entries, Tatie and ED. The
  rows use the authored thumbnails and PixelMplus row font.
* Saved data is written atomically (temp file, read-back check, `.bak` copy,
  rename) and falls back to `save.dat.bak` if the primary is corrupt.
* The collision grid is rasterized at 0.05 units, so very small ledges can be
  slightly conservative.

The port is honest about being a data-driven approximation: it reproduces the
game's look, stage layouts, collision, player tuning and enemy stats from the
player's own files, but it does not run the original Unity code.
