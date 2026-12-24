"""Free menu art (no DK64 ROM), menu page layout and the graphics API selector.

docs/DK64_MENUS.md ("Fallback: free menu art", "Page layout in 16:9 and
4:3") and docs/GRAPHICS_API.md.
"""
import io
import pathlib
import re
import subprocess
import sys
import tempfile
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[1]
RUNNER = ROOT / "runner"
MODS = (RUNNER / "dkc1_mods.c").read_text(encoding="utf-8")
HOST = (RUNNER / "sdl_host.c").read_text(encoding="utf-8")
ART = (RUNNER / "dkc1_menu_art.c").read_text(encoding="utf-8")
DATA = (RUNNER / "dkc1_menu_art_data.h").read_text(encoding="utf-8")


def function(source, signature):
    body = source[source.index(signature):]
    return body[:body.index("\n}\n")]


class FreeMenuArtTests(unittest.TestCase):
    def test_licences_and_sources_are_in_the_repository(self):
        font = ROOT / "third_party" / "fonts" / "freckle-face"
        self.assertTrue((font / "FreckleFace-Regular.ttf").is_file())
        ofl = (font / "OFL.txt").read_text(encoding="utf-8")
        self.assertIn("Reserved Font Name 'Freckle Face'", ofl)
        art = ROOT / "third_party" / "menu-art"
        readme = (art / "README.md").read_text(encoding="utf-8")
        self.assertIn("CC0", readme)
        for name in ("Planks019_1K-JPG_Color.jpg", "WoodFloor043_1K-JPG_Color.jpg"):
            self.assertTrue((art / name).is_file())
            self.assertIn(name, readme)
        notices = (ROOT / "THIRD_PARTY_NOTICES.md").read_text(encoding="utf-8")
        self.assertIn("Slamma menu font", notices)
        # The derived font must not use the Reserved Font Name as its name.
        self.assertIn("the Slamma menu font, a Modified Version of Freckle Face",
                      DATA)

    def test_data_holds_a_glyph_strip_and_the_textures(self):
        self.assertIn("enum { kMenuArtFontHeight = 24 };", DATA)
        glyphs = re.findall(r"\{'(.|\\')', (\d+), (\d+)\},", DATA)
        chars = "".join(c if c != "\\'" else "'" for c, _, _ in glyphs)
        self.assertEqual(chars, "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789,.:!-'?%&/()+")
        for name in ("Wood", "Plank", "Arrow"):
            self.assertIn(f"static const unsigned char kMenuArt{name}Png[", DATA)
            self.assertIn(f"MENU_ART_TEXTURE({name})", DATA)

    def test_glyphs_are_16_bit_with_1_bit_alpha(self):
        try:
            from PIL import Image
        except ImportError:
            self.skipTest("Pillow not installed")
        block = DATA[DATA.index("kMenuArtFontPng["):]
        block = block[block.index("{") + 1:block.index("};")]
        png = bytes(int(v, 16) for v in re.findall(r"0x([0-9a-f]{2})", block))
        strip = Image.open(io.BytesIO(png)).convert("RGBA")
        self.assertEqual(strip.height, 24)
        alphas = {a for _, _, _, a in strip.getdata()}
        self.assertLessEqual(alphas, {0, 255})
        for r, g, b, a in strip.getdata():
            if a:  # RGB555 expanded: the low 3 bits repeat the high bits
                for v in (r, g, b):
                    self.assertEqual(v & 7, v >> 5)

    def test_build_is_reproducible(self):
        try:
            import PIL  # noqa: F401
        except ImportError:
            self.skipTest("Pillow not installed")
        with tempfile.TemporaryDirectory() as tmp:
            out = pathlib.Path(tmp) / "art.h"
            subprocess.run([sys.executable, str(ROOT / "tools" / "build_menu_art.py"),
                            str(out)], check=True, capture_output=True)
            self.assertEqual(out.read_text(encoding="utf-8"), DATA)

    def test_menus_prefer_dk64_then_the_free_set(self):
        self.assertIn("const Dkc1Dk64Texture *t = Dkc1Dk64Get(id);\n"
                      "  return t ? t : Dkc1MenuArtGet(id);", MODS)
        self.assertIn("return Dkc1Dk64Ready() ? Dkc1Dk64FontGlyph(c) : "
                      "Dkc1MenuArtGlyph(c);", MODS)
        usable = function(MODS, "static bool DkTextUsable(const char *text) {")
        self.assertNotIn("Dkc1Dk64Ready", usable)
        for use in ("MenuTex(kDk64TexPlank)", "MenuTex(kDk64TexWood)",
                    "MenuTex(kDk64TexArrowFirst"):
            self.assertIn(use, MODS)
        self.assertIn('getenv("DKC1_MENU_ART")', ART)
        self.assertIn("runner/dkc1_menu_art.c",
                      (ROOT / "CMakeLists.txt").read_text(encoding="utf-8"))


class MenuLayoutTests(unittest.TestCase):
    def test_player_line_never_covers_the_heading(self):
        page = function(MODS, "static void DrawRaPage(void) {")
        self.assertIn("if (heading_w + 10 + uw <= max_width) {", page)
        self.assertIn("line[FitText(line, max_width)] = 0;", page)
        self.assertNotIn("max_width - 110", page)

    def test_long_texts_take_the_lines_they_need(self):
        self.assertIn("static int WrapText(const char *text, int x, int y, "
                      "int max_width,", MODS)
        online = function(MODS, "static void DrawOnlinePage(void) {")
        self.assertIn('"by everyone in the game.", tx + 10, y, max_width - 10, 3, '
                      'kMenuDim);', online)
        # The Mods description steps through its lines (ScrollingAndSlidingTests).
        self.assertIn("static void WrapTextPaged(", MODS)


