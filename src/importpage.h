// Import: pick a card or folder, see what is on it (and which days), say
// where it goes and what the files are to be called, and watch it go.
#pragma once

#include "importer.h"

#include <QHash>
#include <QSet>
#include <QWidget>

class QCheckBox;
class QComboBox;
class QFrame;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QProgressBar;
class QPushButton;
class QRadioButton;
class QThread;
class QVBoxLayout;

namespace bb {

class Loader;
class Toaster;

class ImportPage : public QWidget
{
    Q_OBJECT
public:
    ImportPage(Loader *loader, Toaster *toaster, QWidget *parent = nullptr);
    ~ImportPage() override;
    void shown();                           // the page was turned to
    void setSource(const QString &path);
    void scan();
    void previewDates();
    void start();                           // the import, as the page is filled in
    void reset();
    bool busy() const { return m_thread != nullptr; }
    bool eventFilter(QObject *watched, QEvent *event) override;

signals:
    void imported();

private:
    void estimate();
    void showDates(const QVector<DateGroup> &days);
    void hideDates();
    void pick(QFrame *day, bool picked);
    void summarise();
    void loadExisting();
    void finished(const ImportResult &result);

    Loader *m_loader;
    Toaster *m_toaster;
    ScanResult m_scan;
    qint64 m_free = 0;
    bool m_haveDates = false;
    QVector<DateGroup> m_days;
    QSet<QString> m_picked;
    QHash<QString, QLabel *> m_samples;     // where each sample photo goes when it is read
    QVector<QFrame *> m_dayFrames;
    QThread *m_thread = nullptr;
    Importer *m_importer = nullptr;

    QFrame *m_step1, *m_step2, *m_step3, *m_step4;
    QLineEdit *m_source, *m_projectName, *m_prefix;
    QLabel *m_ffmpeg, *m_raw, *m_jpeg, *m_video, *m_gopro, *m_other, *m_size, *m_freeLabel, *m_required, *m_diskWarning;
    QLabel *m_daySummary, *m_goproWarning, *m_presetAbout, *m_existingInfo;
    QWidget *m_dates, *m_newGroup, *m_existingGroup, *m_conversion, *m_converting;
    QVBoxLayout *m_datesBox;
    QPushButton *m_datesButton, *m_stop;
    QRadioButton *m_new, *m_existing;
    QComboBox *m_existingProject, *m_preset;
    QPlainTextEdit *m_notes;
    QCheckBox *m_convert, *m_move;
    QProgressBar *m_progress, *m_convertProgress;
    QLabel *m_progressText, *m_convertText, *m_convertFile;
};

}  // namespace bb
