# Lua mods

DKC1Recomp loads mods written in Lua 5.4/5.5, in a style similar to
sm64coopdx: each mod is a `main.lua` with a comment header. A mod hooks
functions to game events (`hook_event`), reads and writes game memory,
draws its own HUD, saves data and adds options to the mods menu.

Status: Lua 5.5.1 is bundled and builds on Linux, Windows and macOS. Only
Linux has been tested.

## Installing and enabling mods

- **User mods folder:** `~/.local/share/Flat2VR/DKC1Recomp/mods/` on
  Linux, `%APPDATA%\Flat2VR\DKC1Recomp\mods\` on Windows and
  `~/Library/Application Support/Flat2VR/DKC1Recomp/mods/` on macOS (or
  `$DKC1_USER_DIR/mods`). It is created on first run.
- **Platforms:** Lua 5.5.1 ships in `third_party/lua` and builds on all
  three platforms, so there is nothing to install. Only Linux is tested;
  Windows and macOS build the same code but are untested.
  `-DDKC1_USE_SYSTEM_LUA=ON` uses the system Lua and `-DDKC1_LUA_MODS=OFF`
  removes mods.
- **Example mods:** copied next to the executable (`build/linux/mods/`; on
  macOS, inside the app's `Contents/Resources`) and shown disabled in the
  menu. A user mod with the same id as an example wins.
- **Format:** a folder with `main.lua` (plus other `.lua` files, images…)
  or a single `.lua` file. The mod id is the folder or file name. Folders
  starting with `_` are ignored (for example `_template`).
- **Menu:** on Linux, `Esc`, the controller's Guide button or Start+Select
  open the menu (the game pauses). On Windows and macOS those keys still
  open the native pause menu; the mods menu opens with `Shift+Esc`, which
  also works on Linux. On every desktop, clicking the controller's right
  stick (R3) opens the mods menu, and the d-pad, `A` and `B` drive it.
  Clicking the left stick (L3) cycles the display filter (Flat, CRT,
  CRT-Lottes, CRT-Hyllian, like `Shift+F10`). Neither click does this if
  it is bound to a game or assist button in the controls.
  - **Mods**: `A`/`Enter` enables or disables a mod at once, and `→` opens
    its options.
  - **Reload mods** (or `F5` at any time) rereads the files from disk, so
    you can edit a mod with the game running.
  - **Open mods folder** opens the folder in the file manager.
- **Console:** the key left of 1 (`` ` `` on a US keyboard) opens the
  command console, like sm64coopdx's chat. Type `/help` to list commands;
  `↑`/`↓` browse the history and `Esc` closes it. While it is open, the
  keyboard does not move the Kong. Built-in commands: `/help`, `/mods`,
  `/reload`, `/clear`, `/lua` and `/ra` (RetroAchievements; see
  [RETROACHIEVEMENTS.md](RETROACHIEVEMENTS.md)).
  - `/lua 1 + 2` or `/lua dkc.level_name()` runs Lua with the full mod API
    and shows the result.
  - `/lua @level-timer frames` runs the code inside that mod, to look at
    its variables. An error here is only shown: it does not stop the mod.
- **Auto reload:** in the desktop executable, saving a file of an enabled
  mod reloads that mod within a second (also if it had stopped on an
  error). Errors show file and line on screen and in the console.
- The list of enabled mods is saved in `mods_enabled.txt`, in the user
  folder. `DKC1_MODS=id1,id2` overrides it for that run only.

Header (optional, in the first lines of `main.lua`):

```lua
-- name: My mod
-- description: What it does, shown in the menu.
-- author: Your name
-- version: 1.0
-- incompatible: physics
-- online: game mode
-- server: example.net
```

`incompatible` is a list of tags separated by commas or spaces. Two mods
sharing a tag cannot be enabled together: the menu warns and does not
enable the second one.

`online: game mode` marks a mod that is a game mode for online play. The
Online page lists those mods under **Game mode**, next to the built-in DKC
Golden Banana; see "Game modes" in the `net` section.

`server` gives a game mode its own server. When that mode is chosen and the
Online page's Address is empty, **Join** connects there (DKC Golden Banana
names the Dreamcast server, the same one `/gb join` uses). A typed address
always wins.

## Safety and errors

- Each mod has its own Lua state, so one mod cannot break another.
- Available libraries: `base`, `table`, `string`, `math`, `utf8`,
  `coroutine` and part of `os` (`time`, `clock`, `date`, `difftime`).
- No file or process access: `io`, `os.execute`, `os.getenv`, `os.remove`,
  `dofile`, `loadfile` and `string.dump` do not exist.
- `load` only accepts text (no bytecode). `require` only loads `.lua`
  files from the mod's own folder.
- **Limits:** 64 MiB of memory per mod and an instruction budget per call
  (~20 million, about 200 million while loading). Going over stops the mod
  instead of hanging the game.
- **When a mod fails:** it stops, a notice appears on screen and the menu
  marks it red with the message. The full traceback goes to the terminal
  (stderr). Fix the file and press F5.

## Events

