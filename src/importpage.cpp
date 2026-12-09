#include "importpage.h"

#include "apps.h"
#include "convert.h"
#include "project.h"
#include "widgets.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDate>
#include <QDir>
#include <QEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QMouseEvent>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QRadioButton>
#include <QScrollArea>
#include <QStorageInfo>
#include <QThread>
#include <QTimer>
#include <QVBoxLayout>
#include <QVariant>

namespace bb {

namespace {

QLabel *label(const QString &text, const char *role = nullptr)
{
    auto *l = new QLabel(text);
    if (role)
        l->setProperty("role", QString::fromLatin1(role));
    return l;
}

QFrame *step(const QString &title, QVBoxLayout **box)
{
    auto *frame = new QFrame;
    frame->setProperty("role", "step");
    *box = new QVBoxLayout(frame);
    (*box)->setContentsMargins(18, 14, 18, 16);
    (*box)->setSpacing(8);
    (*box)->addWidget(label(title, "h3"));
    return frame;
}

void restyle(QWidget *w)
{
    w->style()->unpolish(w);
    w->style()->polish(w);
    w->update();
}

}  // namespace

ImportPage::ImportPage(Loader *loader, Toaster *toaster, QWidget *parent) : QWidget(parent), m_loader(loader), m_toaster(toaster)
{
    auto *outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->setSpacing(0);
    auto *bar = new QWidget;
    bar->setObjectName("toolbar");
    bar->setAttribute(Qt::WA_StyledBackground);
    auto *barRow = new QHBoxLayout(bar);
    barRow->setContentsMargins(20, 12, 20, 12);
    barRow->addWidget(label(tr("Import Media"), "h2"));
    barRow->addStretch();
    m_ffmpeg = label(QString());
    barRow->addWidget(m_ffmpeg);
    outer->addWidget(bar);

    auto *scroll = new QScrollArea;
    scroll->setWidgetResizable(true);
    auto *inner = new QWidget;
    auto *page = new QVBoxLayout(inner);
    page->setContentsMargins(24, 20, 24, 20);
    page->setSpacing(16);
    scroll->setWidget(inner);
    outer->addWidget(scroll, 1);
    QVBoxLayout *box;

    // 1: where from
    m_step1 = step(tr("Step 1: Select Source Folder"), &box);
    box->addWidget(label(tr("Source Path")));
    auto *sourceRow = new QHBoxLayout;
    m_source = new QLineEdit;
    m_source->setPlaceholderText(tr("Click Browse or paste a path"));
    sourceRow->addWidget(m_source, 1);
    QPushButton *browse = button(tr("Browse..."));
    sourceRow->addWidget(browse);
    box->addLayout(sourceRow);
    QPushButton *scanButton = button(tr("Scan Folder"), "primary");
    box->addWidget(scanButton, 0, Qt::AlignLeft);
    page->addWidget(m_step1);
    connect(browse, &QPushButton::clicked, this, [this] {
        const QString path = QFileDialog::getExistingDirectory(this, tr("Select Source Folder"), m_source->text().isEmpty() ? QDir::homePath() : m_source->text());
        if (!path.isEmpty()) {
            m_source->setText(path);
            scan();
        }
    });
    connect(scanButton, &QPushButton::clicked, this, &ImportPage::scan);
    connect(m_source, &QLineEdit::returnPressed, this, &ImportPage::scan);

    // 2: what is there
    m_step2 = step(tr("Step 2: Review Found Files"), &box);
    auto *counts = new QHBoxLayout;
    counts->setSpacing(22);
    auto count = [&](const QString &name, QLabel **value, const char *role = nullptr) {
        counts->addWidget(label(name, "stat"));
        *value = label("0", role);
        counts->addWidget(*value);
    };
    count(tr("RAW:"), &m_raw);
    count(tr("JPEG:"), &m_jpeg);
    count(tr("Video:"), &m_video);
    count(tr("GoPro:"), &m_gopro, "warn");
    count(tr("Other:"), &m_other);
    count(tr("Source Size:"), &m_size, "good");
    counts->addStretch();
    box->addLayout(counts);
    auto *disk = new QHBoxLayout;
    disk->setSpacing(22);
    disk->addWidget(label(tr("Target Drive Free:"), "stat"));
    m_freeLabel = label("--");
    disk->addWidget(m_freeLabel);
    disk->addWidget(label(tr("Estimated Required:"), "stat"));
    m_required = label("--");
    disk->addWidget(m_required);
    m_diskWarning = label(tr("Not enough disk space!"), "bad");
    disk->addWidget(m_diskWarning);
    disk->addStretch();
    box->addLayout(disk);
    auto *datesRow = new QHBoxLayout;
    m_datesButton = button(tr("Preview by Date"));
    datesRow->addWidget(m_datesButton);
    datesRow->addWidget(label(tr("See sample photos from each day"), "help"));
    datesRow->addStretch();
    box->addLayout(datesRow);
    m_dates = new QWidget;
    m_datesBox = new QVBoxLayout(m_dates);
    m_datesBox->setContentsMargins(0, 6, 0, 0);
    m_datesBox->setSpacing(10);
    box->addWidget(m_dates);
    m_dates->hide();
    m_daySummary = nullptr;
    page->addWidget(m_step2);
    connect(m_datesButton, &QPushButton::clicked, this, &ImportPage::previewDates);
    connect(m_loader, &Loader::sampleReady, this, [this](const QString &file, const QImage &image) {
        QLabel *at = m_samples.value(file);
        if (!at)
            return;
        if (image.isNull())
            at->setText(isRawExt(extOf(file)) ? tr("RAW") : tr("Error"));
        else
            at->setPixmap(QPixmap::fromImage(image.scaled(at->size(), Qt::KeepAspectRatio, Qt::SmoothTransformation)));
    });

    // 3: where to, and as what
    m_step3 = step(tr("Step 3: Configure Import"), &box);
    box->addWidget(label(tr("Project Mode")));
    auto *mode = new QHBoxLayout;
    m_new = new QRadioButton(tr("Create New Project"));
    m_existing = new QRadioButton(tr("Add to Existing Project"));
    m_new->setChecked(true);
    mode->addWidget(m_new);
    mode->addWidget(m_existing);
    mode->addStretch();
    box->addLayout(mode);
    m_existingGroup = new QWidget;
    auto *existingBox = new QVBoxLayout(m_existingGroup);
    existingBox->setContentsMargins(0, 0, 0, 0);
    existingBox->addWidget(label(tr("Select Project")));
    m_existingProject = new QComboBox;
    m_existingProject->setMaximumWidth(520);
    existingBox->addWidget(m_existingProject);
    m_existingInfo = label(QString(), "help");
    existingBox->addWidget(m_existingInfo);
    box->addWidget(m_existingGroup);
    m_existingGroup->hide();
    m_newGroup = new QWidget;
    auto *newBox = new QVBoxLayout(m_newGroup);
    newBox->setContentsMargins(0, 0, 0, 0);
    newBox->addWidget(label(tr("Project Name")));
    m_projectName = new QLineEdit;
    m_projectName->setObjectName("projectName");
    m_projectName->setPlaceholderText(tr("Summer Vacation 2024"));
    m_projectName->setMaximumWidth(520);
    newBox->addWidget(m_projectName);
    box->addWidget(m_newGroup);
    box->addWidget(label(tr("File Name Prefix")));
    m_prefix = new QLineEdit;
    m_prefix->setObjectName("prefix");
    m_prefix->setPlaceholderText(tr("vacation"));
    m_prefix->setMaximumWidth(520);
    box->addWidget(m_prefix);
    box->addWidget(label(tr("Files will be renamed to prefix_0001.ext, prefix_0002.ext, etc."), "help"));
    box->addWidget(label(tr("Notes (optional)")));
    m_notes = new QPlainTextEdit;
    m_notes->setPlaceholderText(tr("Trip to the beach with family..."));
    m_notes->setFixedHeight(64);
    m_notes->setMaximumWidth(720);
    box->addWidget(m_notes);
    auto *convertRow = new QHBoxLayout;
    m_convert = new QCheckBox(tr("Convert GoPro files for editing"));
    m_convert->setChecked(true);
    convertRow->addWidget(m_convert);
    m_goproWarning = label(QString(), "warn");
    convertRow->addWidget(m_goproWarning);
    convertRow->addStretch();
    box->addLayout(convertRow);
    m_conversion = new QWidget;
    auto *conversionBox = new QVBoxLayout(m_conversion);
    conversionBox->setContentsMargins(26, 0, 0, 0);
    conversionBox->addWidget(label(tr("Conversion Preset")));
    m_preset = new QComboBox;
    m_preset->setMaximumWidth(520);
    for (const Preset &p : presets())
        m_preset->addItem(QStringLiteral("%1  (%2)").arg(p.name, p.group), p.id);
    conversionBox->addWidget(m_preset);
    m_presetAbout = label(QString(), "help");
    conversionBox->addWidget(m_presetAbout);
    box->addWidget(m_conversion);
    m_move = new QCheckBox(tr("Move files (delete originals after import)"));
    box->addWidget(m_move);
    QPushButton *startButton = button(tr("Start Import"), "primary");
    startButton->setMinimumHeight(44);
    box->addWidget(startButton, 0, Qt::AlignLeft);
    page->addWidget(m_step3);
    connect(m_existing, &QRadioButton::toggled, this, [this](bool existing) {
        m_existingGroup->setVisible(existing);
        m_newGroup->setVisible(!existing);
        if (existing)
            loadExisting();
    });
    connect(m_existingProject, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) {
        const QString path = m_existingProject->currentData().toString();
        if (path.isEmpty()) {
            m_existingInfo->clear();
            return;
        }
        const QJsonObject metadata = loadMetadata(path);
        const QString prefix = detectedPrefix(path);
        if (!prefix.isEmpty())
            m_prefix->setText(prefix);
        const QDate created = QDateTime::fromString(metadata.value("created").toString(), Qt::ISODate).date();
        m_existingInfo->setText(tr("Created: %1%2").arg(created.isValid() ? QLocale().toString(created, QLocale::ShortFormat) : tr("Unknown"),
                                                        prefix.isEmpty() ? QString() : tr(" | Prefix: %1").arg(prefix)));
        m_notes->setPlainText(metadata.value("notes").toString());
    });
    connect(m_convert, &QCheckBox::toggled, this, [this](bool on) {
        m_conversion->setVisible(on);
        estimate();
    });
    connect(m_preset, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) { estimate(); });
    connect(startButton, &QPushButton::clicked, this, &ImportPage::start);

    // 4: going
    m_step4 = step(tr("Importing..."), &box);
    m_progress = new QProgressBar;
    m_progress->setRange(0, 1000);
    box->addWidget(m_progress);
    m_progressText = label(tr("Starting import..."));
    m_progressText->setWordWrap(true);
    box->addWidget(m_progressText);
    m_converting = new QWidget;
    auto *convertingBox = new QVBoxLayout(m_converting);
    convertingBox->setContentsMargins(0, 10, 0, 0);
    convertingBox->addWidget(label(tr("Converting Videos"), "h3"));
    m_convertFile = label(QString());
    convertingBox->addWidget(m_convertFile);
    m_convertProgress = new QProgressBar;
    m_convertProgress->setRange(0, 1000);
    convertingBox->addWidget(m_convertProgress);
    m_convertText = label(QString());
    convertingBox->addWidget(m_convertText);
    box->addWidget(m_converting);
    m_stop = button(tr("Stop"), "danger");
    box->addWidget(m_stop, 0, Qt::AlignLeft);
    page->addWidget(m_step4);
    connect(m_stop, &QPushButton::clicked, this, [this] {
        if (m_importer) {
            m_importer->stop();
            m_stop->setEnabled(false);
            m_progressText->setText(tr("Stopping..."));
        } else {
            reset();
        }
    });
    page->addStretch();
    reset();
    estimate();
}

