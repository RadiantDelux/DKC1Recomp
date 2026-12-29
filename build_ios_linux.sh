#!/usr/bin/env bash
# Builds the iOS app (the SDL host, cmake/ios.cmake) on Linux and packs an
# unsigned IPA, using the iPhoneOS SDK that xtool extracts from Xcode
# (`xtool sdk build Xcode.xip build/ios-sdk`, or `xtool setup`). See
# docs/IOS.md.
#
#   bash build_ios_linux.sh            # SDK found under the xtool/SwiftPM folders
#   DKC1_IOS_SDK=/path/iPhoneOS.sdk bash build_ios_linux.sh
#
# Output: build/ios-linux/DKC1Recomp.app and build/DKC1Recomp-ios-unsigned.ipa.
# Sign it for a device with xtool, AltStore, Sideloadly or similar.
set -euo pipefail

repo_dir="$(cd "$(dirname "$0")" && pwd)"
build_dir="${DKC1_BUILD_DIR:-$repo_dir/build/ios-linux}"

sdk="${DKC1_IOS_SDK:-}"
if [[ -z "$sdk" ]]; then
    for root in "$repo_dir/build/ios-sdk" "$HOME/.swiftpm/swift-sdks" \
                "$HOME/.local/share/xtool" "$HOME/.xtool" "$HOME/.config/xtool"; do
        [[ -d "$root" ]] || continue
        found="$(find -L "$root" -maxdepth 8 -type d -name 'iPhoneOS*.sdk' 2>/dev/null | sort | tail -n 1)"
        if [[ -n "$found" ]]; then sdk="$found"; break; fi
    done
fi
if [[ -z "$sdk" || ! -f "$sdk/SDKSettings.json" ]]; then
    echo "No iPhoneOS SDK found. Run 'xtool setup' first, or set DKC1_IOS_SDK." >&2
    exit 2
fi
echo "iPhoneOS SDK: $sdk"
export DKC1_IOS_SDK="$sdk"

for tool in cmake ninja clang ld64.lld llvm-ar python3 zip; do
    command -v "$tool" >/dev/null || { echo "missing tool: $tool" >&2; exit 2; }
done
if ! compgen -G "$repo_dir/generated/snesrecomp/*.c" >/dev/null; then
    rom="${1:-${DKC1_ROM:-}}"
    if [[ -z "$rom" ]]; then echo "Private generated sources are missing; pass the supported ROM." >&2; exit 2; fi
    python3 "$repo_dir/scripts/generate_snesrecomp.py" --rom "$rom"
fi

cmake -S "$repo_dir" -B "$build_dir" -G Ninja \
    -DCMAKE_TOOLCHAIN_FILE="$repo_dir/cmake/ios-linux-toolchain.cmake" \
    -DDKC1_IOS_SDK="$sdk" -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_POLICY_DEFAULT_CMP0177=NEW
cmake --build "$build_dir" --target dkc1_ios --parallel "${DKC1_BUILD_JOBS:-16}"

app="$(find "$build_dir" -maxdepth 2 -type d -name 'DKC1Recomp.app' | head -n 1)"
[[ -d "$app" ]] || { echo "DKC1Recomp.app was not produced" >&2; exit 1; }

# Only the mods the repository ships: art kept out of it stays out of the IPA.
if [[ -d "$app/mods" ]]; then
    for mod in "$app"/mods/*/; do
        name="$(basename "$mod")"
        if [[ -z "$(git -C "$repo_dir" ls-files "mods/$name" | head -n 1)" ]]; then
            echo "leaving out unshipped mod: $name"
            rm -r -- "$mod"
        fi
    done
fi

# Icons (no asset catalog compiler on Linux): plain PNGs named in Info.plist.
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
python3 -I - "$icon_src" "$app" <<'PY'
import sys
from PIL import Image
source, app = sys.argv[1], sys.argv[2]
icon = Image.open(source).convert("RGB")
for name, points in (("AppIcon60x60", 60), ("AppIcon76x76", 76), ("AppIcon83.5x83.5", 83.5)):
    for scale in (2, 3):
        if points != 60 and scale == 3:
            continue
        size = round(points * scale)
        icon.resize((size, size), Image.LANCZOS).save(f"{app}/{name}@{scale}x.png")
PY

llvm-strip -S "$app/DKC1Recomp" || true
# An ad-hoc signature if ldid is installed; sideloading tools re-sign anyway.
if command -v ldid >/dev/null; then ldid -S "$app/DKC1Recomp"; fi

ipa="$repo_dir/build/DKC1Recomp-ios-unsigned.ipa"
stage="$(mktemp -d "$repo_dir/build/ipa.XXXXXX")"
mkdir "$stage/Payload"
cp -R "$app" "$stage/Payload/"
rm -f "$ipa"
(cd "$stage" && zip -qry "$ipa" Payload)
rm -r -- "$stage"
echo "IOS_BUILD_OK"
echo "$ipa"