`hook_event(EVENT, function)`. You can register several functions per
event. Mods run in alphabetical order of id.

| Event | Arguments | When |
|---|---|---|
| `HOOK_BEFORE_UPDATE` | `p1, p2` (buttons) | Before each game frame. Return `p1, p2` to change the controller input |
| `HOOK_UPDATE` | — | After each game frame (60 per second) |
| `HOOK_ON_HUD_RENDER` | — | While drawing the image: the only place where `hud.*` works |
| `HOOK_ON_LEVEL_INIT` | `level, start` | A level starts (also when respawning after a death). `start` is `"main"` from the beginning or `"checkpoint"` from the checkpoint barrel |
| `HOOK_ON_LEVEL_COMPLETE` | `level` | The level is finished (when the screen starts fading after the exit) |
| `HOOK_ON_DEATH` | `level` | The last Kong in the level is lost (before the life is taken) |
| `HOOK_ON_LEVEL_EXIT` | `level, reason` | Leaving the level; `reason` is `LEVEL_EXIT_COMPLETE`, `LEVEL_EXIT_DEATH` or `LEVEL_EXIT_QUIT` (leaving unfinished, loading a state…) |
| `HOOK_ON_AREA_CHANGE` | `new, old` | Entering another area of the same level (for example a bonus room) |
| `HOOK_ON_LIVES_CHANGED` | `new, old` | The lives counter changes |
| `HOOK_ON_ENEMY_DEFEATED` | `sprite, x, y` | An enemy switches to its defeat animation (stomped, rolled into, trampled…) |
| `HOOK_ON_BOSS_HIT` | `sprite` | A boss takes a hit |
| `HOOK_ON_BOSS_DEFEATED` | `level` | The boss of a lair is beaten (followed by `HOOK_ON_LEVEL_COMPLETE`) |
| `HOOK_ON_NET_JOIN` | `player, name` | Someone joined the online game (player 1-16) |
| `HOOK_ON_NET_LEAVE` | `player, name` | Someone left or timed out |
| `HOOK_ON_NET_CHAT` | `player, name, text` | A chat message arrived |
| `HOOK_ON_CHECKPOINT` | `x` | The checkpoint barrel breaks |
| `HOOK_ON_ANIMAL_MOUNT` | `animal` | The Kong mounts an animal buddy (`ANIMAL_RAMBI`…) |
| `HOOK_ON_ANIMAL_DISMOUNT` | `animal` | The Kong leaves the animal buddy (hit, or leaving the level) |
| `HOOK_ON_ANIMAL_TOKEN` | `animal, count` | An animal token is collected |
| `HOOK_ON_ACTOR_SPAWN` | `slot, sprite` | An actor appears in a table slot |
| `HOOK_ON_ACTOR_DESPAWN` | `slot, sprite` | An actor disappears |
| `HOOK_ON_BANANA` | `total, delta` | The banana counter changes |
| `HOOK_ON_KONG_LETTER` | `mask, new` | The K-O-N-G letters change (bits 0..3) |
| `HOOK_ON_KONG_SWAP` | `new, old` | The Kong the player controls changes |
| `HOOK_ON_STATE_SAVE` | — | On a quick save. Return a string (up to 256 KB) to store with it |
| `HOOK_ON_STATE_LOAD` | `data` | After loading a quick save; `data` is the string you returned when saving, or `nil` |
| `HOOK_ON_MODS_LOADED` | — | After loading or reloading the mods |

Game events are detected by comparing memory between frames, without
touching the recompiled code, and before any mod runs (an infinite-lives
mod does not hide deaths from the others).

**Quick saves.** A `.mods` file is written next to each quick save with
the current level and the `HOOK_ON_STATE_SAVE` data. On load, the level
session continues where it was (no new `HOOK_ON_LEVEL_INIT`) and each mod
gets its data back: the level timer keeps counting from the saved time.

**How actor events are detected.** Each frame the actor table (ids at
`$0D45`, animations at `$10D1`) is compared with the previous one. A
defeated enemy is an actor switching to its species' `*_Dead` animation;
the checkpoint is the `CheckpointBarrel` turning into a
`CheckpointStarSpawner`; mounting is an animal buddy showing the
carrying-a-Kong animation; tokens are the `$0571`–`$0574` counters. Sprite
and animation names come from the disassembly
(`tools/data/dkc1_sprites.txt`).

Verified in Jungle Hijinxs: Gnawty and Kritter defeats, mounting and being
knocked off Rambi, the Expresso token, the checkpoint, the goal and death.
Other enemies and the bosses use the same rules with their own animations,
but have not been tested one by one.

