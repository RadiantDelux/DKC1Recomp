"""SNES touch controls: finger handling, layout and embedded pictures."""
from pathlib import Path
import subprocess
import tempfile
import unittest
from c_build import compile_model

ROOT = Path(__file__).resolve().parents[1]


class TouchControlsTests(unittest.TestCase):
    def test_fingers_buttons_and_pictures(self):
        with tempfile.TemporaryDirectory() as directory:
            executable = Path(directory) / "touch-controls"
            compile_model([ROOT / "tests/test_touch_controls.c",
                           ROOT / "runner/dkc1_touch.c",
                           ROOT / "runner/dkc1_touch_art.c",
                           ROOT / "runner/ios/ios_touch_button.c"],
                          [ROOT / "runner"], executable)
            result = subprocess.run([str(executable)], capture_output=True, text=True)
            self.assertEqual(result.returncode, 0, result.stderr)

    def test_host_wiring(self):
        host = (ROOT / "runner/sdl_host.c").read_text()
        for needle in ("case SDL_FINGERDOWN:", "Dkc1TouchButtons() & 0xFFF",
                       "Dkc1TouchTakeMenu()", "Dkc1TouchOtherInput()",
                       "Dkc1WindowsGraphicsSetTouch(", "DrawTouchRenderer();",
                       '"Touch controls", "Auto|On|Off"', "DKC1_TOUCH_MOUSE",
                       "DKC1_TOUCH_TEST"):
            self.assertIn(needle, host)
        cmake = (ROOT / "CMakeLists.txt").read_text()
        self.assertEqual(cmake.count("${DKC1_TOUCH_SOURCES}"), 3)
        for path in ("runner/linux_platform.c", "runner/windows_platform.c"):
            text = (ROOT / path).read_text()
            self.assertIn("touch_controls", text)
            self.assertIn("touch_opacity", text)
        ios = (ROOT / "cmake/ios.cmake").read_text()
        for needle in ("runner/sdl_host.c", "${DKC1_TOUCH_SOURCES}", "DKC1_IOS=1",
                       "SDL2::SDL2main", "LUA_USE_IOS",
                       "runner/ios/ios_file_picker.m", "UniformTypeIdentifiers",
                       "DKC1_IOS_LINKED_SDK_VERSION"):
            self.assertIn(needle, ios)
        self.assertIn("Dkc1TouchShow();", host)
        picker = (ROOT / "runner/ios/ios_file_picker.m").read_text()
        self.assertIn("initForOpeningContentTypes:", picker)
        platform = (ROOT / "runner/linux_platform.c").read_text()
        self.assertIn("#define MobilePickFile Dkc1IosPickFile", platform)
        self.assertIn("MobilePickFile(dir)", platform)
        self.assertIn("UIFileSharingEnabled",
                      (ROOT / "assets/ios/Info.plist.in").read_text())
        notices = (ROOT / "THIRD_PARTY_NOTICES.md").read_text()
        self.assertIn("PocketArch", notices)

    def test_phones_stay_fullscreen_with_the_gl_presenter(self):
        host = (ROOT / "runner/sdl_host.c").read_text()
        # Applying Options never leaves full screen on a phone, and the
        # window rows are hidden there.
        self.assertIn("next.fullscreen=1; /* a phone has no windowed mode */", host)
        self.assertIn("s_setting_items[kSetFullscreen].category = kDkc1SettingCategoryCount;", host)
        self.assertIn("#if defined(_WIN32) || defined(__linux__) || defined(DKC1_IOS)\n"
                      "#define DKC1_GL_PRESENTER 1", host)
        self.assertIn("SDL_GL_CONTEXT_PROFILE_ES", host)
        # Applying Options keeps a phone's automatic width (it was clamped to 16:9).
        # Phones offer 4:3, 16:9 and a fixed 19.5:9 (424 columns).
        self.assertIn('"Aspect ratio", "4:3|16:9|19.5:9"', host)
        self.assertIn("enum { kDkc1Mobile195x9Width = 424 };", host)
        self.assertIn("s->aspect = 3; /* phones start at 19.5:9", (ROOT / "runner/desktop_graphics.c").read_text())
        self.assertIn("s->aspect=Clamp(s->aspect,0,3);", (ROOT / "runner/desktop_graphics.c").read_text())
        # No graphics API row on a phone, and an old saved choice is ignored.
        self.assertIn("s_setting_items[kSetApi].category = kDkc1SettingCategoryCount;", host)
        self.assertIn("return kDkc1ApiAuto; /* an older saved choice must not stick on a phone */", host)
        graphics = (ROOT / "runner/windows_graphics.c").read_text()
        for needle in ("#version 300 es", "GL_TEXTURE_SWIZZLE_R", "GL_EXT_color_buffer_half_float",
                       "info.info.uikit.framebuffer", "v_uv.y=1.0-v_uv.y"):
            self.assertIn(needle, graphics)
        for path in ("cmake/ios.cmake", "cmake/android.cmake"):
            self.assertIn("runner/windows_graphics.c", (ROOT / path).read_text())

    def test_android_app(self):
        cmake = (ROOT / "CMakeLists.txt").read_text()
        self.assertIn("include(cmake/android.cmake)", cmake)
        android = (ROOT / "cmake/android.cmake").read_text()
        for needle in ("add_library(main SHARED", "DKC1_ANDROID=1", "${DKC1_TOUCH_SOURCES}",
                       "runner/android/android_bridge.c", "-Wl,--whole-archive SDL2::SDL2-static",
                       "max-page-size=16384", "c++_static"):
            self.assertIn(needle, android)
        activity = (ROOT / "android/java/com/flat2vr/dkc1recomp/DKC1Activity.java").read_text()
        for needle in ("extends SDLActivity", "ACTION_OPEN_DOCUMENT", "public String pickRom(String dir)",
                       "public int[] safeInsets()", "return new String[] { \"main\" };"):
            self.assertIn(needle, activity)
        bridge = (ROOT / "runner/android/android_bridge.c").read_text()
        self.assertIn('"pickRom", "(Ljava/lang/String;)Ljava/lang/String;"', bridge)
        self.assertIn('"safeInsets", "()[I"', bridge)
        manifest = (ROOT / "android/AndroidManifest.xml").read_text()
        for needle in ('android:name=".DKC1Activity"', "sensorLandscape",
                       "android.permission.INTERNET", 'android:extractNativeLibs="false"'):
            self.assertIn(needle, manifest)
        script = (ROOT / "build_android_linux.sh").read_text()
        for needle in ("zipalign\" -f -P 16 4", "apksigner\" sign", "git -C \"$repo_dir\" ls-files"):
            self.assertIn(needle, script)


if __name__ == "__main__":
    unittest.main()
