#!/usr/bin/env bash
# Builds the Android app (the SDL host as libmain.so, cmake/android.cmake) and
# packs a signed APK without Gradle: CMake + the NDK for the native library,
# javac + d8 for SDL's Java classes and DKC1Activity, aapt2 for the manifest
# and icons, zipalign and apksigner. See docs/ANDROID.md.
#
#   bash build_android_linux.sh        # SDK in build/android-sdk or $ANDROID_HOME
#   DKC1_ANDROID_ABIS="arm64-v8a" bash build_android_linux.sh
#
# Output: build/DKC1Recomp-android.apk, signed with a local debug key
# (build/android-debug.keystore, made on first use).
set -euo pipefail

repo_dir="$(cd "$(dirname "$0")" && pwd)"
build_root="${DKC1_BUILD_DIR:-$repo_dir/build/android}"
sdk="${ANDROID_HOME:-${ANDROID_SDK_ROOT:-$repo_dir/build/android-sdk}}"
[[ -d "$sdk/platforms" ]] || { echo "No Android SDK at $sdk (set ANDROID_HOME)." >&2; exit 2; }
ndk="${ANDROID_NDK_HOME:-$(ls -d "$sdk"/ndk/* 2>/dev/null | sort -V | tail -n 1)}"
[[ -f "$ndk/build/cmake/android.toolchain.cmake" ]] || { echo "No NDK under $sdk/ndk." >&2; exit 2; }
build_tools="$(ls -d "$sdk"/build-tools/* | sort -V | tail -n 1)"
platform="$(ls -d "$sdk"/platforms/android-* | sort -V | tail -n 1)"
android_jar="$platform/android.jar"
abis="${DKC1_ANDROID_ABIS:-arm64-v8a x86_64}"
min_sdk=24
target_sdk=35
echo "SDK: $sdk"
echo "NDK: $ndk"
echo "build-tools: $build_tools, platform: $platform, ABIs: $abis"

for tool in cmake ninja javac keytool python3 zip unzip; do
    command -v "$tool" >/dev/null || { echo "missing tool: $tool" >&2; exit 2; }
done
if ! compgen -G "$repo_dir/generated/snesrecomp/*.c" >/dev/null; then
    rom="${1:-${DKC1_ROM:-}}"
    if [[ -z "$rom" ]]; then echo "Private generated sources are missing; pass the supported ROM." >&2; exit 2; fi
    python3 "$repo_dir/scripts/generate_snesrecomp.py" --rom "$rom"
fi

version="$(sed -n 's/^project(dkc1_port.*VERSION \([0-9.]*\).*/\1/p' "$repo_dir/CMakeLists.txt" | head -n 1)"
[[ -n "$version" ]] || version="$(grep -A3 '^project(dkc1_port' "$repo_dir/CMakeLists.txt" | sed -n 's/.*VERSION \([0-9.]*\).*/\1/p' | head -n 1)"
[[ -n "$version" ]] || version="0.0.0"
IFS=. read -r v_major v_minor v_patch <<<"$version"
version_code=$(( ${v_major:-0} * 10000 + ${v_minor:-0} * 100 + ${v_patch:-0} ))
echo "version: $version ($version_code)"

# ---- Native library per ABI ------------------------------------------------
for abi in $abis; do
    cmake -S "$repo_dir" -B "$build_root/$abi" -G Ninja \
        -DCMAKE_TOOLCHAIN_FILE="$ndk/build/cmake/android.toolchain.cmake" \
        -DANDROID_ABI="$abi" -DANDROID_PLATFORM="android-$min_sdk" \
        -DANDROID_STL=c++_static -DCMAKE_BUILD_TYPE=Release \
        -DDKC1_RETROACHIEVEMENTS=OFF \
        -DCMAKE_POLICY_DEFAULT_CMP0177=NEW
    cmake --build "$build_root/$abi" --target main --parallel "${DKC1_BUILD_JOBS:-16}"
done
first_abi="${abis%% *}"
sdl_src="$(cat "$build_root/$first_abi/sdl2_source_dir.txt")"

stage="$(mktemp -d "$build_root/apk.XXXXXX")"
trap 'rm -r -- "$stage"' EXIT

# ---- Java: SDL's classes and DKC1Activity -> classes.dex -------------------
mkdir -p "$stage/classes" "$stage/dex"
find "$sdl_src/android-project/app/src/main/java" "$repo_dir/android/java" -name '*.java' >"$stage/java.txt"
javac -nowarn -Xlint:-options --release 11 -encoding UTF-8 \
    -classpath "$android_jar" -d "$stage/classes" @"$stage/java.txt"
"$build_tools/d8" --release --min-api "$min_sdk" --lib "$android_jar" \
    --output "$stage/dex" $(find "$stage/classes" -name '*.class')

# ---- Resources: launcher icons ---------------------------------------------
mkdir -p "$stage/res"
# The icon is Donkey Kong on a Jungle Hijinxs background, both from the ROM
# (tools/build_app_icon.py; never committed). Without the ROM or a Linux
# headless runner, or with DKC1_ICON_ROM=0, the committed fallback is used.
icon_src="$repo_dir/assets/ios/Assets.xcassets/AppIcon.appiconset/AppIcon.png"
icon_rom="${DKC1_ICON_ROM:-$repo_dir/Donkey Kong Country (USA).sfc}"
icon_headless="${DKC1_ICON_HEADLESS:-$repo_dir/build/linux/dkc1_snesrecomp_headless}"
icon_out="$repo_dir/build/app-icon/AppIcon.png"
icon_adaptive="$repo_dir/build/app-icon/AdaptiveIcon.png"
if [ "$icon_rom" != 0 ] && [ -f "$icon_rom" ] && [ -x "$icon_headless" ]; then
  if [ -f "$icon_adaptive" ] && [ "$icon_out" -nt "$repo_dir/tools/build_app_icon.py" ] ||
     python3 -I "$repo_dir/tools/build_app_icon.py" --rom "$icon_rom" \
       --headless "$icon_headless" --out "$icon_out" --adaptive "$icon_adaptive"; then
    icon_src="$icon_out"
  fi