**How a level is recognised.** A level is any time a level tile map is
loaded (`$00D5 ≠ 0`); the title, menus and world map run without one.
`$0032` is the level type, not a "playing" flag: 0 for jungle levels, 1
Torchlight Trouble, 4 Snow Barrel Blast, 5 Mine Cart Carnage, 6 Tanked Up
Trouble, 7 Blackout Basement, `$0A` Tree Top Town, `$0C` boss lairs, `$0D`
Gang-Plank Galleon… (the world map is 1 as well). From start to exit, a level is a *session*. Bonus rooms
stay inside the same session, which keeps the entrance id it started with.
The goal and death are read from `$1929` (01 = goal, 03 = Kong lost) only
with the screen at full brightness, because loading a level also changes
that value with the screen black. `$1929` is also 01 for a moment when
mounting an animal buddy, so the goal only counts once the screen starts
fading with that value set. Death is also recognised by the Kong's defeat
animation. Boss lairs have no goal: their arena controller (sprite `$6C`)
sets `$1E2B = 1` for a few frames when the boss is beaten, and that ends
the level as complete.

Verified level detection in Jungle Hijinxs, Torchlight Trouble, Snow
Barrel Blast, Mine Cart Carnage, Tanked Up Trouble, Croctopus Chase,
Blackout Basement, Tree Top Town, Very Gnawty's Lair, Boss Dumb Drum and
Gang-Plank Galleon (level start). Goal and death were verified in Jungle
Hijinxs, and the boss win in Very Gnawty's Lair; the other levels use the
same rules but were not played to the end.

## API

### `dkc` — game state

| Function | Returns / does |
|---|---|
| `dkc.frame()` | Game frame counter |
| `dkc.in_level()` | `true` while playing a level (not on the map or in shops) |
| `dkc.level()` | Id of the current level, or `nil` outside a level. It is the level's main entrance even when starting from the checkpoint (Jungle Hijinxs = `0x16`) |
| `dkc.level_start()` | How the current level started: `"main"`, `"checkpoint"`… |
| `dkc.level_name(id)` | Level name (`"Jungle Hijinxs"`); without `id`, the current level's |
| `dkc.levels()` | The 40 levels in game order: tables like those of `entrance_info` |
| `dkc.entrance_info(id)` | Data for an entrance (`$003E`); without `id`, the current one: `{id, level, kind, world, world_name, name, raw}`. `kind` is `main`, `checkpoint`, `bonus`, `bonus_exit`, `warp`, `map`, `shop` or `other` |
| `dkc.area()` | Current entrance (`$003E`); changes in bonus rooms |
| `dkc.level_frames()` | Frames played in the current level |
| `dkc.game_mode()` | Raw `$0032` value: the level type (0 jungle, `$0C` boss lair…) |
| `dkc.warp_next(entrance)` | The next level you enter from the world map loads this entrance instead (main or checkpoint entrance of a level, from `dkc.levels()`); `nil` cancels. Returns `true` or `nil, reason` |
| `dkc.sprite_name(id)` | Name of an actor type (`"Gnawty"`, `"Rambi"`…); `dkc.actor` tables also carry `name` |
| `dkc.riding()` | The animal buddy being ridden (`ANIMAL_RAMBI`…), or `nil` |
| `dkc.animal_tokens()` | `{rambi, expresso, winky, enguarde}` with each one's tokens |
| `dkc.bananas()` / `dkc.set_bananas(n)` | Bananas (0..999) |
| `dkc.lives()` / `dkc.set_lives(n)` | Lives (0..99) |
| `dkc.kong()` | `KONG_DONKEY` (1) or `KONG_DIDDY` (2) |
| `dkc.kong_letters()` / `dkc.set_kong_letters(m)` | KONG letters as a 4-bit mask |
| `dkc.camera()` | Camera `x, y` |
| `dkc.player()` | The actor of the Kong you control, or `nil` |
| `dkc.actors()` | List of active actors |
| `dkc.actor(slot)` | One actor by slot (even offset `$02..$32`) |
| `dkc.set_actor(slot, field, value)` | Writes a field: those of the actor table or any of `dkc.actor_fields` |
| `dkc.world_to_screen(x, y)` | An actor's position on screen (uses the level's own Y base, so it also works in the water levels) |
| `dkc.view_shift()` | How far the wide picture is slid sideways near a level wall, in pixels. Subtract it from the x of `dkc.world_to_screen` to match what is drawn |
| `dkc.wram.<Name>` | Named addresses from the RAM map (`dkc1_wram_gen.h`) |
| `dkc.actor_fields.<Name>` | Base of each actor field (address = base + slot) |

An actor is a table `{slot, id, x, y, vx, vy, anim, pose, flags, state}`.
Known ids: 1 = Donkey, 2 = Diddy. Coordinates are anchored at the feet and
**Y grows upward**, so a positive `vy` lifts the actor.

### Spawning enemies (**experimental**)

| Function | Does |
|---|---|
| `dkc.spawn(sprite, x, y [, initializer])` | Creates an actor and returns its slot, or `nil, reason` |
| `dkc.spawnable()` | List of `{id, name, initializer}` for everything that can be spawned |

`sprite` is a name (`"Gnawty"`, `"klaptrap"`, case-insensitive) or an id.
`x, y` use the same coordinates as `dkc.actor`; to put it on the ground,
use the player's `y` while standing.

```lua
local p = dkc.player()
local slot, err = dkc.spawn("Kritter", p.x + 60, p.y)
if not slot then print("could not spawn: " .. err) end
```

