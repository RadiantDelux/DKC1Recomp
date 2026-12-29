import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


class AppIconTests(unittest.TestCase):
    def test_mobile_builds_draw_the_icon_from_the_rom(self):
        for script in ("build_ios_linux.sh", "build_android_linux.sh"):
            text = (ROOT / script).read_text(encoding="utf-8")
            self.assertIn("tools/build_app_icon.py", text, script)
            self.assertIn('DKC1_ICON_ROM', text, script)
            self.assertIn("assets/ios/Assets.xcassets/AppIcon.appiconset/AppIcon.png", text, script)

    def test_android_uses_an_adaptive_icon(self):
        text = (ROOT / "build_android_linux.sh").read_text(encoding="utf-8")
        self.assertIn("mipmap-anydpi-v26", text)
        self.assertIn("ic_launcher_background", text)

    def test_the_rom_icon_stays_out_of_the_repository(self):
        tool = (ROOT / "tools" / "build_app_icon.py").read_text(encoding="utf-8")
        self.assertIn("ROM_SHA256", tool)
        self.assertIn("build/app-icon", tool)
        self.assertIn("build/", (ROOT / ".gitignore").read_text(encoding="utf-8").splitlines())


if __name__ == "__main__":
    unittest.main()
