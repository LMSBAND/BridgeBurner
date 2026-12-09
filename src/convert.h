// Video conversion with ffmpeg: GoPro's files made into something an editor
// takes (DNxHD, ProRes), or smaller (H.264, H.265).
#pragma once

#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <QVector>

#include <atomic>
#include <functional>

namespace bb {

struct Preset {
    QString id, group, name, description, extension;
    QStringList args;           // what ffmpeg is given between the input and the output
    double sizeMultiplier;      // how large what comes out is, against what went in
    double speed;               // how fast it goes, against the video's own length (0.5: twice as long as it plays)
};
const QVector<Preset> &presets();
const Preset &presetOf(const QString &id);      // (DNxHD 1080p for one it does not know)

QJsonObject videoInfo(const QString &filepath);     // what ffprobe says of it ({}: no ffprobe, or not a video)
bool isGoproName(const QString &filename);          // GH010001.MP4, GOPR0001.MP4, GP010001.MP4, GX010001.MP4
bool isGopro(const QString &filepath);              // by its name, or by what ffprobe says made it

struct Converted {
    bool ok = false;
    QString error, output;
};
// Runs ffmpeg to its end (a while: not for the window's thread). The output
// takes the preset's extension. progress: 0 to 100, as ffmpeg gets through
// the video. stop: set from elsewhere to give up (what was written is removed).
Converted convertVideo(const QString &input, const QString &output, const Preset &preset,
                       const std::function<void(double)> &progress = {}, const std::atomic_bool *stop = nullptr);

}  // namespace bb
