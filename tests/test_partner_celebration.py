"""Source contracts for the partner celebration hook in runner/dkc1_game.c.

The hook copies the leader's victory/failure pose onto the following Kong.
These checks pin the properties that keep it safe: it is compiled out of
the Dixie variant, can be turned off, writes WRAM only (never calls
cartridge code), and only engages a grounded partner the game itself parked
or left following.
"""

import pathlib
import re
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[1]
GAME = (ROOT / "runner" / "dkc1_game.c").read_text(encoding="utf-8")


def hook_source() -> str:
    start = GAME.index("static void Dkc1PartnerCelebration(void) {")
    end = GAME.index("#endif", start)
    return GAME[start:end]


class PartnerCelebrationTests(unittest.TestCase):
    def test_runs_after_each_frame_outside_the_dixie_variant(self):
        run = GAME[GAME.index("static void Dkc1RunOneFrame(void) {"):]
        run = run[:run.index("\n}\n")]
        self.assertIn("#ifndef DKC1_DIXIE_VARIANT\n  Dkc1PartnerCelebration();", run)
        self.assertLess(run.index("s_resume_pc = interp_bridge_lle_resume_pc();"),
                        run.index("Dkc1PartnerCelebration();"))

    def test_can_be_disabled(self):
        self.assertIn('getenv("DKC1_PARTNER_CELEBRATION")', hook_source())

    def test_is_off_by_default(self):
        graphics = (ROOT / "runner" / "desktop_graphics.c").read_text(encoding="utf-8")
        self.assertIn(".partner_celebration_optin=0", graphics)
        self.assertIn("s_partner_celebration = env && *env && env[0] != '0';",
                      hook_source())

    def test_partner_never_ends_the_scene(self):
        """BE:8B31 ends the scene: twice for a bonus room, too early for K. Rool."""
        guard = GAME[GAME.index("static void PartnerGuardScript("):
                     GAME.index("static void Dkc1PartnerCelebration(")]
        for call in ("0x8917", "0x8b73", "0x8b31", "0x8b0a"):
            self.assertIn("case " + call, guard)
        self.assertIn("PartnerGuardScript(partner);", hook_source())

    def test_writes_wram_only(self):
        src = hook_source()
        setter = GAME[GAME.index("static bool PartnerSetAnimation("):
                      GAME.index("static void Dkc1PartnerCelebration(")]
        for body in (src, setter):
            self.assertNotIn("_M0X0(", body)
            self.assertNotIn("CpuState", body)
        # Player_SetAnimation's fields, at their RAM-map addresses.
        for field in ("0x10d1", "0x1139", "0x1105", "0x130d", "0x116d", "0x16ad"):
            self.assertIn(field, setter)
        self.assertIn("RomPtr(0xbe8572", setter)

    def test_engages_only_a_present_grounded_partner(self):
        src = hook_source()
        self.assertIn("(PartnerWram16(0x0579) & 1) == 0", src)
        self.assertIn("(PartnerWram16(0x0579) & 0x2000) != 0", src)
        self.assertRegex(src, re.compile(
            r"partner_anim != kKongAnimIdle && partner_anim != kKongAnimRun &&\s*"
            r"partner_anim != kKongAnimWalk"))

    def test_releases_the_partner_when_the_leader_stops_posing(self):
        src = hook_source()
        release = src[src.index("release a partner"):]
        self.assertIn("PartnerSetAnimation(partner, kKongAnimIdle)", release)
        self.assertIn("kKongStateFollow", release)


if __name__ == "__main__":
    unittest.main()