ImportPage::~ImportPage()
{
    if (m_thread) {
        m_importer->stop();
        m_thread->quit();
        m_thread->wait();
    }
}

void ImportPage::shown()
{
    auto version = std::make_shared<QString>();
    m_loader->run(this, [=] { *version = ffmpegVersion(); }, [=] {
        m_ffmpeg->setText(version->isEmpty() ? tr("FFmpeg Not Found") : tr("FFmpeg OK"));
        m_ffmpeg->setProperty("role", version->isEmpty() ? "bad" : "good");
        restyle(m_ffmpeg);
    });
    if (m_existing->isChecked())
        loadExisting();
}

void ImportPage::setSource(const QString &path)
{
    m_source->setText(path);
}

void ImportPage::scan()
{
    const QString path = m_source->text().trimmed();
    if (path.isEmpty()) {
        m_toaster->show(tr("Please enter a source folder path"), "error");
        return;
    }
    if (!QFileInfo(path).isDir()) {
        m_toaster->show(QFileInfo::exists(path) ? tr("Path is not a directory: %1").arg(path) : tr("Path not found: %1").arg(path), "error");
        return;
    }
    m_toaster->show(tr("Scanning folder..."), "info");
    auto result = std::make_shared<ScanResult>();
    m_loader->run(this, [=] { *result = scanFolder(path); }, [=] {
        if (m_source->text().trimmed() != path)
            return;         // another folder was asked for meanwhile
        m_scan = *result;
        m_raw->setText(QString::number(m_scan.raw.size()));
        m_jpeg->setText(QString::number(m_scan.jpeg.size()));
        m_video->setText(QString::number(m_scan.video.size()));
        m_gopro->setText(QString::number(m_scan.gopro.size()));
        m_other->setText(QString::number(m_scan.other.size()));
        m_size->setText(formatSize(m_scan.totalSize));
        m_goproWarning->setText(m_scan.gopro.isEmpty() ? QString() : tr("(%n GoPro files detected!)", nullptr, m_scan.gopro.size()));
        hideDates();
        // How much room there is where the library is (or will be).
        QString at = libraryPath();
        while (!QFileInfo::exists(at) && at != QFileInfo(at).path())
            at = QFileInfo(at).path();
        const QStorageInfo storage(at);
        m_free = storage.isValid() ? storage.bytesAvailable() : 0;
        m_freeLabel->setText(storage.isValid() ? QStringLiteral("%1 (%2)").arg(formatSize(m_free), QDir::toNativeSeparators(storage.rootPath())) : QStringLiteral("--"));
        estimate();
        m_step2->show();
        m_step3->show();
        m_toaster->show(tr("Found %n files", nullptr, m_scan.total()), "success");
    });
}

