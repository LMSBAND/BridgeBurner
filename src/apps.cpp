#include "apps.h"

#include <QUrl>
#include <QDesktopServices>
#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QHash>
#include <QMutex>
#include <QProcess>
#include <QRegularExpression>
#include <QStandardPaths>

namespace bb {

namespace {

#ifndef Q_OS_WIN
const char *kDarktableFlatpak = "org.darktable.Darktable";
const char *kGimpFlatpak = "org.gimp.GIMP";
const qint64 kLookAgainMs = 300 * 1000;

struct Darktable {
    QStringList gui, cli;
};

struct Found {
    qint64 when = 0;
    Darktable darktable;
    QStringList gimp;
};
QMutex g_mutex;
QHash<QString, Found> g_found;

QVector<int> versionOf(const QStringList &command)
{
    const Ran r = runProgram(command, 20000);
    return parseVersion(r.out + r.err);
}

// The version of an installed Flatpak; {} if it is not installed.
QVector<int> flatpakVersion(const char *app)
{
    if (QStandardPaths::findExecutable("flatpak").isEmpty())
        return {};
    const Ran r = runProgram({"flatpak", "info", QString::fromLatin1(app)}, 20000);
    if (!r.ok)
        return {};
    static const QRegularExpression line(R"(^\s*Version:\s*(\S+))", QRegularExpression::MultilineOption);
    const auto m = line.match(r.out);
    const QVector<int> version = m.hasMatch() ? parseVersion(m.captured(1)) : QVector<int>();
    return version.isEmpty() ? QVector<int>{0} : version;       // installed, but it does not say which: it counts as the oldest
}

bool newer(const QVector<int> &a, const QVector<int> &b)
{
    return std::lexicographical_compare(b.begin(), b.end(), a.begin(), a.end());
}

Darktable linuxDarktable()
{
    Darktable best;
    QVector<int> bestVersion;
    const QString cli = QStandardPaths::findExecutable("darktable-cli"), gui = QStandardPaths::findExecutable("darktable");
    if (!cli.isEmpty() || !gui.isEmpty()) {
        bestVersion = versionOf({cli.isEmpty() ? gui : cli, "--version"});
        if (bestVersion.isEmpty())
            bestVersion = {0};
        if (!gui.isEmpty())
            best.gui = QStringList{gui};
        if (!cli.isEmpty())
            best.cli = QStringList{cli};
    }
    const QVector<int> flatpak = flatpakVersion(kDarktableFlatpak);
    if (!flatpak.isEmpty() && (bestVersion.isEmpty() || newer(flatpak, bestVersion))) {
        best.gui = QStringList{"flatpak", "run", kDarktableFlatpak};
        best.cli = QStringList{"flatpak", "run", "--command=darktable-cli", kDarktableFlatpak};
    }
    return best;
}

QStringList linuxGimp()
{
    QStringList best;
    QVector<int> bestVersion;
    for (const char *name : {"gimp-3", "gimp-3.0", "gimp"}) {
        const QString exe = QStandardPaths::findExecutable(name);
        if (exe.isEmpty())
            continue;
        QVector<int> version = versionOf({exe, "--version"});
        if (version.isEmpty())
            version = {0};
        if (best.isEmpty() || newer(version, bestVersion)) {
            best = QStringList{exe};
            bestVersion = version;
        }
    }
    const QVector<int> flatpak = flatpakVersion(kGimpFlatpak);
    if (!flatpak.isEmpty() && (best.isEmpty() || newer(flatpak, bestVersion)))
        best = QStringList{"flatpak", "run", kGimpFlatpak};
    return best;
}

Found lookedUp(const QString &what)
{
    QMutexLocker lock(&g_mutex);
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    Found &f = g_found[what];
    if (f.when && now - f.when < kLookAgainMs)
        return f;
    if (what == "darktable")
        f.darktable = linuxDarktable();
    else
        f.gimp = linuxGimp();
    f.when = now;
    return f;
}

#else
QStringList ifThere(const QString &path)
{
    return QFileInfo::exists(path) ? QStringList{path} : QStringList();
}
#endif

}  // namespace

QVector<int> parseVersion(const QString &text)
{
    static const QRegularExpression rx(R"((\d+)\.(\d+)(?:\.(\d+))?)");
    const auto m = rx.match(text);
    if (!m.hasMatch())
        return {};
    return {m.captured(1).toInt(), m.captured(2).toInt(), m.captured(3).toInt()};
}

Ran runProgram(const QStringList &command, int timeoutMs)
{
    Ran ran;
    if (command.isEmpty())
        return ran;
    QProcess p;
    p.start(command.first(), command.mid(1));
    if (!p.waitForStarted(10000)) {
        ran.err = p.errorString();
        return ran;
    }
    p.closeWriteChannel();
    if (!p.waitForFinished(timeoutMs)) {
        p.kill();
        p.waitForFinished(3000);
        ran.err = QStringLiteral("timed out");
        return ran;
    }
    ran.code = p.exitCode();
    ran.out = QString::fromLocal8Bit(p.readAllStandardOutput());
    ran.err = QString::fromLocal8Bit(p.readAllStandardError());
    ran.ok = p.exitStatus() == QProcess::NormalExit && ran.code == 0;
    return ran;
}

bool startDetached(const QStringList &command)
{
    return !command.isEmpty() && QProcess::startDetached(command.first(), command.mid(1));
}

bool showInFolder(const QString &filepath)
{
    const QFileInfo info(filepath);
#if defined(Q_OS_WIN)
    return QProcess::startDetached("explorer", {"/select,", QDir::toNativeSeparators(info.absoluteFilePath())});
#elif defined(Q_OS_MAC)
    return QProcess::startDetached("open", {"-R", info.absoluteFilePath()});
#else
    // What the file managers on Linux agree on (Dolphin, Nautilus, Nemo, Thunar): asked over D-Bus.
    const QString url = QString::fromLatin1(QUrl::fromLocalFile(info.absoluteFilePath()).toEncoded());
    if (runProgram({"dbus-send", "--session", "--print-reply", "--dest=org.freedesktop.FileManager1", "--type=method_call",
                    "/org/freedesktop/FileManager1", "org.freedesktop.FileManager1.ShowItems", "array:string:" + url, "string:"}, 5000).ok)
        return true;
    return QDesktopServices::openUrl(QUrl::fromLocalFile(info.absolutePath()));     // none that answers: the folder alone
#endif
}

QStringList findDarktableCli()
{
#ifdef Q_OS_MAC
    if (QFileInfo::exists("/Applications/darktable.app/Contents/MacOS/darktable-cli"))
        return {"/Applications/darktable.app/Contents/MacOS/darktable-cli"};
#endif
#ifdef Q_OS_WIN
    return ifThere("C:/Program Files/darktable/bin/darktable-cli.exe");
#else
    return lookedUp("darktable").darktable.cli;
#endif
}

QStringList findDarktable()
{
#ifdef Q_OS_MAC
    if (QFileInfo::exists("/Applications/darktable.app/Contents/MacOS/darktable"))
        return {"/Applications/darktable.app/Contents/MacOS/darktable"};
#endif
#ifdef Q_OS_WIN
    return ifThere("C:/Program Files/darktable/bin/darktable.exe");
#else
    return lookedUp("darktable").darktable.gui;
#endif
}

QStringList findGimp()
{
#ifdef Q_OS_MAC
    if (QFileInfo::exists("/Applications/GIMP.app/Contents/MacOS/gimp"))
        return {"/Applications/GIMP.app/Contents/MacOS/gimp"};
#endif
#ifdef Q_OS_WIN
    // GIMP 3 from the Microsoft Store is started by its alias (which a look at
    // the disk does not always find: it is tried even if it does not seem to be there).
    const QString alias = QDir::homePath() + "/AppData/Local/Microsoft/WindowsApps/gimp-3.exe";
    QStringList found = ifThere(alias);
    if (found.isEmpty()) {
        const QString exe = QStandardPaths::findExecutable("gimp-3");
        found = QStringList{exe.isEmpty() ? alias : exe};
    }
    return found;
#else
    return lookedUp("gimp").gimp;
#endif
}

QString findFfmpeg()
{
    const QString inPath = QStandardPaths::findExecutable("ffmpeg");
    if (!inPath.isEmpty())
        return inPath;
#ifdef Q_OS_WIN
    for (const QString &path : {QStringLiteral("C:/ffmpeg/bin/ffmpeg.exe"), QStringLiteral("C:/Program Files/ffmpeg/bin/ffmpeg.exe"),
                                QStringLiteral("C:/Program Files (x86)/ffmpeg/bin/ffmpeg.exe"), QDir::homePath() + "/ffmpeg/bin/ffmpeg.exe",
                                QCoreApplication::applicationDirPath() + "/ffmpeg/bin/ffmpeg.exe"}) {
        if (QFileInfo::exists(path))
            return path;
    }
#endif
    return QString();
}

QString findFfprobe()
{
    const QString ffmpeg = findFfmpeg();
    if (!ffmpeg.isEmpty()) {
        const QFileInfo info(ffmpeg);
        const QString beside = info.absolutePath() + "/" + info.fileName().replace("ffmpeg", "ffprobe");
        if (QFileInfo::exists(beside))
            return beside;
    }
    return QStandardPaths::findExecutable("ffprobe");
}

QString ffmpegVersion()
{
    const QString ffmpeg = findFfmpeg();
    if (ffmpeg.isEmpty())
        return QString();
    const Ran r = runProgram({ffmpeg, "-version"}, 10000);
    return r.ok ? r.out.section('\n', 0, 0).trimmed() : QString();
}

}  // namespace bb
