# Where Bridge Burner's Windows installer is built: a MinGW cross-compiler, Qt's
# own build for Windows, and NSIS to make the installer. No Windows machine is
# involved.
FROM ubuntu:22.04
ENV DEBIAN_FRONTEND=noninteractive
RUN apt-get update && apt-get install -y --no-install-recommends \
        build-essential cmake ninja-build pkg-config ca-certificates curl \
        g++-mingw-w64-x86-64-posix qtbase5-dev python3-pip nsis \
    && rm -rf /var/lib/apt/lists/*

# Qt 5.15.2 for Windows, as built by the Qt project with MinGW (with the plugins that read TIFF and WebP).
RUN pip3 install --no-cache-dir aqtinstall \
    && aqt install-qt windows desktop 5.15.2 win64_mingw81 --archives qtbase qtimageformats -O /opt/qt

COPY toolchain.cmake hostqt.cmake /opt/win/
