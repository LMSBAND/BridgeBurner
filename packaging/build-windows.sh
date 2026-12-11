#!/bin/sh
# Runs inside the build container (started by windows.sh): cross-compile, lay
# out a folder with everything Bridge Burner needs on Windows, pack it into an
# installer.
set -e
SRC=/src
WORK=/work
APP=$WORK/BridgeBurner
QT=/opt/qt/5.15.2/mingw81_64
GCC=/usr/lib/gcc/x86_64-w64-mingw32/10-posix

cmake -S $SRC -B $WORK/build -G Ninja -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_TOOLCHAIN_FILE=/opt/win/toolchain.cmake -DCMAKE_PROJECT_INCLUDE=/opt/win/hostqt.cmake
cmake --build $WORK/build --target bridgeburner

rm -rf "$APP"
mkdir -p $APP/platforms $APP/styles $APP/imageformats
cp $WORK/build/bridgeburner.exe $APP/

# Qt, the compiler's runtime, and the Qt plugins in use.
cp $QT/bin/Qt5Core.dll $QT/bin/Qt5Gui.dll $QT/bin/Qt5Widgets.dll $APP/
cp $GCC/libgcc_s_seh-1.dll $GCC/libstdc++-6.dll /usr/x86_64-w64-mingw32/lib/libwinpthread-1.dll $APP/
cp $QT/plugins/platforms/qwindows.dll $APP/platforms/
cp $QT/plugins/styles/qwindowsvistastyle.dll $APP/styles/
cp $QT/plugins/imageformats/qgif.dll $QT/plugins/imageformats/qico.dll $QT/plugins/imageformats/qjpeg.dll \
   $QT/plugins/imageformats/qtiff.dll $QT/plugins/imageformats/qwebp.dll $APP/imageformats/
x86_64-w64-mingw32-strip $APP/bridgeburner.exe $APP/libgcc_s_seh-1.dll $APP/libstdc++-6.dll $APP/libwinpthread-1.dll
# Bridge Burner's licence, and those of what it is shipped with.
cp $SRC/LICENSE $APP/LICENSE.txt
cp $SRC/THIRD-PARTY.md $APP/THIRD-PARTY.txt
mkdir -p $APP/licenses
cp $SRC/licenses/*.txt $APP/licenses/

VERSION=$(sed -n 's/^project(bridgeburner VERSION \([0-9.]*\).*/\1/p' $SRC/CMakeLists.txt)
rm -f /out/BridgeBurner-Setup-x86_64.exe
makensis -V2 -DVERSION="$VERSION" -DAPP="$APP" -DICON=$SRC/packaging/windows/bridgeburner.ico \
    -DSIZE_KB="$(du -sk "$APP" | cut -f1)" -DOUT=/out/BridgeBurner-Setup-x86_64.exe $SRC/packaging/windows/installer.nsi
