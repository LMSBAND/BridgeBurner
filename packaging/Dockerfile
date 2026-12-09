# Where Bridge Burner is built for Linux: an older Ubuntu (so the result also
# runs on everything newer), Qt, and the tools that pack an AppImage.
FROM ubuntu:22.04
ENV DEBIAN_FRONTEND=noninteractive
RUN apt-get update && apt-get install -y --no-install-recommends \
        build-essential cmake pkg-config file ca-certificates curl \
        qtbase5-dev qt5-image-formats-plugins qtwayland5 fonts-dejavu-core \
    && rm -rf /var/lib/apt/lists/*

RUN mkdir -p /opt/tools && cd /opt/tools \
    && curl -fsSL -o linuxdeploy https://github.com/linuxdeploy/linuxdeploy/releases/download/continuous/linuxdeploy-x86_64.AppImage \
    && curl -fsSL -o linuxdeploy-plugin-qt https://github.com/linuxdeploy/linuxdeploy-plugin-qt/releases/download/continuous/linuxdeploy-plugin-qt-x86_64.AppImage \
    && chmod +x linuxdeploy linuxdeploy-plugin-qt

# linuxdeploy is itself an AppImage; containers have no FUSE to mount it with.
ENV APPIMAGE_EXTRACT_AND_RUN=1
