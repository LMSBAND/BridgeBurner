#!/bin/sh
# Build dist/BridgeBurner-Setup-x86_64.exe: an installer for 64-bit Windows
# holding Bridge Burner and the Qt it needs. Needs Docker; Bridge Burner is
# cross-compiled with MinGW in an Ubuntu container, so no Windows machine is
# involved.
set -e
cd "$(dirname "$0")/.."
docker build -q -t bridgeburner-build-windows packaging/windows >/dev/null
mkdir -p dist build/windows
docker run --rm --user "$(id -u):$(id -g)" -e HOME=/tmp \
    -v "$PWD":/src:ro -v "$PWD/build/windows":/work -v "$PWD/dist":/out \
    bridgeburner-build-windows sh /src/packaging/build-windows.sh
ls -lh dist/BridgeBurner-Setup-x86_64.exe
