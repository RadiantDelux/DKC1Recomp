# DKC1 recomp widescreen architecture

The recomp's standard widescreen mode displays a 342x224 source image: 43
extra SNES pixels on each side of the native 256x224 frame. With the SNES 7:6
pixel aspect, this is 1.78125, within one source pixel of 16:9. The native
macOS host also offers a symmetric 308x224 mode with 26 pixels per side; its
1.60417 display aspect is the closest even-width presentation to 16:10.

The iOS frontend also selects a display-matched, even source width inside the
existing 448-pixel PPU capacity (418×224 on iPhone 16 Pro Max). It keeps SNES
7:6 pixel proportions and overlays touch controls. This extends the host width
selection without changing shared calibration/decoder or gameplay policies.
Mobile validation is limited; see [iOS evidence and remaining gates](IOS.md).

The visible desktop exposes presentation modes under `View -> Aspect Ratio`.
Windows offers `Native 4:3 (256x224)` and `Widescreen 16:9 (342x224)`; macOS
also offers `Widescreen 16:10 (308x224)`. Switching modes changes only the
host framebuffer, source pitch, presentation history, and window size; it does
not reload the ROM or alter cartridge WRAM, camera, collision, or level state.
The desktop defaults to 16:9. On macOS, `DKC1_ASPECT=16:10` selects 16:10 at
startup. For scripted/headless runs, `DKC1_WIDESCREEN=1` selects 16:9 and
`DKC1_WIDESCREEN=0` selects native 4:3.

The macOS texture always retains its native source width (256, 308, or 342
pixels). The Metal presentation width applies the SNES 7:6 pixel aspect,
giving approximately 299x224, 359x224, or 399x224 on screen. Windowed mode
keeps nearest-neighbor integer scaling. Fullscreen uses a fractional fit. The
default `Sharp Bilinear` sampler keeps most of each source texel flat and
blends only across an approximately one-output-pixel boundary; it avoids both
full-frame blur and the alternating 9/10-pixel columns produced by a nearest
fit on the tested Retina panel. The View menu also retains persistent `Smooth
(Linear)` and `Pixel Sharp (Nearest)` choices. Every choice consumes the same
maximum display area. This scaling is presentation-only and never changes PPU
pixels or cartridge state.

## Whole-game model: a virtual presentation tilemap

The scalable design follows DKC's existing rolling-map contract instead of
widening rooms one at a time. `Level_SetTilemapPointers` at `$81:8C66`
publishes the map, metatile-definition, and VRAM-ring sources. The horizontal
column DMA at `$81:883F` advances only when `CameraX & $FFF8` changes; the
vertical path at `$81:8A6F/$81:8DFA` follows the equivalent eight-pixel camera
phase. The host mirrors those cartridge-authentic writes into a world-keyed
presentation cache and decodes authored ROM metatiles only for cells the
native 256-pixel viewport has not populated yet.

Each rendered tile is resolved by provenance, not by level ID:

1. a live PPU/VRAM tile intersecting the native viewport;
2. a cartridge tilemap write observed at its exact world key;
3. an authored ROM metatile that calibrates against the live native image;
4. a separately proven periodic/parallax continuation;
5. transparent fallback or centered stock presentation.

This makes the native image the oracle and keeps collision, exits, bosses,
camera bounds, and object state independent from presentation. It also gives
the project one place to fix coverage math. A fine-scrolled 256-pixel viewport
intersects 33 8x8 tile columns, not 32; the shared shadow therefore retains the
partial 33rd live tile on every wide 64-column map. The serialized v2 shadow
format deliberately retains its historical 32-column array: the live overhang
is recaptured on the first frame after load, preserving old save-state
continuity without freezing transient edge data into the file format.

The model cannot manufacture art that does not exist in the ROM. Some fixed
rooms have intentionally transparent cells outside the stock camera. Those
scenes require a source-backed continuation capability or must fail closed;
silently repeating a wall or wrapping the tilemap is not a whole-game fix.

## What came from DKC2Recomp

DKC2Recomp supplied the useful architecture rather than game-specific
constants:

- extend the host PPU presentation instead of moving the game's logical
  camera;
- prefill a private world-keyed tilemap shadow for the extra margins;
- calibrate decoded world tiles against the live rolling tilemap;
- widen only when the scene passes exact structural and calibration gates;
- center unsupported screens over black rather than showing stale memory;
- isolate source adaptations in an idempotent, fail-closed post-generator.

