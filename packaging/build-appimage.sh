#!/bin/sh
# Runs inside the build container (started by appimage.sh): compile, lay out an
# AppDir with everything Bridge Burner needs, pack it into one file.
set -e
SRC=/src
WORK=/work
A=$WORK/AppDir

cmake -S $SRC -B $WORK/build -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/usr
cmake --build $WORK/build -j"$(nproc)" --target bridgeburner
rm -rf "$A"
DESTDIR=$A cmake --install $WORK/build
# Bridge Burner's licence, and those of what it is shipped with.
D=$A/usr/share/doc/bridgeburner
mkdir -p $D/licenses
cp $SRC/LICENSE $SRC/THIRD-PARTY.md $D/
cp $SRC/licenses/*.txt $D/licenses/

# Qt and its plugins: X11 and Wayland, and every picture format it can read.
cd $WORK
rm -f Bridge*.AppImage
export QMAKE=/usr/bin/qmake
export EXTRA_PLATFORM_PLUGINS="libqwayland-egl.so;libqwayland-generic.so;libqoffscreen.so"
export VERSION=$(sed -n 's/^project(bridgeburner VERSION \([0-9.]*\).*/\1/p' $SRC/CMakeLists.txt)
/opt/tools/linuxdeploy --appdir $A \
    -e $A/usr/bin/bridgeburner \
    -d $A/usr/share/applications/bridgeburner.desktop \
    -i $A/usr/share/icons/hicolor/512x512/apps/bridgeburner.png \
    --plugin qt --output appimage
mv Bridge*.AppImage /out/BridgeBurner-x86_64.AppImage

# The same thing as a folder to unpack, for where an AppImage will not start
# (no FUSE) or is not wanted: BridgeBurner/AppRun starts it.
tar -C $WORK --transform 's,^AppDir,BridgeBurner,' -czf /out/BridgeBurner-x86_64.tar.gz AppDir