How it works: it runs the same sequence the game uses to place level
objects (`BD:FA79`–`FABB`). First `BD:F3F3` reserves an actor and a
sprite graphics slot. Then the object's template runs (`B5:8052`). The
actor behaves like a normal one: it walks, hurts the Kong, can be defeated
(firing `HOOK_ON_ENEMY_DEFEATED`) and the game removes it once it is far
from the camera. Since actor graphics are uploaded to VRAM every frame,
any enemy can appear in any level with its own palette.

Limits:

- Only inside a level, and only with templates used by the level object
  lists (`$BD:8000`). Each sprite uses its most common one; the fourth
  argument picks another of those.
- The game has 11 sprite graphics slots; when they are full, `dkc.spawn`
  returns `nil, "no free actor slot"`.
- It is not remembered in the level lists: once it leaves the camera, it
  is gone for good.
- **Bosses** are not in the level lists by name: each lair places one arena
  controller (sprite `$6C`, listed as `MinigameController`) that creates
  the boss (`$70`, `CurrentWorldBoss`). It can be spawned
  (`dkc.spawn(0x6C, x, y, 0xF841)` makes Very Gnawty), but a boss only
  works in its own lair: its code uses the arena's fixed coordinates (Very
  Gnawty only counts a stomp above `y = $13F`). Elsewhere it appears and
  hurts the Kong but cannot be beaten. For a real fight, use
  `dkc.warp_next` (or `/warp`) to enter the lair.
- Verified in Jungle Hijinxs, in 4:3 and widescreen, with Gnawty,
  Kritter, Klaptrap and Zinger: they show, move and hurt the Kong. Gnawty
  and Kritter were also checked to be defeated by stomping and to despawn
  off camera. Bosses, animal buddies, barrels and special objects are
  untested and may not work away from their usual place.

### `net` — online play

Up to sixteen players see each other's Kong as a **ghost**: each one plays
their own game, and the others are drawn semi-transparent, with their name,
when they are in the same place. A place is what the game itself uses for
checkpoints (the table at `$BC:BABA`): a level's main entrance, its
checkpoint barrel and the ways back from its bonus rooms and DK's house are
one place, so players keep seeing each other after a bonus room or a
respawn even though the entrance id (`$003E`) differs. Ghosts never touch the game: they
cannot be hit, carried or stood on.

Online play does not need this mod: the in-game menu (Esc on Linux,
Shift+Esc on Windows, R3 on a controller) has an **Online** page with the
name, the address and port, host, join, chat, leave, the shared world
switch and the player list. Its settings are kept in `online.cfg` in the
user directory.

**Shared world.** The host can turn on *Shared world* before or during
the game. Then, besides the ghosts:

- **Level progress** is shared: the save's per-level table
  (`$0583-$0682`: cleared levels, the Kong who cleared them and the bonus
  rooms found) of every player is merged with OR, so a level anyone
  clears is cleared for everyone. It applies to whichever file each
  player has loaded, and is saved with it. The world map opens the paths
  of those levels at once, the way a clear does (BC:B9C6 on the path list
  at `$B8:9853`), so nobody has to reload the file.
- **Defeated enemies and taken items** are shared between players in the
  same room: Kritters, Klumps, Neckys, Zingers, Klaptraps, Slippas,
  Armies, Krushas, Gnawtys, Manky Kongs, Chomps, Bitesizes, Squidges,
  Rockkrocs, banana bunches, life balloons and animal tokens. An object another player used up never
  appears, or vanishes if it is on screen. One that touches your Kong
  waits (it may be held or ridden).
- **Boss health** is shared for Very Gnawty and Really Gnawty: every
  stomp anyone lands counts for everyone in the lair. A hit someone else
  landed plays the boss's hurt animation in your game (what B6:DB9B does),
  and the boss's own code counts it, so it also falls the normal way. The
  other bosses (Master Necky, Master Necky Snr., Queen B., Dumb Drum and
  King K. Rool) are still fought separately; beating one clears the level
  for everyone through the shared progress.
- KONG letters, barrels, animal crates, invincible enemies and the game's
  helper objects stay local, and so do single bananas.
- Objects used up in a room are forgotten two seconds after the last
  player leaves it, so replaying a level brings them back.
- RetroAchievements waits while the shared world changes memory, as it
  does for mods.

**Game modes.** The Online page's *Game mode* row (Left/Right) picks
*Free play* or a game mode. **DKC Golden Banana** is built into the game:
its script, `game_modes/dkc-golden/main.lua`, is compiled into the
executable (`cmake/embed_game_modes.cmake` turns every
`game_modes/<id>/` folder into `dkc1_game_modes.h`), so nobody installs
anything and it is not on the Mods page. A folder mod whose header has
`-- online: game mode` is offered in the same row; a folder mod with a
built-in mode's id is ignored, so every player runs the same script.

- Offline, choosing a mode starts it at once and *Free play* stops it.
  The choice is kept in `online.cfg` as `mode=` and comes back at the
  next start.
- Hosting with a game mode turns it on for the host and turns the shared
  world off (a game mode runs its own rules).
