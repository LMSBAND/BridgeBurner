// Where the programs Bridge Burner hands photos to are: darktable (its window
// and its command line), GIMP, ffmpeg. On Linux a native package and a Flatpak
// may both be installed: the newest wins. darktable's window and command line
// always come from the same install, so that what was edited in the one can be
// rendered by the other (an older darktable-cli cannot read newer modules).
#pragma once

#include <QStringList>

namespace bb {

// The command to start each with (the program and what goes before the file),
// empty if it is not installed. Looked up again every five minutes, so
// installing one does not need a restart. They may take a moment the first
// time (each install is asked its version): not for the window's own thread.
QStringList findDarktableCli();
QStringList findDarktable();
QStringList findGimp();
QString findFfmpeg();       // "": not installed
QString findFfprobe();
QString ffmpegVersion();    // the first line of `ffmpeg -version` ("": no ffmpeg)

// A program run to its end: what it printed, and whether it ended well.
struct Ran {
    bool ok = false;
    int code = -1;
    QString out, err;
};
Ran runProgram(const QStringList &command, int timeoutMs);
bool startDetached(const QStringList &command);     // left running on its own
// The folder a file is in, opened in the system's file manager with the file picked out
// in it (or, where that cannot be asked for, just the folder). May take a moment: not for
// the window's own thread.
bool showInFolder(const QString &filepath);

QVector<int> parseVersion(const QString &text);     // "darktable 5.2.1" -> {5, 2, 1}; {} if it has none

}  // namespace bb