void ImportPage::estimate()
{
    const Preset &preset = presetOf(m_preset->currentData().toString());
    m_presetAbout->setText(preset.description);
    qint64 needed = m_scan.totalSize;
    if (m_convert->isChecked() && !m_scan.gopro.isEmpty())
        needed = qint64(m_scan.goproSize * preset.sizeMultiplier) + (m_scan.totalSize - m_scan.goproSize);
    m_required->setText(m_scan.total() ? formatSize(needed) : QStringLiteral("--"));
    m_diskWarning->setVisible(m_scan.total() && m_free > 0 && m_free < needed);
}

void ImportPage::previewDates()
{
    const QString path = m_source->text().trimmed();
    if (path.isEmpty()) {
        m_toaster->show(tr("Please enter a source folder first"), "error");
        return;
    }
    hideDates();
    m_dates->show();
    m_datesBox->addWidget(label(tr("Loading date previews..."), "stat"));
    m_datesButton->setEnabled(false);
    auto days = std::make_shared<QVector<DateGroup>>();
    m_loader->run(this, [=] { *days = datePreviews(path); }, [=] {
        m_datesButton->setEnabled(true);
        showDates(*days);
    });
}

void ImportPage::showDates(const QVector<DateGroup> &days)
{
    hideDates();
    m_dates->show();
    if (days.isEmpty()) {
        m_datesBox->addWidget(label(tr("No images found"), "stat"));
        return;
    }
    m_days = days;
    m_haveDates = true;
    auto *actions = new QHBoxLayout;
    QPushButton *all = button(tr("Select All")), *none = button(tr("Deselect All")), *hide = button(tr("Hide Previews"));
    actions->addWidget(all);
    actions->addWidget(none);
    actions->addWidget(hide);
    actions->addStretch();
    auto *actionsHolder = new QWidget;
    actionsHolder->setLayout(actions);
    actions->setContentsMargins(0, 0, 0, 0);
    m_datesBox->addWidget(actionsHolder);
    m_daySummary = label(QString());
    m_datesBox->addWidget(m_daySummary);
    m_datesBox->addWidget(label(tr("Click dates to select/deselect for import"), "help"));
    for (const DateGroup &day : days) {
        auto *frame = new QFrame;
        frame->setProperty("role", "day");
        frame->setProperty("date", day.date);
        frame->setCursor(Qt::PointingHandCursor);
        frame->installEventFilter(this);
        auto *box = new QVBoxLayout(frame);
        box->setContentsMargins(12, 8, 12, 10);
        auto *head = new QHBoxLayout;
        QLabel *tick = label(QString::fromUtf8("\xE2\x9C\x93"), "good");
        tick->setObjectName("tick");
        tick->setFixedWidth(18);
        head->addWidget(tick);
        const QDate date = QDate::fromString(day.date, "yyyy-MM-dd");
        head->addWidget(label(date.isValid() ? QLocale::c().toString(date, "ddd, MMM d, yyyy") : day.date, "title"));
        head->addWidget(label(tr("%n photos", nullptr, day.total) + (day.raws ? tr(" (%1 RAW)").arg(day.raws) : QString()), "stat"));
        head->addStretch();
        box->addLayout(head);
        auto *thumbs = new QHBoxLayout;
        thumbs->setSpacing(8);
        for (const DateSample &sample : day.samples) {
            auto *thumb = new QLabel(QStringLiteral("..."));
            thumb->setFixedSize(150, 112);
            thumb->setAlignment(Qt::AlignCenter);
            thumb->setStyleSheet("background: #000000; color: #808080; border: 2px solid #808080;");
            thumb->setToolTip(sample.filename + (sample.isRaw ? tr(" (RAW)") : QString()));
            thumb->setAttribute(Qt::WA_TransparentForMouseEvents);
            thumbs->addWidget(thumb);
            m_samples.insert(sample.filepath, thumb);
            m_loader->sample(sample.filepath);
        }
        thumbs->addStretch();
        box->addLayout(thumbs);
        m_datesBox->addWidget(frame);
        m_dayFrames.append(frame);
        pick(frame, true);
    }
    connect(all, &QPushButton::clicked, this, [this] {
        for (QFrame *frame : qAsConst(m_dayFrames))
            pick(frame, true);
    });
    connect(none, &QPushButton::clicked, this, [this] {
        for (QFrame *frame : qAsConst(m_dayFrames))
            pick(frame, false);
    });
    connect(hide, &QPushButton::clicked, this, &ImportPage::hideDates);
    summarise();
}