DKC1's level maps are static ROM data rather than DKC2's WRAM maps, so its
margin decoder follows DKC1's horizontal and vertical metatile formats.
The terrain decoder retains absolute world-X/world-Y coordinates, while each
bounded shadow plane projects them through a stable scene-local origin. X
origins are 512-pixel aligned to preserve the rolling map's two-screen parity;
Y origins are 256-pixel aligned to preserve its 32-row wrap. This is required
for high-coordinate bonus and vertical stages whose absolute tile indices
exceed the shared cache dimensions. `RetainHistory` remains disabled because
its viewport-relative Y contract is incompatible with DKC1's ROM-prefill rows.

## What came from the SuperZSNES work

The emulator ROM-patch investigation supplied exact DKC1 routine families,
failure mechanisms, and save-state evidence. The generated-code override pass
ports the parts that remain necessary when the logical camera stays stock:

| Domain | Recomp adaptation | Why it remains necessary |
| --- | --- | --- |
| common sprites | widen the two shared display-cull windows | otherwise objects exist but pop at the old 256px edge |
| placed objects | widen 18 left, 14 span, and two right-prefetch paths | ropes, enemies, barrels, and logic objects must become eligible across the visible margins |
| bananas | widen its private coverage and preserve 9-bit OAM X | prevents late bananas and positive-X wraparound ghosts |
| vertical ropes | widen the private renderer cull and pack OAM X-high | prevents left/right margin pop-in and wrapped rope segments |
| type-$05 groups | retry only zero-bookmark children while the group remains visible | wider prefetch increases actor-pool pressure; the stock one-shot parent could otherwise permanently lose a target barrel or child actor |
| OBJ scanline budget | add one sprite/sliver slot per live 8-pixel margin column | prevents extra-margin objects from consuming the native 32-sprite/34-sliver budget and cutting 8x8 pieces out of Kong poses |
| diagnostics | BGSC, per-layer scroll, and terrain-ready telemetry | identifies whether a bad frame is unsupported, miscalibrated, or an object-domain failure |

All transformations match exact generated labels and constants, fail if the
expected source shape changes, and are tested for idempotence. They are gated
by `Dkc1VideoTerrainReady()`, so fixed screens and unsupported layouts retain
the stock visibility rules.

## What was intentionally not ported

The SuperZSNES ROM hack moved DKC1's logical camera bounds inward to reveal
more world. That required compensating patches for tilemap initialization,
row streaming, player endpoint clamps, cave exits, banana coordinates, and
K. Rool's arena logic. The recomp does not move those bounds, so copying those
patches would recreate the very gameplay bugs they repaired.

These remain cartridge-authentic in the recomp:

- camera and layer coordinates;
- collision and player movement limits;
- exit-door and level-transition tests;
- boss arena and progression bounds;
- tilemap stream coordinates and initialization.

This separation is the central rule: presentation may reveal more pixels;
gameplay coordinates are not translated merely to make the picture wider.

## Widescreen OBJ scanline capacity

The hardware renderer accepts at most 32 sprites and fetches at most 34
eight-pixel OBJ slivers on one 256-pixel scanline. Applying those same totals
to a 342-pixel world view lets sprites in the 86 added columns consume the
native viewport's budget. A dense two-Kong pose can then lose complete 8x8
pieces even though WRAM OAM, PPU OAM, and OBJ graphics are valid; changing pose
or moving can make the damage disappear again.

DKC1 opts into a host render policy that adds one sprite and one sliver of
capacity for every additional eight-pixel column actually visible. The policy
uses `extraLeftCur + extraRightCur`, not the allocated framebuffer border.
Consequently native-width play and centered logos, menus, and unsupported
scenes retain the exact 32/34 limits. `NoSpriteLimits` is deliberately not
used: removing the limits entirely could expose normally hidden overlap and
flicker behavior in future scenes.

The headless summary, per-frame OAM JSONL, checkpoints, and F9 flight-recorder
manifest now record the PPU `rangeOver` and `timeOver` latches. The original
reported bad frame predates those captures, so final acceptance still requires
one exact recurrence/replay proving that the latch fires before this policy and
does not fire after it. The focused synthetic PPU test already proves the
native, centered, and live-margin boundary cases.

## Fail-closed scene policy

`Dkc1DrawPpuFrame` first builds a hard scene identity from DKC mode, level,
entrance, source/map/metatile/VRAM signatures, PPU layout, active layers, and
terrain selection. A changed identity rejects retained pixels immediately.
The candidate world coordinates and calibration are then computed read-only.
They cannot mutate the retained shadow. Camera bounds must span the requested
wide extension before calibration is eligible. Only an accepted horizontal or
vertical layout enters phase two and commits shadow origins, capture, and
prefill.

