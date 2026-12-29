# Start menu (Banana Slamma) and DK64-textured menus

## What it is

The desktop hosts (Linux, Windows and macOS SDL builds) open a start menu
before the first emulated frame, in the manner of sm64coopdx's pre-game menu:

- **Play** closes the menu and the game boots. Back does not close it.
- **Options** has four pages:
  - Graphics: display, upscaler, colors, aspect ratio, window scale, full
    screen.
  - Audio: sound and volume.
  - Controls: player 1 keyboard and controller bindings, plus a reset.
  - Gameplay: partner celebration, start menu at launch, save-state slot,
    wall extrapolation.
- **Online**, **Mods** and **RetroAchievements** are the existing overlay
  pages.
- **Quit** exits.

The in-game overlay menu (Esc on Linux, Shift+Esc on Windows and macOS)
gains the same **Options** entry.

Settings go through the host's own `Dkc1MacApplyGraphics` and
`Dkc1MacSaveControls`, so they are saved in the same files the native menus
use (`linux.ini`, `windows.ini`, macOS defaults). Two settings are new:
`GraphicsV1.launcher` and `GraphicsV1.partner_celebration_optin`, on and off by
default. Setting "Start menu at launch" to Off skips the menu on the next
launch.

## DK64 textures

If the user has their own Donkey Kong 64 (USA) ROM, the menus use its art:

- the wooden-planks backdrop (2D table 14, #46);
- a darkened plank tile (texture table 25, #3) inside a gold frame for every
  panel;
- the animated yellow arrow (table 14, #131-141, mirrored) as the pointer;
- the DK64 menu font for the start menu title ("BANANA SLAMMA" over
  "DONKEY KONG COUNTRY"), the start menu's entries (PLAY, OPTIONS, ONLINE,
  MODS, RETROACHIEVEMENTS, QUIT) and its footer, and the page headings
  (MENU, OPTIONS, the four categories, MODS, ONLINE, RETROACHIEVEMENTS).

The letters dance as in DK64's menus: each glyph bobs on a sine wave a
little behind its left neighbour (`DrawDkText`). The big title swings by a
seventh of its height, headings and the subtitle by one pixel.

The recomp is called Banana Slamma: the start menu title, the window title
and the error dialogs use the name. The executable, the user folder
(`Flat2VR/DKC1Recomp`), the settings files and the saves keep their old
names, so nothing already saved is lost.

The menu font is DK64's yellow-to-green capitals. It is stored as 13 strips
in table 14, #6-18, each 76x24 RGBA5551. The loader cuts the strips at their
fully transparent columns into 59 glyphs, in this order:
A-H , . [R] I-L M N O : P-S [START] T U V W X Y [L] Z ! - ' ? [A] % & [B]
[Z] 0-9, then four arrows, (c), infinity and the two inverted marks. The
DK64 "O" has a star inside. The button and symbol glyphs are not mapped to
characters. If the split does not give exactly 59 glyphs, the load fails and
the menus keep the plain look.

Lower-case letters draw as capitals. A heading with a character the font
lacks (such as "/" in DK64's) falls back to the outlined game font. On a
4:3 frame the title shrinks to fit
the width. The start menu's entries are drawn 12 pixels tall, 17 pixels
apart: the chosen one in full colour with its letters dancing by a pixel,
the others at two thirds brightness, and the panel widens to fit the
longest (RETROACHIEVEMENTS). Its footer reads "A OR ENTER: SELECT" at 9
pixels, because DK64's font has no slash. With `DKC1_MENU_ART=0` and no
DK64 ROM, the entries, the 15-pixel rows, the 150-pixel panel and
"A/Enter: select" stay in the game font. Body text and the rows of the
other pages keep the game font,
because the long labels and values there do not fit at a readable size.

This applies to every page, both in the start menu and in game, and to the
RetroAchievements unlock popup.

`runner/dkc1_dk64_assets.c` handles the ROM:

1. It reads a `.z64`, `.n64`, `.v64` or a `.zip` that contains one of them.
2. It normalizes the byte order and checks the image against the retail USA
   SHA-256 `b6347d9f1f75d38a88d829b4f80b1acf0d93344170a5fbe9546c484dae416ce3`
   (z64 order).
3. It inflates and decodes only the textures above into memory, then frees
   the ROM. This takes about 0.35 s once at startup.
4. Nothing from DK64 is written to disk, stored in a setting or committed.
   `.gitignore` excludes `*.n64`, `*.z64`, `*.v64` and `Donkey Kong 64*.zip`.

**ROM search.** The ROM is looked for, by a file name containing
"Donkey Kong 64" or "DK64", in three places: next to the DKC ROM, in the user
folder, and next to the executable. `DKC1_DK64_ROM=<path>` names it directly,
and `DKC1_DK64_ROM=0` turns the textures off.

**Fallback: free menu art.** Without a ROM, or with a wrong one, the menus
use a free set built into the executable (`runner/dkc1_menu_art.c`, data in
`runner/dkc1_menu_art_data.h`, made by `tools/build_menu_art.py`). It has
the same shapes as the DK64 lookups, so every page above draws either one:

- **Font:** the "Slamma menu font", drawn from Freckle Face (Astigmatic,
  SIL OFL 1.1, `third_party/fonts/freckle-face/`). Chosen out of 33 free
  cartoon fonts as the closest to DK64's. Each glyph is baked like DK64's
  strips: 24 pixels tall (capitals 18), RGBA5551 colour, 1-bit alpha, no
  smoothing, DK64's orange-yellow-lime gradient and a 2-pixel dark brown
  outline. It has 49 glyphs: A-Z, 0-9 and `, . : ! - ' ? % & / ( ) +`.
- **Backdrop:** ambientCG Planks019 (CC0), turned upright, tinted orange and
  crossed by four drawn metal straps with rivets, 320x240 RGBA5551.
- **Panels:** ambientCG WoodFloor043 (CC0) as the 32x64 plank tile, which
  the panel darkens as it does DK64's.
- **Pointer:** one drawn arrow frame in the font's gradient (DK64 has 11).

The sources and licences are in `third_party/menu-art/README.md` and
`THIRD_PARTY_NOTICES.md`. `python3 tools/build_menu_art.py
runner/dkc1_menu_art_data.h` rebuilds the data byte for byte.
`DKC1_MENU_ART=0` turns the set off: then the menus keep the plain
translucent panels, a `>` pointer and a dark brown gradient.

**ROM layout.** The pointer table sits at `$101C50`: 32 table offsets, then
32 entry counts. Entries are offsets relative to `$101C50`; bit 31 marks a
copy of another entry. Each asset is a gzip stream of raw texels, and these
are RGBA5551 big-endian.

## Page layout in 16:9 and 4:3 (2026-12-23)

Every page was captured at 342x224 and 256x224 with both art sets
(`build/repros/menupages2/`). Fixed:

- **RetroAchievements, logged in:** the player line ("name (points)") was
  drawn at the right of the heading's row, over "RETROACHIEVEMENTS" in both
  widths, and in 4:3 it ran past the panel. It now sits beside the heading
  only when both fit, else on its own row below, cut to the panel. The
  footer drops "Up/Down: scroll" when it does not fit. Checked logged in to
  a local mock server (`DKC1_RA_HOST`, a stored mock token).
- **Online:** the shared-world note and the 16-player note stopped
  mid-sentence in 4:3; they now take a third line.
- **Mods:** the description stopped at "Author:"; it now has three lines
  of its own and steps through longer ones (see below).

**Long lists and long texts (2026-12-23).** The Mods page keeps three
lines for the description above the footer and gives the list the rest:
as many 11-pixel rows as fit (10 in the 224-line frame), scrolling with
the cursor, with a scroll bar on the right when there are more mods. Texts
that do not fit move so they can be read (`DrawMarquee`,
`WrapTextPaged`): the chosen mod's name and the chosen achievement's title
slide sideways, after a one-second wait, and back to the start; an
achievement's description slides after its title; a description longer
than three lines steps down a line every two seconds. They start again
when the selection changes. The sliding text is clipped to its column
(`s_clip_x0`/`s_clip_x1` in `BlendPixel`). Checked with 27 mods (15 test
mods with long names and descriptions) and long achievement texts from the
mock server, in 16:9 and 4:3 (`build/repros/marquee/`).

`WrapText` returns the lines it used (and counts without drawing with
`kWrapCount`), so the pages move the next row down by what was drawn.

## Live scene behind the start menu

While the start menu is up, the real game runs hidden behind it
(`runner/dkc1_title_scene.c`): a random level with the enemies removed,
where Donkey and Diddy stand at the left of the view and perform the
routine they play on the cast stage at the end of the credits. The menu
stays centred over the scene, which is dimmed a little, and the level's
own music plays. Nobody walks while the scene is shown.

1. **Power-on snapshot.** Before anything runs, the power-on machine is
   saved to memory and the cartridge SRAM is zeroed, so the scene plays a
   new game and never sees or changes the player's files.
2. **Route to the map.** Start pulses take the game through the title and
   file select into a new game, which ends on the world map at Jungle
   Hijinxs (`$003E = $0016`). After 90 frames at full brightness the map is
   saved.
3. **A random level.** For each scene the map is restored, Diddy is added
   to the party (`$0579` bit 0), and Start enters the level. As the map
   fades, `$003E` is swapped for a random entry from `kLevels`, as
   `dkc.warp_next` does. The list holds only the ten land levels where a
   capture showed both Kongs on the ground and in view beside the menu
   (`$07`, `$0A`, `$0C`, `$12`, `$17`, `$18`, `$40`, `$6D`, `$CE`, `$EA`).
   Misty Mine (`$0A`) was out for a while: in 16:9 its fog was drawn as
   horizontal stripes, a widescreen fault of the level itself, fixed since
   (see "Parallax ratios" in `docs/WIDESCREEN.md`).
   Bosses, water levels, levels that start on something moving or in the
   dark are left out. So are seven levels where one Kong ended up behind
   the menu, behind scenery or below the bottom of the screen (`$0D`,
   `$24`, `$42`, `$43`, `$A5`, `$D0`, `$D9`), and four whose scene was not
   ready within 900 menu frames (`$16`, `$31`, `$A4`, `$A7`).
4. **No enemies.** After every frame in a level, each actor whose sprite is
   an enemy or something an enemy throws or drops is released the way the
   cartridge releases a defeated actor (BD:F476). Its level record stays
   marked as spawned, so the scanner does not bring it back.
5. **Walk to the left.** While still hidden, the game walks the pair left
   with its own physics until Donkey is 10 pixels into the view (or stops
   moving, or 150 frames pass), so both stand on real ground at the left
   edge, clear of the centred menu. Then they settle.
6. **The credits routine, two sprites.** Both Kongs are parked in state
   `$0C`, whose routine (BF:8FB9) is a bare RTL: no movement, no
   animation script, Diddy no longer follows. Each frame the scene sets
   their sprite frame (`$0D11`, NorSpr_CurrentPose) and facing (`$0C69`
   bit `$4000`) from two recorded tracks, `kCreditsDonkey` and
   `kCreditsDiddy`. They were recorded from the two credits actors
   (sprite `$77`) while they perform in place on the cast stage: credits
   frames 9600-10119 and 10313-10915, counted from the first credits
   frame. The stretch where Diddy walks off and back is left out. The
   tracks are run-length encoded (frame, facing, length) and loop.

   Each Kong must play his own frames: Donkey's start at `$0B4`, Diddy's
   at `$954` and `$FA0`. Crossed, each sprite is drawn with the other
   Kong's palette. Earlier versions with an autoplayer, with staged
   game animations (state `$11`), and with the credits themselves looping
   at DK's treehouse were dropped.
7. **End of a scene.** A scene ends after about 40 seconds or when the
   level is left, and the next one starts from the map snapshot.

**Speed and music.** While the scene loads hidden, up to 400 frames run in
one menu tick and the audio device is paused with its queue cleared. While
it is shown, one frame runs per tick, at the game's own cadence: after a
shown tick the frame pacer advances its deadline by one frame, as after a
game frame, instead of being re-anchored. Two earlier forms ran the scene
slow. A fixed 16 ms sleep on top of `Present` ran it at about half speed.
Re-anchoring the pacer every tick made the wait at the top of the loop
start from the end of the last tick, so a tick lasted a frame plus the
menu's work: 17.7 ms measured, some 6% slow, and the scene made less audio
than the device played, which broke the music up in places. With the
pacer's cadence the median tick is 16.68 ms (3000 ticks offscreen) and the
device queue never fell below 800 frames. Each shown
frame feeds the scene's audio to the device the way the game's frames do
(`SceneAudio`, `PumpAudio`), so the level music plays.

The hidden frames also fill the engine's 8192-sample audio ring to the
top. Shown as it was, the music started with about 230 ms of stale audio
and ran slightly sharp for some 18 s while the servo drained the ring
(this is how it first sounded wrong). So each time the scene shows again
after hidden frames (`Dkc1TitleSceneTakeReshown`, also when one level ends
and the next comes up within the same tick), the host marks the hidden
stretch as audio fast-forward and leaves it (`RtlAudioSetFastForward`),
which trims the ring and fades in, and restarts its own timeline. It is
done at that moment because loading the map snapshot clears the engine's
fast-forward flag. Measured over 7000 ticks and several levels, the ring
then holds 534-565 samples while shown, with no underflows.

The scene's music never stops with a cut. Over the last 45 frames before a
level change, `Dkc1TitleSceneAudioGain` falls from 1 to 0 and `PumpAudio`
ramps the gain sample by sample across each block. On Play or Quit,
`SceneAudioFadeOut` renders one more block of the scene's audio fading to
zero, queues it, waits (at most 300 ms, about 40 ms in practice) for the
device to play out its queue, and pauses it; only then is the scene torn
down. An audit of the device output (SDL disk driver, 94 s through a level
change and Play) measured every edge between sound and silence: before
the fades the level change cut from a sample of 2801 and Play from 1143;
with them the last sample before each silence is 1 and 3. The other short
silences in that recording end and start at 0 or 1, so they are rests in
the level's music, not cuts. The large sample jumps after Play are the
logo sounds, which a normal launch has too. A normal launch, recorded the
same way, also shows two 20-40 ms gaps while the game boots (2.9 s and
4.4 s); they are older than the scene and were left alone. The first time
the scene shows, a 30 ms gap appeared in two of three recordings, at a
near-silent level (rms 29) during the fade-in.
Closing the menu resets the audio timeline before the game's first frame.

**Play** and **Quit** first restore the power-on snapshot, then run the
runtime's power-on reset with SRAM kept (`RtlReset(1)`). The reset is
needed because a snapshot does not carry the host's audio pacing or the
SPC player. The scene is also stopped before the final state and SRAM
flush at exit. `DKC1_TITLE_SCENE=0` turns the scene off.

## Determinism

- The game starts from power-on when Play is chosen, whatever the scene
  did before.
- The launcher does not change the game. Frame 600 of a run that started
  with Play, after 400 menu ticks of the scene, is byte-identical to a run
  without the launcher. Both captures hash to `bc306563ce251313…` (Linux,
  `DKC1_PACING=fixed`, offscreen).
- The final machine state 2400 frames after Play (smoke test, snapshot
  output) was compared with a run without the launcher. Play came after
  600 and after 1800 menu ticks, with a copy of a real `save.srm`. Without
  the `RtlReset(1)` the states differed in 39,343 bytes: APU, DSP and WRAM.
  With it, they differ in one byte: the DSP's output-ring write counter,
  which is the host's audio-thread timing. Two runs without the launcher
  already differ from each other in 19 bytes of host timing. The SRAM hash
  was unchanged in every run (`bafa39df…`), including Quit from the menu
  while the scene ran.
- The start menu is skipped whenever a run is automated: a loaded state, a
  SuperZSNES import, a startup script, input playback, a smoke test, a menu
  or console test, or `DKC1_START_PAUSED`. `DKC1_LAUNCHER=0|1` overrides the
  setting either way.
- Headless runners never open it.

## Evidence

Captures were taken with `SDL_VIDEODRIVER=offscreen` and a scratch
`DKC1_USER_DIR`, and are kept under `build/repros/launcher/` (not
committed). They cover:

- the main page, Options, Graphics, Controls, Gameplay and Mods;
- the plain fallback (`DKC1_DK64_ROM=0`) and the 4:3 layout;
- the in-game menu with its Options entry.

- Start menu entries and footer in the DK64 font: captured at 342x224 and
  256x224 over the live scene (`build/repros/menufont/`); every entry and
  the footer fit inside the panel and the frame.
- Headings in the DK64 font: the main page (16:9 and 4:3), Options,
  Graphics, Online and Mods were captured again. The Windows build under
  Wine gives the same main-page capture as Linux (`efcd1215…`).

Other checks:

- **Saved settings.** Changes made through the menu keys reached `linux.ini`:
  `display=1`, `aspect=0`, `launcher=0`. The next launch skipped the menu.
- **Windows (MinGW, under Wine).** `--platform-test` passes with 24 settings
  fields. The Graphics page capture is byte-identical to Linux
  (`7b86e898…`), and the ROM was found from a Windows path.
- **Unit tests.** `tests/test_dk64_menus.py` covers the hash pin, that
  nothing is written to disk, the git-ignore patterns, the fallbacks, the
  automation skip, the saved settings, the heading fallback and the
  59-glyph font order. When the ROM is present, it also compiles the loader
  and runs it against the ROM, including glyph lookups.

## Not validated

- Each of the ten levels was checked in one 16:9 capture, from the same
  route. A scene that takes a different turn (a level object that moves
  the camera) could still place a Kong badly. In 4:3 the left space is
  narrower: the Kongs show in the lower left corner, just below the panel.

- The macOS build: the code is shared, and the two new settings were added
  to its field list, but it was not compiled here.
- Binding capture with a real keyboard or controller: the offscreen test
  harness cannot send key events.
- The DK64 ROM in a `.v64` file or in a zip that stores it uncompressed. The
  code handles both, but only the deflated `.n64`-in-zip case was tested.
