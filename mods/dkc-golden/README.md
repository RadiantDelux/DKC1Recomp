# DKC Golden Banana (v3.3)

Install: copy the `dkc-golden` folder into your game's `mods` folder (other game-mode mods off).
Load a save file; the menu appears on the map (Up/Down, Left/Right, A on START): level, 3-10 minutes, 3-10 lives or Unlimited.
Your Kong: pick Donkey Kong or Diddy Kong in the menu before each round (online every player picks his own with Left/Right). He is fixed until the round is over.
Online from the game's menu: on the Online page set "Game mode" to DKC Golden Banana and host; everyone who joins and has this mod gets it turned on. Players without it see a message instead. The golden banana picture is not shipped: without golden_banana.png the mod draws its own banana.
Online: type /gb join (no address = the Dreamcast server), /gb name <name> to set your name. The first player in is the host: only the host sets the level, time and lives (others see his settings) and presses START, and the round then starts for everybody. Up to 16 players.

Round
- The level's original enemies are back (no DK barrels). A defeated one returns after 45 seconds. One golden banana on the floor at a random spot you can walk to.
- Touch it to hold it: a message names you, you get a yellow outline. The holder dies -> it respawns elsewhere.
- Falling in a pit or being hit by an enemy puts you back at the start of the level. You never go to the map. There are no checkpoint barrels. Costs a life.
- Time up: whoever held it the longest in total wins (your time and the leader's are at the top); 5 s later back to the menu.
  0 lives = out (online the round goes on without you;
  the last player left wins at once).
- Bananas you pick up are money. They grow back 30 s after being picked. The big counter shows all of them, also above 100.
- Shop: press R on the controller or O on the keyboard (L is the skin pack's key). Up/Down, A to buy, R, O or B to close. Kremling 3, Gnawty 3, Zinger 8, Krusha 10, Armadillo 20.
  The enemy appears ahead of whoever holds the golden banana (near the banana if nobody does).
  If the game has no free enemy slot you get your bananas back.
- Jump on the player with the golden banana and he drops it; it lands at a random spot near him. He loses no life. A barrel thrown into him costs him a life.
- No animal buddies, animal crates or animal tokens in the levels, only those from the shop.
- Bonus rooms, Kong's Banana Hoard, DK's house and the level exits are closed.
- Both ends of the level are walls. Jungle Hijinx and Reptile Rumble are shortened: they end at an invisible wall, where the screen stops too.
- Map: a strip under the picture shows the level as a line, with the golden banana, you above it and the others below. A "!" behind a name: that player rides an animal.
- Winky (75 bananas), Rambi and Espresso (100 each) in the shop, each twice per round (no Winky or Espresso in Jungle Hijinx). He appears next to you; jump on him. He leaves 15 s (Winky 25 s) after you mount him,
  and the next one can be bought 30 s after that. Riding into another player with Rambi costs that player a life.

Levels: Jungle Hijinx (short), Reptile Rumble (short), Millstone Mayhem, Orang-utan Gang and Oil Drum Alley (a part of each). In Reptile Rumble and Oil Drum Alley some ledges need a tire: land on it and hold jump.

Commands: /gb status | join [address] | host | leave | name <name> | start [level 1-5] [minutes] [lives] | end |
fake (a pretend second player) | coins <n> | log

Barrels: a few ordinary barrels, steel kegs and TNT barrels stand along each level (never DK barrels). A barrel that gets
used up comes back 60 seconds later at the same spot. Shop enemies appear ahead of the holder, or ahead of every player
when nobody holds the golden banana.

## v1.1 changes
- Every player needs v1.1: the online messages changed.
- Platforms missing in Blackout Basement: objects the mod removed kept their graphics slot. They are now released fully.
- Loops and respawns: the camera moves with the Kong (short fade), so he no longer falls through ground that is not loaded.
- Standing next to another player no longer counts as jumping on him. The player who is hit confirms the hit.
- Barrels thrown by others fly and roll like real ones; the hit is decided in the game of the player who is hit.
- The host's clock ends the round for everybody. If two grab the banana, the first to reach the host gets it. If the
  holder leaves, the banana comes back.
- The outline follows the Kong exactly and needs no game patch. Another holder gets a frame and an arrow.

## v1.2 changes
- Bonus entrances and level exits are removed in all three levels. Somebody who still ends up in one is put back without
  losing a life.
- An enemy that knocks you out also sends you to the last checkpoint now, never to the map.
- Jumping on another player no longer kills him. Every player needs v1.2.

## v1.3 changes
- Animal buddies, their crates and their tokens are removed, and an animal is not carried in from an earlier level.

## v1.4 changes
- The level wraps happen in the doors: walk into the exit and you come out at the start, walk into the start and you come
  out at the exit, with a fade out and in.

## v1.5 changes
- Blackout Basement is replaced by Slipslide Ride. New: Winky's Walkway and Misty Mine.
- Slipslide Ride is a cave that also goes up. The game draws other players in the wrong place there, so the mod draws
  them as a simple Kong shape in their colour, with the name.

## v1.6 changes
- The codes at the top of the screen (#gB..., #gT...) are gone in online rounds. The time, the holder, lives and bananas
  are shown there instead. No new exe is needed.

## v1.7 changes
- No more level wrap: walls at both ends. Longest total time with the golden banana wins. Jumping on the holder makes him
  drop it. Radar. Rambi in the shop. Every player needs v1.7.

## v1.8 changes
- Slipslide Ride, Rope Bridge Rumble and Misty Mine are removed. New: a short Reptile Rumble.
- Jungle Hijinx ends about halfway. In both short levels the screen stops scrolling at a giant wall.
- Widescreen: the outline and the golden banana are in the right place near the ends of a level. Every player needs v1.8.

## v1.9 changes
- The walls at the end of the short levels are invisible. Checkpoint barrels are removed: you always come back at the start.

## v2.0 changes
- Bananas: the big counter no longer stops at 90. It shows your real total, so you can see when Rambi (100) is in reach.
- Choose Donkey Kong or Diddy Kong before each round. No swapping during it, not even after a hit.
- The menu comes back after a round in Reptile Rumble, and a round started right after another gets the right level.
- Skin pack: while its menu is open, R, O, Select and P no longer open the shop or the radar, and the other way round.
  Close the skin menu with L2 + R2 or Backspace. L2 + R2 needs the new DKC1Recomp.exe; with an older one it is still L + R.
- On the level screen the skin menu now also hears the controller. The text of this mode no longer covers it.
- Every player should use v2.0.

## v2.1 changes
- Near the ends of a level the yellow outline, the golden banana and the names are in the right place again: the newest
  game slides the wide picture differently there.

## v3.0 changes
- Shop: no more Gnawty. New: Mini-Necky (20, flies and spits nuts), Klaptrap (50, the jumping one of Loopy Lights) and
  Espresso (100, twice per game). Rambi and Espresso stay 15 seconds. Espresso is fast but runs nobody over.
- New levels: Millstone Mayhem, Orang-utan Gang and Oil Drum Alley (no rope, no oil drums; a tire helps you back up).
- The map of the level is always there, in a strip under the picture. It needs the new DKC1Recomp.exe; an older one shows
  it over the lowest part of the picture. Select and P no longer switch it.
- Skin pack: Select closes the skin menu (Backspace and L2 + R2 still do too).
- Everybody in an online game needs v3.0: the shop and the levels have new numbers.

## v3.1 changes
- Shop: Winky for 75 bananas, twice per game. He stays 25 seconds.
- Winky's Walkway is left out for now. The levels are numbered 1 to 5, so everybody in an online game needs v3.1.

## v3.2 changes
- When another player kills you (Rambi or a barrel), you are back at the start at once. Before, you could be thrown high into the air and had to wait off screen until you fell down.
- Winky and Espresso cannot be bought in Jungle Hijinx. Rambi still can.
- Millstone Mayhem and Oil Drum Alley: five more rows of three bananas and two more bunches (10 each) per level. Bananas come back after 30 seconds, these bunches after 60.
- Everybody in an online game should use v3.2.

## v3.3 changes
- Enemies of the level that are defeated come back at their own spot after 45 seconds. If you are standing on that spot, they wait until you have moved a few steps away. Enemies bought in the shop do not come back.
- Each player's game runs its own enemies, so an enemy you defeat is only gone in your game.
