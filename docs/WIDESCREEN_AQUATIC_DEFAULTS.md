# Default aquatic presentation fixes — 2026-12-20

Three of the five aquatic presentation switches are now **on by default** in
every host:

- `DKC1_WS_PIXEL_BOUNDARIES`
- `DKC1_WS_LIVE_SCROLL`
- `DKC1_WS_SCROLL_REBASE`

They are described in [WIDESCREEN_AQUATIC_BACKPORTS.md](WIDESCREEN_AQUATIC_BACKPORTS.md)
and [WIDESCREEN_WATER_FLASH.md](WIDESCREEN_WATER_FLASH.md). Setting a variable
to exactly `0` restores the previous behaviour. That is the rollback.

The wall-extrapolation switches stay opt-in:

- `DKC1_WS_WALL_ADJACENCY`
- `DKC1_WS_WALL_SEAMS`

The desktop "Wall extrapolation" setting (field `aquatic_fixes`, formerly
"Aquatic fixes") now controls only these two.

## Symptom

In 16:9 the water levels showed vertical cuts in the coral exactly at the
edges of the 4:3 area. The old renderer let a margin shadow chunk overwrite
the first and last native columns. This is issue
`aquatic-shadow-native-boundary`.

The corruption is inside the 256-pixel centre, which must match the cartridge
image pixel for pixel. It also happened in one non-aquatic level: the BG2
chains of Oil Drum Alley and Blackout Basement.

## Method

### Route

- Every one of the 40 levels was entered from one clean world-map root
  (`map-root.state`). The root comes from a controller-only boot to the map.
- Each level was reached through the mod API's `dkc.warp_next`, then played
  with the same 2700-frame schedule (`play.dks`): walk or swim right with
  periodic jumps.
- Presentation: 342x224 (16:9), `DKC1_WIDESCREEN_EDGE=bars`, the same policy
  the desktop hosts use.

### Native-centre oracle (`oracle.sh`)

1. Save the exact machine state at host frames 600, 1200, 1800 and 2400 of the
   widescreen run.
2. Render that state for one frame with widescreen off (256x224) and with the
   candidate.
3. Compare the candidate's columns 43..298 with the native image.

### Run identity

| Item | Value |
| --- | --- |
| ROM SHA-256 | `fa8cacf5bbfc39ee6bbaa557adf89133d60d42f6cf9e1db30d5a36a469f74d15` |
| Map root SHA-256 | `bf6b4c77dc24bb53a824e256204c57c4634789a141cae359c99ebc168926241c` |
| Parent commit | `ea6fd27` |
| Engine | `4d311a9` |

Scripts, the level list and oracle output are kept under
`build/repros/aquatic-defaults-20261220/`. That folder is git-ignored.

## Results

### Native centre

160 samples: four per level, all 40 levels.

| Level | Old default (wrong native pixels) | New default |
| --- | --- | --- |
| Coral Capers | 1433 | 0 |
| Poison Pond | 677 | 0 |
| Croctopus Chase | 672 | 0 |
| Clam City | 535 | 0 |
| Blackout Basement | 261 | 0 |
| The other 35 levels | 0 | 0 |

A single Oil Drum Alley frame (1470) checked the same way had 162 wrong
native pixels with the old default and none with the new one. It is not one
of the four sampled frames.

### Guest state

The final WRAM hash of every level matches the old default exactly. The
change is presentation-only.

### Images

- 35 levels produce byte-identical frames with the old and new defaults.
- The other five change only where the old renderer was wrong. The four water
  levels also differ in their margins.
- Pure-black margin columns are unchanged in every level.

### Determinism

- Three Coral Capers replays give identical frame and WRAM hashes.
- The 40-level run with no variables set is byte-identical to the run with
  the three switches set to `1`.
- Setting the three switches to `0` reproduces the old default frames.

### Stock

The 4:3 3600-frame frame and WRAM hashes are unchanged:

- Frame: `7e6fee75…bce24`
- WRAM: `62e1b941…6b154`

### Builds and tests

- The Linux and Windows (MinGW) builds pass.
- The Windows platform self-test passes under Wine.
- The Python suite has the same four failures as before this change: the iOS
  viewport test and three source-text contract tests.

## Rejected alternatives

### Wall adjacency on by default

`DKC1_WS_WALL_ADJACENCY` paints flat dark rectangles into the right margin of
Croctopus Chase, so it stays opt-in.

### Shift edge policy by default

`DKC1_WIDESCREEN_EDGE=shift` removes the black bar at level walls and boss
walls. It was rejected because the user asked for identical 4:3 and 16:9
camera framing, with bars at walls, for stability.
(Superseded on 2026-12-21: the user asked for the bars to go, and `shift`
is now the desktop default; see WIDESCREEN.md.)

### Physical 64-column arena rendering

This was tried for the fixed bosses: Necky's Nuts, Necky's Revenge and Boss
Dumb Drum. Their BG1 tilemap holds art only in the central 256 pixels, so the
margins showed half-drawn background and black blocks. These arenas keep the
honest centred 4:3 fallback.

## Residual risks and not covered

- Mismatched blocks remain further out in some aquatic margins, notably
  Croctopus Chase. They come from the terrain decoder's map cells, not from
  the native boundary, and are outside this change.
- The visible application window was not captured for this change, because
  the session's desktop was locked. Visual review used the headless composite.
- Bonus rooms, title, menus and death transitions are covered only where the
  route reached them.
- The committed 40-entrance capability floor
  (`check_widescreen_capability_floor.py`) was not run. Its anchors are not
  available on this machine.
