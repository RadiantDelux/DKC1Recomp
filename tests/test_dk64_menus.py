"""Contracts for the start menu and the DK64-textured menus.

The menus may read textures from the user's own Donkey Kong 64 ROM. These
checks pin what keeps that safe and optional: the ROM is verified by hash,
nothing from it is written to disk or committed, the menus fall back to the
plain look, and the start menu never holds automated or replayed runs. When
the DK64 ROM is present in the repository root, the loader is also compiled
and run against it.
"""

import os
import pathlib
import re
import shutil
import subprocess
import tempfile
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[1]
RUNNER = ROOT / "runner"
ASSETS = (RUNNER / "dkc1_dk64_assets.c").read_text(encoding="utf-8")
MODS = (RUNNER / "dkc1_mods.c").read_text(encoding="utf-8")
HOST = (RUNNER / "sdl_host.c").read_text(encoding="utf-8")


class Dk64AssetTests(unittest.TestCase):
    def test_rom_is_verified_by_sha256(self):
        digest = re.search(r"kRomSha256\[32\] = \{([^}]*)\}", ASSETS).group(1)
        hexed = "".join(f"{int(b, 16):02x}" for b in re.findall(r"0x[0-9a-f]{2}", digest))
        self.assertEqual(
            hexed, "b6347d9f1f75d38a88d829b4f80b1acf0d93344170a5fbe9546c484dae416ce3")
        self.assertIn("memcmp(hash, kRomSha256, 32) != 0", ASSETS)

    def test_nothing_is_written_to_disk(self):
        self.assertNotRegex(ASSETS, r'fopen\([^)]*"[wa]')
        self.assertNotIn("fwrite", ASSETS)

    def test_rom_files_are_ignored_by_git(self):
        ignore = (ROOT / ".gitignore").read_text(encoding="utf-8")
        for pattern in ("*.n64", "*.z64", "*.v64", "Donkey Kong 64*.zip"):
            self.assertIn(pattern, ignore)

    def test_menus_fall_back_without_textures(self):
        panel = MODS[MODS.index("static void DrawPanel("):]
        panel = panel[:panel.index("\n}\n")]
        self.assertIn("if (!plank) {", panel)
        pointer = MODS[MODS.index("static void DrawPointer("):]
        pointer = pointer[:pointer.index("\n}\n")]
        self.assertIn('else DrawText(">"', pointer)
        self.assertIn('if (env && !strcmp(env, "0")) return;', MODS)

    def test_headings_fall_back_without_the_dk64_font(self):
        heading = MODS[MODS.index("static int DrawHeading("):]
        heading = heading[:heading.index("\n}\n")]
        self.assertIn("if (DkTextUsable(text)) {", heading)
        self.assertIn("DrawText(text, x, y, 0x00f0c030u, scale);", heading)

    def test_font_glyph_order_matches_the_strips(self):
        order = ASSETS[ASSETS.index("static const char kFontOrder[] = {"):]
        order = order[:order.index("};")]
        self.assertEqual(len(re.findall(r"'(?:\\'|[^'])'|\b0\b", order)), 59)
        self.assertIn("if (order != sizeof kFontOrder) {", ASSETS)

    def test_built_with_the_mods_module(self):
        cmake = (ROOT / "CMakeLists.txt").read_text(encoding="utf-8")
        self.assertIn("runner/dkc1_dk64_assets.c", cmake)


class LauncherTests(unittest.TestCase):
    def test_automation_skips_the_start_menu(self):
        wanted = HOST[HOST.index("static int LauncherWanted(void) {"):]
        wanted = wanted[:wanted.index("\n}\n")]
        for name in ("DKC1_SAVESTATE_INPUT", "DKC1_STARTUP_SCRIPT",
                     "SNESRECOMP_INPUT_PLAY", "DKC1_SMOKE_TEST_FRAMES",
                     "DKC1_MODS_MENU", "DKC1_START_PAUSED"):
            self.assertIn(f'"{name}"', wanted)
        self.assertIn("return s_graphics.launcher;", wanted)

    def test_back_does_not_leave_the_start_menu(self):
        self.assertIn("if (!s_menu.launcher) s_menu.open = false;", MODS)

    def test_settings_are_saved_on_every_desktop(self):
        for name in ("linux_platform.c", "windows_platform.c", "macos_pause_menu.m"):
            text = (RUNNER / name).read_text(encoding="utf-8")
            self.assertRegex(text, r"F(IELD)?\(launcher")
            self.assertRegex(text, r"F(IELD)?\(partner_celebration")