void ImportPage::hideDates()
{
    m_samples.clear();
    m_dayFrames.clear();
    m_days.clear();
    m_picked.clear();
    m_haveDates = false;
    m_daySummary = nullptr;
    while (QLayoutItem *item = m_datesBox->takeAt(0)) {
        delete item->widget();
        delete item;
    }
    m_dates->hide();
}

void ImportPage::pick(QFrame *day, bool picked)
{
    const QString date = day->property("date").toString();
    if (picked)
        m_picked.insert(date);
    else
        m_picked.remove(date);
    day->setProperty("picked", picked);
    if (QLabel *tick = day->findChild<QLabel *>("tick"))
        tick->setText(picked ? QString::fromUtf8("\xE2\x9C\x93") : QString());
    restyle(day);
    summarise();
}

void ImportPage::summarise()
{
    if (!m_daySummary)
        return;
    int images = 0;
    for (const DateGroup &day : m_days) {
        if (m_picked.contains(day.date))
            images += day.total;
    }
    const bool none = m_picked.isEmpty();
    m_daySummary->setText(none ? tr("No dates selected - nothing will be imported") : tr("%1 dates selected, %2 images").arg(m_picked.size()).arg(images));
    m_daySummary->setProperty("role", none ? "warn" : "stat");
    restyle(m_daySummary);
}

