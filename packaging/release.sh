#!/bin/sh
# Put a version of Bridge Burner out: the tests, the packages (AppImage and
# .tar.gz, the Windows installer, the two Mac disk images), a GitHub release holding
# them, and the new one in ~/.local/bin.
#   packaging/release.sh 3.0.1            what is new: the commits since the last version
#   packaging/release.sh 3.0.1 new.md     ...or the lines of new.md
#   packaging/release.sh -n               build and test everything here, send nothing anywhere
#   packaging/release.sh --mac [3.4.2]    the two Mac disk images, built for the newest release (or the
#                                         one named) and put in it: a pipeline of its own, run after
#                                         the release (Linux and Windows) is out
# A release makes no Mac build of its own: they take most of the time, and Bryan has
# them made once a day's work is done ("do not make an apple distro unless I specify
# it"). Until then a release carries the newest Mac disk images there are, each shown
# as what it is ("Bridge Burner 3.4.0 for Mac"): the site's downloads go on working,
# and a Mac that checks for updates is told of the version it can have.
# What goes out is master as it is committed: it is built in a clean copy of
# it (build/release), so nothing lying about in this folder gets in. Needs
# Docker and a gh that is logged in; the Mac is built on GitHub (macos.yml),
# signed and notarized if the repository has the secrets for it.
set -e
FROM=$PWD
cd "$(dirname "$0")/.."
REPO=LMSBAND/BridgeBurner
TOP=$PWD
COPY=$TOP/build/release

newest() { gh run list --repo $REPO --workflow macos.yml --limit 1 --json databaseId --jq '.[0].databaseId'; }
# started REF ARGS: the run of the Mac build that this starts (the newest one, once it is no longer the one that was)
started() {
    ref=$1
    shift
    before=$(newest)
    gh workflow run macos.yml --repo $REPO --ref "$ref" "$@" >&2
    run=$before
    for try in 1 2 3 4 5 6 7 8 9 10 11 12; do
        sleep 5
        run=$(newest)
        [ "$run" = "$before" ] || break
    done
    [ "$run" != "$before" ] || { echo "The Mac build did not start." >&2; exit 1; }
    echo "$run"
}

