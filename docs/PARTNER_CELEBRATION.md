# Partner celebration (2026-12-21)

The following Kong now plays its own victory or failure pose with the Kong
the player controls, instead of standing still. Off by default (stock
behaviour); the "Partner celebration" setting or `DKC1_PARTNER_CELEBRATION=1`
turns it on. Not in the Dixie variant.

## Fixed on 2026-12-28: scenes ended by the partner

Until then it was on by default, and the partner ran the leader's whole script.
Both victory scripts end with a call to `BE:8B31`, which ends the scene unless
the Kong is in state `$55`.

- Bonus rooms: the room was left twice when the partner's dance ended before the
  leader's exit was done (Diddy leading). `B8:83F9` reads the way back from
  `$0565` and clears it, so the second time it was 0, and `C0:82AE` turns
  entrance 0 into `$16`, Jungle Hijinxs.
- K. Rool: for the false defeat (`$1E2B`=3) the leader gets state `$55` so that
  the scene stays open for the fake credits and the last phase. The partner got
  `$11`, and his call left the arena.

Now `PartnerGuardScript` skips the music calls (`BE:8917`, `BE:8B73`) in the
partner's script and holds his last picture before `BE:8B31`/`BE:8B0A`. The
setting is saved under a new name, so an old stored "on" is not read back.

## What the cartridge does

- A scene raises a pose request in `$1E2B`: 1 from the arena controller
  (sprite `$6C`, boss lairs and minigames) and the giant banana (`$74`),
  3 from K. Rool, 2 from Tanked Up Trouble when the fuel runs out. Value 4
  (three animal tokens) is a warp, not a pose.
- `BF:876C` consumes it for the leader only: state `$11` (`BF:9001`, which
  just advances the animation) or `$55` for K. Rool, X speed `$11A1`
  cleared, and `DK_Victory` `$63` / `DK_Failure` `$64` through
  `Player_SetAnimation` (`BE:80A4`, which adds `$68` for Diddy).
- `BF:FD2B` then sets `$0579` bit `$2000`. The partner's follow code
  (`BF:8AA8`) sees it, sets its Idle animation and parks itself in state
  `$0C`, a bare `RTL`. That is the freeze.
- Ordinary levels end with the walk-off exit (states `$1D`/`$1E`); there is
  no pose there and both Kongs already walk out.
- Losing the last Kong has no partner on screen, so there is no partner
  defeat to animate.

## The hook

`Dkc1PartnerCelebration()` in `runner/dkc1_game.c` runs at the end of
`Dkc1RunOneFrame`, after the frame has parked. It is stateless and reads
everything from WRAM:

- both Kongs present (`$0579` bit 0), DK in slot `$02` and Diddy in `$04`;
- the leader (`$056F`) in state `$11`, `$21` or `$55` with the victory or
  failure animation;
- the partner standing, walking or running, either following (`$02`/`$05`)
  or parked by the game (`$0C` with bit `$2000`). An airborne partner is
  retried on later frames.

It then gives the partner the leader's state `$11`, clears `$11A1`, and
writes the fields `BE:80A4` writes (`$10D1`, `$1139` = `$100`, `$1105`,
`$130D`, `$116D` from the ROM table `BE:8572`, `$16AD`). No cartridge code
runs from the host; the partner's own state `$11` runs the new script on its
next frame through `BE:80E1`. The failure script's own callback (`BE:AEA5`)
may move the partner to `$21` (`BF:9316`, posing on the ground), as it can
for the leader.

When the leader leaves the pose (K. Rool's false ending), a partner in
`$11`/`$21` with that animation is returned to follow state `$02` with its
Idle animation. While bit `$2000` is still set, the game's own follow code
parks it again.

Rejected alternatives: calling `BE:80A4` with a scratch CPU (its first
script step can run animation callbacks from the host); patching
`BF:8AA8` (would need generated-code changes); keeping host-side memory of
the partner's prior state (breaks save states and rewind).

## Evidence

ROM sha256 `fa8cacf5…d74f15`. Scratch states and mods are under the session
scratchpad, not committed.

- Anchor: Jungle Hijinxs with both Kongs on the ground near the exit (both
  Kongs set through `$0579` bit 0 on the map, the leader flown in). The pose
  was requested by writing `$1E2B`, which the game handles through its own
  `BF:876C` path.
- Feature off: on the request frame the partner goes to `$0C` with anim
  `$69` and its pose never changes. Feature on: the same frame it is `$11`
  with `$CB` (Diddy_Victory) and its poses advance with the leader's;
  captured frames show Diddy's dance and cap toss.
- Failure (`$1E2B`=2): partner `$CC`, then `$21` from the script, as above.
- Release: forcing the leader back to state 0 returns the partner to `$05`
  and then `$02`, following normally.
- Stock 3600-frame boot: frame `7e6fee75…`, WRAM `62e1b941…`, VRAM
  `9f438610…`, unchanged.
- Two-Kong runs with no pose (flying through the level with a hit and a lead
  swap; the walk-off exit): identical frame/WRAM/OAM hashes on and off.
- Pose run repeated three times: identical. Save at frame 100 mid-dance and
  load: final hashes equal the uninterrupted run.
- `tests/test_partner_celebration.py` pins the contract.

## Not yet validated

Tanked Up Trouble running dry was not reached by automation.