A failed decision clears retained pixels and centers the native frame over
black. Within one unchanged hard identity, calibration has a true two-frame
remaining miss budget for isolated dynamic-tile mismatches; it never
accumulates with play time and cannot cross an identity change. This prevents
transition frames from seeding a wrong layout or retaining stale level art for
seconds.

Jungle Hijinxs uses 64-column BG1/BG2 world layers and a bounded 32-column BG3
sky. Only the stream-selected terrain plane is keyed to the ROM level map.
Every other enabled BG—including the independently staged parallax plane and
BG3 sky—is repeated from its authentic native scanline after world
calibration. Treating the parallax plane as terrain produced all-miss shadow
lookups and transparent side cutoffs; repeating from register shape alone
would instead repeat logos and transition art.

This policy is selected per scene from the physical BGxSC width, not from the
terrain classification. Jungle Hijinxs Bonus 1 uses a real 64-column BG3 cave
foreground (`BG3SC=$5B`), so that BG3 is neither repeated nor clamped to 256
pixels: it is added to the PPU render mask and uses the renderer's BG3-wide
path. Bounded 32-column BG3 scenes continue to use native-scanline repetition.
All BG3 presentation gates reset every frame to prevent scene leakage.

## Validation record

- Override unit tests cover every category, exact-match failure, and applying
  the transformer twice without further changes.
- The shared shadow unit test proves a nonzero fine-X phase captures the live
  33rd tile from a 64-column map while the on-disk v2 snapshot shape remains
  compatible with existing 32-column states.
- Runtime contract tests lock down the exact native-mode 16-bit stack push
  used by the type-$05 child retry and require the presentation camera to move
  BG scroll and OAM together without writing DKC1's logical camera or bounds.
- The PPU sprite-limit test proves native and centered screens still reject
  sprite 33/sliver 35, while a live 16-pixel extension admits exactly two
  additional slots without enabling unlimited sprites.
- The MSVC host builds successfully after regeneration.
- Deterministic frame 7,600 stock-width output retains the known frame, WRAM,
  VRAM, CGRAM, OAM, and audio hashes.
- Deterministic frame 7,600 wide output reports `terrain_ready=1`, extends the
  Jungle world and BG3 sky, and has stable presentation output.
- Frame 600 reports `terrain_ready=0`: both 43-pixel margins are entirely
  black and the centered 256x224 crop is pixel-identical to the native-width
  oracle. Its partial Rare graphic is therefore a native renderer result, not
  a widescreen leak.
- A 14,000-frame scripted wide run completes. The pre-existing unresolved
  `$BE8179` dispatch warning remains a separate recomp bring-up issue.
- The visible 7,644-frame boot/map/Jungle route records two PPU-frame epochs,
  one hard-identity transition, one horizontal cold start, zero grace accepts,
  zero raw fallbacks, and zero trace-policy violations. No shadow commit occurs
  before DKC publishes camera bounds wide enough for both margins.

## Level-edge presentation clamp and black-screen repair

Keeping DKC1's logical camera stock avoids the ROM hack's collision, exit, and
boss-boundary regressions, but a centered wide host viewport at the authored
left endpoint asks for margin pixels before the beginning of the level. Those
nonexistent world pixels produced the hard left-side cutoff until the player
first moved right. The host now computes a presentation-only target using the
active per-side extent:

`clamp(logicalCamera, lowerBound + extra, upperBound - extra)`

The resulting bias is applied to all BG scroll inputs and decoded OAM X for
the rendered frame, then removed before HDMA continues. Generated object cull
adapters account for the same bias. Logical camera, collision, exits, level
streaming, and WRAM bounds remain unchanged. The deterministic first Jungle
frame now reports `presentation_bias=43` and renders continuous scene data at
the left edge; frame 7,600 reports bias zero after ordinary scrolling.

The later all-black failure was unrelated to background culling. The type-$05
child-allocation retry had emulated a native 16-bit 65816 push by writing at
the old stack pointer and subtracting two. A later `PLA` therefore consumed
one stale byte and shifted the caller's return frame; the captured failure
returned from `$BD:FC19` to invalid `$BD:FE01` and eventually executed garbage.
The retry now follows the generated core's exact push sequence: decrement S,
write the little-endian word, then decrement S again. A complete 12,984-frame
widescreen route finishes without that invalid return or a black frame.

## Slip-Slide Ride moving-margin calibration