- Every player who joins gets a hidden chat line `#mode:<id>` from the
  host, `#mode:` for free play (it is not shown, does not reach
  `HOOK_NET_CHAT` and is only taken from the host, player 1). The joiner's
  game switches to that mode, or to free play, and says so. Leaving goes
  back to the player's own choice.
- `net.mode()` returns the id of the current online game's mode, or `nil`
  for free play or offline.

The golden banana is the game's own giant banana (sprite `$74`,
its pose at `$F3:C0C6`, palette `$BC:885A`), read from the
player's ROM when the round starts and recoloured gold
(`Dkc1GoldenBananaSheet` in `runner/dkc1_ghost.c`). Its 16 turning frames
narrow the picture with the cosine and mirror it for the far side. Nothing
is drawn into the repository: a built-in mode's `hud.load_image` looks in
`<user dir>/mods/<id>/` first, and only `golden_banana.png` falls back to
the ROM.

How a used-up object is detected: `$192B+record` holds the actor slot of
a placed object, or 0 when it may spawn. Scrolling an object away clears
it (BD:F570), so it comes back; defeating or taking it frees the actor
(BD:F476) and leaves it set. An object whose actor vanished while the byte
stayed set is used up. More than three at once (a death or a level
reload) is ignored, as is the first half second in a room.

| Function | Description |
|---|---|
| `net.host([port])` | Starts a game others can join (UDP, default 27615). Returns `true` or `nil, reason` |
| `net.join(address)` | Joins `address` or `address:port` (a name or an IPv4 address) |
| `net.leave()` | Leaves (the host leaving ends the game for everyone) |
| `net.say(text)` | Sends a chat message (95 characters) to everyone; `false` if offline |
| `net.mode()` | The id of the current online game mode (see "Game modes"), or `nil` |
| `net.status()` | `"off"`, `"hosting"`, `"connecting"` or `"connected"` |
| `net.id()` | Your player number (1-16), or `nil` |
| `net.name()` / `net.set_name(name)` | Your name (15 printable ASCII characters), sent when you host or join |
| `net.players()` | List of `{id, name, me, in_level, level, area, x, y, kong, skin}`; `skin` is `nil` for the plain Kong |
| `net.skin(kong, id, frame, x, y, flip)` | That Kong (`KONG_DONKEY` or `KONG_DIDDY`) is drawn this frame as picture `frame` of the skin `id`, standing at `x, y` in the game's 256-pixel view. The other players see it on our ghost. `net.skin(kong)` goes back to the plain Kong |
| `net.screens(on)` | Show the other players' screens: with `true` this game receives them, and everybody in the session sends theirs |
| `net.screen(id)` | `{age, lives, in_level}` of that player's screen (`age`: frames since it last changed), or `nil` |
| `net.bots(count)` | Makes that many AI players run (0-15, 0 stops them): copies of the game without a window that join the session you are in, your own or somebody else's, as far as there are free places; hosts first when offline. They leave with you. Returns how many run, or `nil, reason`; without a count it only tells how many run. In them only the mod `ai-players` runs, with `bot.number`, `bot.owner` (the id of the player who added them) and `bot.enter(entrance, now)`, the level to play next; `bot.play(entrance, run, speed, slips)` enters a level and waits, `bot.go()` plays the run there, `bot.status()` tells how it goes. `<rom> --learn <entrance> <seconds> <seed> <file>` searches for a run (with 0 seconds it checks every one in the file); `DKC1_LEARN_FROM=<file>:<frame>` goes on from a known run, and `DKC1_LEARN_HIT=1` stops at a boss's next hit; `DKC1_LEARN_ALONG=<file>` looks for a quicker run along a known one, `DKC1_LEARN_GOAL=<x>,<y>` heads for a place; `--vary` with the same arguments looks for different ways through and adds them. A slip in `bot.play` is a life lost: back to the start, or to the middle once reached |

**Skins on ghosts.** A ghost wears the character skin its player is using, in
every online mode (plain ghosts, shared world, and modes made by mods). The
skin mod reports what it draws with `net.skin`; the game sends the skin's id
and picture number, never the picture itself, and draws it from `ghosts.bin`
in the mod folder. That file is read even while the mod is disabled, so you
see other players' skins without wearing one. Without the file, or with a
skin you do not have, the ghost is the plain Kong. A ghost riding an animal
buddy or a mine cart is drawn with it. After changing the pictures of
a skin mod, run `python tools/build_ghost_skins.py`. The skin mods
(`skin-pack`, `dixie-kong`) hold character art and are not in this
repository.

**Player screens.** The small screens are not video. Each game sends where its
view is and the pose, palette and place of every actor in it, 10 to 15 times a
second, and small compressed pieces of the background when they first come
into view (`runner/dkc1_screens.c`). The receiver draws the actors from its own
ROM. A packet fits the protocol's 512 bytes; builds without player screens
ignore it, and a host without them does not pass it on. `DKC1_NET_STATS=1`
prints the traffic. With 16 players, 15 of them simulated from recorded play,
the host sent about 0.45 MB/s of screens on top of about 0.9 MB/s of ghosts.
Not shown: effects made only of loose sprites, and a partner Kong's skin.

