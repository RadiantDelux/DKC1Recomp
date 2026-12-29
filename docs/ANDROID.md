# Android build

The Android app is the same SDL host as the Linux, Windows and iOS builds
(`runner/sdl_host.c`), built as `libmain.so` for SDL's Java activity
(`cmake/android.cmake`). SDL2 is linked statically into it. It has the start
menu, Options, Lua mods, game modes, online play and the SNES touch pad
([touch controls](TOUCH_CONTROLS.md)).

- **Graphics.** The OpenGL presenter (`runner/windows_graphics.c`) runs on
  OpenGL ES 3.0, so the CRT, CRT-Lottes, CRT-Hyllian and reconstruct filters
  work. On a device without ES 3.0, SDL's OpenGL ES 2 renderer presents
  without them.
- **Screen.** Always full screen and landscape (`sensorLandscape`). The
  Graphics options have no window scale, full screen or graphics API rows.
  "Aspect ratio" offers 4:3, 16:9 (398x224) and 19.5:9 (424x224, the
  default); 20:9 phones show thin bars at the sides of 19.5:9.
- **Requirements.** Android 7.0 (API 24) or later; arm64-v8a phones and
  x86_64 (emulators, Waydroid, Chromebooks). The libraries are aligned for
  16 KB pages.

Not in it yet: RetroAchievements (needs libcurl) and an MSU-1 folder picker.

## Building on Linux

No Gradle and no Android Studio: CMake and the NDK build the native library,
`javac` and `d8` compile SDL's Java classes (from the same SDL checkout) and
`android/java/.../DKC1Activity.java`, `aapt2` links the manifest and icons,
then `zipalign` and `apksigner` finish the APK.

1. Install the SDK pieces (once). With Google's command-line tools in
   `build/android-sdk/cmdline-tools/latest`:

```bash
build/android-sdk/cmdline-tools/latest/bin/sdkmanager --sdk_root="$PWD/build/android-sdk" "platforms;android-37.0" "build-tools;37.0.0" "ndk;29.0.14206865" "platform-tools"
```

   Any recent platform, build-tools and NDK work; `ANDROID_HOME` and
   `ANDROID_NDK_HOME` point the script at another installation.
2. Build (also needs a JDK 17 or newer, Python 3 with Pillow, and zip):

```bash
bash build_android_linux.sh
```

Output: `build/DKC1Recomp-android.apk`, for arm64-v8a and x86_64
(`DKC1_ANDROID_ABIS="arm64-v8a"` builds one). It is signed with a local
debug key, `build/android-debug.keystore`, made on first use; keep that file
to install updates over an earlier APK. The APK carries only the mods the
repository ships, plus the licences. It holds no ROM and no saves.

**App icon.** `build_android_linux.sh` (like the iOS script) draws the icon from the ROM with
`tools/build_app_icon.py`: Donkey Kong beating his chest on the Jungle
Hijinxs path as an adaptive icon, so launchers fill their shape with it (the background is a frame the Linux headless runner renders).
It needs `Donkey Kong Country (USA).sfc` in the repository root (or
`DKC1_ICON_ROM=/path/to/rom`) and `build/linux/dkc1_snesrecomp_headless`
(or `DKC1_ICON_HEADLESS`). The result goes to `build/app-icon/`, which is
never committed, because the art is Nintendo's. Without them, or with
`DKC1_ICON_ROM=0`, the committed fallback in `assets/ios` is used.

## Using the app

- **ROM.** On first launch the app offers "Choose ROM", which opens the
  system document picker (Storage Access Framework, `ACTION_OPEN_DOCUMENT`).
  The picked file is copied into the app's folder, so this happens once; a
  file that fails the checksum shows the reason and the picker can be opened
  again. A verified `.sfc`/`.smc` already in the app's folder is used without
  asking.
- **Storage.** Saves, settings (`linux.ini`), the ROM copy and the player's
  mods live in the app's external files folder,
  `Android/data/com.flat2vr.dkc1recomp/files` (reachable over USB), or its
  internal folder when there is no external storage. The mods in the APK are
  extracted to the internal folder at each install or update.
- **Controls.** The touch pad shows from the start; a game controller hides
  it while it plays (Touch controls: Auto). **Back** opens the menu, and goes
  back inside it.

## Code

| Piece | Role |
| --- | --- |
| `cmake/android.cmake` | `libmain.so`: the host, SDL2 (static), Lua, the GLES presenter. |
| `android/AndroidManifest.xml` | Package `com.flat2vr.dkc1recomp`, landscape activity, internet and vibration. |
| `android/java/com/flat2vr/dkc1recomp/DKC1Activity.java` | SDL's activity plus the ROM picker, cutout insets and mod extraction. |
| `runner/android/android_bridge.c` | JNI calls from the host into the activity. |
| `build_android_linux.sh` | Native builds per ABI, dex, resources, assets, alignment, signing. |

## Validated scope

Built on Linux with NDK 29 and platform 37 for arm64-v8a and x86_64. On
Waydroid (LineageOS 20, x86_64, Mesa) with a verified ROM in the app folder:
the app starts full screen in landscape on the OpenGL ES presenter with the
right colours; touch START reaches the game, MENU opens the menu with the
eight bundled mods, A and B drive it, and switching Display between
CRT-Lottes and CRT-Hyllian applies at once and keeps the full screen. Taps
of a few milliseconds (`adb shell input tap`) press buttons. A physical
arm64 phone, audio, controllers, the ROM picker flow and online play have
not been checked yet.