The supplied Slip-Slide Ride quicksave (mode `$0009`, level `$0051`, entrance
`$006D`) exposed a presentation-only flicker while traversing. The first bad
trace frame was absolute frame `271198` (zero-based capture index 6). The
cartridge logical camera normally leads or trails BG1's rendered PPU scroll by
one to four pixels in this room, while the vertical map has an authored
512-pixel phase. Calibration previously floor-divided each absolute coordinate
to a tile and then subtracted. Whenever only one coordinate crossed an
eight-pixel boundary, the decoder jumped to an adjacent ROM row or column for
one frame and rebuilt both margins from the wrong source.

Calibration now subtracts the signed pixel coordinates first and rounds that
delta to the nearest tile, resolving an exact four-pixel half-tile tie toward
zero. This is a coordinate-domain conversion rather than a room capability:
independently truncating two absolute pixel positions can select adjacent tiles
even when the positions differ only by the cartridge's normal camera smoothing.
The signed conversion keeps the X decode offset at zero across that smoothing,
still advances a real five-pixel crossing, and preserves authored vertical
phases such as 512 pixels. It therefore applies to every calibrated layout
without consulting mode, level, entrance, or ROM-bank IDs.

The exact 330-frame Right+Y route reduced world-aligned temporal changes in the
two margins from 2,064,024 to 582,396 pixels (71.8%). It improved 123 frames and
made none worse. The old trace used six decode-offset states; the corrected
trace uses `[0,64]` on 329 frames and `[0,-64]` only at the wrap. Three repeats
match in framebuffer, WRAM, VRAM, CGRAM, both OAM copies, audio, and trace.
The correction changes center pixels on 13 transient frames, and every one of
those corrected centers matches the native-width oracle exactly.

A later user state on the icy slope exposed the exact half-tile case while
moving uphill and downhill. With ties rounded away from zero, its 780-frame
Right+Y/Left+Y replay used X offsets `-1` on 120 frames and `+1` on seven
frames. Resolving the tie toward zero keeps `[0,-32]` for every frame. The A/B
changes 1,666,730 pixels across 129 frames, all in the two margins and none in
the native 256-pixel center; final WRAM and VRAM are byte-identical. Three
independent repeats match in framebuffer, WRAM, VRAM, CGRAM, both OAM copies,
audio, and trace. The second immutable user state is SHA-256
`1c72f2e5151f7603d255ff7e79ba458b9feeb6979a0634b48826f9a3d3f05af5`.

The supplied state was also validated through a fresh-entry branch rather than
treated as the only oracle. A deterministic controller route climbed the
vertical rope, traversed to the visible Zinger, took the normal death, settled
on the Slip-Slide Ride map node, and re-entered with B. The 900-frame re-entry
trace contains 135 fail-closed transition frames followed by 765 accepted
extended frames, with zero raw fallback and zero trace-policy violations. All
evidence is under `build/repros/ice-cave-flicker-20260830/`; the preserved user
state is SHA-256
`42176b43e8fc6ef90a10f651355218d68137216402ab4af34deb5f82b60d68d3`.

The global promotion was checked against the pre-promotion runner on the exact
underwater state and the 780-frame cave traversal: framebuffer, WRAM, and VRAM
remain byte-identical. A controller-only map sweep reached four authentic
entrances (`$003E`, `$00A7`, `$006D`, and `$0024`); all four passed three
repeats with zero terrain misses, raw margin fallback, policy violations, or
repeat instability. Twelve 420-frame neutral/Right+Y/Left+Y traversal branches
also match the pre-promotion runner exactly in final framebuffer, WRAM, VRAM,
CGRAM, OAM, scene state, and widescreen grade. The available map root does not
unlock the other 36 entrances in the committed capability floor, so this is
not recorded as a complete all-entrance promotion result.

## Level-wall presentation policy

The inward presentation clamp above fixed the black left margin, but it also
froze the picture. Under a held Right from the Jungle Hijinxs entry the
cartridge camera starts moving at frame 74 and reaches X=44 by frame 91; the
clamp held the presented view at world 0 for those seventeen frames while DK
and every other screen-space sprite slid across a stationary background, and
only then did the view begin scrolling. Play testing of the same rule in
DKC2Recomp reported it as a large, abrupt background jump.

The wall presentation is now a host policy (`runner/dkc1_edge_policy.h`,
selected with `DKC1_WIDESCREEN_EDGE=reflect|bars|shift|glide` on every
host; the macOS app also offers it under View > Level Edge and remembers
the choice, with the environment variable overriding it for one run):