How it works:

- The host is the only one who needs a reachable port: over the internet,
  forward that **UDP** port on the router to the host's computer. Clients
  send to the host and the host relays to everyone else.
- Every player sends their state once per frame (37 bytes, up to 67 with a
  skin; builds without skins ignore the extra bytes); in a shared
  world also their world every 10 frames (298 bytes), and the host sends
  each player the merged world for their room. The host drops a player
  after 10 seconds without packets, and a client gives up after 10
  seconds without an answer.
- Chat messages are sent three times and duplicates are dropped, so a
  lost packet rarely loses a message; there is no other retransmission.
- Ghost art comes straight from the ROM: the pose pointer table at
  `$BB:CC9C` (indexed by `$0D11`), with the palette the player's own game
  uses (the pointers at `$1AD3`, in bank `$BC`), so ghosts darken with the
  level.
- The position uses the `dkc.world_to_screen` mapping, so it shares its
  limits: it was checked in Jungle Hijinxs and Very Gnawty's Lair.
- There is no encryption or authentication; play with people you trust.
  Packets are checked for size and type, and names and chat are limited to
  printable ASCII.

Environment variables (desktop and headless): `DKC1_NET_HOST=<port>`
(`1` means the default port) or `DKC1_NET_JOIN=<address[:port]>` start a
session at launch, `DKC1_NET_NAME` sets the name and `DKC1_NET_SHARED=1`
turns on the shared world when hosting. The debug option
`DKC1_NET_SELF_GHOST=N` draws your own Kong as a ghost N pixels to the
right, to check the ghost art against the real sprite.

### `memory` — WRAM

Addresses: `0..0x1FFFF`, `$7E0000..$7FFFFF`, or the low mirror of
`$0000..$1FFF` in banks `$00-$3F`/`$80-$BF`.

`read_u8`, `read_s8`, `read_u16`, `read_s16`, `read_u24`, `write_u8`,
`write_u16`, `read_bytes(addr, n)` and `write_bytes(addr, string)`.

Writing game memory really changes the game: whatever you do is kept in
quick saves and save files.

### `rom`

`rom.read_u8(addr)`, `rom.read_u16(addr)` and `rom.size()`. They use SNES
addresses with HiROM mapping, for example `$C00000`.

### `ppu`

| Function | Does |
|---|---|
| `ppu.get_color(i)` / `ppu.set_color(i, r, g, b)` | CGRAM palette, index 0..255, channels 0..31 |
| `ppu.read_vram(word)` / `ppu.write_vram(word, value)` | VRAM, words 0..0x7FFF |
| `ppu.scroll(layer)` | `h, v` of BG layer 1..4 |

The game uploads palettes now and then. To tint without compounding,
remember what you wrote (see `mods/night-mode`).

### `input`

- `input.held(player)` and `input.pressed(player)`: button masks for the
  current frame. `player` is 1 or 2 and defaults to 1.
- Constants: `BUTTON_B`, `BUTTON_Y`, `BUTTON_SELECT`, `BUTTON_START`,
  `BUTTON_UP`, `BUTTON_DOWN`, `BUTTON_LEFT`, `BUTTON_RIGHT`, `BUTTON_A`,
  `BUTTON_X`, `BUTTON_L` and `BUTTON_R`.
- To change the controller input, return new masks from
  `HOOK_BEFORE_UPDATE`.
- `input.trigger("left")` and `input.trigger("right")`: L2 or R2 is held on
  a controller. The original pad had no such buttons, so they are free for
  mods (unless the player bound them in the controls).
- `input.key_down("F")` and `input.key_pressed("F")`: keyboard. Names are
  SDL's (`"A"`, `"Space"`, `"Left Shift"`, `"F3"`, `"Keypad 1"`…). They
  return `false` while the console or the menu is open, and always in the
  headless runner.
- `input.rumble(strength, frames)`: controller rumble, `strength` 0 to 1.

### `hud` — drawing (only inside `HOOK_ON_HUD_RENDER`)

Drawing uses game pixels: 256×224 in 4:3, or wider in 16:9 (use
`hud.width()`). It goes over the image and under the CRT filters.

Colours: `0xRRGGBB` is opaque. For transparency, build the colour with
`hud.rgba(r, g, b, a)`.

| Function | Does |
|---|---|
| `hud.width()`, `hud.height()` | Canvas size |
| `hud.footer(rows)` | Keep a black strip of up to 48 rows under the picture for this frame; call it in the HUD hook, then draw with `hud.rect`, `hud.pixel` and `hud.text` from y = 224 on. Nothing of the picture is covered. False when this display cannot show it |
| `hud.sides(width, color, redraw)` | Keep strips left and right of the picture for this frame, `width` 1080ths of the window height wide. Without `redraw` they keep what was drawn last. Returns whether this display can show them, and whether to draw them now. The picture has the game's own 256 columns meanwhile |
| `hud.target("left")`, `"right"`, or nothing | Which strip (1080 units high) `hud.*` draws on until the next call |
| `hud.player_screen(id, x, y, w, h, light)` | Draws that player's screen at that size; `light` 0-255 dims it. False when there is none yet |
| `hud.rect(x, y, w, h, color)` / `hud.rect_outline(...)` | Filled rectangle or just its outline |
| `hud.pixel(x, y, color)` | One pixel |
| `hud.text(text, x, y, color, scale, shadow)` | Text in the game's font (see below); `\n` breaks lines (10 px per line); returns the width |
| `hud.measure(text, scale)` | `width, height` of the text |
| `hud.font([name])` | `"game"` (default) or `"classic"`: the font this mod's `hud.text` uses; returns the one in use |

