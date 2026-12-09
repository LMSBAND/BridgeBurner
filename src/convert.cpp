#include "convert.h"

#include "apps.h"
#include "config.h"

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QProcess>
#include <QRegularExpression>

namespace bb {

const QVector<Preset> &presets()
{
    static const QString dnx = "DNxHD/DNxHR (Resolve/Avid)", prores = "Apple ProRes", share = "H.264/H.265 (Sharing)", other = "Other";
    static const QVector<Preset> all = {
        {"dnxhd_1080p", dnx, "DNxHD 1080p", "Avid DNxHD for 1080p editing (DaVinci Resolve compatible)", ".mov",
         {"-c:v", "dnxhd", "-profile:v", "dnxhr_hq", "-pix_fmt", "yuv422p", "-c:a", "pcm_s16le"}, 17.0, 0.8},
        {"dnxhd_4k", dnx, "DNxHR 4K", "Avid DNxHR for 4K editing (DaVinci Resolve compatible)", ".mov",
         {"-c:v", "dnxhd", "-profile:v", "dnxhr_hqx", "-pix_fmt", "yuv422p10le", "-c:a", "pcm_s16le"}, 20.0, 0.4},
        {"prores_proxy", prores, "ProRes Proxy", "Apple ProRes Proxy - smallest ProRes, good for offline editing", ".mov",
         {"-c:v", "prores_ks", "-profile:v", "0", "-pix_fmt", "yuv422p10le", "-c:a", "pcm_s16le"}, 3.0, 0.6},
        {"prores_lt", prores, "ProRes LT", "Apple ProRes LT - good balance of quality and size", ".mov",
         {"-c:v", "prores_ks", "-profile:v", "1", "-pix_fmt", "yuv422p10le", "-c:a", "pcm_s16le"}, 6.0, 0.5},
        {"prores_422", prores, "ProRes 422", "Apple ProRes 422 - standard editing quality", ".mov",
         {"-c:v", "prores_ks", "-profile:v", "2", "-pix_fmt", "yuv422p10le", "-c:a", "pcm_s16le"}, 10.0, 0.4},
        {"prores_hq", prores, "ProRes 422 HQ", "Apple ProRes 422 HQ - high quality mastering", ".mov",
         {"-c:v", "prores_ks", "-profile:v", "3", "-pix_fmt", "yuv422p10le", "-c:a", "pcm_s16le"}, 15.0, 0.35},
        {"h264_high", share, "H.264 High Quality", "H.264/AVC - good for sharing, smaller files", ".mp4",
         {"-c:v", "libx264", "-preset", "slow", "-crf", "18", "-c:a", "aac", "-b:a", "192k"}, 0.8, 0.3},
        {"h264_medium", share, "H.264 Medium", "H.264/AVC - balanced quality and size", ".mp4",
         {"-c:v", "libx264", "-preset", "medium", "-crf", "23", "-c:a", "aac", "-b:a", "128k"}, 0.5, 0.6},
        {"h265_high", share, "H.265 High Quality", "H.265/HEVC - best compression, smaller than H.264", ".mp4",
         {"-c:v", "libx265", "-preset", "slow", "-crf", "20", "-c:a", "aac", "-b:a", "192k"}, 0.5, 0.15},
        {"h265_medium", share, "H.265 Medium", "H.265/HEVC - good compression, fast encode", ".mp4",
         {"-c:v", "libx265", "-preset", "medium", "-crf", "25", "-c:a", "aac", "-b:a", "128k"}, 0.3, 0.25},
        {"copy", other, "Copy (Remux)", "Just copy streams to new container, no re-encoding", ".mov",
         {"-c:v", "copy", "-c:a", "copy"}, 1.0, 10.0},
    };
    return all;
}

const Preset &presetOf(const QString &id)
{
    for (const Preset &p : presets()) {
        if (p.id == id)
            return p;
    }
    return presets().first();
}

QJsonObject videoInfo(const QString &filepath)
{
    const QString ffprobe = findFfprobe();
    if (ffprobe.isEmpty())
        return QJsonObject();
    const Ran r = runProgram({ffprobe, "-v", "quiet", "-print_format", "json", "-show_format", "-show_streams", filepath}, 30000);
    return r.ok ? QJsonDocument::fromJson(r.out.toUtf8()).object() : QJsonObject();
}

bool isGoproName(const QString &filename)
{
    static const QRegularExpression rx(R"(^(?:GH\d{6}|GOPR\d{4}|GP\d{6}|GX\d{6})\.MP4$)");
    return rx.match(QFileInfo(filename).fileName().toUpper()).hasMatch();
}

bool isGopro(const QString &filepath)
{
    if (isGoproName(filepath))
        return true;
    const QJsonObject tags = videoInfo(filepath).value("format").toObject().value("tags").toObject();
    return tags.value("encoder").toString().contains("GoPro") || tags.value("handler_name").toString().contains("GoPro");
}

Converted convertVideo(const QString &input, const QString &output, const Preset &preset,
                       const std::function<void(double)> &progress, const std::atomic_bool *stop)
{
    Converted result;
    const QString ffmpeg = findFfmpeg();
    if (ffmpeg.isEmpty()) {
        result.error = "ffmpeg not found";
        return result;
    }
    if (!QFileInfo::exists(input)) {
        result.error = "Input file not found: " + input;
        return result;
    }
    const QFileInfo out(output);
    result.output = out.absolutePath() + "/" + stemOf(out.fileName()) + preset.extension;
    QDir().mkpath(out.absolutePath());

    const double duration = videoInfo(input).value("format").toObject().value("duration").toString().toDouble();
    // If ffmpeg cannot say how far it is (no duration to measure against), the clock does.
    const double expected = duration > 0 ? duration / preset.speed : 60;

    QProcess p;
    QStringList args{"-y", "-i", input};
    args << preset.args << "-progress" << "pipe:1" << "-nostats" << result.output;
    p.start(ffmpeg, args);
    if (!p.waitForStarted(10000)) {
        result.error = "ffmpeg could not be started: " + p.errorString();
        return result;
    }
    p.closeWriteChannel();
    QElapsedTimer clock;
    clock.start();
    QString said, pending;
    static const QRegularExpression at(R"(out_time_(?:us|ms)=(\d+))");      // (both are microseconds)
    double seen = -1;
    while (p.state() != QProcess::NotRunning) {
        p.waitForReadyRead(500);
        if (stop && stop->load()) {
            p.kill();
            p.waitForFinished(5000);
            QFile::remove(result.output);
            result.error = "Stopped";
            return result;
        }
        said = (said + QString::fromLocal8Bit(p.readAllStandardError())).right(4000);
        pending += QString::fromLatin1(p.readAllStandardOutput());
        const int lastLine = pending.lastIndexOf('\n');
        if (lastLine >= 0) {
            for (auto it = at.globalMatch(pending.left(lastLine)); it.hasNext();)
                seen = it.next().captured(1).toDouble() / 1e6;
            pending = pending.mid(lastLine + 1);
        }
        if (progress) {
            const double percent = duration > 0 && seen >= 0 ? seen / duration * 100 : clock.elapsed() / 1000.0 / expected * 100;
            progress(qBound(0.0, percent, 99.0));
        }
    }
    said = (said + QString::fromLocal8Bit(p.readAllStandardError())).right(4000);
    if (p.exitStatus() == QProcess::NormalExit && p.exitCode() == 0) {
        if (progress)
            progress(100);
        result.ok = true;
    } else {
        QFile::remove(result.output);
        result.error = "ffmpeg failed: " + said.trimmed().right(500);
    }
    return result;
}

}  // namespace bb