class ScrollingAndSlidingTests(unittest.TestCase):
    def test_mods_list_leaves_room_for_the_description_and_scrolls(self):
        self.assertIn("const int fy = y0 + panel_h - 20 - kAboutLines * kDkc1ModFontHeight;",
                      MODS)
        self.assertIn("const int list_rows = (fy - 6 - y) / kRowH", MODS)
        self.assertIn("const bool bar = s_mod_count > list_rows;", MODS)
        self.assertIn("DrawMarquee(label, lx, y, tx + list_w - lx, color, sel, s_mods, i);",
                      MODS)
        self.assertIn("WrapTextPaged(about, tx, fy, max_width, kAboutLines,", MODS)

    def test_sliding_text_stays_inside_its_column(self):
        blend = function(MODS, "static void BlendPixel(int x, int y, uint32_t color) {")
        self.assertIn("if (x < s_clip_x0 || x >= s_clip_x1) return;", blend)
        at = function(MODS, "static void DrawMarqueeAt(const char *text, int x, int y, int width,")
        self.assertIn("s_clip_x0 = x;\n  s_clip_x1 = x + width;", at)
        self.assertIn("s_clip_x0 = x0;\n  s_clip_x1 = x1;", at)

    def test_achievement_title_and_description_slide_in_turn(self):
        page = function(MODS, "static void DrawRaPage(void) {")
        self.assertIn("if (t < (long)title_cycle) t_title = t;\n"
                      "          else t_about = t - (long)title_cycle;", page)
        self.assertNotIn("line[FitText(line, text_w)] = 0;", page)


class ResetGameTests(unittest.TestCase):
    def test_in_game_menu_offers_reset_with_a_confirmation(self):
        self.assertIn("if (s_config.reset_game) ids[n++] = kMainReset;", MODS)
        self.assertIn("if (was_armed) s_config.reset_game();\n"
                      "      else s_menu.reset_armed = true;", MODS)
        self.assertIn('"Reset Game? A again: yes"', MODS)
        self.assertIn("mods.reset_game = ResetFromMenu;", HOST)

    def test_menu_name_tables_are_keyed_by_entry(self):
        # Adding kMainReset once shifted positional tables: the start menu
        # read a NULL name for Quit and crashed on every launch.
        for table in re.findall(r"const char \*(?:names|dk)\[kMainCount\] = \{(.*?)\};",
                                MODS, re.S):
            self.assertIn("[kMainQuit] =", table)
            self.assertNotRegex(table.split("=", 1)[0], r'"')
        self.assertIn('if (!dk[i]) dk[i] = "";', MODS)

    def test_menu_reset_runs_outside_menu_input_and_keeps_saves(self):
        loop = HOST[HOST.index("  while (s_running) {"):]
        self.assertTrue(loop.startswith("  while (s_running) {\n    if (s_reset_requested) {"))
        now = function(HOST, "static void ResetGameNow(void) {")
        self.assertIn("memcpy(saves, g_sram, save_size);", now)
        self.assertIn("RtlReset(1);", now)
        self.assertIn("memcpy(g_sram, saves, save_size);", now)
        self.assertNotIn("ConfirmReset", now)


class GraphicsApiTests(unittest.TestCase):
    def test_saved_numbers_keep_their_order(self):
        header = (RUNNER / "desktop_graphics.h").read_text(encoding="utf-8")
        self.assertIn("enum { kDkc1ApiAuto, kDkc1ApiOpenGl33, kDkc1ApiDirect3D11, "
                      "kDkc1ApiDirect3D12,\n       kDkc1ApiDirect3D9, kDkc1ApiOpenGl21, "
                      "kDkc1ApiOpenGles2, kDkc1ApiMetal,\n       kDkc1ApiSoftware, "
                      "kDkc1ApiCount };", header)
        for platform in ("linux_platform.c", "macos_pause_menu.m"):
            self.assertIn("graphics_api", (RUNNER / platform).read_text(encoding="utf-8"))
        win = (RUNNER / "windows_platform.c").read_text(encoding="utf-8")
        self.assertIn('"Auto|OpenGL 3.3|Direct3D 11|Direct3D 12|Direct3D 9|'
                      'OpenGL 2.1|-|-|Software"', win)

    def test_sdl_driver_names(self):
        for api, driver in (("Direct3D11", "direct3d11"), ("Direct3D12", "direct3d12"),
                            ("Direct3D9", "direct3d"), ("OpenGl21", "opengl"),
                            ("OpenGles2", "opengles2"), ("Metal", "metal"),
                            ("Software", "software")):
            self.assertRegex(HOST, rf'\[kDkc1Api{api}\] = \{{"[^"]+", "{driver}",')

    def test_no_api_choice_can_stop_the_game_from_opening(self):
        init = function(HOST, "static bool InitVideo(void) {")
        # Windows no longer returns the OpenGL 3.3 result directly.
        self.assertNotIn("return s_gl_presenter;", init)
        self.assertIn('fprintf(stderr, "[video] %s is not available here; using auto\\n"',
                      init)
        self.assertIn('s_renderer = CreateSdlRenderer("software", '
                      'SDL_RENDERER_SOFTWARE);', init)
        self.assertIn('"direct3d11", "direct3d", "opengl",', init)

    def test_menu_offers_only_what_this_machine_has(self):
        self.assertIn('"Graphics API (restart)", s_api_choices};', HOST)
        self.assertIn("if (!ApiAvailable(api)) continue;", HOST)
        self.assertIn("if (api == kDkc1ApiOpenGles2) return false;", HOST)


if __name__ == "__main__":
    unittest.main()
