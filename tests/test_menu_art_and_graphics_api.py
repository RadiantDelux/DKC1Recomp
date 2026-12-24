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
        self.assertIn("const bool bar = s_list_count > list_rows;", MODS)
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



DSP = (ROOT / "snesrecomp" / "runner" / "src" / "snes" / "dsp.c").read_text(encoding="utf-8")
DSP_H = (ROOT / "snesrecomp" / "runner" / "src" / "snes" / "dsp.h").read_text(encoding="utf-8")
SPC = ROOT / "reference" / "disassembly" / "DKC1" / "SPC700" / "SPC700_Engine_DKC1.asm"
GFX = (RUNNER / "desktop_graphics.c").read_text(encoding="utf-8")
PLATFORMS = {name: (RUNNER / name).read_text(encoding="utf-8")
             for name in ("linux_platform.c", "windows_platform.c", "macos_pause_menu.m")}


class OnlineGameModeTests(unittest.TestCase):
    def test_header_marks_game_modes_and_golden_banana_is_one(self):
        self.assertIn('m->game_mode = strstr(clean, "game mode") != NULL;', MODS)
        golden = (ROOT / "game_modes" / "dkc-golden" / "main.lua").read_text(encoding="utf-8")
        self.assertIn("-- online: game mode", golden.splitlines()[:20])

    def test_golden_banana_is_built_in_not_a_folder_mod(self):
        self.assertFalse((ROOT / "mods" / "dkc-golden" / "main.lua").exists())
        cmake = (ROOT / "CMakeLists.txt").read_text(encoding="utf-8")
        self.assertIn("cmake/embed_game_modes.cmake", cmake)
        self.assertIn("dkc1_game_modes.h", cmake)
        # A removed mode file must rebuild the header: the file list is a dependency.
        self.assertIn("file(CONFIGURE OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/dkc1_game_modes.list", cmake)
        self.assertIn("DEPENDS cmake/embed_game_modes.cmake ${CMAKE_CURRENT_BINARY_DIR}/dkc1_game_modes.list", cmake)
        self.assertIn('#include "dkc1_game_modes.h"', MODS)
        self.assertIn("if (IsGameModeId(id)) continue;", MODS)
        load = function(MODS, "static bool ModLoad(Mod *m) {")
        self.assertIn("luaL_loadbufferx(L, m->builtin, m->builtin_size", load)
        self.assertIn("!s_mods[i].builtin", function(MODS, "static void SaveEnabledList(void) {"))

    def test_embed_script_writes_every_mode_file(self):
        with tempfile.TemporaryDirectory() as tmp:
            src = pathlib.Path(tmp) / "modes"
            (src / "demo").mkdir(parents=True)
            (src / "demo" / "main.lua").write_bytes(b"-- name: Demo\nprint(1)\n")
            (src / "no-main").mkdir()
            out = pathlib.Path(tmp) / "modes.h"
            subprocess.run(["cmake", f"-DSRC={src}", f"-DOUT={out}", "-P",
                            str(ROOT / "cmake" / "embed_game_modes.cmake")], check=True)
            header = out.read_text(encoding="utf-8")
        self.assertIn('{"demo", "main.lua", kGameModeFile0, 23}', header)
        self.assertIn("kGameModeFileCount = 1", header)
        self.assertNotIn("no-main", header)

    def test_mods_page_lists_only_folder_mods(self):
        page = MODS[MODS.index('    DrawHeading("MODS", tx, y, 20, 2);'):]
        page = page[:page.index("const Mod *m = &s_mods[cur];")]
        self.assertNotIn("s_mod_count", page)
        self.assertIn("s_list_count", page)
        self.assertIn(": s_menu.page == kPageMods ? s_list_count", MODS)

    def test_choosing_a_mode_switches_and_joiners_follow_free_play(self):
        use = function(MODS, "static void UseGameMode(Mod *want) {")
        self.assertIn("s_mods[i].game_mode && s_mods[i].enabled && &s_mods[i] != want", use)
        step = function(MODS, "static void OnlineStepMode(int step) {")
        self.assertIn("if (Dkc1NetGetMode() == kDkc1NetOff) UseGameMode(OnlineModeMod());", step)
        self.assertIn("NetAnnounceMode(); /* free play too", MODS)

    def test_golden_banana_comes_from_the_rom_giant_banana(self):
        ghost = (RUNNER / "dkc1_ghost.c").read_text(encoding="utf-8")
        self.assertIn("kGiantBananaPose = 0x33c0c6", ghost)
        self.assertIn("kGiantBananaPalette = 0x3c885a", ghost)
        self.assertIn('!strcmp(name, "golden_banana.png")', MODS)
        self.assertIn("Dkc1GoldenBananaSheet(&px, &w, &h)", MODS)
        lua = (ROOT / "game_modes" / "dkc-golden" / "main.lua").read_text(encoding="utf-8")
        self.assertIn("SPIN_N = (hud.image_size(SPIN)) // 8", lua)
        self.assertFalse(list((ROOT / "game_modes").glob("*/*.png")))
        asm = ROOT / "reference" / "disassembly" / "DKC1" / "Routine_Macros_DKC1.asm"
        if not asm.is_file():
            self.skipTest("reference disassembly not present")
        text = asm.read_text(encoding="utf-8", errors="replace")
        pose = text[text.index("DATA_F3C0C6:"):]
        self.assertIn("GFX_GiantBanana_Pose.bin", pose[:400])
        script = text[text.index("!Define_DKC1_NorSpr74_GiantBanana)"):]
        self.assertIn("%DKC1_SSS_Op88(DATA_BC885A)", script[:500])

    def test_mode_line_is_hidden_and_only_taken_from_the_host(self):
        self.assertIn('static const char kModeLine[] = "#mode:";', MODS)
        chat = MODS[MODS.index("strncmp(e.text, kModeLine"):]
        chat = chat[:chat.index("break;")]
        self.assertIn("e.player == 0", chat)
        self.assertIn("NetReceiveMode", chat)

    def test_join_without_address_uses_the_game_mode_server(self):
        self.assertIn('else if (strcmp(p, "server") == 0)', MODS)
        self.assertIn(": game && game->server[0] ? game->server : \"\";", MODS)
        self.assertIn("Dkc1NetJoin(address, s_net_name", MODS)
        golden = (ROOT / "game_modes" / "dkc-golden" / "main.lua").read_text(encoding="utf-8")
        header = golden.splitlines()[:10]
        self.assertIn("-- server: 206.189.184.207", header)
        # /gb join without an address goes to the same server.
        self.assertIn('(nick == "dreamcast") and "206.189.184.207"', golden)

    def test_receiving_needs_a_local_game_mode_mod(self):
        body = function(MODS, "static void NetReceiveMode(")
        self.assertIn("m->game_mode", body)
        self.assertIn("which this game does not have", body)
        self.assertIn("UseGameMode(NULL);", body)

    def test_joiners_hear_the_mode_and_lua_can_read_it(self):
        self.assertIn('{"mode", L_NetMode}', MODS)
        self.assertIn("kOnlineMode", MODS)

    def test_art_mods_stay_out_of_git(self):
        ignore = (ROOT / ".gitignore").read_text(encoding="utf-8")
        self.assertIn("golden_banana.png", ignore)


