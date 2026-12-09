#!/bin/sh
# Put a version of Bridge Burner out: the tests, the packages (AppImage and
# .tar.gz, the Windows installer), a GitHub release holding them, and the new
# one in ~/.local/bin.
#   packaging/release.sh 3.0.1            what is new: the commits since the last version
#   packaging/release.sh 3.0.1 new.md     ...or the lines of new.md
#   packaging/release.sh -n               build and test everything here, send nothing anywhere
# What goes out is master as it is committed: it is built in a clean copy of
# it (build/release), so nothing lying about in this folder gets in. Needs
# Docker and a gh that is logged in.
set -e
FROM=$PWD
cd "$(dirname "$0")/.."
REPO=bleavelle/BridgeBurner
TOP=$PWD
COPY=$TOP/build/release

TRY=
if [ "$1" = -n ]; then
    TRY=1
    shift
fi
VERSION=$1
NEW=$2
case $NEW in
    /* | "") ;;
    *) NEW=$FROM/$NEW ;;
esac
HAS=$(sed -n 's/^project(bridgeburner VERSION \([0-9.]*\).*/\1/p' CMakeLists.txt)
if [ -n "$TRY" ]; then
    VERSION=$HAS
else
    case $VERSION in
        [0-9]*.[0-9]*.[0-9]*) ;;
        *) echo "usage: packaging/release.sh 3.0.1 [new.md]   (the version now is $HAS)"; exit 1 ;;
    esac
    [ -z "$NEW" ] || [ -f "$NEW" ] || { echo "No such file: $NEW"; exit 1; }
    [ "$(git branch --show-current)" = master ] || { echo "Not on master."; exit 1; }
    if git rev-parse -q --verify "refs/tags/v$VERSION" >/dev/null; then
        echo "There is a v$VERSION already."
        exit 1
    fi
    gh auth status >/dev/null 2>&1 || { echo "gh is not logged in."; exit 1; }
    if [ "$HAS" != "$VERSION" ]; then
        git diff --quiet HEAD -- CMakeLists.txt || { echo "CMakeLists.txt has changes that are not committed."; exit 1; }
        sed -i "s/^project(bridgeburner VERSION $HAS /project(bridgeburner VERSION $VERSION /" CMakeLists.txt
        git commit -q -m "Version $VERSION" CMakeLists.txt
    fi
fi
COMMIT=$(git rev-parse HEAD)

# The clean copy.
git worktree remove --force "$COPY" 2>/dev/null || rm -rf "$COPY"
git worktree prune
git worktree add -q --detach "$COPY" "$COMMIT"
trap 'cd "$TOP"; git worktree remove --force "$COPY" 2>/dev/null || true' EXIT
cd "$COPY"

echo "== Bridge Burner $VERSION ($(git rev-parse --short HEAD)): the tests"
packaging/local.sh test >"$TOP/build/release-tests.log" 2>&1 || { tail -30 "$TOP/build/release-tests.log"; exit 1; }
tail -1 "$TOP/build/release-tests.log"

echo "== the AppImage and the .tar.gz"
packaging/appimage.sh >"$TOP/build/release-appimage.log" 2>&1 || { tail -30 "$TOP/build/release-appimage.log"; exit 1; }
echo "== the Windows installer"
packaging/windows.sh >"$TOP/build/release-windows.log" 2>&1 || { tail -30 "$TOP/build/release-windows.log"; exit 1; }
built=$(dist/BridgeBurner-x86_64.AppImage --version)
[ "$built" = "bridgeburner $VERSION" ] || { echo "The AppImage says \"$built\", not $VERSION."; exit 1; }

# What Check for Updates checks a download against before it installs it.
(cd dist && sha256sum BridgeBurner-Setup-x86_64.exe BridgeBurner-x86_64.AppImage BridgeBurner-x86_64.tar.gz >SHA256SUMS)
mkdir -p "$TOP/dist"
cp dist/BridgeBurner-* dist/SHA256SUMS "$TOP/dist/"
ls -lh dist
if [ -n "$TRY" ]; then
    echo "== built and tested, nothing sent (the packages are in dist/)"
    exit 0
fi

# What the release says.
last=$(git describe --tags --abbrev=0 --match 'v*' 2>/dev/null || true)
{
    cat <<'NOTES'
A fast, keyboard-driven photo culling and organization tool. One download, nothing else to install. darktable, GIMP and FFmpeg are used if they are there (RAW edits, Open in GIMP, GoPro conversion).

**Windows 10/11:** `BridgeBurner-Setup-x86_64.exe`. It is not signed, so Windows asks first: "More info", then "Run anyway".

**Linux:** `BridgeBurner-x86_64.AppImage` (`chmod +x`, then run it), or `BridgeBurner-x86_64.tar.gz` (unpack, run `BridgeBurner/AppRun`).

New in this version:
NOTES
    if [ -n "$NEW" ]; then
        cat "$NEW"
    else
        git log --no-merges --format='- %s' ${last:+$last..}HEAD | grep -v '^- Version [0-9.]*$' || true
    fi
    printf '\nComing from an earlier version: Settings > Check for Updates.\n'
} >"$TOP/build/release-notes.md"

echo "== the release"
git push -q origin master
git tag "v$VERSION" "$COMMIT"
git push -q origin "v$VERSION"
gh release create "v$VERSION" --repo $REPO --title "Bridge Burner $VERSION" --notes-file "$TOP/build/release-notes.md" \
    dist/BridgeBurner-Setup-x86_64.exe dist/BridgeBurner-x86_64.AppImage dist/BridgeBurner-x86_64.tar.gz dist/SHA256SUMS

packaging/local.sh
echo "== Bridge Burner $VERSION is out"
