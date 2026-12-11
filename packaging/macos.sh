#!/bin/sh
# Build dist/BridgeBurner-arm64.dmg, on a Mac: BridgeBurner.app holding Bridge
# Burner and the Qt it needs, in a disk image to drag it out of.
# Needs Homebrew and Xcode's command line tools; .github/workflows/macos.yml
# runs this on GitHub. Qt is Homebrew's, which is built for the macOS it is
# installed on: the app runs on that macOS and newer ones.
#
# On an Intel Mac it builds dist/BridgeBurner-x86_64.dmg instead, for older
# Macs: Qt is the Qt Company's own 5.15.2 (which runs from macOS 10.13 on),
# and the program is built for BB_MACOS_MIN (10.13 if it is not said).
#
# Signing. With MACOS_SIGN_IDENTITY set (the name of a "Developer ID
# Application" certificate in a keychain that is open), the app and the disk
# image are signed with it, with the hardened runtime; with APPLE_API_KEY_PATH,
# APPLE_API_KEY_ID and APPLE_API_ISSUER_ID as well (an App Store Connect key),
# the disk image is sent to Apple to be notarized and the answer stapled to
# it, so that a Mac opens it without asking. Without them the app is signed
# "ad hoc" (an Apple-silicon Mac runs nothing unsigned), and macOS asks first.
set -e
cd "$(dirname "$0")/.."
SRC=$PWD
WORK=$SRC/build/macos
APP=$WORK/BridgeBurner.app
C=$APP/Contents
ARCH=$(uname -m)
JOBS=$(sysctl -n hw.ncpu)
DMG=dist/BridgeBurner-$ARCH.dmg
mkdir -p "$WORK" dist

export HOMEBREW_NO_INSTALL_CLEANUP=1 HOMEBREW_NO_ENV_HINTS=1
if [ "$ARCH" = x86_64 ]; then
    export MACOSX_DEPLOYMENT_TARGET=${BB_MACOS_MIN:-10.13}      # (the compiler and CMake go by this)
    command -v cmake >/dev/null || brew install cmake      # (Homebrew builds it from source when it has none ready-made for Intel: half an hour)
    QT=$WORK/qt/5.15.2/clang_64
    if [ ! -x "$QT/bin/macdeployqt" ]; then
        python3 -m venv "$WORK/aqt"
        "$WORK/aqt/bin/pip" install --quiet aqtinstall
        "$WORK/aqt/bin/aqt" install-qt mac desktop 5.15.2 clang_64 -O "$WORK/qt"
    fi
else
    brew install qt@5 cmake
    QT=$(brew --prefix qt@5)
fi

cmake -S "$SRC" -B "$WORK/build" -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH="$QT"
cmake --build "$WORK/build" -j"$JOBS"

# The app: the program, its icon (made here from the picture the others use).
rm -rf "$APP"
mkdir -p "$C/MacOS" "$C/Resources"
VERSION=$(sed -n 's/^project(bridgeburner VERSION \([0-9.]*\).*/\1/p' CMakeLists.txt)
sed -e "s/@VERSION@/$VERSION/g" -e "s/@MACOS@/${MACOSX_DEPLOYMENT_TARGET:-$(sw_vers -productVersion | cut -d. -f1).0}/" \
    packaging/macos/Info.plist > "$C/Info.plist"
ICONS=$WORK/BridgeBurner.iconset
rm -rf "$ICONS" && mkdir "$ICONS"
for s in 16 32 128 256 512; do
    sips -z $s $s data/icon-512.png --out "$ICONS/icon_${s}x${s}.png" >/dev/null
done
for s in 16 32 128 256; do
    sips -z $((s * 2)) $((s * 2)) data/icon-512.png --out "$ICONS/icon_${s}x${s}@2x.png" >/dev/null
done
iconutil -c icns "$ICONS" -o "$C/Resources/BridgeBurner.icns"
cp "$WORK/build/bridgeburner" "$C/MacOS/"
# Bridge Burner's licence, and those of what it is shipped with.
cp LICENSE THIRD-PARTY.md "$C/Resources/"
rm -rf "$C/Resources/licenses"
cp -R licenses "$C/Resources/licenses"

# Qt and its plugins, with every path to them rewritten to inside the app.
"$QT/bin/macdeployqt" "$APP" -verbose=1