bool ImportPage::eventFilter(QObject *watched, QEvent *event)
{
    if (event->type() == QEvent::MouseButtonRelease) {
        auto *frame = qobject_cast<QFrame *>(watched);
        if (frame && m_dayFrames.contains(frame)) {
            pick(frame, !m_picked.contains(frame->property("date").toString()));
            return true;
        }
    }
    return QWidget::eventFilter(watched, event);
}

void ImportPage::loadExisting()
{
    const QString had = m_existingProject->currentData().toString();
    m_existingProject->blockSignals(true);
    m_existingProject->clear();
    m_existingProject->addItem(tr("-- Select Project --"), QString());
    for (const ProjectSummary &p : Project::list(libraryPath()))
        m_existingProject->addItem(tr("%1 (%n files)", nullptr, p.totalFiles).arg(p.name), p.path);
    m_existingProject->setCurrentIndex(qMax(0, m_existingProject->findData(had)));
    m_existingProject->blockSignals(false);
}

void ImportPage::start()
{
    if (m_thread)
        return;
    ImportOptions options;
    if (m_existing->isChecked()) {
        const QString path = m_existingProject->currentData().toString();
        if (path.isEmpty()) {
            m_toaster->show(tr("Please select an existing project"), "error");
            return;
        }
        options.projectName = QDir(path).dirName();
    } else {
        options.projectName = m_projectName->text().trimmed();
        if (options.projectName.isEmpty()) {
            m_toaster->show(tr("Please enter a project name"), "error");
            return;
        }
        if (options.projectName.contains('/') || options.projectName.contains('\\') || options.projectName.startsWith('.')) {
            m_toaster->show(tr("A project name cannot have / or \\ in it, or start with a dot"), "error");
            return;
        }
    }
    options.prefix = m_prefix->text().trimmed();
    if (options.prefix.isEmpty()) {
        m_toaster->show(tr("Please enter a file name prefix"), "error");
        return;
    }
    options.source = m_source->text().trimmed();
    if (options.source.isEmpty() || !QFileInfo(options.source).isDir()) {
        m_toaster->show(tr("Please scan a source folder first"), "error");
        return;
    }
    if (m_haveDates && m_picked.isEmpty()) {
        m_toaster->show(tr("No dates selected - nothing will be imported!"), "error");
        return;
    }
    options.notes = m_notes->toPlainText();
    options.convertGopro = m_convert->isChecked();
    options.preset = m_preset->currentData().toString();
    options.deleteOriginals = m_move->isChecked();
    options.selectedDates = m_haveDates ? m_picked.values() : QStringList();

    m_step1->hide();
    m_step2->hide();
    m_step3->hide();
    m_step4->show();
    m_converting->hide();
    m_stop->setText(tr("Stop"));
    m_stop->setEnabled(true);
    m_progress->setValue(0);
    m_convertProgress->setValue(0);
    m_progressText->setText(tr("Starting import..."));

    m_thread = new QThread(this);
    m_importer = new Importer(options, libraryPath());
    m_importer->moveToThread(m_thread);
    connect(m_thread, &QThread::started, m_importer, &Importer::run);
    connect(m_importer, &Importer::copying, this, [this](int done, int total, const QString &file) {
        m_progress->setValue(total ? done * 1000 / total : 1000);
        m_progressText->setText(tr("Copying %1/%2 files... %3").arg(done).arg(total).arg(file.isEmpty() ? QString() : QStringLiteral("(%1)").arg(file)));
    });
    connect(m_importer, &Importer::converting, this, [this](double percent, int done, int total, const QString &file) {
        m_converting->show();
        m_convertProgress->setValue(int(percent * 10));
        m_convertText->setText(tr("%1/%2 files converted (%3%)").arg(done).arg(total).arg(qRound(percent)));
        m_convertFile->setText(file.isEmpty() ? QString() : tr("Converting: %1").arg(file));
    });
    connect(m_importer, &Importer::finished, this, &ImportPage::finished);
    m_thread->start();
}

