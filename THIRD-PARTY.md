# What Bridge Burner's downloads carry besides Bridge Burner

- **Qt 5** (The Qt Company and contributors), under the GNU Lesser General Public
  License version 3. It is shipped as separate libraries (the `Qt5*.dll` files on
  Windows, `usr/lib` in the AppImage) that can be replaced with another build of
  Qt. Source: https://download.qt.io/archive/qt/5.15/
- **LibRaw 0.22.3** (LibRaw LLC), which reads RAW files, under the GNU Lesser
  General Public License version 2.1 or the Common Development and Distribution
  License version 1.0, whichever is chosen. It is compiled into Bridge Burner.
  Its source, unchanged, and both licences are in `third_party/libraw` of Bridge
  Burner's source: https://github.com/LMSBAND/BridgeBurner
- **GCC's runtime libraries** on Windows (`libgcc_s_seh-1.dll`, `libstdc++-6.dll`,
  `libwinpthread-1.dll`), under the GPL with the GCC Runtime Library Exception
  and, for winpthreads, the MIT and BSD licences of MinGW-w64.

Bridge Burner runs darktable, GIMP and ffmpeg if they are installed. It does not
contain them.