- `reflect` keeps the presented view locked to the cartridge
  camera. When a margin runs past an authored wall, the terrain layer
  continues with its own rendered columns mirrored about a line one tile
  inside the wall (`PpuSetWidescreenLayerMirrorAxis`, a per-layer engine
  policy reset every frame like clamp/repeat, which never rewrites a native
  column). The one-tile inset exists because DKC's map edge columns were
  hidden by CRT overscan and can hold unfinished art: Jungle Hijinxs' first
  three BG1 columns are transparent, and a reflection exactly about the wall
  doubled that strip into a six-pixel slit through the treehouse. Only the
  terrain layer is mirrored: parallax planes keep their periodic
  continuation and a bounded BG3 its hardware wrap. A physical 64-column BG3
  falls back to its rendered-line repeat while the margin is past the wall,
  because its raw ring holds nothing authored there.
- `bars` keeps the view locked and shows nothing past the wall: that side's
  visible margin is clamped to the authored extent (`PpuSetExtraSideSpace`)
  and the clamped columns are blanked.
- `shift` is the previous inward clamp, byte-identical to the earlier build.
- `glide` (default) pins the wide frame inside the level exactly like `shift`, but
  releases the inward shift one pixel per eight pixels of camera travel
  instead of all at once: the background scrolls at seven eighths of the
  camera speed for the first eight margins (344 pixels at 16:9) away from
  a wall, so nothing past the wall is ever shown and the relative motion
  between sprites and background is a slow drift rather than a stop.

Every policy leaves the logical camera, the published bounds, collision,
exits, streaming, and OAM untouched; the decision is recomputed from
`$088B/$1B23/$1B25` each frame and never persisted. Under `reflect` and
`bars` the presentation bias is always zero, so save states written under
them load unchanged on the previous build.

Evidence (headless, 16:9, Jungle Hijinxs entry state at camera 0 with bounds
0..5120): `reflect` and `bars` keep the 256-pixel center pixel-exact against
the native 4:3 render, `shift` reproduces the previous build's composite
byte for byte, and the held-Right trace under `reflect` shows the presented
view moving with the camera from frame 74 with no HUD motion. Five
mid-level and vertical-room states (ice cave, underwater, both live
quicksaves) render identically before and after because their margins never
leave the authored level. The model test (`tests/edge_policy_model.c`), the
engine's mirror-axis unit test, and the runtime contracts cover the policy.
The `jungle-entry` closure contract stays deterministic across its three
repeats under every policy; its retrodiction budget of zero was already
exceeded by 1,766 east-margin events on the untouched build before this
change (the same events, byte for byte, under `shift`), so that failure is
recorded here as pre-existing rather than caused by the policy.

## Structural vertical-wall continuation

Vertical rooms can contain wholly transparent lateral map cells that stock
hardware could never show even though an authored wall ends at the native
viewport. Margin continuation is now selected from the ROM topology instead
of a Croctopus Chase scene tuple. The target metatile must be wholly
transparent, the source back toward the stock edge must be fully populated,
and the same empty-target/full-source relationship must occur on an adjacent
metatile row. Any partial intervening metatile is treated as an authored
opening and fails closed. Horizontal layouts are ineligible.

This capability runs only while pre-filling presentation margins. It does not
write WRAM, VRAM, camera bounds, collision, object state, or native pixels. The
historic Croctopus wall maps satisfy the structural predicate on consecutive
rows; the currently available exact underwater and cave states remain
byte-identical because the predicate correctly stays inactive at their tested
positions.

## Tradeoffs and next tests

Object prefetch is not purely visual: an actor may start simulating before it
would in a native-width run. This is necessary when the actor is visible, but
it can change allocation order or phase. The current child retry repairs the
proven permanent-loss case; it does not prove every actor family safe.

An experimental, default-off dispatch guard can retain the early allocation
and bookmark while delaying placed-actor behavior until the source enters the
stock scanner interval. Its phase history is keyed to gameplay context and
survives soft presentation fallbacks; native state loads/imports reset it
explicitly. The three-repeat forced-fallback contract passes, but the guard is
not a release default until wide-persistent actors and opaque initialization
work have authored route oracles.

Future acceptance should compare narrow and wide deterministic routes at
object lifecycle boundaries, not require byte-identical WRAM after prefetch.
The important invariants are authored object identity, world position,
collision/interaction alignment, level progression, exits, and deterministic
replay. Save-state reports from the SuperZSNES project remain valuable as
route definitions and correctness oracles even though their binary states are
not directly loadable by this host.

## Aquatic presentation candidate (2026-09-06)