fi
[ "$icon_src" = "$icon_out" ] || echo "app icon: using the fallback (no ROM or headless runner)"
# Android 8+ masks launcher icons to the device's shape: an adaptive icon
# whose 108 dp layer is the wider picture (its 72 dp middle is the square
# icon), so the launcher does not shrink a square into a white circle.
[ "$icon_src" = "$icon_out" ] && icon_layer="$icon_adaptive" || icon_layer="$icon_src"
python3 -I - "$icon_src" "$icon_layer" "$stage/res" <<'PY'
import os, sys
from PIL import Image
source, layer_source, res = sys.argv[1], sys.argv[2], sys.argv[3]
icon = Image.open(source).convert("RGB")
layer = Image.open(layer_source).convert("RGB")
for density, size in (("mdpi", 48), ("hdpi", 72), ("xhdpi", 96), ("xxhdpi", 144), ("xxxhdpi", 192)):
    folder = os.path.join(res, f"mipmap-{density}")
    os.makedirs(folder, exist_ok=True)
    icon.resize((size, size), Image.LANCZOS).save(os.path.join(folder, "ic_launcher.png"))
    big = size * 108 // 48
    layer.resize((big, big), Image.LANCZOS).save(os.path.join(folder, "ic_launcher_background.png"))
os.makedirs(os.path.join(res, "mipmap-anydpi-v26"), exist_ok=True)
with open(os.path.join(res, "mipmap-anydpi-v26", "ic_launcher.xml"), "w") as f:
    f.write('<?xml version="1.0" encoding="utf-8"?>\n'
            '<adaptive-icon xmlns:android="http://schemas.android.com/apk/res/android">\n'
            '    <background android:drawable="@mipmap/ic_launcher_background"/>\n'
            '    <foreground android:drawable="@android:color/transparent"/>\n'
            '</adaptive-icon>\n')
PY
"$build_tools/aapt2" compile --dir "$stage/res" -o "$stage/res.zip"
"$build_tools/aapt2" link -o "$stage/base.apk" -I "$android_jar" \
    --manifest "$repo_dir/android/AndroidManifest.xml" \
    --min-sdk-version "$min_sdk" --target-sdk-version "$target_sdk" \
    --version-code "$version_code" --version-name "$version" \
    "$stage/res.zip"

# ---- Assets: only the mods the repository ships ----------------------------
mkdir -p "$stage/pack/assets/mods"
for mod in "$repo_dir"/mods/*; do
    name="$(basename "$mod")"
    if [[ -z "$(git -C "$repo_dir" ls-files "mods/$name" | head -n 1)" ]]; then
        echo "leaving out unshipped mod: $name"
        continue
    fi
    cp -R "$mod" "$stage/pack/assets/mods/"
done
# Licences inside the app.
mkdir -p "$stage/pack/assets/licenses"
for notice in LICENSE THIRD_PARTY_NOTICES.md snesrecomp/LICENSE \
              snesrecomp/THIRD_PARTY_ATTRIBUTION.md third_party/touch-art/LICENSE; do
    cp "$repo_dir/$notice" "$stage/pack/assets/licenses/${notice//\//-}"
done
for abi in $abis; do
    mkdir -p "$stage/pack/lib/$abi"
    "$ndk/toolchains/llvm/prebuilt/linux-x86_64/bin/llvm-strip" --strip-unneeded \
        -o "$stage/pack/lib/$abi/libmain.so" "$build_root/$abi/libmain.so"
done
cp "$stage/dex/classes.dex" "$stage/pack/"

# Native libraries stored uncompressed (extractNativeLibs=false) and aligned
# to 16 KB pages by zipalign; everything else compressed.
cp "$stage/base.apk" "$stage/unaligned.apk"
(cd "$stage/pack" && zip -qr "$stage/unaligned.apk" classes.dex assets && zip -q0r "$stage/unaligned.apk" lib)
"$build_tools/zipalign" -f -P 16 4 "$stage/unaligned.apk" "$stage/aligned.apk"

# ---- Signing: a local debug key --------------------------------------------
keystore="${DKC1_ANDROID_KEYSTORE:-$repo_dir/build/android-debug.keystore}"
if [[ ! -f "$keystore" ]]; then
    keytool -genkeypair -keystore "$keystore" -storepass android -keypass android \
        -alias dkc1debug -keyalg RSA -keysize 2048 -validity 10000 \
        -dname "CN=DKC1Recomp debug" >/dev/null
fi
apk="$repo_dir/build/DKC1Recomp-android.apk"
"$build_tools/apksigner" sign --ks "$keystore" --ks-pass pass:android \
    --key-pass pass:android --ks-key-alias dkc1debug --out "$apk" "$stage/aligned.apk"
"$build_tools/apksigner" verify "$apk"
rm -f "$apk.idsig"
echo "ANDROID_BUILD_OK"
echo "$apk"
