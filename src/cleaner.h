// Cleaning behind the window's back (Settings > Clean in the background).
//
// While a project is open, its RAW files that are kept (not the culled ones,
// nor those nothing was said of yet: only what is going to be used), were
// taken at the settings' ISO or above, and were not cleaned yet, are cleaned
// one after another (clean.h) and the cleaning kept in the project: come to
// in the lightbox later, such a photo is clean already. When a photo is kept,
// it is looked at again. A cleaning takes every core, so there is one at a time, and
// it gives way to one that is asked for in the lightbox (Foreground, clean.h):
// the file it was on is begun again afterwards.
#pragma once

#include <QObject>
#include <QString>

#include <atomic>
#include <memory>
#include <thread>
#include <vector>

class QTimer;

namespace bb {

class BackgroundCleaner : public QObject
{
    Q_OBJECT
public:
    explicit BackgroundCleaner(QObject *parent = nullptr);
    ~BackgroundCleaner() override;
    void setProject(const QString &path);       // the project that is open ("": none)
    void settingsChanged();                     // turned on or off, or another ISO: begun again as they now are
    void marksChanged();                        // photos were kept or culled: which files it is for is looked at again
    bool busy() const;

signals:
    void said(const QString &text);             // what it is doing, for the foot of the window ("": nothing)
    void cleaned(const QString &file);          // a file was cleaned, and kept

private:
    struct State {
        std::atomic_bool quit{false};           // this run is over
        std::atomic_bool giveWay{false};        // the file it is on is to be let go (and begun again)
        std::atomic_bool running{true};
        std::atomic_bool again{false};          // what was kept has changed since the files were listed
    };
    void begin();
    void end();
    QString m_project;
    std::shared_ptr<State> m_state;             // of the run that is going, if one is
    std::vector<std::thread> m_threads;         // every run there was: each ends soon after it is told to
    QTimer *m_watch;
};

}  // namespace bb
