// Check for Updates: is there a newer Bridge Burner where releases are
// published, and if this one can be swapped for another (the AppImage, on
// Windows what the installer put in, on a Mac the app where it was dragged
// to), fetch it and put it in place. Nothing is asked of the network until
// this is chosen.
//
// Releases are GitHub's (LMSBAND/BridgeBurner); BRIDGEBURNER_UPDATE_URL names
// another place that answers in the same form. Files are fetched by curl (or
// wget), which every Windows 10 and nearly every Linux has, so that no TLS
// library has to be shipped. Only a download the release's SHA256SUMS vouches
// for is ever put in place.
#pragma once

#include <QByteArray>
#include <QHash>
#include <QString>

#include <functional>

namespace bb {

struct Release {
    QString version;                    // "3.1.0" (the tag without its v)
    QString page;                       // where a person can download it
    QHash<QString, QString> files;      // each file's name, and where it is fetched from
    QHash<QString, qint64> sizes;
    QHash<QString, QString> labels;     // what a file is shown as: "Bridge Burner 3.4.0 for Mac" (a release may carry an older version's Mac build)
};
Release parseRelease(const QByteArray &json);       // GitHub's answer to releases/latest

struct Update {
    QString version, page;
    QString name, url, sumsUrl;         // the file this machine would take, and the release's list of checksums
    qint64 size = 0;
    bool newer = false;                 // than this one
    bool replaceable = false;           // this program is one file that can be swapped, and the release has it
};
QString updateFileName();                           // BridgeBurner-Setup-x86_64.exe, BridgeBurner-x86_64.AppImage, BridgeBurner-arm64.dmg or -x86_64.dmg
bool isNewer(const QString &version, const QString &than);
QByteArray listedChecksum(const QByteArray &sums, const QString &name);     // from SHA256SUMS, lower case hex ("": not listed)
QByteArray sha256Of(const QString &file);           // lower case hex ("": it cannot be read)

// tick: called a few times a second while something is fetched (to show how
// far it is and keep the window alive); false from it gives up.
using Tick = std::function<bool()>;
// Ask what the newest release is. False: it could not be asked (*why says).
bool lookForUpdate(Update *update, QString *why, const Tick &tick = {});
// Fetch the update's file and check it. *file is where it is. False: it failed
// or was given up (*why is empty then); nothing is left behind.
bool fetchUpdate(const Update &update, QString *file, QString *why, const Tick &tick = {});
QString updateTarget();                             // where fetchUpdate puts it
// The fetched AppImage in this one's place; on a Mac, the app in the fetched disk
// image in this app's place. (Not for Windows: there the file is an installer, to be run.)
bool putInPlace(const QString &file, QString *why);
// On a Mac: the folder this program is the app of ("": it is not in one that can
// be replaced: run from a disk image, or from where macOS runs an app that was
// never moved out of Downloads).
QString macBundle();
// On a Mac: the app in a disk image put where `bundle` is, which is kept until
// the new one is whole. signedOnly: only an app whose signature holds.
bool replaceBundle(const QString &diskImage, const QString &bundle, bool signedOnly, QString *why);

}  // namespace bb