The independently default-off `DKC1_WS_PIXEL_BOUNDARIES=1`,
`DKC1_WS_LIVE_SCROLL=1`, and `DKC1_WS_WALL_ADJACENCY=1` backports are documented
in [the aquatic validation record](WIDESCREEN_AQUATIC_BACKPORTS.md). The trace
records root `presentation_features` bits 1/2/4 and
`boundary_adjacency_tiles` (also part of `boundary_continuation_tiles`).
Headless/layer capture accept `DKC1_ASPECT=16:10` with widescreen enabled.
Native-edge and scanline-scroll evidence passes for the preserved aquatic
branches; wall continuation is model-tested only. The complete 40-entrance
floor remains unpassed because 36 required clean anchors are unavailable.

## September 6 upward-scroll candidate

[Croctopus cache-boundary investigation](WIDESCREEN_WATER_FLASH.md) identifies and removes the reproduced black-margin flashes behind `DKC1_WS_SCROLL_REBASE=1`. The 40-entrance promotion floor remains incomplete; standard release defaults retain the previous policy.

## Default aquatic presentation fixes (2026-12-20)

`DKC1_WS_PIXEL_BOUNDARIES`, `DKC1_WS_LIVE_SCROLL` and `DKC1_WS_SCROLL_REBASE`
are now on unless set to exactly `0`. A 40-level sweep with saved-state native
oracles showed that the old default corrupted the 256-pixel centre in five
levels and the new one in none, with every guest WRAM hash unchanged. Wall
adjacency and wall seams stay opt-in behind the desktop "Wall extrapolation"
setting. Evidence, method and residual risks:
[WIDESCREEN_AQUATIC_DEFAULTS.md](WIDESCREEN_AQUATIC_DEFAULTS.md).

## Coral Capers authored wall seam candidate

The separate default-off `DKC1_WS_WALL_SEAMS=1` capability repairs a verified populated-art junction in the supplied Coral Capers save. It uses a complete matching wall pattern from the same source and changes only the offscreen west column. It is not an expansion of generic empty-cell continuation. See [source evidence, validation, and fresh-entry limits](WIDESCREEN_WALL_SEAM.md).

## No black bars at walls and boss defeats (2026-12-21)

The Linux and Windows desktops now default to the `shift` edge policy
instead of `bars`. `bars` left that side's margin black whenever the camera
sat within one margin of a level wall: at every level's start and end, and
for the whole fight in the two-screen boss lairs (Very Gnawty, Really
Gnawty, Bumble B., Gang-Plank Galleon), which run with the camera at a wall.
`shift` slides the presented view inward instead; terrain and parallax are
pinned to their real scroll, so a view held at a wall stays still rather
than drifting. `DKC1_WIDESCREEN_EDGE` still overrides it. The headless
runner keeps its own default.

DKC also collapses the published camera bounds to lock the camera: when a
boss falls, Very Gnawty's 0..256 becomes 0..0 for the defeat sequence, and
the old gate then centred the 4:3 picture over black for about three
seconds. `Dkc1PresentationCameraRange` now reuses the last usable range
published under the same hard scene identity while the camera stays inside
it. Any identity change forgets it, and gameplay never reads it.

Still centred 4:3:

- The Necky's Nuts, Necky's Revenge and Dumb Drum lairs lock the camera at
  256..256 from their first frame. At their camera height the shared lair
  map (bank `$C3`, map `$EDA0`) holds no terrain left of X=256; a wider view
  was tried and showed empty cells under the backdrop.
- The world map is a 32-column, single-screen picture.

### Evidence

All 40 levels were entered from the map root with the deterministic play
route at 16:9, 2,582 frames each, sampled every 15 frames. Frames with whole
black margin columns while the level was visible:

| Policy | Level frames with a black margin |
| --- | --- |
| `bars` | 1,460 |
| `shift` | 632: 398 in the three fixed lairs, 195 in the darkness of Torchlight Trouble, Blackout Basement and Loopy Lights, and 39 dark columns of art in six cave and mine levels |

- Forced Very Gnawty defeat (every hit replayed through the hurt animation):
  185 centred frames before, none after.
- Retrodiction (`SNESRECOMP_WS_RETRODICT`) events fell from 153,580 under
  `bars` to 146,607 under `shift`. No level got more.
- Stock 4:3 frame and WRAM hashes at frame 3,600 are unchanged. Three Gnawty
  defeat repeats give identical frame, WRAM and VRAM hashes.
- Under `shift`, 17 of the 40 levels end with a different WRAM than under
  `bars`. In Jungle Hijinxs the first difference is the object-window scratch
  byte `$5E` (43 vs 86) at the first level frame: the wider object window
  follows the shifted view. The scene-transition timing of the first life
  matches in every compared level.
- Retrodiction events are mostly tile 0 with different attribute bits. The
  wrong-tile ones often differ by exactly `$100` in the tile number. They
  exist in every level under both policies and are not changed here.

