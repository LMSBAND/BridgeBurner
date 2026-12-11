#include "updater.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QSysInfo>
#include <QVersionNumber>

#include <cstdio>

namespace bb {

namespace {

const char *kLatest = "https://api.github.com/repos/LMSBAND/BridgeBurner/releases/latest";

// Fetch a URL with curl or wget: into a file, or (toFile empty) into *out.
bool fetch(const QString &url, const QString &toFile, QByteArray *out, QString *why, const Tick &tick)
{
    why->clear();
    QString program = QStandardPaths::findExecutable("curl");
    QStringList args;
    if (!program.isEmpty()) {
        args << "-fsSL" << "--connect-timeout" << "30" << "-A" << "BridgeBurner" << "-o" << (toFile.isEmpty() ? "-" : toFile) << url;
    } else {
        program = QStandardPaths::findExecutable("wget");
        if (program.isEmpty()) {
            *why = QStringLiteral("Neither curl nor wget is installed.");
            return false;
        }
        args << "-q" << "-T" << "30" << "-U" << "BridgeBurner" << "-O" << (toFile.isEmpty() ? "-" : toFile) << url;
    }
    QProcess p;
    p.start(program, args);
    if (!p.waitForStarted(10000)) {
        *why = QStringLiteral("Could not start %1.").arg(program);
        return false;
    }
    p.closeWriteChannel();
    while (!p.waitForFinished(150)) {
        if (out)
            out->append(p.readAllStandardOutput());
        if (p.state() == QProcess::NotRunning)
            break;
        if (tick && !tick()) {
            p.kill();
            p.waitForFinished(3000);
            return false;       // given up: no reason to give
        }
    }
    if (out)
        out->append(p.readAllStandardOutput());
    if (p.exitStatus() != QProcess::NormalExit || p.exitCode() != 0) {
        const QString said = QString::fromLocal8Bit(p.readAllStandardError()).trimmed();
        *why = said.isEmpty() ? QStringLiteral("%1 failed (%2).").arg(QFileInfo(program).fileName()).arg(p.exitCode()) : said.right(300);
        return false;
    }
    return true;
}

}  // namespace

Release parseRelease(const QByteArray &json)
{
    Release r;
    const QJsonObject o = QJsonDocument::fromJson(json).object();
    r.version = o.value("tag_name").toString();
    if (r.version.startsWith('v'))
        r.version.remove(0, 1);
    r.page = o.value("html_url").toString();
    for (const QJsonValue &v : o.value("assets").toArray()) {
        const QJsonObject asset = v.toObject();
        const QString name = asset.value("name").toString();
        r.files.insert(name, asset.value("browser_download_url").toString());
        r.sizes.insert(name, qint64(asset.value("size").toDouble()));
        r.labels.insert(name, asset.value("label").toString());
    }
    return r;
}

QString updateFileName()
{
#if defined(Q_OS_WIN)
    return QStringLiteral("BridgeBurner-Setup-x86_64.exe");
#elif defined(Q_OS_MAC)
    // (the one this program was built as: an Intel one stays an Intel one, which runs on every Mac it ran on)
    return QSysInfo::buildCpuArchitecture() == QLatin1String("arm64") ? QStringLiteral("BridgeBurner-arm64.dmg") : QStringLiteral("BridgeBurner-x86_64.dmg");
#else
    return QStringLiteral("BridgeBurner-x86_64.AppImage");
#endif
}

bool isNewer(const QString &version, const QString &than)
{
    return QVersionNumber::fromString(version) > QVersionNumber::fromString(than);
}

QByteArray listedChecksum(const QByteArray &sums, const QString &name)
{
    for (const QByteArray &line : sums.split('\n')) {       // "<hex>  <name>", as sha256sum writes it
        const QList<QByteArray> parts = line.simplified().split(' ');
        if (parts.size() != 2)
            continue;
        QByteArray file = parts[1];
        if (file.startsWith('*'))
            file.remove(0, 1);      // (binary mode)
        if (file == name.toUtf8())
            return parts[0].toLower();
    }
    return QByteArray();
}

QByteArray sha256Of(const QString &file)
{
    QFile f(file);
    QCryptographicHash hash(QCryptographicHash::Sha256);
    if (!f.open(QIODevice::ReadOnly) || !hash.addData(&f))
        return QByteArray();
    return hash.result().toHex();
}

QString macBundle()
{
    QDir dir(QCoreApplication::applicationDirPath());       // X.app/Contents/MacOS
    if (dir.dirName() != "MacOS" || !dir.cdUp() || dir.dirName() != "Contents" || !dir.cdUp() || !dir.dirName().endsWith(".app"))
        return QString();
    const QString path = dir.absolutePath();
    if (path.startsWith("/Volumes/") || path.contains("/AppTranslocation/"))
        return QString();
    return path;
}

#ifdef Q_OS_MAC
namespace {
bool ran(const QString &program, const QStringList &args, QString *said = nullptr)
{
    QProcess p;
    p.setProcessChannelMode(QProcess::MergedChannels);
    p.start(program, args);
    const bool ok = p.waitForStarted(10000) && p.waitForFinished(300000) && p.exitStatus() == QProcess::NormalExit && p.exitCode() == 0;
    if (said)
        *said = QString::fromLocal8Bit(p.readAll()).trimmed();
    return ok;
}
}  // namespace

bool replaceBundle(const QString &diskImage, const QString &bundle, bool signedOnly, QString *why)
{
    const QString name = QFileInfo(bundle).fileName(), fresh = bundle + ".new", old = bundle + ".old";
    const QString mount = QDir::tempPath() + "/bridgeburner-update-" + QString::number(QCoreApplication::applicationPid());
    QDir(fresh).removeRecursively();
    QDir(old).removeRecursively();
    QString said;
    if (bundle.isEmpty() || !ran("/usr/bin/hdiutil", {"attach", diskImage, "-nobrowse", "-readonly", "-mountpoint", mount}, &said)) {
        *why = QStringLiteral("The disk image could not be opened. %1").arg(said);
        return false;
    }
    // (the app in it: Bridge Burner's, whatever this one's folder was renamed to)
    QString inside = mount + "/BridgeBurner.app";
    if (!QFileInfo(inside).isDir()) {
        const QStringList apps = QDir(mount).entryList({"*.app"}, QDir::Dirs | QDir::NoDotAndDotDot);
        inside = apps.isEmpty() ? QString() : mount + "/" + apps.first();
    }
    bool ok = !inside.isEmpty() && ran("/usr/bin/ditto", {inside, fresh}, &said);
    if (!ok)
        *why = QStringLiteral("The new Bridge Burner could not be copied beside this one. %1").arg(said);
    ran("/usr/bin/hdiutil", {"detach", mount, "-quiet"});
    if (ok && signedOnly && !ran("/usr/bin/codesign", {"--verify", "--deep", "--strict", fresh}, &said)) {
        ok = false;
        *why = QStringLiteral("The new Bridge Burner's signature does not hold, so it was not installed. %1").arg(said);
    }
    // This one out of the way, the new one in its place; this one back if that fails.
    if (ok && !QDir().rename(bundle, old)) {
        ok = false;
        *why = QStringLiteral("Could not replace %1.").arg(name);
    }
    if (ok && !QDir().rename(fresh, bundle)) {
        QDir().rename(old, bundle);
        ok = false;
        *why = QStringLiteral("Could not replace %1.").arg(name);
    }
    QDir(fresh).removeRecursively();
    QDir(old).removeRecursively();
    QFile::remove(diskImage);
    return ok;
}
#else
bool replaceBundle(const QString &, const QString &, bool, QString *why)
{
    *why = QStringLiteral("Only a Mac has an app to replace.");
    return false;
}
#endif

QString updateTarget()
{
#if defined(Q_OS_WIN) || defined(Q_OS_MAC)
    return QDir::tempPath() + "/" + updateFileName();
#else
    return qEnvironmentVariable("APPIMAGE") + ".new";
#endif
}

bool lookForUpdate(Update *update, QString *why, const Tick &tick)
{
    const QString from = qEnvironmentVariable("BRIDGEBURNER_UPDATE_URL", QString::fromLatin1(kLatest));
    QByteArray answer;
    if (!fetch(from, QString(), &answer, why, tick))
        return false;
    const Release release = parseRelease(answer);
    if (release.version.isEmpty()) {
        *why = QStringLiteral("No release is published there yet.");
        return false;
    }
    *update = Update();
    update->version = release.version;
    update->page = release.page;
    update->newer = isNewer(release.version, QStringLiteral(BB_VERSION));
    update->name = updateFileName();
    update->url = release.files.value(update->name);
    update->size = release.sizes.value(update->name);
    update->sumsUrl = release.files.value("SHA256SUMS");
    // (a Mac build carried over from an older release is that older version: it is what is offered)
    static const QRegularExpression carried(QStringLiteral("^Bridge Burner (\\d+(?:\\.\\d+)*) for "));
    const QRegularExpressionMatch m = carried.match(release.labels.value(update->name));
    if (m.hasMatch()) {
        update->version = m.captured(1);
        update->newer = isNewer(update->version, QStringLiteral(BB_VERSION));
    }
#if defined(Q_OS_WIN)
    const bool swappable = true;
#elif defined(Q_OS_MAC)
    // The app where it was dragged to, if that is somewhere this person may write (Applications is, for whoever put it there).
    const QString bundle = macBundle();
    const bool swappable = !bundle.isEmpty() && QFileInfo(bundle).isWritable() && QFileInfo(QFileInfo(bundle).absolutePath()).isWritable();
#else
    // Only an AppImage is one file that can be swapped for another: a build from
    // source or an unpacked folder is shown where the new one is.
    const QString image = qEnvironmentVariable("APPIMAGE");
    const bool swappable = !image.isEmpty() && QFileInfo(QFileInfo(image).absolutePath()).isWritable();
#endif
    update->replaceable = swappable && !update->url.isEmpty() && !update->sumsUrl.isEmpty();
    return true;
}

bool fetchUpdate(const Update &update, QString *file, QString *why, const Tick &tick)
{
    const QString target = updateTarget();
    QByteArray sums;
    if (!fetch(update.sumsUrl, QString(), &sums, why, tick) || !fetch(update.url, target, nullptr, why, tick)) {
        QFile::remove(target);
        return false;
    }
    // Only what the release's list of checksums vouches for is kept: a download
    // cut short, or a file swapped for another, is not.
    const QByteArray expected = listedChecksum(sums, update.name);
    if (expected.isEmpty() || sha256Of(target) != expected) {
        QFile::remove(target);
        *why = QStringLiteral("The download is not the file the release lists, so it was not installed. "
                              "Try again later, or get it from the release's page.");
        return false;
    }
    *file = target;
    return true;
}

bool putInPlace(const QString &file, QString *why)
{
#ifdef Q_OS_MAC
    return replaceBundle(file, macBundle(), true, why);
#endif
    const QString image = qEnvironmentVariable("APPIMAGE");
    QFile::setPermissions(file, QFile::permissions(image) | QFile::ExeOwner | QFile::ReadOwner | QFile::WriteOwner);
    if (image.isEmpty() || std::rename(QFile::encodeName(file).constData(), QFile::encodeName(image).constData()) != 0) {
        QFile::remove(file);
        *why = QStringLiteral("Could not replace %1.").arg(image);
        return false;
    }
    return true;
}

}  // namespace bb
