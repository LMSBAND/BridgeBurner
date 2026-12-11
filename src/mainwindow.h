// The window: Projects (the library's projects as cards), a project's photos
// as a grid with the lightbox over it, Import, Settings.
#pragma once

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
class QScrollArea;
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

private:
    Loader *m_loader;
    QString m_project;
    QVector<FileInfo> m_files;
    QCache<QString, QPixmap> m_pixmaps;
    QSet<QString> m_waiting;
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
    void openPicked();          // ...and shown in the lightbox

signals:
    void back();
    void marked();          // photos were culled or kept

private:
    void show();            // the files the filter lets through, and the numbers
    void showOriginal(const QString &exportPath);   // the photo an export was made from, in the lightbox
    void mark(int row, bool culled);
    void deleteCulled();
    Loader *m_loader;
    Toaster *m_toaster;
    Lightbox *m_lightbox;
    Project m_project;
    QString m_filter = "all";
    bool m_lookedLongest = false;       // the Looked At tab: by how long each was looked at, not by when
    QLineEdit *m_search;    // only the files with this in their name are shown
    FileModel *m_model;
    FileGrid *m_grid;
    QLabel *m_name, *m_total, *m_culled, *m_kept, *m_empty;
    QWidget *m_notesPanel;
    QPlainTextEdit *m_notes;
    QButtonGroup *m_tabs;
    QPushButton *m_exportsTab;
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
    QCheckBox *m_editors;           // the Open in GIMP and Open in darktable buttons shown
};

// ---- the window --------------------------------------------------------------------------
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

    QPushButton *m_navProjects, *m_navImport;
    QDialog *m_settingsDialog = nullptr;
    QString m_cameFrom = "projects";    // what was shown when Import was gone to: Projects goes back to it
    BackgroundCleaner *m_cleaner;
};

}  // namespace bb