Not covered: the 40-entrance capability floor (its anchors are not on this
machine) and the visible application window. Evidence is under
`build/repros/ws-polish-20261221/`, which is git-ignored.

## Planes held at a wall and the HUD on centred frames (2026-12-21)

Under `shift`, while the presented view is held at a wall the terrain is
pinned and every other plane is pinned to the position it had when the
hold began. Play on Ropey Rampage showed two faults:

- The pin was taken on the level's first widened frame, before the level
  had set its planes' scroll (BG2 went from 0 to 896 one frame later). The
  plane then carried an offset of about 150 pixels, which eased away over the
  next seconds: the rocks slid suddenly.
- The rain (BG3) scrolls with the camera plus 8 pixels a frame of its own.
  The pin cancelled that motion while the camera moved and only carried it
  after half a second of rest, so the rain stopped and restarted sideways.
  Its scroll also wraps at 256 (302 is followed by 55), which the 1024-pixel
  delta read as a jump.

Fix (`Dkc1LayerHoldBias`, `Dkc1TrackLayerParallax`):

- Each plane's own speed is a running mean of its motion while the camera
  has rested for half a second, so a bobbing plane (Platform Perils' lower
  band steps -1, 0, +1) counts as still.
- A held plane's step is split into the camera's share, which the hold
  cancels, and the rest (own drift, catching up with a stopped camera),
  which it keeps. The camera's share is ratio x terrain step, rounded to the
  neighbouring integer nearer the step the cartridge made, with the owed
  fraction carried, so the cartridge's integer parallax steps cancel
  exactly and the plane neither trembles nor creeps.
- A bias change the camera does not explain (the first real frame after a
  level's loading frames, a respawn) moves every plane by its share of it.
- A plane that leaps more than 32 pixels from the terrain's step in one
  frame (load, rebase) is re-pinned to its parallax share of the bias.
- After a hold each plane follows its share of the terrain's easing offset;
  only what its pin held beyond that eases out separately.
- Plane deltas wrap at the plane's own period (256 or 512 pixels).

Ropey Rampage, held at the start wall: the terrain and BG2 stand still and
the rain steps 8 pixels every frame, including the release frame. Before,
the rain stood still for 3 frames and then jumped 33 pixels.

### Parallax ratios

The hold needs each plane's ratio to the terrain on the first frame of a
level, before the camera has moved. The old estimate started every plane at
half speed, kept the previous level's measurements, and capped the ratio at
1. In Gang-Plank Galleon the sky and sea lines (ratio 0) were placed 22
pixels off and slid back while Kong walked, and the rigging in front (ratio
2) was rejected and snapped about 60 pixels on release.

- `runner/dkc1_parallax_table.h` holds ratios measured offline for every
  level the 40-entrance route reaches, per scene (level, map source,
  terrain layer), plane and scanline band, in sixteenths. It is generated by
  `tools/build_parallax_table.py` from `DKC1_WS_LAYER_BIAS_LINES=1` logs; a
  line enters it only when every sample agrees with one ratio.
- A scene change clears the session's measurements. Lines in the table use
  its ratio; other lines start at one half and are measured as the camera
  moves (steps of at most 8 pixels, plane steps up to 2.5x).
- Ratios may reach 4.
- A line the table leaves out takes the ratio of its plane's nearest
  measured lines when those above and below, at most 8 lines away, agree
  within one sixteenth; at the top or bottom of the screen the nearest
  measured line within 4 lines is enough (`Dkc1FillParallaxGaps`, run when
  a scene's table loads). `DKC1_PARALLAX_GAP_FILL=0` turns it off for A/B.

Misty Mine's fog (BG2, 32 columns, on the main screen over the color-math
level) moves at about 1.47 times the terrain, but the cartridge scrolls it
in 4-line HDMA bands with a one-pixel wobble that alternates between bands.
Every other band failed the table's agreement test, so those lines started
from the one-half seed while their neighbours used 1.47. Wherever the host
offsets the planes (the view held at the level's left wall, and later while
the presentation bias eased), the fog's bands were drawn up to 27 pixels
apart, as horizontal stripes; in 4:3 there is no offset and the fog was
right. With the gap fill every line of the fog takes one ratio, and the
spread between its lines at the wall is at most 3 pixels (the per-line hold
pins), 0 in 414 of 500 frames of a run from the level's entry.

Only Misty Mine's fog has such gaps in the current table (108 inner lines
and 5 at the edges of level 3, layer 1). Evidence
(`build/repros/misty/`, presentation only):

- The 40-level matrix (3000 frames from the map root per level, 16:9,
  default edge policy, a frame every 15) with the fill on and off: 6920
  frames compared, only Misty Mine's differ (56 of 173).