class TitleSceneTests(unittest.TestCase):
    SCENE = (RUNNER / "dkc1_title_scene.c").read_text(encoding="utf-8")

    def test_stop_restores_power_on_and_resets_audio(self):
        stop = self.SCENE[self.SCENE.index("void Dkc1TitleSceneStop(void) {"):]
        stop = stop[:stop.index("\n}\n")]
        self.assertIn("RtlLoadSnapshotFromMemory(s.power_on, s.power_on_size)", stop)
        self.assertIn("RtlReset(1);", stop)

    def test_scene_never_sees_the_saves(self):
        start = self.SCENE[self.SCENE.index("bool Dkc1TitleSceneStart(unsigned seed) {"):]
        start = start[:start.index("\n}\n")]
        self.assertLess(start.index("s.power_on = Save("), start.index("memset(g_sram, 0"))

    def test_host_stops_the_scene_before_saving_or_playing(self):
        self.assertLess(HOST.index("  StopTitleScene();\n  const char *final_state"),
                        HOST.index("Dkc1SramFlush(&s_sram_store, g_sram, (size_t)g_sram_size,\n                    true"))
        menu_input = HOST[HOST.index("static void OverlayMenuInput(int action) {"):]
        menu_input = menu_input[:menu_input.index("\n}\n")]
        self.assertLess(menu_input.index("StopTitleScene();"),
                        menu_input.index("OverlayMenuClosed();"))
        self.assertIn('getenv("DKC1_TITLE_SCENE")', HOST)

    def test_scene_levels_are_safe_lit_land_levels(self):
        levels = self.SCENE[self.SCENE.index("static const uint16_t kLevels[] = {"):]
        levels = levels[:levels.index("};")]
        # Mine carts, Tanked Up Trouble, Platform Perils, dark starts,
        # water levels, bosses and the credits stay out of the scene.
        for entrance in ("0x2e", "0x27", "0x30", "0x2b", "0x41", "0x14", "0x36",
                         "0xbf", "0xde", "0x3e", "0x22", "0xe0", "0xe1", "0x5e"):
            self.assertNotIn(entrance, levels)

    def test_scene_clears_enemies_in_level(self):
        self.assertIn("if (s.phase >= kSettle && InLevel()) ClearHazards();", self.SCENE)
        clear = self.SCENE[self.SCENE.index("static void ClearHazards(void) {"):]
        clear = clear[:clear.index("\n}\n")]
        self.assertIn("g_ram[kSpawned + record] = kLastSlot", clear)

    def test_kongs_play_the_credits_routine_while_shown(self):
        run = self.SCENE[self.SCENE.index("static bool RunOne(void) {"):]
        run = run[:run.index("  const int was_bright")]
        # No controller input once the scene is shown; the walk is hidden.
        self.assertIn("case kShow: ShowFrame(); break;", run)
        self.assertIn("case kWalk: input = kPadLeft; break;", run)
        self.assertNotIn("kPadRight", self.SCENE)
        show = self.SCENE[self.SCENE.index("static void ShowKong(int slot"):]
        show = show[:show.index("\n}\n")]
        # Parked in the state whose routine is a bare RTL, posed by hand.
        self.assertIn("SetRam16(kState + slot, kStateParked);", show)
        self.assertIn("SetRam16(kPose + slot, p->pose);", show)
        self.assertIn("kStateParked = 0x0c,", self.SCENE)
        # Each Kong plays his own recorded frames (Donkey's from 0x0b4,
        # Diddy's from 0x954 and 0xfa0): crossed, the sprites come out in
        # the other Kong's colours.
        self.assertIn("static const CreditsPose kCreditsDonkey[] = {\n    {0x0d8,",
                      self.SCENE)
        self.assertIn("static const CreditsPose kCreditsDiddy[] = {\n    {0xfa0,",
                      self.SCENE)
        self.assertIn("StartTrack(&s.track[0], kCreditsDonkey,", self.SCENE)
        self.assertIn("StartTrack(&s.track[1], kCreditsDiddy,", self.SCENE)

    def test_start_menu_panel_stays_centred(self):
        mods = (RUNNER / "dkc1_mods.c").read_text(encoding="utf-8")
        self.assertNotIn("ShiftScene", mods)
        main = mods[mods.index("static void DrawLauncherMain(void) {"):]
        main = main[:main.index("\n}\n")]
        self.assertIn("const int x0 = (w - panel_w) / 2", main)

    def test_start_menu_entries_use_the_dk64_font(self):
        mods = (RUNNER / "dkc1_mods.c").read_text(encoding="utf-8")
        main = mods[mods.index("static void DrawLauncherMain(void) {"):]
        main = main[:main.index("\n}\n")]
        for entry in ('[kMainContinue] = "PLAY"', '[kMainOptions] = "OPTIONS"',
                      '[kMainMods] = "MODS"', '[kMainOnline] = "ONLINE"',
                      '[kMainRa] = "RETROACHIEVEMENTS"', '[kMainQuit] = "QUIT"'):
            self.assertIn(entry, main)
        self.assertIn("DrawDkTextShaded(dk[ids[i]], lx, y - 1, dk_h, sel ? 1 : 0, "
                      "sel ? 256 : 170);", main)
        self.assertIn('const char *dk_foot = "A OR ENTER: SELECT";', main)
        # Without the DK64 ROM the plain rows stay.
        self.assertIn("DrawText(names[ids[i]], lx, y, sel ? kMenuHi : kMenuText, 1);",
                      main)

    def test_scene_runs_only_under_the_start_menu(self):
        self.assertIn("const bool scene_live = Dkc1ModMenuIsLauncher() &&\n"
                      "          Dkc1TitleSceneActive() && Dkc1TitleSceneStep(400);",
                      HOST)

    def test_scene_plays_its_music_at_full_speed(self):
        menu = HOST[HOST.index("const bool scene_live = "):]
        menu = menu[:menu.index("      continue;")]
        # Its audio reaches the device only while it is shown.
        self.assertIn("SceneAudio(scene_live);", menu)
        audio = HOST[HOST.index("static void SceneAudio(bool live) {"):]
        audio = audio[:audio.index("\n}\n")]
        self.assertIn("    RtlAudioSetFastForward(false);\n    PumpAudio();", audio)
        # Audio made while hidden fills the engine ring; trimmed on reshow.
        self.assertIn("if (live && Dkc1TitleSceneTakeReshown()) {\n", audio)
        self.assertIn("RtlAudioSetFastForward(true);\n    ResetAudioTimeline();",
                      audio)
        step = self.SCENE[self.SCENE.index("bool Dkc1TitleSceneStep("):]
        self.assertIn("if (s.hidden) s.reshown = true;", step)
        self.assertIn("SDL_PauseAudioDevice(s_audio_device, 1);", audio)
        # While shown it keeps the game pacer's cadence: no re-anchor and
        # no sleep, which stretched each tick to a frame plus the menu work.
        tail = HOST[HOST.index("      SceneAudio(scene_live);"):]
        tail = tail[:tail.index("      continue;")]
        self.assertIn("if (scene_live) {", tail)
        self.assertIn("FramePacerAdvance(&pacer, FramePacerNow(), 0);", tail)
        shown = tail[tail.index("if (scene_live) {"):tail.index("} else {")]
        self.assertNotIn("s_reanchor_pacer = 1", shown)
        self.assertNotIn("SDL_Delay", shown)
        self.assertNotIn("MenuPace", HOST)

    def test_scene_music_fades_instead_of_cutting(self):
        # Before a level change: a gain the host ramps across each block.
        self.assertIn("float Dkc1TitleSceneAudioGain(void) {", self.SCENE)
        self.assertIn("s_scene_gain = live ? Dkc1TitleSceneAudioGain() : 1.0f;", HOST)
        pump = HOST[HOST.index("static void PumpAudio(void) {"):]
        pump = pump[:pump.index("\n}\n")]
        self.assertIn("(gain_from + (gain_to - gain_from) * (float)f / (float)frames)", pump)
        # On Play or Quit: one block faded to zero, played out before the
        # scene is torn down (the wait must run: SDL_TICKS_PASSED(now, end)).
        stop = HOST[HOST.index("static void StopTitleScene(void) {"):]
        stop = stop[:stop.index("\n}\n")]
        self.assertIn("SceneAudioFadeOut();", stop)
        fade = HOST[HOST.index("static void SceneAudioFadeOut(void) {"):]
        fade = fade[:fade.index("\n}\n")]
        self.assertIn("!SDL_TICKS_PASSED(SDL_GetTicks(), deadline))\n    SDL_Delay(2);", fade)

    def test_misty_mine_is_back_in_the_scene(self):
        # Out while its 16:9 fog was striped; the parallax gap fill fixed it.
        levels = self.SCENE[self.SCENE.index("static const uint16_t kLevels[] = {"):]
        levels = levels[:levels.index("};")]
        self.assertIn("0x0a", levels)


