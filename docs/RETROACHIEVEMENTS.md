# RetroAchievements

The Linux and Windows desktop builds can earn
[RetroAchievements](https://retroachievements.org) for Donkey Kong Country
(SNES). They use RetroAchievements' own `rcheevos` library (v12.5.0, vendored
in `third_party/rcheevos`). The headless runner does not include it.

## Using it

Open the in-game menu and choose **RetroAchievements**:

- Linux: Esc.
- Windows: Shift+Esc, or the window menu **Mods > RetroAchievements...**.
- Any controller: R3.

While logged out the page shows a login form:

1. Select **User** and press Enter (or A).
2. Type your name, then press Enter. This moves to **Password**.
3. Type the password, which shows as asterisks, and press Enter to log in.

Tab and the arrow keys move between fields. Esc stops editing, and a second
Esc goes back. The next time the game starts, you are logged in
automatically.

When logged in the page shows:

- your name and softcore points;
- the game, how many achievements you have unlocked, your points and a
  progress bar;
- **Log out**;
- every achievement, grouped as *Locked* and *Unlocked*, with its badge,
  points, description and progress.

Up/Down scrolls one line and Left/Right moves five.

When you earn an achievement, a popup slides up from the bottom of the screen
for about five seconds. It shows the badge, the title, the description and
the points.

The console still works too: open it with the key left of 1 (`` ` `` on a US
keyboard).

Console commands:

| Command | Action |
| --- | --- |
| `/ra` | Login state, ROM hash and progress |
| `/ra list` | Every achievement: `*` unlocked, `-` locked, with points and progress |
| `/ra login NAME` | Log in. The password goes on the next line. |
| `/ra logout` | Log out and delete the saved session |

Unlocks, leaderboard attempts and connection problems appear as notices over
the game and as lines in the console.

## Behaviour

### Softcore only

Hardcore mode is never enabled: this build has save states, rewind and mods.
RetroAchievements only accepts hardcore unlocks from emulators it has
approved. Unlocks count toward your softcore score.

### Game identification

The client hashes the verified ROM with MD5, before the in-memory MSU-1 music
mute is applied. For the supported ROM the hash is
`30c5f292ff4cbbfcc00fd8fa96c2de3b`, which RetroAchievements lists as game 337.
The Dixie Kong Country variant does not use RetroAchievements, because its ROM
is patched.

### Memory

Achievements read memory through RetroAchievements' SNES map:

- `$000000-$01FFFF` is WRAM (`$7E0000-$7FFFFF`).
- `$020000` onwards is cartridge SRAM.

Reads happen on the main thread after each emulated frame. The module never
writes guest memory.

### Mods

Every Lua write to game memory is counted: `memory.write_*`, `dkc.*` setters,
warps and actor spawns. While a mod writes, achievements are not evaluated
and a notice says so once.

One second after the last write, every trigger is reset. This keeps a value a
mod changed from counting as progress. Mods that only read or draw, such as
the HUD or online ghosts, do not pause achievements.

### Save states and rewind

Loading a quick save and finishing a rewind reset the triggers. The next
achievement then has to be earned from the loaded state.

### Network

- HTTP requests run on worker threads. Responses are handled on the main
  thread.
- Linux uses the system libcurl. Windows uses WinHTTP, so no extra DLL ships.
- If the server cannot be reached, rcheevos retries unlocks and reports when
  it reconnects.

### Badges

Badge icons are downloaded once, at most four at a time, from the URLs the
server sends. They are saved as PNG files in `ra-badges/` in the user
directory. Locked achievements use RetroAchievements' grey `_lock` variant.
Until an icon arrives, an empty frame is drawn in its place.

With the *Flat* display on the OpenGL presenter (Linux and Windows), the
icons are drawn at window resolution from the original image (up to 64x64)
with mipmapped linear filtering, so they stay smooth at any window size.
The CRT displays, the SDL renderer fallback and the test PPM of the game
frame keep the 24x24 version inside the frame, so the CRT effect applies to
them too. An unlock popup waits while the menu is open.

### Stored data

`retroachievements.cfg` in the user directory holds the user name and the
session token. On Linux it has file mode 0600. The password is
never stored or logged:

- the console draws it as asterisks;
- it is kept out of the command history;
- it is wiped from memory as soon as it is sent.

`/ra logout`, or a rejected token, deletes the file.

## Switches

| Variable | Effect |
| --- | --- |
| `DKC1_RETROACHIEVEMENTS=0` | Disable the client entirely |
| `DKC1_RA_HOST=URL` | Use another server, such as a local mock. Test only. |
| `DKC1_MODS_CONSOLE`, `DKC1_MODS_CONSOLE_FRAME` | Run console commands at a host frame and echo the console to stderr. Test only. |
| `DKC1_RA_DEBUG=1` | Save the server's achievement definitions to `ra-debug/achievementsets.json` and log every trigger state change, with its frame, to `ra-debug/trace.log` in the user directory. No token or password is written. Default off. |
| `DKC1_MODS_MENU`, `DKC1_MODS_MENU_FRAME` | Open the overlay menu at a host frame and replay keys: `u d l r a b`, `x` to erase, `[text]` to type. Test only. |
| `DKC1_CAPTURE_TICKS`, `DKC1_CAPTURE_PREFIX`, `DKC1_TEST_MAX_TICKS` | Write the game frame as PPM at host loop iterations, and quit after a number of them. With the OpenGL presenter, `PREFIXwin_N.ppm` also holds the window image, including the window-resolution icons. Test only. |
| CMake `-DDKC1_RETROACHIEVEMENTS=OFF` | Build without it. It is also left out when libcurl is missing on Linux. |

## Validation (2026-12-20)

Every test run used `SDL_VIDEODRIVER=offscreen` and a scratch
`DKC1_USER_DIR`.

### Mock server

A local mock of the RetroAchievements API on `127.0.0.1` served two test
achievements:

- `0xL051a=15`: the screen reaches full brightness;
- an impossible condition.

Results on Linux, and on Windows under Wine:

- The password login, game load, session start and unlock request all ran.
  The requests carried the ROM hash and `h=0` (softcore), with the user
  agent `DKC1Recomp/<commit> (<OS>) rcheevos/12.5`.
- The token file was written with mode 0600 and held no password.
- The impossible achievement stayed locked.
- A test mod that wrote WRAM on every frame up to frame 700 held the unlock
  back. Without the mod it unlocks before frame 100. After the quiet second
  it re-armed and unlocked on the next fade-in.

### Menu and popups

On Linux, and on Windows under Wine, the test hooks drove the menu: they
opened the RetroAchievements page, typed into the form, logged in, scrolled
to the *Unlocked* group and captured each screen. Results:

- All 24 mock badges were fetched once, then read from `ra-badges/`.
- The unlock popup showed the colour badge.
- Locked rows showed the grey badge.

### Real server

- A bogus stored token, sent over HTTPS through both libcurl and WinHTTP, was
  rejected cleanly ("Invalid user/token combination"), and the file was
  deleted.
- The real API maps the ROM hash to game ID 337.

### Inertness

- Final save states after 1500 frames are byte-identical with
  RetroAchievements off and with it on, logged in and unlocking.
- The headless stock 4:3 3600-frame frame and WRAM hashes are unchanged.

### Not tested

- No login with a real account: that needs the user's own credentials.
- Real achievement definitions for game 337 were not exercised.
- The macOS host does not include RetroAchievements yet.