if [ "$1" = --mac ]; then
    gh auth status >/dev/null 2>&1 || { echo "gh is not logged in."; exit 1; }
    TAG=${2:+v$2}
    [ -n "$TAG" ] || TAG=$(gh release view --repo $REPO --json tagName --jq .tagName)
    gh release view "$TAG" --repo $REPO >/dev/null 2>&1 || { echo "There is no $TAG to add the Mac builds to."; exit 1; }
    VERSION=${TAG#v}
    RUN=$(started "$TAG") || exit 1          # (the version as it was put out, not master as it is now)
    echo "== the Mac build of Bridge Burner $VERSION: https://github.com/$REPO/actions/runs/$RUN"
    RUN_INTEL=$(started "$TAG" -f arch=intel) || exit 1
    echo "== the Intel Mac build: https://github.com/$REPO/actions/runs/$RUN_INTEL"
    MAC=$TOP/build/mac
    rm -rf "$MAC"
    mkdir -p "$MAC"
    gh run watch "$RUN" --repo $REPO --interval 30 --exit-status >/dev/null 2>&1 \
        || { echo "The Mac build failed: https://github.com/$REPO/actions/runs/$RUN"; exit 1; }
    gh run download "$RUN" --repo $REPO --name BridgeBurner-arm64 --dir "$MAC"
    gh run watch "$RUN_INTEL" --repo $REPO --interval 30 --exit-status >/dev/null 2>&1 \
        || { echo "The Intel Mac build failed: https://github.com/$REPO/actions/runs/$RUN_INTEL"; exit 1; }
    gh run download "$RUN_INTEL" --repo $REPO --name BridgeBurner-x86_64 --dir "$MAC"
    # The release's list of checksums, with these files' in place of the ones it carried.
    gh release download "$TAG" --repo $REPO --pattern SHA256SUMS --dir "$MAC"
    (cd "$MAC" && { grep -v ' BridgeBurner-.*\.dmg$' SHA256SUMS >sums || true; } && sha256sum BridgeBurner-arm64.dmg BridgeBurner-x86_64.dmg >>sums && mv sums SHA256SUMS)
    gh release upload "$TAG" --repo $REPO --clobber "$MAC/BridgeBurner-arm64.dmg#Bridge Burner $VERSION for Mac" \
        "$MAC/BridgeBurner-x86_64.dmg#Bridge Burner $VERSION for Intel Macs" "$MAC/SHA256SUMS"
    # ...and what the release says of the Macs: that they are this version now.
    gh release view "$TAG" --repo $REPO --json body --jq .body \
        | sed -e 's/^\*\*Mac (Apple silicon, macOS 15 or newer):\*\*.*$/**Mac (Apple silicon, macOS 15 or newer):** `BridgeBurner-arm64.dmg`. Open it and drag Bridge Burner to Applications./' \
              -e 's/^\*\*Mac (Intel, macOS 10.13 or newer):\*\*.*$/**Mac (Intel, macOS 10.13 or newer):** `BridgeBurner-x86_64.dmg`. The same, for older Macs./' \
        >"$MAC/notes.md"
    gh release edit "$TAG" --repo $REPO --notes-file "$MAC/notes.md" >/dev/null
    echo "== Bridge Burner $VERSION for the Mac is out"
    exit 0
fi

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

if [ -z "$TRY" ]; then
    git push -q origin master
fi

# Linux and Windows are built side by side, each on its own (they share nothing but dist/):
# each one's log says how it went, and either failing stops the release.
echo "== the AppImage and the .tar.gz, and the Windows installer, side by side"
packaging/appimage.sh >"$TOP/build/release-appimage.log" 2>&1 &
LINUX=$!
packaging/windows.sh >"$TOP/build/release-windows.log" 2>&1 &
WINDOWS=$!
LINUX_OK=1
WINDOWS_OK=1
wait $LINUX || LINUX_OK=
wait $WINDOWS || WINDOWS_OK=
[ -n "$LINUX_OK" ] || { echo "The Linux build failed:"; tail -30 "$TOP/build/release-appimage.log"; }
[ -n "$WINDOWS_OK" ] || { echo "The Windows build failed:"; tail -30 "$TOP/build/release-windows.log"; }
[ -n "$LINUX_OK" ] && [ -n "$WINDOWS_OK" ] || exit 1
echo "== Linux and Windows built"
built=$(dist/BridgeBurner-x86_64.AppImage --version)
[ "$built" = "bridgeburner $VERSION" ] || { echo "The AppImage says \"$built\", not $VERSION."; exit 1; }

# The Mac disk images are not made now (see the top): the release carries the ones the
# release before it has, each shown as the version it is.
MACIS=
INTELIS=
if [ -z "$TRY" ]; then
    was=$(gh release view --repo $REPO --json tagName --jq .tagName 2>/dev/null || true)
    labelOf() { gh release view "$was" --repo $REPO --json assets --jq ".assets[] | select(.name == \"$1\") | .label // \"\""; }
    if [ -n "$was" ] && gh release download "$was" --repo $REPO --pattern BridgeBurner-arm64.dmg --dir dist --clobber 2>/dev/null; then
        MACIS=$(labelOf BridgeBurner-arm64.dmg)
        case $MACIS in "Bridge Burner "[0-9]*" for Mac") ;; *) MACIS="Bridge Burner ${was#v} for Mac" ;; esac
        echo "== the Mac disk image is the one there was: $MACIS"
    fi
    if [ -n "$was" ] && gh release download "$was" --repo $REPO --pattern BridgeBurner-x86_64.dmg --dir dist --clobber 2>/dev/null; then
        INTELIS=$(labelOf BridgeBurner-x86_64.dmg)
        case $INTELIS in "Bridge Burner "[0-9]*" for Intel Macs") ;; *) INTELIS="Bridge Burner ${was#v} for Intel Macs" ;; esac
        echo "== the Intel Mac disk image is the one there was: $INTELIS"
    fi
fi
# What Check for Updates checks a download against before it installs it.
(cd dist && sha256sum BridgeBurner-Setup-x86_64.exe BridgeBurner-x86_64.AppImage BridgeBurner-x86_64.tar.gz $( [ -n "$MACIS" ] && echo BridgeBurner-arm64.dmg ) $( [ -n "$INTELIS" ] && echo BridgeBurner-x86_64.dmg ) >SHA256SUMS)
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

NOTES
    if [ -n "$MACIS" ]; then
        printf '**Mac (Apple silicon, macOS 15 or newer):** `BridgeBurner-arm64.dmg` is %s for now: the Mac build of this version follows. Open it and drag Bridge Burner to Applications.\n' "${MACIS% for Mac}"
    fi
    if [ -n "$INTELIS" ]; then
        printf '\n**Mac (Intel, macOS 10.13 or newer):** `BridgeBurner-x86_64.dmg` is %s for now, for older Macs.\n' "${INTELIS% for Intel Macs}"
    fi
    printf '\nNew in this version:\n'

    if [ -n "$NEW" ]; then
        cat "$NEW"
    else
        git log --no-merges --format='- %s' ${last:+$last..}HEAD | grep -v '^- Version [0-9.]*$' || true
    fi
    printf '\nComing from an earlier version: Settings > Check for Updates.\n'
} >"$TOP/build/release-notes.md"

echo "== the release"
git tag "v$VERSION" "$COMMIT"
git push -q origin "v$VERSION"
set -- dist/BridgeBurner-Setup-x86_64.exe dist/BridgeBurner-x86_64.AppImage dist/BridgeBurner-x86_64.tar.gz
[ -z "$MACIS" ] || set -- "$@" "dist/BridgeBurner-arm64.dmg#$MACIS"
[ -z "$INTELIS" ] || set -- "$@" "dist/BridgeBurner-x86_64.dmg#$INTELIS"
gh release create "v$VERSION" --repo $REPO --title "Bridge Burner $VERSION" --notes-file "$TOP/build/release-notes.md" "$@" dist/SHA256SUMS

packaging/local.sh
echo "== Bridge Burner $VERSION is out"
