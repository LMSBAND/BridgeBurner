# What Bridge Burner is shipped with

Bridge Burner's own source is under the licence in `LICENSE`. What is listed
here is the work of others: it stays under its own licences, which `LICENSE`
does not change. The texts of the licences named below are in `licenses/`.

## Linked by Bridge Burner

| | version shipped | licence |
| --- | --- | --- |
| [Qt](https://www.qt.io) (Core, Gui, Widgets, the platform plugins, the picture-format plugins) | 5.15.3 (Linux), 5.15.2 (Windows, Intel Mac), 5.15 as Homebrew has it (Apple-silicon Mac) | LGPL-3.0 (`licenses/LGPL-3.0.txt`, with `licenses/GPL-3.0.txt`, which it builds on) |

Qt is separate files beside the program (`.so` in the AppImage and the
tarball, `.dll` on Windows, in `Contents/Frameworks` of the Mac's
`BridgeBurner.app`), not part of it. You may put builds of your own in their
place: unpack the AppImage with `--appimage-extract` (or use the tarball, the
installed folder on Windows, or the app's folder on a Mac) and replace the
files. Everything Bridge Burner is built and packed with is in `packaging/`,
so the whole of it can be built again from source.

Where Qt's source is:

- Linux: Ubuntu 22.04's packages, unchanged. `apt source
  qtbase-opensource-src` (and `qtwayland-opensource-src`,
  `qtimageformats-opensource-src`) on Ubuntu 22.04, or
  https://packages.ubuntu.com/jammy/.
- Windows and the Intel Mac: Qt 5.15.2 as the Qt Project built it (MinGW on
  Windows, clang on the Mac); its source is at
  https://download.qt.io/archive/qt/5.15/5.15.2/.
- Apple-silicon Mac: Qt as [Homebrew](https://brew.sh) builds it (`brew fetch
  --build-from-source qt@5` gives its source), with the other libraries of
  Homebrew's that Qt uses there (glib, PCRE2, FreeType, the picture formats and
  so on), each under its own licence.

## Built into the program

| | version | licence |
| --- | --- | --- |
| [LibRaw](https://www.libraw.org), which reads RAW files | 0.22.3 | LGPL-2.1 or CDDL-1.0, whichever is chosen (`licenses/LGPL-2.1.txt`, `licenses/CDDL-1.0.txt`) |

LibRaw is compiled into Bridge Burner. Its source, unchanged, and both its
licences are in `third_party/libraw` of Bridge Burner's source
(https://github.com/LMSBAND/BridgeBurner), and the program can be built again
with another LibRaw in its place.

## The rest of each download

- The AppImage and the tarball also carry the shared libraries Qt depends on
  (glib, ICU, FreeType, the X11 and Wayland client libraries and so on), as
  Ubuntu 22.04 ships them and each under its own licence: `apt source
  <package>` there gives the source and the licence of any of them.
- The Windows installer carries GCC's runtime libraries (`libgcc_s_seh-1.dll`,
  `libstdc++-6.dll`, `libwinpthread-1.dll`), under the GPL with the GCC
  Runtime Library Exception and, for winpthreads, the MIT and BSD licences of
  MinGW-w64. The installer itself is made with NSIS (zlib licence).

## Not shipped

Bridge Burner runs darktable, GIMP and FFmpeg if they are installed. It does
not contain them.