Text uses the game's own outlined font, the one the world map writes level
names in. It is read from your ROM at start-up (nothing from the game is in
the repository): `color` is the fill and the outline is black, glyphs are
proportional, and Latin-1 accents (á, ñ, ü, ç, ¡, ¿…) are composed from it.
The ASCII signs the game does not have (`` [ ] { } | \ ^ _ ` ~ # ``) are drawn
in the same style. The mods menu, console and notices use it too.
`hud.font("classic")` switches that mod's text to the plain 6×10 font
(X11 misc-fixed), which is also the fallback if the font cannot be read.
| `hud.load_image("file.png")` | Loads a PNG from the mod folder (up to 1024×1024); returns an id |
| `hud.image(id, x, y, scale, flip)` | Draws the image |
| `hud.image_size(id)` | `width, height` of the image |
| `hud.image_part(id, sx, sy, sw, sh, x, y, scale, flip, alpha)` | Draws part of it (for sprite sheets); `alpha` 0 to 255 |
| `hud.line(x0, y0, x1, y1, color)` | Line |
| `hud.circle(x, y, radius, color, filled)` | Circle; `filled` is `true` when omitted |

### `audio` — sounds and music

Files are looked up in the mod folder. They are mixed with the game sound
(after the SPC and MSU-1) and go quiet while the menu is open.

| Function | Does |
|---|---|
| `audio.load_sound("x.wav")` | Loads an effect (8/16-bit PCM `.wav` or `.ogg`, up to 60 s); returns an id |
| `audio.play(id, volume, pan, pitch)` | Plays it; `pan` -1 to 1, `pitch` 1 = normal; returns the voice id |
| `audio.stop(voice)` | Stops that voice |
| `audio.load_music("x.ogg")` | Opens a long track (streamed `.ogg`, or `.wav`) |
| `audio.play_music(id, volume, loop)` | Starts it from the beginning; `loop` is `true` when omitted |
| `audio.stop_music(id)`, `audio.resume_music(id, true)` | Pause or resume |
| `audio.music_volume(id, v)`, `audio.music_playing(id)` | Volume and state |
| `audio.game_volume(v)` | Lowers the game's music and effects (0 to 1), for example to play your own music; if several mods ask, the lowest wins |

### Storage and menu options

| Function | Does |
|---|---|
| `mod_storage_save(key, value)` | Saves `value` in `mod_storage/<id>.txt` |
| `mod_storage_load(key)` | Returns the saved string, or `nil` |
| `mod_storage_load_number(key)` | Returns the value as a number, or `nil` |
| `mod_storage_load_bool(key)` | Returns the value as a boolean, or `nil` |
| `mod_storage_remove(key)` | Deletes the key |
| `hook_mod_menu_checkbox(name, default, fn(v))` | Checkbox in the mod's options |
| `hook_mod_menu_slider(name, default, min, max, fn(v))` | Slider |
| `hook_mod_menu_button(name, fn())` | Button |

Checkbox and slider options remember their value between sessions: when
the mod loads, the function gets the saved value once.

### Other

| Function or variable | Does |
|---|---|
| `print(...)`, `log(...)` | Write to the terminal and the console, tagged with the mod id |
| `notify(text)` | Shows an on-screen notice for a few seconds. Options > Gameplay > "On-screen messages" shows notices as boxes at the top (Normal), in small text at the bottom-left (Compact) or not at all (Off) |
| `require("module")` | Loads `module.lua` from the mod folder; `a.b` looks for `a/b.lua` |
| `run(fn, ...)` / `wait(frames)` | Tasks: `run` starts a coroutine and `wait` sleeps it for that many game frames |
| `hook_chat_command(name, help, fn(args))` | Console command `/name`; `fn` gets the rest of the line. Returning `false` shows the help |
| `shared_set(key, value)`, `shared_get(key)` | Values (number, string, boolean) shared by all mods; `nil` deletes |
| `mod_enabled(id)` | `true` if that mod is enabled |
| `LEVEL_EXIT_COMPLETE`, `LEVEL_EXIT_DEATH`, `LEVEL_EXIT_QUIT` | Reasons for `HOOK_ON_LEVEL_EXIT` |
| `ANIMAL_RAMBI`, `ANIMAL_EXPRESSO`, `ANIMAL_WINKY`, `ANIMAL_ENGUARDE`, `ANIMAL_SQUAWKS` | Animal buddy sprite ids |
| `MOD_ID`, `MOD_NAME`, `DKC_MOD_API_VERSION` | Mod data and API version |

## Included examples (`mods/`)

| Mod | Shows |
|---|---|
| `hud-info` | HUD with options (checkbox and sliders) |
| `level-timer` | Goal and death, saving records, a PNG image and a menu button |
| `stats` | Enemy, animal buddy and token events; on-screen counter and `/stats` |
| `commands` | Console commands (`/lives`, `/bananas`, `/letters`, `/info`, `/enemy`, `/warp`) |
| `online` | Online play from the console: `/host`, `/join`, `/say`, `/players`, `/name`, `/leave` |
| `infinite-lives.lua` | Single-file mod that writes memory |
| `moon-jump.lua` | Reading the controller and moving the player (`set_actor`) |
| `night-mode` | Tinting the palette with `ppu` |
| `ai-players` | Computer players for your online game (`net.bots`), and how they play |
| `player-screens` | Every online player's game in small screens on both sides of yours (`net.screens`, `hud.sides`) |
| `_template` | Starting template |

DKC Golden Banana is not an example mod any more: it is built in (see
"Game modes" in the `net` section; its rules are in
`game_modes/dkc-golden/README.md`).

**On by default.** No mod is on until the player picks it; a build can list
mods to enable before the first change in the Mods menu in `kDefaultMods`
(`runner/dkc1_mods.c`). The `crash-bandicoot` mod is shipped separately: its
pictures are made from the player's own Crash Bandicoot: The Huge Adventure
ROM by `tools/crash_sprites/extract.py` and are git-ignored.

**Mods shipped separately.** `skin-pack` (character skins drawn as the
game's own sprites; L or L1 opens its menu), `dixie-kong` (Dixie Kong with
her ponytail spin) and `arctic-jungle` (Jungle Hijinx drawn as a snow
stage) are not in this repository, because their pictures come from other
games and from real people. The
scripts that made the art are in `tools/skin_builder/`,
`tools/arctic_jungle/` and `tools/build_ghost_skins.py`; they need the
source models, which are not included. Put a shared mod folder in
`<user dir>/mods`; `.gitignore` keeps those folders out of commits.

The entrance table comes from the `EntranceID` names in Yoshifanatic1's
DKC1 disassembly (`tools/data/dkc1_entrances.txt`);
`tools/gen_mod_levels.py` generates `runner/dkc1_mod_levels.inc`.

## Differences from sm64coopdx

What coopdx has that is missing here, and why:

- **Shared online play.** coopdx syncs objects and players with the
  port's own code. Here every player runs their own game and the others
  are ghosts: DKC1 only has one active Kong and reads two controllers, so
  Kongs cannot touch each other. The shared world copies progress and
  used-up enemies and items between the games instead.
- **Warping anywhere.** `dkc.warp_next` only redirects the next level
  picked on the world map; it cannot leave a level that is running.
- **Custom object behaviour** (`hook_behavior`). Existing actors can be
  read and changed (`dkc.actors`, `dkc.set_actor`) and level objects can
  be spawned (`dkc.spawn`), but their behaviour is the game's own.
- **Custom models and textures.** The palette and VRAM can be changed with
  `ppu`, and PNGs drawn on top with `hud`; there is no sprite replacement
  from files.

## Headless testing

The headless runner only loads mods when asked:

```bash
DKC1_MODS=hud-info,level-timer DKC1_MODS_DIR=mods ./build/linux/dkc1_snesrecomp_headless "Donkey Kong Country (USA).sfc" 600
```

- `DKC1_USER_DIR` keeps mod storage on disk; without it everything stays
  in memory.
- `DKC1_MODS_MENU=dar` opens the menu and presses keys: `u`/`d`/`l`/`r`
  are the arrows, `a` accepts and `b` goes back. Useful for captures with
  `DKC1_FRAME_PPM_*`.
- `DKC1_MODS_WATCH=1` turns on auto reload (desktop only by default).
- `state_save` and `state_load` in `.dks` scripts also write and read the
  `.mods` file.
- `DKC1_MODS_CONSOLE="help;lives 9"` runs console commands at start and
  leaves the console open. With `DKC1_MODS_CONSOLE_FRAME=N` they run after
  frame N (for example, once inside a level).
- Without `DKC1_MODS`, the headless runner behaves exactly as before: the
  regression hashes do not change.

## Maintenance

- `tools/gen_mod_symbols.py` regenerates `runner/dkc1_mod_symbols.inc`
  (the `dkc.wram` and `dkc.actor_fields` names) from `dkc1_wram_gen.h`.
  `--check` warns when the file is stale.
- `tools/gen_mod_font.py` regenerates the font from the public-domain X11
  misc-fixed 6×10.
- `tools/gen_mod_levels.py` regenerates `runner/dkc1_mod_levels.inc`
  (level and entrance names) and `runner/dkc1_mod_sprites.inc` (sprite
  names). `--check` warns when a file is stale.
- PNG loading uses `third_party/stb/stb_image.h` and OGG loading
  `third_party/stb/stb_vorbis.c` (built separately in
  `runner/dkc1_mods_vorbis.c`), both MIT or public domain.