class MessageStyleTests(unittest.TestCase):
    def test_tiny_font_covers_printable_ascii(self):
        table = MODS[MODS.index("static const uint8_t kTinyFont[95][5] = {"):]
        table = table[:table.index("};")]
        self.assertEqual(len(re.findall(r"\{0x[0-9a-f]+(?:, 0x[0-9a-f]+){4}\}", table)), 95)

    def test_styles_normal_compact_off(self):
        body = function(MODS, "static void DrawNotes(void) {")
        self.assertIn("if (s_message_style == 2) return;", body)
        self.assertIn("DrawNotesCompact();", body)
        self.assertIn('"On-screen messages", "Normal|Compact|Off"', HOST)
        self.assertIn("Dkc1ModsSetMessageStyle(s_graphics.messages);", HOST)
        self.assertIn("s->messages=Clamp(s->messages,0,2);", GFX)
        for name, text in PLATFORMS.items():
            self.assertIn("messages", text, name)


class VoiceVolumeTests(unittest.TestCase):
    def test_both_full_keeps_the_dsp_path_untouched(self):
        body = function(HOST, "static void ApplyVoiceVolumes(void) {")
        self.assertIn("if (music >= 100 && sfx >= 100)", body)
        self.assertIn("dsp_setVoiceClassGain(g_snes->apu->dsp, -1, 256, 256);", body)
        sample = function(DSP, "static inline int dsp_voiceSample(")
        self.assertIn("if (dsp->voice_class_adr < 0) return s;", sample)
        self.assertIn("dsp->voice_class_adr = -1;", function(DSP, "Dsp* dsp_init("))

    def test_gain_fields_stay_outside_save_states(self):
        struct = DSP_H[DSP_H.index("struct Dsp {"):]
        self.assertLess(struct.index("voice_class_gain"), struct.index("uint8_t ram[0x80];"))
        self.assertIn("sizeof(Dsp) - offsetof(Dsp, ram)", DSP)

    def test_dry_mix_and_echo_input_both_use_the_gain(self):
        self.assertEqual(DSP.count("const int s = dsp_voiceSample(dsp, i);"), 2)

    def test_flag_address_is_the_drivers_effect_voice_table(self):
        self.assertIn("kDkcSfxVoiceFlags = 0x01A0", HOST)
        if not SPC.is_file():
            self.skipTest("reference disassembly not present")
        asm = SPC.read_text(encoding="utf-8", errors="replace")
        start = asm[asm.index("CODE_1173:"):]
        self.assertIn("MOV $01A0+x, A", start[:start.index("MOV $F2, #$3D")])
        end = asm[asm.index("CODE_0A69:"):]
        end = end[:end.index("CODE_0AB2:")]
        self.assertIn("MOV $01A0+x, A", end)

    def test_settings_are_saved_everywhere(self):
        self.assertIn(".music_volume=100, .sfx_volume=100", GFX)
        for name, text in PLATFORMS.items():
            self.assertIn("music_volume", text, name)
            self.assertIn("sfx_volume", text, name)


if __name__ == "__main__":
    unittest.main()
