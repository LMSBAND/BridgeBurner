#!/bin/sh
# Put a version of Bridge Burner out: the tests, the packages (AppImage and
# .tar.gz, the Windows installer, the two Mac disk images), a GitHub release holding
# them, and the new one in ~/.local/bin.
#   packaging/release.sh 3.0.1            what is new: the commits since the last version
#   packaging/release.sh 3.0.1 new.md     ...or the lines of new.md
#   packaging/release.sh -n               build and test everything here, send nothing anywhere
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

# The Mac builds take the longest and run elsewhere: started first. Two of them: for Apple
# silicon, and for Intel Macs and older macOS.
if [ -z "$TRY" ]; then
    git push -q origin master
    newest() { gh run list --repo $REPO --workflow macos.yml --limit 1 --json databaseId --jq '.[0].databaseId'; }
    # started: the run that "$@" starts (the newest one, once it is no longer the one that was)
    started() {
        before=$(newest)
        gh workflow run macos.yml --repo $REPO --ref master "$@" >&2
        run=$before
        for try in 1 2 3 4 5 6 7 8 9 10 11 12; do
            sleep 5
            run=$(newest)
            [ "$run" = "$before" ] || break
        done
        [ "$run" != "$before" ] || { echo "The Mac build did not start." >&2; exit 1; }
        echo "$run"
    }
    RUN=$(started) || exit 1
    echo "== the Mac build: https://github.com/$REPO/actions/runs/$RUN"
    RUN_INTEL=$(started -f arch=intel) || exit 1
    echo "== the Intel Mac build: https://github.com/$REPO/actions/runs/$RUN_INTEL"
fi

echo "== the AppImage and the .tar.gz"
packaging/appimage.sh >"$TOP/build/release-appimage.log" 2>&1 || { tail -30 "$TOP/build/release-appimage.log"; exit 1; }
echo "== the Windows installer"
packaging/windows.sh >"$TOP/build/release-windows.log" 2>&1 || { tail -30 "$TOP/build/release-windows.log"; exit 1; }
built=$(dist/BridgeBurner-x86_64.AppImage --version)
[ "$built" = "bridgeburner $VERSION" ] || { echo "The AppImage says \"$built\", not $VERSION."; exit 1; }

NOTARIZED=
if [ -z "$TRY" ]; then
    echo "== waiting for the Mac build"
    gh run watch "$RUN" --repo $REPO --interval 30 --exit-status >/dev/null 2>&1 \
        || { echo "The Mac build failed: https://github.com/$REPO/actions/runs/$RUN"; exit 1; }
    gh run download "$RUN" --repo $REPO --name BridgeBurner-arm64 --dir dist
    gh run watch "$RUN_INTEL" --repo $REPO --interval 30 --exit-status >/dev/null 2>&1 \
        || { echo "The Intel Mac build failed: https://github.com/$REPO/actions/runs/$RUN_INTEL"; exit 1; }
    gh run download "$RUN_INTEL" --repo $REPO --name BridgeBurner-x86_64 --dir dist
    if gh run view "$RUN" --repo $REPO --log 2>/dev/null | grep -q 'Notarized\.'; then
        NOTARIZED=1
    fi
fi
# What Check for Updates checks a download against before it installs it.
(cd dist && sha256sum BridgeBurner-Setup-x86_64.exe BridgeBurner-x86_64.AppImage BridgeBurner-x86_64.tar.gz $( [ -z "$TRY" ] && echo BridgeBurner-arm64.dmg BridgeBurner-x86_64.dmg ) >SHA256SUMS)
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
    if [ -n "$NOTARIZED" ]; then
        echo '**Mac (Apple silicon, macOS 15 or newer):** `BridgeBurner-arm64.dmg`. Open it and drag Bridge Burner to Applications.'
    else
        echo '**Mac (Apple silicon, macOS 15 or newer):** `BridgeBurner-arm64.dmg`. Open it and drag Bridge Burner to Applications. It is not notarized by Apple, so the first start is refused: System Settings > Privacy & Security > "Open Anyway".'
    fi
    printf '\n**Mac (Intel, macOS 10.13 or newer):** `BridgeBurner-x86_64.dmg`. The same, for older Macs.\n'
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
gh release create "v$VERSION" --repo $REPO --title "Bridge Burner $VERSION" --notes-file "$TOP/build/release-notes.md" \
    dist/BridgeBurner-Setup-x86_64.exe dist/BridgeBurner-x86_64.AppImage dist/BridgeBurner-x86_64.tar.gz dist/BridgeBurner-arm64.dmg dist/BridgeBurner-x86_64.dmg dist/SHA256SUMS

packaging/local.sh
echo "== Bridge Burner $VERSION is out"
