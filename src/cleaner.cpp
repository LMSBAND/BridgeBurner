#include "cleaner.h"

#include "clean.h"
#include "config.h"
#include "light.h"
#include "project.h"
#include "raw.h"

#include <QCoreApplication>
#include <QFileInfo>
#include <QPointer>
#include <QThread>
#include <QTimer>

namespace bb {

BackgroundCleaner::BackgroundCleaner(QObject *parent) : QObject(parent)
{
    // A cleaning that is asked for comes first: the one going on here is let go when one begins.
    m_watch = new QTimer(this);
    m_watch->setInterval(250);
    connect(m_watch, &QTimer::timeout, this, [this] {
        if (m_state && foregroundCleaning())
            m_state->giveWay.store(true);
    });
}

BackgroundCleaner::~BackgroundCleaner()
{
    blockSignals(true);     // (nothing more is said: who would hear it may be gone already)
    end();
    for (std::thread &t : m_threads) {
        if (t.joinable())
            t.join();       // (each gives up at the next stage of the file it is on)
    }
}

void BackgroundCleaner::setProject(const QString &path)
{
    if (path == m_project && m_state)
        return;
    m_project = path;
    settingsChanged();
}

void BackgroundCleaner::settingsChanged()
{
    end();
    if (!m_project.isEmpty() && backgroundClean())
        begin();
}

bool BackgroundCleaner::busy() const
{
    return m_state && m_state->running.load();
}

void BackgroundCleaner::end()
{
    if (!m_state)
        return;
    m_state->quit.store(true);
    m_state->giveWay.store(true);
    m_state.reset();
    m_watch->stop();
    emit said(QString());
}

void BackgroundCleaner::begin()
{
    auto state = std::make_shared<State>();
    m_state = state;
    m_watch->start();
    const QString project = m_project;
    const int iso = backgroundCleanIso();
    const Brightness mode = cleanBrightness();
    const QPointer<BackgroundCleaner> self(this);
    // (said on the window's thread, and only by the run that is still the one going)
    const auto say = [self, state](const QString &text) {
        QMetaObject::invokeMethod(qApp, [self, state, text] {
            if (self && self->m_state == state)
                emit self->said(text);
        }, Qt::QueuedConnection);
    };
    m_threads.emplace_back([=] {
        // which of the project's RAW files it is for: taken at the ISO or above, and not cleaned yet
        QStringList todo;
        for (const QString &file : Project::mediaFiles(project)) {
            if (state->quit.load())
                break;
            if (isRawExt(extOf(file)) && !hasKeptCleaning(file, project) && rawIso(file) >= float(iso))
                todo << file;
        }
        int done = 0;
        for (int i = 0; i < todo.size() && !state->quit.load(); ++i) {
            const QString file = todo[i];
            for (;;) {
                while (foregroundCleaning() && !state->quit.load())
                    QThread::msleep(200);
                if (state->quit.load() || hasKeptCleaning(file, project))
                    break;      // (cleaned in the lightbox meanwhile)
                state->giveWay.store(false);
                say(BackgroundCleaner::tr("Cleaning in the background: %1 (%2 of %3)").arg(QFileInfo(file).fileName()).arg(i + 1).arg(todo.size()));
                const CleanedLight light = cleanLight(file, mode, {}, &state->giveWay, project);
                if (light.isNull() && state->giveWay.load() && !state->quit.load())
                    continue;   // it gave way: again, once the other is done
                if (!light.isNull()) {
                    ++done;
                    QMetaObject::invokeMethod(qApp, [self, state, file] {
                        if (self && self->m_state == state)
                            emit self->cleaned(file);
                    }, Qt::QueuedConnection);
                }
                break;          // done, or it is not a file that can be cleaned
            }
        }
        if (!state->quit.load())
            say(done ? BackgroundCleaner::tr("Cleaned in the background: %n photo(s)", nullptr, done) : QString());
        state->running.store(false);
    });
}

}  // namespace bb