- From a Misty Mine entry state (sha256 `8d8ce4b5699786ec…`, a level entry
  through the map) running right for 500 frames: three repeats with the
  fill and one without end in the same state except offset 99264 (the DSP
  output counter, host audio timing); every 4:3 frame is identical on and
  off; 13 levels' entry states, run the same way in 16:9, differ only in
  Misty Mine.
- Not run: the Windows `check_widescreen_capability_floor.py` floor and the
  transition-contamination sentinel (their Windows tool builds are not
  available on this machine), and a look in the real visible window.

Gang-Plank Galleon also draws its distant island as a sprite: the level
loop draws actor `$DD` through `$BB:A772` at the fixed screen X 10, not at a
world position. The presentation offset moved it with the terrain, so it
slid 43 pixels when the start hold let go. That sprite is now kept where the
game draws it, like the sky it sits in.

A per-line check of 40 levels compares the host's offset change on every
line and frame with ratio x bias change, skipping load frames
(`planecheck.py` in the evidence folder `build/repros/ws-polish-20261221/`).
After the fix every level has at most 132 frame-lines off by more than 1.6
pixels (Tanked Up Trouble), all of 2 pixels or less on single frames.

Checks: the stock 4:3 hashes at frame 3,600 are unchanged. Three Ropey
Rampage repeats and three Gang-Plank Galleon repeats give identical frame,
WRAM and VRAM hashes. The 40-level black-margin sweep under `shift` gives 645
sampled level frames, against 632 before: the extra 13 are dark art columns
in Manic Mincers, Platform Perils and Bouncy Bonanza, now shown at their
parallax position (checked by eye). Untested: level sections the route does
not reach (bonus rooms, later sections) have no table entry and still
start at half speed until the camera moves.

### Tall foreground maps in the factory levels

Oil Drum Alley and Blackout Basement draw their foreground pillars, chains
and gears on BG1 with a 64x64-tile map (`BG1SC` bit 1 set), scrolling at
about twice the camera speed. The margin cache read every map as 32 rows:
the view capture used `row & 31` and the upload mirror ignored the lower
screen pair. Once the camera dropped below Y 32 (the sloped platforms after
the first oil drums), rows 32..63 were captured from rows 0..31, so the
left margin showed parts of gears and pipes from elsewhere in the map, with
hard edges at the native border. The live VRAM at those positions was
empty; `SNESRECOMP_WS_WRITE_TRACE=1` attributed the wrong cells to
`view_capture` a few frames earlier.

`snesrecomp/runner/src/snes/ws_shadow.c` now keeps a `tall` flag per layer.
The view capture adds the lower screen pair for rows 32..63, and the upload
mirror accepts writes to it and places map rows in a 64-row window that
starts 16 rows above the view. No other entrance in the 40-entrance route
widens a tall map, and levels 10 and 48 give byte-identical per-frame
trace hashes before and after the change.

The right margin then still had no history: the game rewrites foreground
columns only as they scroll in, so a pillar arriving from the right popped
in at the native edge. The foreground is a 512-pixel loop. The 64x64 BG1
map holds metatile columns 0..15 of the level map (`$E2:0000`, the part left
of the camera's lower bound X 512) with the terrain's metatile set, and the
live map matched that decode in all 4,096 cells at every sampled frame of
both levels. `Dkc1ForegroundLoopVerified` repeats that full comparison every
frame for a non-terrain 64x64 layer of a horizontal layout. When it passes,
cache misses on that layer take the hardware-ring tile (the shadow's raw
continuation), which is the authored loop. Any mismatch keeps the blank
fallback.

Checks: the stock 4:3 hashes at frame 3,600 are unchanged. Three 1,200-frame
Oil Drum Alley repeats give identical frame, WRAM and VRAM hashes. A
fly-through of both factory levels at 342x224 shows no stray tiles, and
pillars and chains enter through the right margin whole.
Retrodiction mismatches on the terrain layer in Oil Drum Alley are columns
caught between the low-byte and high-byte VRAM passes of the column
streamer (the final VRAM matches the ROM decode), not visible errors.

### Scenery sprite during hit pauses (unverified)

The Gang-Plank Galleon island could move right for about a second when
K. Rool was hit. The suspected cause: during a hit pause the PPU OAM no
longer matches the latched WRAM shadow, so the island lost its
screen-fixed class and moved with the terrain offset. A PPU OAM slot that
equals the last published entry now keeps its previous mask and class.
This could not be reproduced headlessly (no scripted K. Rool hit), so it
is untested.