void ImportPage::finished(const ImportResult &result)
{
    m_thread->quit();
    m_thread->wait();
    m_importer->deleteLater();
    m_thread->deleteLater();
    m_importer = nullptr;
    m_thread = nullptr;

    m_progress->setValue(1000);
    QString text = result.stopped ? tr("Stopped. ") : tr("Import complete! ");
    text += tr("%1 files (RAW: %2, JPEG: %3, Video: %4)").arg(result.copied()).arg(result.raw).arg(result.jpeg).arg(result.video);
    if (result.toConvert)
        text += tr(", %1 of %2 GoPro videos converted").arg(result.converted).arg(result.toConvert);
    if (!result.errors.isEmpty())
        text += tr("\n%n could not be done:\n", nullptr, result.errors.size()) + result.errors.mid(0, 8).join('\n');
    m_progressText->setText(text);
    m_stop->setText(tr("Done"));
    m_stop->setEnabled(true);
    emit imported();
    if (result.errors.isEmpty() && !result.stopped) {
        m_toaster->show(result.toConvert ? tr("Import and conversion complete!") : tr("Import complete!"), "success");
        QTimer::singleShot(3000, this, [this] {
            if (!m_thread && m_step4->isVisible())
                reset();
        });
    } else {
        m_toaster->show(result.stopped ? tr("Import stopped") : tr("Import finished with errors"), "warning");
    }
}

void ImportPage::reset()
{
    if (m_thread)
        return;
    m_source->clear();
    m_projectName->clear();
    m_prefix->clear();
    m_notes->clear();
    m_convert->setChecked(true);
    m_move->setChecked(false);
    m_new->setChecked(true);
    m_scan = ScanResult();
    hideDates();
    m_goproWarning->clear();
    m_step1->show();
    m_step2->hide();
    m_step3->hide();
    m_step4->hide();
    m_converting->hide();
    m_progress->setValue(0);
    m_convertProgress->setValue(0);
}

}  // namespace bb
