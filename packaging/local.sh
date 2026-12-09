#!/bin/sh
# Build Bridge Burner in the build container: for a machine with Docker and
# none of the Qt headers.
#   packaging/local.sh              build, and put it in ~/.local/bin as bridgeburner-qt
#   packaging/local.sh test         build and run the tests
#   packaging/local.sh test images  ...only those whose name contains "images"
#   BB_SHOTS=1 packaging/local.sh test window    ...and pictures of the window, in build/docker/shots
set -e
cd "$(dirname "$0")/.."
docker build -q -t bridgeburner-build packaging >/dev/null
mkdir -p build/docker
run() {
    docker run --rm --user "$(id -u):$(id -g)" -e HOME=/tmp -e BB_SHOTS="$BB_SHOTS" \
        -v "$PWD":/src:ro -v "$PWD/build/docker":/work bridgeburner-build sh -c "$1"
}
run 'cmake -S /src -B /work -DCMAKE_BUILD_TYPE=Release >/dev/null \
     && cmake --build /work -j"$(nproc)" --target bridgeburner bridgeburner-tests'
if [ "$1" = test ]; then
    run "cd /tmp && QT_QPA_PLATFORM=offscreen BB_SHOTS=\${BB_SHOTS:+/work/shots} /work/bridgeburner-tests $2"
else
    install -m755 build/docker/bridgeburner "$HOME/.local/bin/bridgeburner-qt.new"
    mv "$HOME/.local/bin/bridgeburner-qt.new" "$HOME/.local/bin/bridgeburner-qt"
    echo "Installed: $HOME/.local/bin/bridgeburner-qt"
fi
