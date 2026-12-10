// The lightbox: one photo filling the window, and the keys to go through them
// with. Left and right move, X culls, K keeps (each goes on to the next),
// Space turns a cull around, G, D and J hand the photo to GIMP, to darktable,
// and to the Exports folder as a JPEG. For a RAW file, C makes a cleaned JPEG
// (clean.h) and A puts out sliders for its light and colour (light.h): the file
// is cleaned then, once, and it is the cleaned picture that the sliders work on
// and the lightbox shows. Nothing is written until a Clean JPG is asked for.
#pragma once

#include "project.h"

#include <QHash>
#include <QImage>
#include <QPixmap>
#include <QWidget>

#include <atomic>
#include <memory>

class QLabel;
class QPushButton;
class QSlider;
class QTimer;

namespace bb {

class Loader;
class Toaster;
struct CleanedLight;
struct SmallRaw;        // a RAW file, small enough to develop again as a slider moves

class Lightbox : public QWidget
{
    Q_OBJECT
public:
    Lightbox(Loader *loader, Toaster *toaster, QWidget *parent);
    void open(Project *project, const QVector<FileInfo> &files, int index);
    void shut();
    bool isOpen() const { return isVisible(); }
    void reload();      // the photo again: it may have been edited in darktable meanwhile
    QString currentFile() const { return m_files.value(m_index).filepath; }

signals:
    void changed();         // a photo was culled or kept
    void exported();        // a Quick JPG or a Clean JPG was made
    void closed();
    void originalAsked(const QString &exportPath);     // the photo an export was made from is wanted

protected:
    void keyPressEvent(QKeyEvent *event) override;
    void paintEvent(QPaintEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void contextMenuEvent(QContextMenuEvent *event) override;

private:
    void showCurrent();
    void ask(int index);        // for the photo at index, unless it is had already
    void step(int by);
    void mark(bool culled);
    void quickJpg();
    void cleanJpg();
    void adjust(bool on);       // the sliders put out or away
    void loadSmall();           // the shown RAW file read small, for the sliders to work on: quickly as it is, then cleaned
    void startClean(const QString &file, bool again = false);     // again: even if its cleaning was kept
    void dropClean();
    void render();              // it developed with the sliders' Look: what is then shown
    void lookChanged();
    void keepLook();            // a changed Look written to the project now, if one is waiting to be
    Look slidersLook() const;
    void slidersTo(const Look &look);
    void openInDarktable();
    void openInGimp();
    void gimpWith(const QString &path, bool convert);
    void play();
    void arrange();
    QRect pictureArea() const;

    Loader *m_loader;
    Toaster *m_toaster;
    Project *m_project = nullptr;
    QVector<FileInfo> m_files;
    int m_index = 0;
    int m_bound = 2000;
    QHash<QString, QImage> m_had;       // the photos around the one that is shown, read already
    QPixmap m_fitted;                   // the one that is shown, at the size it is shown at
    QString m_fittedOf;
    QSize m_fittedIn;
    bool m_busy = false;                // something is being exported or converted
    QDateTime m_editedAt;               // when darktable last wrote the shown photo's sidecar, as of when it was read

    QLabel *m_name, *m_counter;
    QPushButton *m_close, *m_prev, *m_next, *m_cull, *m_keep, *m_gimp, *m_darktable, *m_quick, *m_clean, *m_play;
    QWidget *m_actions;

    enum { Sliders = 8 };
    QPushButton *m_adjust;
    QWidget *m_panel;
    QSlider *m_sliders[Sliders];
    QLabel *m_values[Sliders];
    QTimer *m_keep_soon;
    std::shared_ptr<SmallRaw> m_small;  // the shown RAW file, small (m_smallOf says which)
    QString m_smallOf;
    QImage m_adjusted;                  // it with the Look on (m_adjustedOf says which)
    QString m_adjustedOf;
    bool m_rendering = false, m_renderAgain = false;
    QString m_lookOf;                   // the file whose changed Look is waiting to be written
    Look m_lookWaiting;
    QLabel *m_cleanNote;                        // how the cleaning is getting on
    std::shared_ptr<CleanedLight> m_cleaned;    // the shown RAW file cleaned and sharpened, whole, once that is done
    QString m_cleanOf;                          // the file that is being cleaned, or was
    std::shared_ptr<std::atomic_bool> m_cleanStop;
    bool m_saveWhenClean = false;               // a Clean JPG was asked for while it was still being cleaned
};

}  // namespace bb
