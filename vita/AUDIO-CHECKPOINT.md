# Audio checkpoint — approved by the user

On 2026-12-03 the user confirmed: **"audios perfect"**.

This is the frozen audio baseline. Do not change the mixer, port type, sample
rate, preload path, or effect cap unless the user reports a concrete new audio
problem. If audio work is ever requested again, diff against this checkpoint
first instead of rebuilding the audio path from scratch.

## What this checkpoint guarantees

- BGM uses `sceAudioOutOpenPort(SCE_AUDIO_OUT_PORT_TYPE_BGM, ...)` at the
  source's native **44100 Hz**. It is not resampled to the main port's 48000 Hz.
- The complete BGM is preloaded before playback; the audio thread does no SD
  card I/O.
- Music plays at the source level; effects are capped at 5/10 for headroom.
- Title BGM is preloaded during the splash and starts at the title.
- Verified device log: `audio_init port=256 rate=44100 type=BGM`,
  `BGM LOADED 0_Title frames=5748480 rate=44100 ch=2`.

## Frozen files

`checkpoints/audio-approved-2026-12-03/audio.c` and `audio.h`, with SHA-256
hashes in `hashes.txt`. The current `vita/source/audio.c` must remain
byte-identical to the checkpoint.