# Homebrew's libraries name some of their own kind by "@rpath" (or by where
# Homebrew has them), which macdeployqt does not follow: those are brought too,
# and named by where they now are.
F=$C/Frameworks
while :; do
    more=
    for lib in "$F"/*.dylib; do
        [ -f "$lib" ] || continue
        for dep in $(otool -L "$lib" | sed 1d | awk '{print $1}' | grep -E '^(@rpath/lib[^/]*\.dylib|(/opt/homebrew|/usr/local)/.*\.dylib)$' || true); do
            name=$(basename "$dep")
            [ "$name" = "$(basename "$lib")" ] && continue      # (its own name)
            if [ ! -f "$F/$name" ]; then
                case $dep in
                    @rpath/*) cp "$(brew --prefix)/lib/$name" "$F/$name" ;;
                    *) cp "$dep" "$F/$name" ;;
                esac
                chmod u+w "$F/$name"
                more=1
            fi
            install_name_tool -change "$dep" "@loader_path/$name" "$lib" 2>/dev/null
        done
    done
    [ -n "$more" ] || break
done

# Nothing in the app may still point at this machine's Homebrew or build folder.
left=$(find "$C/MacOS" "$C/Frameworks" "$C/PlugIns" -type f | while read -r f; do
    file -b "$f" | grep -q Mach-O || continue
    own=$(otool -D "$f" | sed 1d)
    otool -L "$f" | sed 1d | awk '{print $1}' | grep -v -x -F "${own:-none}" \
        | grep -E "^(/opt/homebrew|/usr/local|$WORK)" | sed "s|^|$f: |"
done)
if [ -n "$left" ]; then
    echo "Still pointing outside the app:"
    echo "$left"
    exit 1
fi

# The oldest macOS each part of the app says it runs on (the highest of what
# its programs and libraries say).
echo "Oldest macOS, by part of the app:"
for part in MacOS Frameworks PlugIns; do
    [ -d "$C/$part" ] || continue
    find "$C/$part" -type f | while read -r f; do
        file -b "$f" | grep -q Mach-O || continue
        otool -l "$f" | awk '/LC_VERSION_MIN_MACOSX/ { getline; getline; print $2 } /LC_BUILD_VERSION/ { getline; getline; getline; print $2 }'
    done | sort -t. -k1,1n -k2,2n | tail -1 | sed "s|^|  $part: |"
done

if [ -n "$MACOS_SIGN_IDENTITY" ]; then
    # Every library in it, then the frameworks, then the app: inside out, as codesign wants.
    find "$C/Frameworks" "$C/PlugIns" -type f | while read -r f; do
        if file -b "$f" | grep -q Mach-O; then
            codesign --force --options runtime --timestamp --sign "$MACOS_SIGN_IDENTITY" "$f"
        fi
    done
    for framework in "$C/Frameworks"/*.framework; do
        if [ -d "$framework" ]; then
            codesign --force --options runtime --timestamp --sign "$MACOS_SIGN_IDENTITY" "$framework"
        fi
    done
    codesign --force --options runtime --timestamp --sign "$MACOS_SIGN_IDENTITY" "$APP"
    codesign --verify --deep --strict --verbose=2 "$APP"
    echo "Signed as: $MACOS_SIGN_IDENTITY"
else
    codesign --force --deep --sign - "$APP"
    echo "Signed ad hoc (no MACOS_SIGN_IDENTITY)."
fi

# The disk image: the app, and the folder to drag it to.
rm -rf "$WORK/dmg" "$DMG"
mkdir "$WORK/dmg"
cp -a "$APP" "$WORK/dmg/"
ln -s /Applications "$WORK/dmg/Applications"
for try in 1 2 3; do        # (the first try now and then finds the folder "busy")
    hdiutil create -quiet -volname "Bridge Burner" -srcfolder "$WORK/dmg" -ov -format UDZO "$DMG" && break
    sleep 5
done

if [ -n "$MACOS_SIGN_IDENTITY" ]; then
    codesign --force --timestamp --sign "$MACOS_SIGN_IDENTITY" "$DMG"
fi
if [ -n "$MACOS_SIGN_IDENTITY" ] && [ -n "$APPLE_API_KEY_PATH" ]; then
    # Apple looks it over (a few minutes); what it says is stapled to the image, so it opens offline too.
    # (Sending it can hang without a word, at the very start. One that goes through takes under a
    # minute: each try is given four, and there are six.)
    for attempt in 1 2 3 4 5 6; do
        perl -e 'alarm shift; exec @ARGV' 240 \
            xcrun notarytool submit "$DMG" --key "$APPLE_API_KEY_PATH" --key-id "$APPLE_API_KEY_ID" --issuer "$APPLE_API_ISSUER_ID" \
            --wait 2>&1 | tee "$WORK/notary.log" || true
        if grep -q "status: " "$WORK/notary.log"; then
            break
        fi
        echo "Apple's notary service did not answer (try $attempt)."
    done
    if ! grep -q "status: Accepted" "$WORK/notary.log"; then
        id=$(sed -n 's/^ *id: *//p' "$WORK/notary.log" | head -1)
        [ -z "$id" ] || xcrun notarytool log "$id" --key "$APPLE_API_KEY_PATH" --key-id "$APPLE_API_KEY_ID" --issuer "$APPLE_API_ISSUER_ID" || true
        echo "Apple did not notarize it."
        exit 1
    fi
    xcrun stapler staple "$DMG"
    spctl --assess --type open --context context:primary-signature --verbose=2 "$DMG"
    echo "Notarized."
fi
ls -lh "$DMG"
