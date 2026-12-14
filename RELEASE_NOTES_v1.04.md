# Interspecies Cave — v1.04

This is the v1.04 build tested on the physical PS Vita at `192.168.0.159`
and the Boss 2 fix build tested on Vita3K. The release VPK is the fixed
build; install this same VPK on the Vita to match Vita3K exactly.

## Changes

- The title screen version label is v1.04.
- The stage-select loading screen is black. The stage-select hub no longer
  shows during the load.
- Stage 1's camera starts at its settled position. The first-frame jump and
  look-ahead pan are removed.
- Stage 1's frogs now use the PC jump force and 180-frame timer. A hit no
  longer stops the jump cycle.
- The escape/capture gauge now sits at the player's side, at the PC root
  height, lowered 12 px for the Vita screen.
- The jump button now works on ramps from any facing. The rising body does
  not collide with the ramp under it, and a blocked takeoff returns to the
  stand pose. The Stage 2 slippery slopes are unchanged.
- The Windows converter generates the v1.04 title label.
- Boss 2 no longer disappears after the web capture escape. The first shot
  after the escape now kills the boss normally and the room completes.
- The package version is `01.04`.

## Files

- `UDONGCAVE.vpk` — installable PS Vita package.
- `Interspecies Cave Converter.exe` — Windows converter. It needs Python
  3.10+ with UnityPy and Pillow installed (see `tools/requirements.txt` in
  the source zip).
- `Interspecies-Cave-v1.04-source.zip` — source code, build scripts and the
  VPK.

## Data

The data folder does not need to change. Use the data from the newest
converter.
