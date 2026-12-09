#!/bin/sh
# Build dist/BridgeBurner-x86_64.AppImage: one file holding Bridge Burner and
# the Qt it needs. And dist/BridgeBurner-x86_64.tar.gz: the same, as a folder
# to unpack. Needs Docker; the build happens in an Ubuntu 22.04 container so
# that the result runs there and on anything newer.
set -e
cd "$(dirname "$0")/.."
docker build -q -t bridgeburner-build packaging >/dev/null
mkdir -p dist build/appimage
docker run --rm --user "$(id -u):$(id -g)" -e HOME=/tmp \
    -v "$PWD":/src:ro -v "$PWD/build/appimage":/work -v "$PWD/dist":/out \
    bridgeburner-build sh /src/packaging/build-appimage.sh
ls -lh dist/BridgeBurner-x86_64.AppImage dist/BridgeBurner-x86_64.tar.gz
