# Music and effect volumes

Options > Audio has **Music volume** and **Effects volume** (0-100, in
steps of 5) besides the main **Volume**. They are saved with the other
settings (`music_volume` and `sfx_volume`; Linux `linux.ini`, Windows and
macOS their own settings stores). The macOS pause menu and the Windows
settings window show them too.

## How it works

The SNES plays music and sound effects on the same eight DSP voices, so
there is no separate music output to turn down. DKC's sound driver, though,
marks the voices its effects borrow:

- `CODE_1173` in `reference/disassembly/DKC1/SPC700/SPC700_Engine_DKC1.asm`
  starts a sound effect on voice `v`: it sets ARAM `$01A0+v` to 1 and runs
  the effect as channel `8+v`.
- `CODE_0A69` clears `$01A0+v` when channel `8+v` ends, and the music
  takes the voice back.
- The music code tests `$01A0+v` before every write to that voice (for
  example `CODE_081A`, `CODE_0986`), so the flag is exactly "this voice is
  playing an effect now".

The DSP (`snesrecomp/runner/src/snes/dsp.c`) multiplies each voice's
sample by the music or effect gain, chosen by that flag at every sample,
before the voice's own volume, in both the dry mix and the echo input
(`dsp_setVoiceClassGain`). The host (`ApplyVoiceVolumes` in
`runner/sdl_host.c`) sets it from the two settings. MSU-1 replacement music
follows Music volume.

## What stays exact

- With both at 100 (the default) the feature is off: the DSP takes the
  same path as before, and audio is byte-identical.
- The setting never writes ARAM, DSP registers or save states: the gain
  fields sit before the `Dsp.ram` region that `dsp_saveload` serializes,
  like the existing `shadow` field. Game logic, timing and states are the
  same at any volume.
- Echo already in the buffer keeps the gain it was written with, so an
  effect's echo fades with the effect, as on hardware.

## Check

Jungle Hijinxs with a test mod jumping every 30 frames, 14 s of audio
(`SDL_AUDIODRIVER=disk`), mean RMS per run:

| Music | Effects | Mean RMS | Silent 100 ms windows |
|---|---|---|---|
| 100 | 100 | 866 | 3 of 139 |
| 0 | 100 | 412 | 86 of 139 (only the jumps remain) |
| 100 | 0 | 556 | 3 of 139 (music, no jumps) |
| 50 | 100 | 627 | 5 of 139 |
