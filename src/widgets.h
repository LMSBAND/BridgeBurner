// What the windows are made with: the look (the 90s, as the web one had it),
// a layout that wraps, messages that come up in a corner and go away, and the
// worker that reads pictures without holding the window up.
#pragma once

#include <QList>
#include <QUrl>
#include <QHash>
#include <QImage>
#include <QLayout>
#include <QObject>
#include <QSet>
#include <QStyle>
#include <QThreadPool>
#include <QVector>

#include <functional>

class QLabel;
class QMenu;
class QPushButton;

class QComboBox;

namespace bb {

namespace colour {
extern const char *const lime, *const silver, *const gray, *const black, *const white, *const danger;
}
// The colours of the window. The first scheme is Bridge Burner's own, which
// the LMS programs share; the others are for whoever would rather look at
// something else (Settings > Colours). What says something by its colour
// (kept is green, culled is red) is the same in all of them.
struct Scheme {
    QString name;       // in the settings
    QString ground;     // the window
    QString panel;      // bars and boxes on it
    QString card;       // a project, a picture's cell
    QString bar;        // the top of the window, frames (white is written on it)
    QString accent;     // what is written and drawn on the ground
    QString hot;        // what is under the mouse, or picked (white is written on it)
    QString mark;       // headings, what stands out
    QString button;     // buttons, and the quiet text (black is written on it)
    QString well;       // where something is typed
    QString ink;        // ...and what is typed there
    QString loud() const { return qGray(QColor(hot).rgb()) < 120 ? accent : hot; }     // (what stands out on the ground: hot, unless it is too dark to)
};
const QVector<Scheme> &schemes();
const Scheme &scheme();                     // the one in force
void setScheme(const QString &name);        // (one that is not known: the first)

QString theme();        // the style sheet the window wears, in the scheme in force
// The pictures compiled into the program (:/shakebot.gif, the icon). They are in
// a library, which a program has to ask for by name: before the first window.
void initResources();
QPushButton *button(const QString &text, const char *kind = nullptr);       // kind: "primary", "danger", "success", "nav", "tab", "link"
// A box to choose one of several from. What it lets down is a list under it,
// drawn whole by the style sheet: solid, in a frame, so that what is behind it
// neither shows through nor is taken for part of it.
QComboBox *dropdown();
// A folder picked: "" if none was. Its side list has the home folder and every drive that is
// mounted (Qt's own picker, which the downloads use on Linux, lists no drives of its own:
// on Fedora they are under /run/media, on Ubuntu /media, on a Mac /Volumes).
QString pickFolder(QWidget *parent, const QString &title, const QString &from);
QList<QUrl> driveUrls();        // ...those drives: what is mounted and is not the system's own

// Lays its widgets out left to right, and on to the next row when one is full.
class FlowLayout : public QLayout
{
public:
    explicit FlowLayout(QWidget *parent = nullptr, int margin = 0, int spacing = 12);
    ~FlowLayout() override;
    void addItem(QLayoutItem *item) override { m_items.append(item); invalidate(); }      // (asks for a layout even when the page is hidden)
    int count() const override { return m_items.size(); }
    QLayoutItem *itemAt(int index) const override { return m_items.value(index); }
    QLayoutItem *takeAt(int index) override { return index >= 0 && index < m_items.size() ? m_items.takeAt(index) : nullptr; }
    Qt::Orientations expandingDirections() const override { return {}; }
    bool hasHeightForWidth() const override { return true; }
    int heightForWidth(int width) const override { return arrange(QRect(0, 0, width, 0), false); }
    void setGeometry(const QRect &rect) override;
    QSize sizeHint() const override { return minimumSize(); }
    QSize minimumSize() const override;
    void clear();       // and delete the widgets

private:
    int arrange(const QRect &rect, bool apply) const;
    QVector<QLayoutItem *> m_items;
};

// Messages in the window's bottom right corner, each for three seconds.
class Toaster : public QObject
{
    Q_OBJECT
public:
    explicit Toaster(QWidget *window);
    void show(const QString &message, const QString &kind = "info");        // kind: info, success, error, warning
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    void place();
    QWidget *m_window;
    QVector<QLabel *> m_toasts;
};

// Work done off the window's thread: pictures read and made, and anything else that takes a while.
class Loader : public QObject
{
    Q_OBJECT
public:
    explicit Loader(QObject *parent = nullptr);
    ~Loader() override;
    // A file's thumbnail (made if the project has none yet): thumbnailReady says when.
    void thumbnail(const QString &file, const QString &projectPath);
    // ...made and kept in the project, for later: nothing is said. These wait for the ones that are asked for.
    void prepare(const QString &file, const QString &projectPath);
    void sample(const QString &file);                               // a small picture of a file that is in no project: sampleReady
    void preview(const QString &file, const QString &projectPath, int bound, int serial);   // what the lightbox shows: previewReady
    // ...made and kept in the project, for when it is turned to: nothing is said. Behind everything else that is asked for.
    void prepareView(const QString &file, const QString &projectPath, int bound);
    // work, off the window's thread; then, back on it, when the work is done (if `owner` is still there).
    void run(QObject *owner, std::function<void()> work, std::function<void()> then);

signals:
    void thumbnailReady(const QString &file, const QImage &image);
    void sampleReady(const QString &file, const QImage &image);
    void previewReady(const QString &file, const QImage &image, int serial);

private:
    QThreadPool m_pool, m_urgent;
};

// What a right click on a photo brings up: Copy (the picture, and the file itself: what it
// is pasted into takes the one it wants), Copy Path, Open Containing Folder. To be shown
// with popup(); it goes when it is done with.
// shown: the picture to copy, if it is not simply the file's own (null: read from the file).
QMenu *photoMenu(QWidget *parent, const QString &filepath, bool isPicture, Loader *loader, Toaster *toaster, const QImage &shown = QImage());

}  // namespace bb