@unittest.skipUnless((ROOT / "Donkey Kong 64 (USA).zip").exists()
                     and shutil.which("cc"), "needs the DK64 ROM and a C compiler")
class Dk64LoaderRunTests(unittest.TestCase):
    def test_loader_accepts_dk64_and_rejects_other_roms(self):
        program = r'''
#define STB_IMAGE_IMPLEMENTATION
#define STBI_NO_LINEAR
#define STBI_NO_HDR
#include "stb_image.h"
#include "dkc1_dk64_assets.h"
#include <stdio.h>
int main(int argc, char **argv) {
  char err[160], found[1024];
  const char *dirs[] = {argv[1]};
  if (argc < 3 || !Dkc1Dk64Find(dirs, 1, found, sizeof found)) return 2;
  if (!Dkc1Dk64Load(found, err, sizeof err)) return 3;
  for (int i = 0; i < kDk64TexCount; i++) {
    const Dkc1Dk64Texture *t = Dkc1Dk64Get(i);
    if (!t || !t->px || t->w <= 0) return 4;
  }
  const char *word = "DONKEY KONG COUNTRY RECOMP OPTIONS 0123456789";
  for (const char *c = word; *c; c++)
    if (*c != ' ' && !Dkc1Dk64FontGlyph(*c)) return 6;
  if (Dkc1Dk64FontGlyph('/')) return 7;
  if (Dkc1Dk64Load(argv[2], err, sizeof err) || Dkc1Dk64Ready()) return 5;
  return 0;
}
'''
        with tempfile.TemporaryDirectory() as tmp:
            src = pathlib.Path(tmp) / "t.c"
            exe = pathlib.Path(tmp) / "t"
            src.write_text(program)
            subprocess.run(
                ["cc", "-O1", "-o", str(exe), str(src), str(RUNNER / "dkc1_dk64_assets.c"),
                 str(ROOT / "snesrecomp/runner/src/sha256.c"), f"-I{RUNNER}",
                 f"-I{ROOT / 'third_party/stb'}", f"-I{ROOT / 'snesrecomp/runner/src'}"],
                check=True)
            result = subprocess.run(
                [str(exe), str(ROOT), str(ROOT / "Donkey Kong Country (USA).sfc")],
                env=dict(os.environ))
            self.assertEqual(result.returncode, 0)


if __name__ == "__main__":
    unittest.main()
