// The lightbox: one photo filling the window, and the keys to go through them
// with. Left and right move, X culls, K keeps (each goes on to the next),
// Space turns a cull around, G, D and J hand the photo to GIMP, to darktable,
// and to the Exports folder as a JPEG. For a RAW file, A puts out sliders for
// its light and colour (light.h) and C cleans it (clean.h): the noise off and
// the blur undone, which takes a while and so is done only when asked for,
// once: it is kept in the project, and from then on the cleaned picture is
// what the sliders work on, what the lightbox shows and what a Quick JPG is
// made of. B shows the photo as it was before any of that, and again takes it
// back. What is shown of a photo is kept by the project at the size it was
// shown at (images.h), and the ones around the photo that is shown are read
// ahead, so that turning to them shows them at once. A video is shown by a
// still of it, and is not opened until it is played.
#pragma once

#include "project.h"

#include "light.h"

#include <QElapsedTimer>
#include <QHash>
#include <QImage>
#include <QPixmap>
#include <QWidget>

#include <atomic>
#include <functional>
#include <memory>

class QCheckBox;
class QComboBox;
class QLabel;
class QPushButton;
class QSlider;
class QTimer;

namespace bb {

class Surface;          // a control surface, if one is plugged in: the sliders on its faders
class Histogram;        // the meter in the sliders' panel: how the shown picture's light is spread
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
    void setSurface(Surface *surface);         // a control surface, the window's: the sliders go on its faders while they are out
    void surfaceRefresh() { surfaceShow(); }    // (it was had again: its faders and screen put as the sliders are)
    bool isOpen() const { return isVisible(); }
    int index() const { return m_index; }     // (the photo shown, of the reel)
    void reload();      // the photo again: it may have been edited in darktable meanwhile
    QString currentFile() const { return m_files.value(m_index).filepath; }
    bool magnifying() const { return m_loupe; }
    bool showsClipping() const { return m_clipping; }
    bool comparing() const { return m_compare; }
    bool panelDetached() const { return m_panelWindow != nullptr; }
    QImage beforePicture() const { return m_beforeImage; }
    Look beforeLook() const { return m_beforeLook; }
    int spotCount() const { return int(m_spots.size()); }
    static bool saveProfile(const QString &name, const Look &look);     // (light and colour only)
    static void removeProfile(const QString &name);
    static QStringList profileNames();
    static Look profile(const QString &name);
    void useProfile(const QString &name);
    void setFoundFaces(const std::vector<Look::Spotlight> &found);      // (for the tests: faces as if found)
    bool cropping() const { return m_cropping; }
    bool glassPinned() const { return m_pinned; }
    QSize magnifiedFrom() const { return m_wholeOf.isEmpty() ? QSize() : m_whole.size(); }     // the whole picture the glass shows a piece of, once it is here

signals:
    void changed();         // a photo was culled or kept
    void exported();        // a Quick JPG was made
    void thumbnailChanged(const QString &file);     // a photo's thumbnail was made again from its adjustments
    void closed();
    void originalAsked(const QString &exportPath);     // the photo an export was made from is wanted

protected:
    void keyPressEvent(QKeyEvent *event) override;
    void paintEvent(QPaintEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void wheelEvent(QWheelEvent *event) override;
    void leaveEvent(QEvent *event) override;
    void changeEvent(QEvent *event) override;
    void contextMenuEvent(QContextMenuEvent *event) override;

private:
    void showCurrent();
    void ask(int index);        // for the photo at index, unless it is had already
    void step(int by);
    void mark(bool culled);
    void quickJpg();
    void clean();               // the shown RAW file cleaned now (again, if it was already)
    void adjust(bool on);       // the sliders put out or away
    void loadSmall();           // the shown RAW file read small, for the sliders to work on: as it is, or cleaned if it was
    void loadPlain(const QString &file, std::function<void()> then);    // ...as it is, small: then() when it is here (or cannot be)
    void startClean(const QString &file, bool again = false);     // again: even if its cleaning was kept
    void dropClean();
    void cleanState();          // what the panel says of the cleaning, and what its button does
    // the photo as it was, shown in place of what was made of it: cropped as the edit is, and as
    // bright (asShot: neither, as the camera had it)
    void before(bool on, bool asShot = false);
    void makeBefore();          // ...that picture made (for Before, and for side by side), if it is not here
    void compare(bool on);      // side by side: the photo as it was on the left, the edit on the right
    void askWholeBefore();      // the photo as it was, whole, for the glass on the left
    QRect fullPictureArea() const;      // where the photo goes, before side by side splits it
    QRect compareArea() const;          // side by side: where the photo as it was goes (the left half)
    QRect beforeRect() const;           // ...and where it is in that
    void crop(bool on);         // cropping: the whole photo with the kept part marked, to be drawn again with the mouse
    Look shownLook() const;     // the Look what is on the screen is developed with
    QRect photoRect() const;    // where the fitted picture is in the lightbox
    double cropShares(bool shift) const;        // the shape held to, as the crop's share of the width over its share of the height (0: any)
    void dragCrop(const QPointF &to, bool shift);
    void holdCropTo(double ratio);              // another shape picked: the crop made that shape, about its middle
    void clipping(bool on);     // what is clipped painted over the photo: red where a colour is full, blue where nothing is left
    void magnify(bool on);      // the magnifying glass: under the pointer, the photo's own places, one to a screen's dot (or more)
    QString wholeKey() const;   // which whole picture the glass wants now: the file, cleaned or not, and with what Look
    void askWhole();            // ...asked for, if it is not here and not on its way
    bool showsAdjusted() const; // what is shown is the picture made here (cleaned, or with the sliders' Look), not the camera's
    bool cleaningNow() const;
    enum { Behind = 2, Ahead = 3 };     // how many photos either side of the one shown are kept read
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
    void colour();              // the sliders and their headings in the colours that are in force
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
    QLabel *m_guide;                    // while adjusting: how the glass and Revive are worked, down the left
    QLabel *m_facts;                    // beside the name: how the shown photo was taken, and how large it is
    QHash<QString, QString> m_factsOf;  // ...read already, for the photos that were shown
    QPushButton *m_close, *m_prev, *m_next, *m_cull, *m_keep, *m_gimp, *m_darktable, *m_quick, *m_play;
    QWidget *m_actions;

    enum { Sliders = 12 };
    QPushButton *m_adjust, *m_cleanButton, *m_before, *m_magnify, *m_clip;
    Histogram *m_histogram;
    QPushButton *m_cropButton;
    bool m_cropping = false;
    double m_crop[4] = {0, 0, 1, 1};    // the shown file's crop, as its Look has it
    int m_quarter = 0;                  // ...and its turns, and its level
    double m_angle = 0;
    QSlider *m_level = nullptr;
    QWidget *m_levelRow;
    bool m_thirds = false;              // the thirds drawn over the photo (T; and always while cropping)
    QSizeF uprightSize() const;         // the shown photo's size upright, before it is turned or levelled
    QPointF turnedOf(double ux, double uy) const;       // a place of it there, in the turned picture (as shares)
    QPointF uprightOf(QPointF turned) const;            // ...and back
    double turnedScale() const;
    void turnBy(int quarters);
    bool eventFilter(QObject *watched, QEvent *event) override;     // (a double click on a slider: back to nought)
    std::vector<Look::Spot> m_heal;     // ...and its healed spots
    // Spotlights: the faces found in the shown photo (and those its Look already has), each with
    // its own light and detail. One is picked by a click on it, and its sliders are on the left.
    std::vector<Look::Spotlight> m_spots;
    std::vector<Look::Spotlight> m_found;       // ...what was found in it (m_foundOf says which)
    QString m_foundOf;
    int m_spotAt = -1;                  // the one picked (-1: none)
    QWidget *m_spotBox;
    QLabel *m_spotName;
    QSlider *m_spotSliders[4] = {};
    QLabel *m_spotValues[4] = {};
    void findFaces();                   // the faces in the shown photo found, if they are not already
    void mergeSpots();                  // what was found, beside what the Look has
    void pickSpot(int at);
    int spotUnder(const QPoint &at) const;      // which spotlight's face is under a place of the lightbox (-1: none)
    QRectF spotRect(const Look::Spotlight &s) const;    // where a spotlight's face is on the screen
    double m_mix[Look::Bands][4] = {};  // ...and its mixer
    int m_mixBand = 0;                  // the band the mixer's three sliders are now for
    Surface *m_surface = nullptr;
    int m_bank = 0;                     // which eight of the sliders are on its faders: the light's (0), or the colour's and the mixer's (1)
    QSlider *surfaceSlider(int strip) const;    // the slider on a fader now (null: none)
    void surfaceShow(int only = -1);    // the faders moved to where the sliders are, and its screen written (only: one strip)
    void surfaceOn(bool on);
    QPushButton *m_mixBands[Look::Bands] = {};
    QSlider *m_mixSliders[4] = {};
    QLabel *m_mixValues[4] = {};
    void mixBand(int band);             // another band picked: the three sliders show what it has
    void mixState();                    // the bands that ask for something are marked
    QVector<QPair<QString, Look>> m_recent;     // the settings last made on other photos, the latest first
    int m_recentAt = -1;                // which of them the sliders now have (-1: this photo's own)
    Look m_own;                         // ...this photo's own, as they were when it was come to
    QPushButton *m_recentBack, *m_recentForth, *m_recentOrder;
    int m_recentHow = 0;                // the order they are stepped through: 0 the latest changed (ever), 1 the most used this session, 2 the latest used this session
    QHash<QString, int> m_usedTimes;    // this session: how often each photo's settings were made or put on another
    QHash<QString, qint64> m_usedLast;  // ...and when last
    void used(const QString &name);
    void recentFill();                  // the list, for the shown photo, in the order picked
    QLabel *m_recentName;
    void recent(int by);                // the sliders set as the next (or the one before) of them has them
    void recentState();
    // Profiles: light and colour settings kept under a name, for any photo in any project (in the
    // settings, "profiles"). Put on a photo, they leave its crop, turns, revived spots and faces as they are.
    QComboBox *m_profiles = nullptr;
    void profilesFill();
    void profilePicked(int index);
    void putOn(Look look);              // the light and colour of `look` on the shown photo, what is its own kept
    // Each photo's own way back, for as long as the program is open: the settings it has had here, one after another.
    struct Past {
        QVector<Look> looks;
        int at = -1;            // which of them it has now
    };
    QHash<QString, Past> m_past;
    bool m_stepping = false;    // (a step back or forward is being made: it is not itself remembered)
    void remember(const QString &file, const Look &look);
    void stepBack(int by);      // undo (1) and redo (-1), of the shown photo's settings
    QPointF pictureShare(const QPoint &at, bool *onIt) const;   // where in the shown picture a place of the lightbox is (0 to 1), through the glass if it is under it
    void healAt(const QPoint &at, double radius);       // a spot healed there (radius: in the lightbox's own dots; 0: the usual size)
    bool unhealAt(const QPoint &at);    // the healed spot there, if there is one, taken off
    bool m_healDrawing = false;         // a circle is being drawn round a spot (Shift, and a drag)
    QPoint m_healFrom, m_healTo;
    void keyReleaseEvent(QKeyEvent *event) override;
    enum { NoDrag, NewCrop, MoveCrop, ResizeCrop };
    enum { Left = 1, Right = 2, Top = 4, Bottom = 8 };
    int m_cropDrag = NoDrag;            // what the mouse is doing to the crop
    int m_cropEdges = 0;                // ...and to which of its edges
    QPointF m_cropStart;                // where that began (as shares of the photo)
    double m_cropWas[4] = {0, 0, 1, 1}; // ...and the crop as it then was
    bool m_cropMoved = false;
    double m_cropRatio = 0;             // the shape it is held to: width over height; 0 any, -1 the photo's own
    QComboBox *m_cropShape;
    bool m_pinned = false;              // the magnifying glass stays where it was clicked
    QPointF m_pinAt;                    // ...there (as shares of the photo)
    bool m_clipping = false;
    QPixmap m_clipped;                  // what is clipped of the fitted picture, to lay over it
    QWidget *m_panel;
    QWidget *m_panelInner;
    // The panel can come away from the lightbox into a window of its own, to be put anywhere,
    // another screen too (kept so, and where it was, in the settings).
    QWidget *m_panelWindow = nullptr;
    QPushButton *m_detach;
    void detach(bool out);
    void showPanel(bool on);
    void slidersOut(const QString &file);
    void dropWhole();
    int glassRadius() const { return qBound(90, qMin(width(), height()) / 5, 220); }      // the magnifying glass's
    bool haveWhole() const { return !m_whole.isNull() && (m_wholeOf == wholeKey() || m_wholeOf.startsWith(currentFile() + "\n")); }   // (the whole picture, read, of the photo shown)
    QTimer *m_thumbSoon;
    bool m_hasLook = false;             // the shown photo has adjustments kept (it is shown with them, sliders out or not)
    void keepThumbnail();
    QSlider *m_sliders[Sliders] = {};
    QPushButton *m_headings[3] = {};    // "Light", "Colour", "Mixer": each folds its section away, or out (kept so)
    QString m_colouredFor;              // the colours the sliders were last given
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
    QString m_lookedAt;                         // the photo being looked at (as the project names it), and since when
    QElapsedTimer m_lookedFor;
    void noteLooked();                          // ...written down, when another is turned to or the lightbox is put away
    std::shared_ptr<std::atomic_bool> m_cleanStop;
    bool m_saveWhenClean = false;               // a Quick JPG was asked for while it was still being cleaned
    QString m_exportAs;                         // ...and where it was said to go (asked once, when it was asked for)
    std::shared_ptr<SmallRaw> m_plain;          // the shown RAW file as it is (not cleaned), small (m_plainOf says which)
    QString m_plainOf;
    bool m_beforeOn = false;                    // the photo as it was is what is shown
    bool m_beforeAsShot = false;                // ...as the camera had it (Shift+B): not cropped, not matched
    Look m_beforeLook;                          // what it was developed with (its crop, and the light that matches)
    bool m_beforeBusy = false, m_beforeAgain = false;
    bool m_compare = false;                     // side by side
    bool m_matchLight = true;                   // ...with the photo as it was as bright as the edit
    QWidget *m_compareBox;
    QPushButton *m_compareButton;
    QCheckBox *m_matchBox;
    QPixmap m_fittedBefore;                     // the photo as it was, at the size it is shown at, side by side
    QString m_fittedBeforeOf;
    QSize m_fittedBeforeIn;
    QImage m_wholeBefore;                       // ...and whole, for the glass (m_wholeBeforeOf says which)
    QString m_wholeBeforeOf;
    bool m_wholeBeforeBusy = false;
    QImage m_beforeImage;                       // ...this (m_beforeOf says of which)
    QString m_beforeOf;
    bool m_loupe = false;                       // the magnifying glass is out
    int m_zoom = 1;                             // screen dots to one of the photo's places
    QPoint m_pointer = QPoint(-1, -1);          // where the pointer is (-1: not over the lightbox)
    QImage m_whole;                             // the picture shown, whole: every place the file has (m_wholeOf says which, as wholeKey() does)
    QString m_wholeOf;
    bool m_wholeBusy = false;                   // one is being made
    std::shared_ptr<CleanedLight> m_plainWhole; // the shown RAW file's light as it is, whole (m_plainWholeOf says which)
    QString m_plainWholeOf;
};

}  // namespace bb
