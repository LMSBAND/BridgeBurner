// The lightbox: one photo filling the window, and the keys to go through them
// with. Left and right move, X culls, K keeps (each goes on to the next),
// Space turns a cull around, G, D and J hand the photo to GIMP, to darktable,
// and to the Exports folder as a JPEG.
#pragma once

#include "project.h"

#include <QHash>
#include <QImage>
#include <QPixmap>
#include <QWidget>

class QLabel;
class QPushButton;

namespace bb {

class Loader;
class Toaster;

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
    void exported();        // a Quick JPG was made
    void closed();

protected:
    void keyPressEvent(QKeyEvent *event) override;
    void paintEvent(QPaintEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;

private:
    void showCurrent();
    void ask(int index);        // for the photo at index, unless it is had already
    void step(int by);
    void mark(bool culled);
    void quickJpg();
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
    QPushButton *m_close, *m_prev, *m_next, *m_cull, *m_keep, *m_gimp, *m_darktable, *m_quick, *m_play;
    QWidget *m_actions;
};

}  // namespace bb
