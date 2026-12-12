// The window: Projects (the library's projects as cards), a project's photos
// as a grid with the lightbox over it, Import, Settings.
#pragma once

#include "alike.h"
#include <atomic>
#include <memory>

#include "project.h"

#include <QAbstractListModel>
#include <QCache>
#include <QListView>
#include <QMainWindow>
#include <QPixmap>
#include <QSet>

class QCheckBox;
class QComboBox;
class QDialog;
class QButtonGroup;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QPushButton;
class QStackedWidget;

namespace bb {

class FlowLayout;
class ImportPage;
class Lightbox;
class BackgroundCleaner;
class Loader;
class Toaster;

// ---- the library's projects ----------------------------------------------------------
class ProjectsPage : public QWidget
{
    Q_OBJECT
public:
    explicit ProjectsPage(Toaster *toaster, QWidget *parent = nullptr);
    void reload();
    bool eventFilter(QObject *watched, QEvent *event) override;
    void roll(int by);          // the next project picked (or the one before): a control surface's wheel
    void rollTo(bool last);     // ...the first, or the last
    void openPicked();

signals:
    void opened(const QString &path);

private:
    void remove(const QString &name, const QString &path);
    Toaster *m_toaster;
    QLabel *m_library, *m_empty;
    QVector<QWidget *> m_cardList;
    int m_picked = -1;
    QWidget *m_cards;
    FlowLayout *m_flow;
};

// ---- a project's photos ----------------------------------------------------------------
class FileModel : public QAbstractListModel
{
    Q_OBJECT
public:
    explicit FileModel(Loader *loader, QObject *parent = nullptr);
    void setProject(const QString &path);                   // (its thumbnails are another project's no longer)
    void setFiles(const QVector<FileInfo> &files);
    const QVector<FileInfo> &files() const { return m_files; }
    int rowCount(const QModelIndex &parent = QModelIndex()) const override { return parent.isValid() ? 0 : m_files.size(); }
    QVariant data(const QModelIndex &index, int role) const override;
    const QPixmap *pixmap(int row);                         // null: not read yet (it is asked for)
    void stale(const QString &file);                        // its thumbnail is of an earlier edit
    // what is written on a card besides (BEST, on the best of a set of look-alikes), and said when the mouse is over it
    void setBadges(const QHash<QString, QPair<QString, QString>> &badges) { m_badges = badges; }
    QPair<QString, QString> badge(const QString &file) const { return m_badges.value(file); }

private:
    Loader *m_loader;
    QString m_project;
    QVector<FileInfo> m_files;
    QCache<QString, QPixmap> m_pixmaps;
    QSet<QString> m_waiting;
    QHash<QString, QPair<QString, QString>> m_badges;
    mutable QHash<QString, bool> m_cleaned;     // (read when a card is first painted)
public:
    bool cleaned(int row) const;                // a RAW whose cleaning is kept
    bool keptEdges = true;                      // a kept photo's card edged in green (the Kept tab can turn it off)
    void cleanedNow(const QString &file);       // ...it is now
private:
    void changed(const QString &file);          // (its card or cards drawn again)
public:
};

class FileGrid : public QListView
{
    Q_OBJECT
public:
    explicit FileGrid(QWidget *parent = nullptr);
    static QRect cullButton(const QRect &cell);
    static QRect keepButton(const QRect &cell);

signals:
    void opened(int row);
    void cullClicked(int row);
    void keepClicked(int row);
    void menuAsked(int row, const QPoint &at);       // a right click on a photo; at: on the screen

protected:
    void mouseReleaseEvent(QMouseEvent *event) override;
    void contextMenuEvent(QContextMenuEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void leaveEvent(QEvent *event) override;
};

QString keysTable();         // the keys, as Settings and Help show them

class DetailPage : public QWidget
{
    Q_OBJECT
public:
    DetailPage(Loader *loader, Toaster *toaster, Lightbox *lightbox, QWidget *parent = nullptr);
    bool open(const QString &path);
    bool isOpen() const { return m_project.isOpen(); }
    void refresh();         // from the folder again: files may have been edited elsewhere
    void setFilter(const QString &filter);
    void markShown(bool culled);    // every photo the filter and the search show, culled or kept
    void roll(int by);          // the next photo picked (or the one before): a control surface's wheel
    void rollTo(bool last);     // ...the first, or the last
    void openPicked();          // ...and shown in the lightbox
    void cullRest();
    void cleanedNow(const QString &file) { m_model->cleanedNow(file); }
    // Keep All, Cull All, Cull All but the Best: each can be taken back (Ctrl+Z), the latest first,
    // to what every photo was before it
    bool undoMarks();
    void alikeAgain();          // the look-alikes looked for again, new photos too; the sets made afresh
    bool readingAlikes() const { return m_reading; }
    bool readingTaken() const { return m_takenReading; }
    void setWhen(const QString &when) { m_when = when; refill(); }
    void setShuffled(bool on);
    int alikeSetCount() const { return int(m_sets.size()); }

signals:
    void back();
    void marked();          // photos were culled or kept

private:
    void refill();          // the files the filter lets through, and the numbers
    bool passes(const FileInfo &f) const;   // ...by the state and the kind lit
    void counts();
    QString readingText() const;
    void showOriginal(const QString &exportPath);   // the photo an export was made from, in the lightbox
    void mark(int row, bool culled);
    void deleteCulled();
    Loader *m_loader;
    Toaster *m_toaster;
    Lightbox *m_lightbox;
    Project m_project;
    QString m_filter = "all";       // all (the photos, narrowed by the two below), exports, or looked
    // Unassigned / Kept / Culled, and Images / RAW / Video, taken together: "" is any
    QString m_state, m_kind;
    bool m_alikeOn = false;         // ...and only the look-alikes, in their sets
    // ...and only those taken on a day, or in an hour of it ("2024-06-14", "2024-06-14 19"; "": any time).
    // When each was taken is read from it once, in the background, and kept in the project (.thumbnails/taken.dat).
    QString m_when;
    QComboBox *m_whenBox;
    QHash<QString, QString> m_taken;            // by filename: "yyyy-MM-dd HH:mm"
    QString m_takenOf;
    bool m_takenReading = false;
    void readTaken();
    void whenFill();
    QString takenOf(const FileInfo &f) const;
    // Shuffled: in an order of its own (the same until shuffled again), a RAW and its JPEG together, a set of look-alikes together
    QPushButton *m_shuffle;
    QPushButton *m_keptEdges;       // (with Kept lit: the green edges of the kept photos, or none)
    quint32 m_seed = 0;
    bool m_lookedLongest = false;       // the Looked At tab: by how long each was looked at, not by when
    QLineEdit *m_search;    // only the files with this in their name are shown
    FileModel *m_model;
    FileGrid *m_grid;
    QLabel *m_name, *m_total, *m_culled, *m_kept, *m_empty;
    QWidget *m_notesPanel;
    QPlainTextEdit *m_notes;
    QButtonGroup *m_tabs;
    QPushButton *m_exportsTab;
    // Look-Alikes: photos that are all basically the same, in sets, the best of each first (src/alike.h).
    // Each photo is read once (a RAW and its JPEG as one) and kept in the project's .thumbnails/alike.dat.
    QHash<QString, AlikeReading> m_alike;       // by the photo's stem
    QHash<QString, QString> m_alikeStamp;       // ...and what it was read from (its edit stamp)
    QString m_alikeOf;                          // the project they are of
    QVector<QStringList> m_sets;                // stems, the best first
    QHash<QString, QString> m_why;              // the best of a set's stem: why it is the best
    bool m_reading = false;
    std::shared_ptr<std::atomic<int>> m_readCount;
    int m_readOf = 0;
    QPushButton *m_cullRest, *m_alikeAgain;
    // The sets are kept in the project ("look_alikes" in its metadata) and stay as they are, tags on
    // the photos in every view, until looked for again (Look Again): new photos are not in them until then.
    bool m_alikeRan = false;
    struct Undo { QString project, what; QHash<QString, Project::Mark> was; };     // (only the files it marked)
    QVector<Undo> m_undo;
    void rememberMarks(const QString &what, const QStringList &names);
    void markNames(const QStringList &names, bool culled, const QString &what);
    void readAlikes();
};

// ---- settings ----------------------------------------------------------------------------
class SettingsPage : public QWidget
{
    Q_OBJECT
public:
    SettingsPage(Loader *loader, Toaster *toaster, QWidget *parent = nullptr);
    void reload();

signals:
    void libraryChanged();
    void updatesAsked();
    void coloursPicked(const QString &name);
    void backgroundChanged();       // cleaning in the background was turned on or off, or its ISO changed
    void surfaceChosen();           // another control surface picked

private:
    Loader *m_loader;
    Toaster *m_toaster;
    QLineEdit *m_library;
    QLabel *m_ffmpeg;
    QComboBox *m_brightness;
    QComboBox *m_colours;
    QCheckBox *m_background;
    QComboBox *m_backgroundIso;
    QCheckBox *m_sideBySide;
    QComboBox *m_surfaces;          // which MIDI device is the control surface
    void surfacesFill();
    QCheckBox *m_editors;           // the Open in GIMP and Open in darktable buttons shown
};

// ---- the window --------------------------------------------------------------------------
// A magnifying glass over the whole window (Z, outside the lightbox): wherever the mouse is, what is
// under it larger, in a ring. It takes no clicks; what is under it is clicked as ever.
class Loupe : public QWidget
{
public:
    explicit Loupe(QMainWindow *window);
    void toggle();

protected:
    void paintEvent(QPaintEvent *) override;

private:
    QMainWindow *m_window;
    QTimer *m_follow;
    QPixmap m_under;
    QPoint m_at;
};

class MainWindow : public QMainWindow
{
    Q_OBJECT
public:
    explicit MainWindow(QWidget *parent = nullptr);
    void showView(const QString &view);         // "projects", "detail", "import"
    void showSettings();                        // the settings, in a window of their own over this one
    QDialog *settingsDialog() const { return m_settingsDialog; }
    void openProject(const QString &path);
    void showHelp();
    void showNotice();
    void checkForUpdates();
    bool loupeOn() const { return m_loupe && m_loupe->isVisible(); }
    // A control surface's ways round the window, outside the lightbox:
    QVector<QVector<QPushButton *>> surfaceRows() const;    // the rows of buttons above the photos (or projects), bottom up
    void surfaceMove(int rows, int along);  // up or down a row, or along one (the wheel, rewind and forward)
    void surfacePress();                    // Play or Enter: the photo, project or button there
    QPushButton *surfaceLit() const { return m_surfaceLit; }
    bool eventFilter(QObject *watched, QEvent *event) override;
    DetailPage *detail() const { return m_detail; }
    Lightbox *lightbox() const { return m_lightbox; }
    ImportPage *importPage() const { return m_import; }

protected:
    void resizeEvent(QResizeEvent *event) override;
    void changeEvent(QEvent *event) override;

private:
    Loader *m_loader;
    Toaster *m_toaster;
    QStackedWidget *m_stack;
    ProjectsPage *m_projects;
    DetailPage *m_detail;
    ImportPage *m_import;
    SettingsPage *m_settings;
    Lightbox *m_lightbox;
    class Surface *m_surface = nullptr;      // a control surface, if one is plugged in
    // Where a control surface is in the window: which row (0 the photos or projects; up from
    // there, the rows of buttons above them), and which button of it.
    QVector<QPushButton *> m_navRow;
    int m_surfaceRow = 0, m_surfaceAt = -1;
    QPushButton *m_surfaceLit = nullptr;
    void unlight();             // (the ring taken off the button it is on)
    Loupe *m_loupe = nullptr;

    QPushButton *m_navProjects, *m_navImport;
    QDialog *m_settingsDialog = nullptr;
    QString m_cameFrom = "projects";    // what was shown when Import was gone to: Projects goes back to it
    BackgroundCleaner *m_cleaner;
};

}  // namespace bb
