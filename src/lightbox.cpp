#include "lightbox.h"

#include "apps.h"
#include "clean.h"
#include "images.h"
#include "raw.h"
#include "widgets.h"

#include <QDesktopServices>
#include <QDialog>
#include <QFileInfo>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QMenu>
#include <QMessageBox>
#include <QLabel>
#include <QPainter>
#include <QPainterPath>
#include <QPointer>
#include <QPushButton>
#include <QScreen>
#include <QSlider>
#include <QStyle>
#include <QStyleFactory>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>
#include <QWheelEvent>

namespace bb {

struct SmallRaw {
    Grid srgb[3];       // linear sRGB
    RawFrame frame;     // (without its readings)
    double gain = 1;    // how bright it starts out
};

namespace {
const int kPanelWidth = 250;

// A RAW file as it is, small enough to develop again as a slider moves. Null if it cannot be read.
std::shared_ptr<SmallRaw> readSmall(const QString &file, Brightness mode)
{
    RawFile raw(file);
    Grid half[3];
    if (!raw.isOpen() || !raw.linear(nullptr, half, true))
        return nullptr;
    auto small = std::make_shared<SmallRaw>();
    const int by = qMax(1, qMax(half[0].w, half[0].h) / 1400);
    for (int c = 0; c < 3; ++c)
        small->srgb[c] = shrunk(half[c], by);
    small->frame = raw.frame();
    small->frame.mosaic.clear();
    toSrgb(small->srgb, small->frame);
    small->gain = baseGain(small->srgb, mode, mode == Brightness::Camera ? rawPreview(file, 512) : QImage());
    return small;
}
// The sliders, in the order they are shown: each from -100 to 100.
const char *const kSliderNames[] = {QT_TRANSLATE_NOOP("bb::Lightbox", "Exposure"), QT_TRANSLATE_NOOP("bb::Lightbox", "Contrast"),
                                    QT_TRANSLATE_NOOP("bb::Lightbox", "Highlights"), QT_TRANSLATE_NOOP("bb::Lightbox", "Shadows"),
                                    QT_TRANSLATE_NOOP("bb::Lightbox", "Vignette"),
                                    QT_TRANSLATE_NOOP("bb::Lightbox", "Warmth"), QT_TRANSLATE_NOOP("bb::Lightbox", "Tint"),
                                    QT_TRANSLATE_NOOP("bb::Lightbox", "Vibrance"), QT_TRANSLATE_NOOP("bb::Lightbox", "Saturation")};
const int kFirstOfColour = 5;       // (the sliders before it are the light's)
}  // namespace

Lightbox::Lightbox(Loader *loader, Toaster *toaster, QWidget *parent) : QWidget(parent), m_loader(loader), m_toaster(toaster)
{
    setFocusPolicy(Qt::StrongFocus);
    setAutoFillBackground(false);
    hide();

    m_close = button(QString::fromUtf8("\xC3\x97"), "x");
    m_prev = button(QString::fromUtf8("\xE2\x86\x90"), "arrow");
    m_next = button(QString::fromUtf8("\xE2\x86\x92"), "arrow");
    for (QPushButton *b : {m_close, m_prev, m_next})
        b->setParent(this);
    m_facts = new QLabel(this);
    m_facts->setObjectName("facts");
    m_facts->setStyleSheet("color: #B0B0B0;");
    m_name = new QLabel(this);
    m_counter = new QLabel(this);
    m_name->setStyleSheet("color: #FFFFFF; font-weight: bold;");
    m_counter->setStyleSheet("color: #C0C0C0;");

    m_actions = new QWidget(this);
    m_actions->setObjectName("actions");
    m_actions->setStyleSheet("#actions { background: transparent; }");
    auto *row = new QHBoxLayout(m_actions);
    row->setContentsMargins(0, 0, 0, 0);
    row->setSpacing(10);
    m_cull = button(tr("Cull (X)"), "danger");
    m_keep = button(tr("Keep (K)"), "success");
    m_gimp = button(tr("Open in GIMP (G)"));
    m_darktable = button(tr("Open in darktable (D)"));
    m_quick = button(tr("Quick JPG (J)"));
    m_quick->setToolTip(tr("A full-size JPEG in Exports of the photo as it now is: cleaned, if it was, and with its light and colour"));
    m_adjust = button(tr("Adjust (A)"));
    m_adjust->setCheckable(true);
    m_adjust->setToolTip(tr("Light and colour for this RAW file, and its cleaning: what Quick JPG then makes of it"));
    m_magnify = button(tr("Magnify (Z)"));
    m_magnify->setObjectName("magnify");
    m_magnify->setCheckable(true);
    m_magnify->setToolTip(tr("A magnifying glass under the pointer: the photo's own dots, one to each of the screen's. The wheel makes them larger."));
    m_play = button(tr("Play (P)"), "primary");
    m_cull->setCheckable(true);
    m_keep->setCheckable(true);
    for (QPushButton *b : {m_cull, m_keep, m_gimp, m_darktable, m_quick, m_adjust, m_magnify, m_play})
        row->addWidget(b);
    setMouseTracking(true);

    connect(m_close, &QPushButton::clicked, this, &Lightbox::shut);
    connect(m_prev, &QPushButton::clicked, this, [this] { step(-1); });
    connect(m_next, &QPushButton::clicked, this, [this] { step(1); });
    connect(m_cull, &QPushButton::clicked, this, [this] { mark(true); });
    connect(m_keep, &QPushButton::clicked, this, [this] { mark(false); });
    connect(m_gimp, &QPushButton::clicked, this, &Lightbox::openInGimp);
    connect(m_darktable, &QPushButton::clicked, this, &Lightbox::openInDarktable);
    connect(m_quick, &QPushButton::clicked, this, &Lightbox::quickJpg);
    connect(m_play, &QPushButton::clicked, this, &Lightbox::play);
    connect(m_adjust, &QPushButton::clicked, this, [this](bool on) { adjust(on); });
    connect(m_magnify, &QPushButton::clicked, this, [this](bool on) { magnify(on); });

    // The sliders: a panel down the right, out only when asked for and only for a RAW file.
    m_panel = new QWidget(this);
    m_panel->setObjectName("adjust");
    m_panel->setStyleSheet("#adjust { background: rgba(20, 20, 30, 235); border: 1px solid #404050; border-radius: 6px; } QLabel { color: #E0E0E0; }");
    m_panel->setAttribute(Qt::WA_StyledBackground);
    auto *column = new QVBoxLayout(m_panel);
    column->setContentsMargins(12, 10, 12, 12);
    column->setSpacing(2);
    // The sliders are drawn by Qt's own Fusion style on every machine, not by the machine's:
    // Qt 5's Mac style draws several sliders in one window as if they were one on newer
    // macOS (QTBUG-98093, QTBUG-109177; seen on an Apple-silicon Mac with 3.3.0).
    QStyle *plain = QStyleFactory::create("Fusion");
    if (plain)
        plain->setParent(this);
    for (int i = 0; i < Sliders; ++i) {
        if (i == 0 || i == kFirstOfColour) {
            QLabel *heading = new QLabel(i == 0 ? tr("Light") : tr("Colour"));
            m_headings[i == 0 ? 0 : 1] = heading;
            column->addWidget(heading);
        }
        auto *line = new QHBoxLayout;
        line->addWidget(new QLabel(tr(kSliderNames[i])));
        line->addStretch();
        m_values[i] = new QLabel("0");
        line->addWidget(m_values[i]);
        column->addLayout(line);
        m_sliders[i] = new QSlider(Qt::Horizontal);
        m_sliders[i]->setObjectName(QStringLiteral("slider%1").arg(i));
        m_sliders[i]->setRange(-100, 100);
        m_sliders[i]->setPageStep(10);
        m_sliders[i]->setFocusPolicy(Qt::NoFocus);          // the keys stay the lightbox's
        if (plain)
            m_sliders[i]->setStyle(plain);
        column->addWidget(m_sliders[i]);
        connect(m_sliders[i], &QSlider::valueChanged, this, [this, i](int v) {
            m_values[i]->setText(i == 0 ? QString::number(v / 50.0, 'f', 2) : QString::number(v));
            lookChanged();
        });
    }
    QPushButton *reset = button(tr("Reset"));
    reset->setFocusPolicy(Qt::NoFocus);
    column->addSpacing(8);
    m_before = button(tr("Before (B)"));
    m_before->setObjectName("before");
    m_before->setCheckable(true);
    m_before->setFocusPolicy(Qt::NoFocus);
    m_before->setToolTip(tr("The photo as it was: not cleaned, nothing done to its light and colour. Again to come back."));
    auto *pair = new QHBoxLayout;       // (side by side: the panel has to fit a small window too)
    pair->setSpacing(6);
    pair->addWidget(reset);
    pair->addWidget(m_before);
    column->addLayout(pair);
    connect(m_before, &QPushButton::clicked, this, [this](bool on) { before(on); });
    m_cleanButton = button(tr("Clean (C)"));
    m_cleanButton->setObjectName("clean");
    m_cleanButton->setFocusPolicy(Qt::NoFocus);
    m_cleanButton->setToolTip(tr("Takes the noise off this RAW file and undoes its blur, by what the sensor is. It takes a while, "
                                 "and is kept in the project once it is done."));
    column->addWidget(m_cleanButton);
    connect(m_cleanButton, &QPushButton::clicked, this, &Lightbox::clean);
    m_cleanNote = new QLabel;
    m_cleanNote->setObjectName("cleanNote");
    m_cleanNote->setWordWrap(true);
    m_cleanNote->setStyleSheet("color: #A0A0A0; font-size: 11px;");
    column->addWidget(m_cleanNote);
    connect(reset, &QPushButton::clicked, this, [this] { slidersTo(Look()); lookChanged(); });
    colour();
    m_panel->hide();
    m_keep_soon = new QTimer(this);
    m_keep_soon->setSingleShot(true);
    m_keep_soon->setInterval(400);
    connect(m_keep_soon, &QTimer::timeout, this, &Lightbox::keepLook);
    connect(m_loader, &Loader::previewReady, this, [this](const QString &file, const QImage &image, int) {
        if (!isVisible())
            return;
        // Kept if it is the one shown or near it; one that was asked for and passed by is let go.
        for (int i = qMax(0, m_index - Behind); i <= qMin(m_files.size() - 1, m_index + Ahead); ++i) {
            if (m_files[i].filepath == file)
                m_had.insert(file, image);
        }
        if (file == currentFile())
            update();
    });
}

void Lightbox::open(Project *project, const QVector<FileInfo> &files, int index)
{
    m_project = project;
    m_files = files;
    m_index = qBound(0, index, files.size() - 1);
    m_had.clear();
    const QScreen *screen = this->screen() ? this->screen() : QGuiApplication::primaryScreen();
    m_bound = screen ? int(qMax(screen->size().width(), screen->size().height()) * screen->devicePixelRatio()) : 2000;
    setGeometry(parentWidget()->rect());
    show();
    raise();
    setFocus();
    showCurrent();
    // What is shown of every photo here is got ready behind that, the nearest first: turned to, it is there.
    for (int away = Ahead + 1; away < m_files.size(); ++away) {
        for (int i : {m_index + away, m_index - away}) {
            if (i < 0 || i >= m_files.size())
                continue;
            const FileInfo &f = m_files[i];
            if (f.type != FileType::Other)
                m_loader->prepareView(f.filepath, m_project->path(), m_bound);
        }
    }
}

void Lightbox::shut()
{
    if (!isVisible())
        return;
    keepLook();
    hide();
    m_had.clear();
    m_factsOf.clear();
    m_fitted = QPixmap();
    m_small.reset();
    m_smallOf.clear();
    m_plain.reset();
    m_plainOf.clear();
    m_beforeOn = false;
    m_beforeImage = QImage();
    m_beforeOf.clear();
    m_adjusted = QImage();
    m_whole = QImage();
    m_wholeOf.clear();
    m_plainWhole.reset();
    m_plainWholeOf.clear();
    dropClean();
    emit closed();
}

void Lightbox::reload()
{
    if (!isVisible() || QFileInfo(sidecarPath(currentFile())).lastModified() == m_editedAt)
        return;         // (nothing was done to it meanwhile)
    m_editedAt = QFileInfo(sidecarPath(currentFile())).lastModified();
    m_had.remove(currentFile());
    m_fittedOf.clear();
    ask(m_index);
    update();
}

void Lightbox::ask(int index)
{
    if (index < 0 || index >= m_files.size())
        return;
    const FileInfo &f = m_files[index];
    if (f.type == FileType::Other || m_had.contains(f.filepath))
        return;         // (a video is asked for too: a still of it)
    m_loader->preview(f.filepath, m_project->path(), m_bound, index);
}

void Lightbox::showCurrent()
{
    if (m_files.isEmpty())
        return;
    const FileInfo &f = m_files[m_index];
    const bool video = f.type == FileType::Video, photo = f.canThumbnail;
    m_name->setText(f.shown());
    // How it was taken: read once, off the window's thread (a RAW file on a slow disk takes a moment).
    m_facts->setProperty("whole", m_factsOf.value(f.filepath));
    if (photo && !m_factsOf.contains(f.filepath)) {
        const QString file = f.filepath;
        const qint64 size = f.size;
        const bool raw = f.type == FileType::Raw && !f.isExport;
        auto line = std::make_shared<QString>();
        m_loader->run(this, [=] { *line = factsLine(raw ? rawFacts(file) : jpegFacts(file), size); }, [=] {
            m_factsOf.insert(file, *line);
            if (currentFile() == file) {
                m_facts->setProperty("whole", *line);
                arrange();
            }
        });
    }
    m_counter->setText(QStringLiteral("%1 / %2").arg(m_index + 1).arg(m_files.size()));
    m_gimp->setVisible(photo);
    m_darktable->setVisible(photo);
    m_quick->setVisible(photo && !f.isExport);
    const bool raw = f.type == FileType::Raw && !f.isExport;
    m_adjust->setVisible(raw);
    m_panel->setVisible(raw && m_adjust->isChecked());
    m_play->setVisible(video);
    m_magnify->setVisible(photo && !video);
    m_cull->setVisible(!f.isExport);       // exports are not culled
    m_keep->setVisible(!f.isExport);
    m_cull->setChecked(f.culled);
    m_keep->setChecked(f.kept);
    m_prev->setVisible(m_index > 0);
    m_next->setVisible(m_index < m_files.size() - 1);
    m_editedAt = QFileInfo(sidecarPath(f.filepath)).lastModified();

    // The ones no longer beside it are let go; the ones beside it are read now, for when they are turned to.
    QSet<QString> near;
    for (int i = qMax(0, m_index - Behind); i <= qMin(m_files.size() - 1, m_index + Ahead); ++i)
        near.insert(m_files[i].filepath);
    for (auto it = m_had.begin(); it != m_had.end();) {
        if (near.contains(it.key()))
            ++it;
        else
            it = m_had.erase(it);
    }
    ask(m_index);
    for (int away = 1; away <= Ahead; ++away) {     // the next ones first: that is the way it mostly goes
        ask(m_index + away);
        if (away <= Behind)
            ask(m_index - away);
    }
    arrange();
    if (m_cleanOf != f.filepath)
        dropClean();            // (another photo's)
    if (m_plainOf != f.filepath) {
        m_plain.reset();
        m_plainOf.clear();
    }
    if (m_plainWholeOf != f.filepath) {
        m_plainWhole.reset();
        m_plainWholeOf.clear();
        m_whole = QImage();     // (the last photo's: the glass shows this one's, soft, until its own is here)
        m_wholeOf.clear();
    }
    m_beforeOn = false;         // (each photo is come to as it now is)
    m_before->setChecked(false);
    cleanState();
    if (m_panel->isVisible()) {
        slidersTo(m_project->look(f.filepath));
        loadSmall();
    } else if (raw && m_cleanOf != f.filepath && hasKeptCleaning(f.filepath, m_project->path())) {
        startClean(f.filepath);         // cleaned before: it is read back, and shown cleaned
    }
    m_fittedOf.clear();
    update();
}

void Lightbox::step(int by)
{
    const int to = m_index + by;
    if (to < 0 || to >= m_files.size())
        return;
    keepLook();
    m_index = to;
    showCurrent();
}

void Lightbox::mark(bool culled)
{
    if (m_files.isEmpty() || m_files[m_index].isExport) {
        showCurrent();
        return;
    }
    FileInfo &f = m_files[m_index];
    if (!(culled ? m_project->cull(f.filename) : m_project->keep(f.filename))) {
        m_toaster->show(culled ? tr("Failed to cull file") : tr("Failed to keep file"), "error");
        showCurrent();
        return;
    }
    f.culled = culled;
    f.kept = !culled;
    emit changed();
    m_toaster->show(culled ? tr("Marked as culled") : tr("Marked as kept"), culled ? "error" : "success");
    if (m_index < m_files.size() - 1)
        step(1);        // on to the next
    else
        showCurrent();
}

void Lightbox::quickJpg()
{
    if (m_files.isEmpty() || m_busy)
        return;
    const FileInfo f = m_files[m_index];
    if (!f.canThumbnail || f.isExport)
        return;
    keepLook();
    // One of this photo is in Exports already: in its place, or beside it? (Asked once: an
    // export that then waits for the cleaning does not ask again when that is done.)
    if (m_exportAs.isEmpty()) {
        QString as = m_project->quickJpgPath(f.filepath);
        if (QFile::exists(as)) {
            QMessageBox box(this);
            box.setWindowTitle(tr("Quick JPG"));
            box.setText(tr("%1 is in Exports already.").arg(QFileInfo(as).fileName()));
            box.setInformativeText(tr("Replace it, or keep it and put this one beside it as %1?")
                                       .arg(QFileInfo(m_project->quickJpgPath(f.filepath, true)).fileName()));
            QPushButton *replace = box.addButton(tr("Replace It"), QMessageBox::AcceptRole);
            QPushButton *both = box.addButton(tr("Keep Both"), QMessageBox::ActionRole);
            box.addButton(QMessageBox::Cancel);
            replace->setObjectName("exportReplace");
            both->setObjectName("exportBoth");
            box.setDefaultButton(replace);
            box.exec();
            if (box.clickedButton() == both)
                as = m_project->quickJpgPath(f.filepath, true);
            else if (box.clickedButton() != replace)
                return;
        }
        m_exportAs = as;
    }
    const bool raw = f.type == FileType::Raw;
    if (raw && m_cleanOf == f.filepath && cleaningNow()) {
        m_saveWhenClean = true;         // it is being cleaned now: exported when that is done
        m_toaster->show(tr("Still cleaning %1: it will be exported when that is done").arg(f.filename), "info");
        return;
    }
    m_busy = true;
    const QString as = m_exportAs;
    m_exportAs.clear();
    const std::shared_ptr<CleanedLight> held = raw && m_cleanOf == f.filepath ? m_cleaned : nullptr;
    m_toaster->show(tr("Exporting %1...").arg(f.filename), "info");
    const Project project(m_project->path());
    auto out = std::make_shared<QString>();
    auto error = std::make_shared<QString>();
    m_loader->run(this, [=] { *out = project.quickJpg(f.filepath, error.get(), held.get(), as); }, [=] {
        m_busy = false;
        if (out->isEmpty()) {
            m_toaster->show(error->isEmpty() ? tr("Quick JPG failed") : *error, "error");
            return;
        }
        m_toaster->show(tr("Exported %1 to Exports/").arg(QFileInfo(*out).fileName()), "success");
        emit exported();
    });
}

// The shown RAW file cleaned, because it was asked for: again, if it was cleaned already.
void Lightbox::clean()
{
    if (m_files.isEmpty())
        return;
    const FileInfo &f = m_files[m_index];
    if (f.type != FileType::Raw || f.isExport || (m_cleanOf == f.filepath && cleaningNow()))
        return;
    const bool again = (m_cleaned && m_cleanOf == f.filepath) || hasKeptCleaning(f.filepath, m_project->path());
    if (!m_panel->isVisible())
        m_toaster->show(tr("Cleaning %1... this takes a little while").arg(f.filename), "info");
    startClean(f.filepath, again);
}

bool Lightbox::cleaningNow() const
{
    return !m_cleanOf.isEmpty() && !m_cleaned && m_cleanStop && !m_cleanStop->load();
}

bool Lightbox::showsAdjusted() const
{
    const QString file = currentFile();
    return m_adjustedOf == file && !m_adjusted.isNull() && (m_panel->isVisible() || (m_cleaned && m_cleanOf == file));
}

// ---- light and colour ---------------------------------------------------------------------

void Lightbox::adjust(bool on)
{
    if (m_files.isEmpty())
        return;
    const FileInfo &f = m_files[m_index];
    const bool raw = f.type == FileType::Raw && !f.isExport;
    m_adjust->setChecked(on && raw);
    m_panel->setVisible(on && raw);
    if (!m_panel->isVisible())
        keepLook();
    arrange();
    if (m_panel->isVisible()) {
        slidersTo(m_project->look(f.filepath));
        loadSmall();
    }
    m_fittedOf.clear();
    update();
}

Look Lightbox::slidersLook() const
{
    Look l;
    double *to[Sliders] = {&l.exposure, &l.contrast, &l.highlights, &l.shadows, &l.vignette, &l.warmth, &l.tint, &l.vibrance, &l.saturation};
    for (int i = 0; i < Sliders; ++i)
        *to[i] = m_sliders[i]->value() / (i == 0 ? 50.0 : 100.0);      // exposure: two stops either way
    return l;
}

void Lightbox::slidersTo(const Look &l)
{
    const double from[Sliders] = {l.exposure, l.contrast, l.highlights, l.shadows, l.vignette, l.warmth, l.tint, l.vibrance, l.saturation};
    for (int i = 0; i < Sliders; ++i) {
        const QSignalBlocker quiet(m_sliders[i]);
        m_sliders[i]->setValue(qRound(from[i] * (i == 0 ? 50.0 : 100.0)));
        m_values[i]->setText(i == 0 ? QString::number(m_sliders[i]->value() / 50.0, 'f', 2) : QString::number(m_sliders[i]->value()));
    }
}

void Lightbox::lookChanged()
{
    if (m_files.isEmpty())
        return;
    m_lookOf = currentFile();
    m_lookWaiting = slidersLook();
    m_keep_soon->start();
    render();
}

void Lightbox::keepLook()
{
    m_keep_soon->stop();
    if (m_lookOf.isEmpty() || !m_project)
        return;
    if (!m_project->setLook(m_lookOf, m_lookWaiting))
        m_toaster->show(tr("The adjustments could not be saved"), "error");
    m_lookOf.clear();
}

void Lightbox::loadSmall()
{
    const QString file = currentFile();
    // Cleaned before, and kept: read back, and that is what the sliders work on. A file that
    // was not is cleaned when that is asked for (the panel's button, C), not on its own.
    if (m_cleanOf != file && hasKeptCleaning(file, m_project->path()))
        startClean(file);
    cleanState();
    if (m_smallOf == file && m_small) {
        render();
        return;
    }
    m_small.reset();
    m_smallOf = file;
    m_adjusted = QImage();
    loadPlain(file, [this, file] {
        if (m_smallOf != file || (m_cleaned && m_cleanOf == file))
            return;         // another photo has been turned to since, or the cleaned one is here already
        m_small = m_plainOf == file ? m_plain : nullptr;
        if (!m_small)
            m_toaster->show(tr("This RAW file cannot be adjusted here"), "error");
        render();
    });
}

void Lightbox::loadPlain(const QString &file, std::function<void()> then)
{
    if (m_plainOf == file && m_plain) {
        then();
        return;
    }
    const Brightness mode = cleanBrightness();
    auto made = std::make_shared<std::shared_ptr<SmallRaw>>();
    m_loader->run(this, [=] { *made = readSmall(file, mode); }, [=] {
        if (currentFile() == file) {
            m_plain = *made;
            m_plainOf = file;
        }
        then();
    });
}

// The photo as it was: the file as it is, with nothing done to its light and colour.
void Lightbox::before(bool on)
{
    const QString file = currentFile();
    m_beforeOn = on && showsAdjusted();
    m_before->setChecked(m_beforeOn);
    if (m_beforeOn && m_beforeOf != file) {
        m_beforeImage = QImage();
        m_beforeOf.clear();
        loadPlain(file, [this, file] {
            if (currentFile() != file || m_plainOf != file || !m_plain)
                return;
            const std::shared_ptr<SmallRaw> plain = m_plain;
            auto image = std::make_shared<QImage>();
            m_loader->run(this, [=] { *image = developed(plain->srgb, plain->frame, plain->gain, Look()); }, [=] {
                if (currentFile() != file)
                    return;
                m_beforeImage = *image;
                m_beforeOf = file;
                m_fittedOf.clear();
                update();
            });
        });
    }
    m_fittedOf.clear();
    update();
}

// What the panel says of the shown file's cleaning when nothing else is saying it, and what its button is for.
void Lightbox::cleanState()
{
    const QString file = currentFile();
    const bool cleaned = m_cleaned && m_cleanOf == file, cleaning = m_cleanOf == file && cleaningNow();
    m_cleanButton->setEnabled(!cleaning);
    m_cleanButton->setText(cleaning ? tr("Cleaning...") : cleaned ? tr("Clean Again") : tr("Clean (C)"));
    if (!cleaned && !cleaning && (m_cleanOf != file || m_cleanOf.isEmpty()))
        m_cleanNote->setText(tr("Not cleaned. Clean (C) takes the noise off and undoes the blur: it takes a while, once."));
}

void Lightbox::dropClean()
{
    if (m_cleanStop)
        m_cleanStop->store(true);       // (one under way gives up at its next stage)
    m_cleanStop.reset();
    m_cleaned.reset();
    m_cleanOf.clear();
    m_saveWhenClean = false;
    m_exportAs.clear();
    if (!m_files.isEmpty())
        cleanState();
}

// The file cleaned and sharpened, once: the sliders then work on that, the lightbox
// shows it, and a Clean JPG of it has only to be developed and written.
void Lightbox::startClean(const QString &file, bool again)
{
    dropClean();
    m_cleanOf = file;
    m_cleanStop = std::make_shared<std::atomic_bool>(false);
    const QString project = m_project->path();
    m_cleanNote->setText(!again && hasKeptCleaning(file, project) ? tr("Reading the cleaned picture...") : tr("Cleaning... the picture shown is not cleaned yet"));
    cleanState();
    const std::shared_ptr<std::atomic_bool> stop = m_cleanStop;
    const Brightness mode = cleanBrightness();
    auto light = std::make_shared<std::shared_ptr<CleanedLight>>();
    auto small = std::make_shared<std::shared_ptr<SmallRaw>>();
    const QPointer<Lightbox> self(this);
    m_loader->run(this, [=] {
        const auto said = [=](int percent) {
            QMetaObject::invokeMethod(qApp, [=] {           // (said on the window's thread)
                if (self && self->m_cleanOf == file && !stop->load() && !self->m_cleaned)
                    self->m_cleanNote->setText(tr("Cleaning... %1%. The picture shown is not cleaned yet").arg(percent));
            }, Qt::QueuedConnection);
        };
        // cleaned before, and kept: read back. If not (or it is to be done again), cleaned now, and kept.
        *light = std::make_shared<CleanedLight>(again ? CleanedLight() : keptLight(file, project, mode));
        if ((*light)->isNull()) {
            const Foreground waitedFor;     // (what is being cleaned behind the window's back gives way)
            *light = std::make_shared<CleanedLight>(cleanLight(file, mode, said, stop.get(), project));
        }
        if ((*light)->isNull())
            return;
        // a copy of it small enough to develop again as a slider moves
        auto s = std::make_shared<SmallRaw>();
        const int by = qMax(1, (qMax((*light)->srgb[0].w, (*light)->srgb[0].h) + 2047) / 2048);
        for (int c = 0; c < 3; ++c)
            s->srgb[c] = shrunk((*light)->srgb[c], by);
        s->frame = (*light)->frame;
        s->gain = (*light)->gain;
        *small = s;
    }, [=] {
        if (m_cleanOf != file || stop->load())
            return;         // another photo has been turned to since
        if (!*light || (*light)->isNull()) {
            m_cleanNote->setText(tr("Not cleaned: %1").arg(*light ? (*light)->error : QString()));
            m_cleanStop.reset();
            const bool wanted = m_saveWhenClean;
            m_saveWhenClean = false;
            cleanState();
            if (wanted)
                quickJpg();     // (as it is, then)
            return;             // (the sliders go on working on the file as it is)
        }
        m_cleaned = *light;
        m_small = *small;
        m_smallOf = file;
        m_cleanNote->setText(m_cleaned->blur > 0 ? tr("Cleaned and sharpened, and kept so in the project. Quick JPG (J) exports it.")
                                               : tr("Cleaned (too few clean edges to sharpen by), and kept so in the project. Quick JPG (J) exports it."));
        cleanState();
        render();
        if (m_saveWhenClean) {
            m_saveWhenClean = false;
            quickJpg();
        }
    });
}

void Lightbox::render()
{
    if (!m_small)
        return;
    if (m_rendering) {
        m_renderAgain = true;       // once this one is done: the sliders have moved on
        return;
    }
    m_rendering = true;
    const std::shared_ptr<SmallRaw> small = m_small;
    const Look look = m_panel->isVisible() ? slidersLook() : m_project->look(m_smallOf);
    const QString file = m_smallOf;
    auto image = std::make_shared<QImage>();
    m_loader->run(this, [=] { *image = developed(small->srgb, small->frame, small->gain, look); }, [=] {
        m_rendering = false;
        if (file == currentFile()) {
            m_adjusted = *image;
            m_adjustedOf = file;
            m_fittedOf.clear();
            update();
        }
        if (m_renderAgain) {
            m_renderAgain = false;
            render();
        }
    });
}

void Lightbox::openInDarktable()
{
    if (m_files.isEmpty() || !m_files[m_index].canThumbnail)
        return;
    const FileInfo f = m_files[m_index];
    auto result = std::make_shared<int>(0);     // 1: started, 2: no darktable
    m_loader->run(this, [=] {
        const QStringList cmd = findDarktable();
        *result = cmd.isEmpty() ? 2 : startDetached(cmd + QStringList{f.filepath}) ? 1 : 0;
    }, [=] {
        if (*result == 1)
            m_toaster->show(tr("Opening in darktable: %1").arg(f.shown()), "success");
        else
            m_toaster->show(*result == 2 ? tr("darktable not installed") : tr("Failed to open darktable"), "error");
    });
}

void Lightbox::openInGimp()
{
    if (m_files.isEmpty() || !m_files[m_index].canThumbnail || m_busy)
        return;
    const FileInfo f = m_files[m_index];
    const QVector<Project::GimpChoice> choices = m_project->gimpChoices(f.filepath);
    if (choices.isEmpty()) {            // not a RAW: GIMP opens it as it is
        gimpWith(f.filepath, false);
        return;
    }
    if (choices.size() == 1 && choices[0].type == "convert") {     // nothing made of it yet: the TIFF is, now
        gimpWith(f.filepath, true);
        return;
    }
    QDialog dialog(window());
    dialog.setWindowTitle(tr("Open in GIMP"));
    auto *box = new QVBoxLayout(&dialog);
    box->setContentsMargins(24, 20, 24, 20);
    box->setSpacing(10);
    auto *head = new QLabel(tr("Open in GIMP"));
    head->setProperty("role", "h2");
    box->addWidget(head);
    box->addWidget(new QLabel(tr("Choose which version to open:")));
    int picked = -1;
    for (int i = 0; i < choices.size(); ++i) {
        QPushButton *b = button(choices[i].label, choices[i].type == "rebuild" ? "primary" : nullptr);
        connect(b, &QPushButton::clicked, &dialog, [&dialog, &picked, i] {
            picked = i;
            dialog.accept();
        });
        box->addWidget(b);
    }
    QPushButton *cancel = button(tr("Cancel"), "link");
    connect(cancel, &QPushButton::clicked, &dialog, &QDialog::reject);
    box->addWidget(cancel);
    if (dialog.exec() != QDialog::Accepted || picked < 0) {
        setFocus();
        return;
    }
    setFocus();
    gimpWith(choices[picked].path, choices[picked].type == "rebuild");
}

// GIMP with a file; convert: the file is a RAW, and what GIMP gets is the TIFF darktable makes of it now.
void Lightbox::gimpWith(const QString &path, bool convert)
{
    if (convert)
        m_toaster->show(tr("Rebuilding TIFF from RAW... please wait"), "info");
    m_busy = convert;
    const Project project(m_project->path());
    auto said = std::make_shared<QString>();
    auto ok = std::make_shared<bool>(false);
    m_loader->run(this, [=] {
        QString file = path;
        if (convert) {
            file = project.tiffForGimp(path, true, said.get());
            if (file.isEmpty())
                return;
        }
        const QStringList gimp = findGimp();
        if (gimp.isEmpty()) {
            *said = QStringLiteral("GIMP not found");
            return;
        }
        *ok = startDetached(gimp + QStringList{file});
        *said = *ok ? QFileInfo(file).fileName() : QStringLiteral("Failed to open GIMP");
    }, [=] {
        m_busy = false;
        if (*ok)
            m_toaster->show((convert ? tr("Rebuilt and opening in GIMP: %1") : tr("Opening in GIMP: %1")).arg(*said), "success");
        else
            m_toaster->show(*said, "error");
        if (convert)
            emit changed();     // (it has a TIFF now: the grid says so)
    });
}

void Lightbox::play()
{
    if (!m_files.isEmpty() && m_files[m_index].type == FileType::Video)
        QDesktopServices::openUrl(QUrl::fromLocalFile(m_files[m_index].filepath));
}

void Lightbox::keyPressEvent(QKeyEvent *event)
{
    switch (event->key()) {
    case Qt::Key_Escape: shut(); break;
    case Qt::Key_Left: step(-1); break;
    case Qt::Key_Right: step(1); break;
    case Qt::Key_X: mark(true); break;
    case Qt::Key_K: mark(false); break;
    case Qt::Key_Space:
        if (!m_files.isEmpty())
            mark(!m_files[m_index].culled);
        break;
    case Qt::Key_G: openInGimp(); break;
    case Qt::Key_D: openInDarktable(); break;
    case Qt::Key_J: quickJpg(); break;
    case Qt::Key_C: clean(); break;
    case Qt::Key_A: adjust(!m_adjust->isChecked()); break;
    case Qt::Key_B: before(!m_beforeOn); break;
    case Qt::Key_Z: magnify(!m_loupe); break;
    case Qt::Key_P:
    case Qt::Key_Return:
    case Qt::Key_Enter: play(); break;
    default: QWidget::keyPressEvent(event);
    }
}

void Lightbox::contextMenuEvent(QContextMenuEvent *event)
{
    if (m_files.isEmpty())
        return;
    const FileInfo &f = m_files[m_index];
    // What is copied is what is shown: the cleaned and adjusted picture, if that is what is on the screen.
    const bool adjusted = showsAdjusted();
    QMenu *menu = photoMenu(this, f.filepath, f.canThumbnail, m_loader, m_toaster, adjusted ? m_adjusted : QImage());
    if (f.isExport) {
        const QString path = f.filepath;
        QAction *original = menu->addAction(tr("Go to Original"));
        connect(original, &QAction::triggered, this, [this, path] { emit originalAsked(path); });
    }
    menu->popup(event->globalPos());
}

void Lightbox::mousePressEvent(QMouseEvent *event)
{
    if (event->button() != Qt::LeftButton)
        return;
    // A click beside the photo puts the lightbox away.
    const QRect area = pictureArea();
    QRect photo = area;
    if (!m_fitted.isNull()) {
        const QSize size = m_fitted.size() / m_fitted.devicePixelRatio();
        photo = QRect(area.center() - QPoint(size.width() / 2, size.height() / 2), size);
    }
    if (!photo.contains(event->pos()) && event->pos().y() < m_name->y() - 8)
        shut();
    else if (photo.contains(event->pos()) && !m_files.isEmpty() && m_files[m_index].type == FileType::Video)
        play();         // a click on a video's still plays it
}

// ---- the magnifying glass -----------------------------------------------------------------

void Lightbox::magnify(bool on)
{
    const bool can = !m_files.isEmpty() && m_files[m_index].canThumbnail && m_files[m_index].type != FileType::Video;
    m_loupe = on && can;
    m_magnify->setChecked(m_loupe);
    setCursor(m_loupe ? Qt::CrossCursor : Qt::ArrowCursor);
    if (!m_loupe) {
        m_whole = QImage();         // (it is large: not kept for a glass that is put away)
        m_wholeOf.clear();
        m_plainWhole.reset();
        m_plainWholeOf.clear();
    }
    update();
}

QString Lightbox::wholeKey() const
{
    if (m_files.isEmpty())
        return QString();
    const FileInfo &f = m_files[m_index];
    if (f.type != FileType::Raw || f.isExport)
        return f.filepath;
    const bool asItWas = m_beforeOn && showsAdjusted(), cleaned = !asItWas && m_cleaned && m_cleanOf == f.filepath;
    const Look look = asItWas ? Look() : m_panel->isVisible() ? slidersLook() : m_project->look(f.filepath);
    return f.filepath + (cleaned ? QStringLiteral("\ncleaned\n") : QStringLiteral("\nas it is\n"))
           + QString::fromUtf8(QJsonDocument(look.toJson()).toJson(QJsonDocument::Compact));
}

// The whole picture: for a photo that is not a RAW file, the file; for a RAW file, its light
// (cleaned, if that is what is shown) developed whole with the Look that is on the screen.
// One at a time: a slider that is being moved asks again when the last one is done.
void Lightbox::askWhole()
{
    if (!m_loupe || m_wholeBusy || m_files.isEmpty())
        return;
    const FileInfo &f = m_files[m_index];
    const QString file = f.filepath, key = wholeKey();
    if (key == m_wholeOf || !f.canThumbnail || f.type == FileType::Video)
        return;
    m_wholeBusy = true;
    auto image = std::make_shared<QImage>();
    auto plain = std::make_shared<std::shared_ptr<CleanedLight>>(m_plainWholeOf == file ? m_plainWhole : nullptr);
    std::function<void()> work;
    if (f.type != FileType::Raw || f.isExport) {
        work = [=] { *image = loadImage(file, 0); };
    } else {
        const bool asItWas = m_beforeOn && showsAdjusted();
        const std::shared_ptr<CleanedLight> cleaned = !asItWas && m_cleaned && m_cleanOf == file ? m_cleaned : nullptr;
        const Look look = asItWas ? Look() : m_panel->isVisible() ? slidersLook() : m_project->look(file);
        const Brightness mode = cleanBrightness();
        work = [=] {
            std::shared_ptr<CleanedLight> light = cleaned;
            if (!light) {
                if (!*plain)
                    *plain = std::make_shared<CleanedLight>(plainLight(file, mode));
                light = *plain;
            }
            if (!light->isNull())
                *image = developed(light->srgb, light->frame, light->gain, look);
        };
    }
    m_loader->run(this, work, [=] {
        m_wholeBusy = false;
        if (!m_loupe || currentFile() != file)
            return;         // (put away, or another photo turned to: that one asks for its own)
        if (*plain) {
            m_plainWhole = *plain;
            m_plainWholeOf = file;
        }
        m_whole = *image;
        m_wholeOf = key;    // (a null one too: a file that cannot be read whole is not asked for over and over)
        update();           // (and if the sliders have moved on meanwhile, painting it asks again)
    });
}

void Lightbox::mouseMoveEvent(QMouseEvent *event)
{
    m_pointer = event->pos();
    if (m_loupe)
        update();
}

void Lightbox::leaveEvent(QEvent *)
{
    m_pointer = QPoint(-1, -1);
    if (m_loupe)
        update();
}

void Lightbox::wheelEvent(QWheelEvent *event)
{
    if (!m_loupe || event->angleDelta().y() == 0) {
        event->ignore();
        return;
    }
    m_zoom = qBound(1, m_zoom + (event->angleDelta().y() > 0 ? 1 : -1), 6);
    update();
}

// The sliders: a thin line, filled up to a square handle, in the colours that are in force.
// (Drawn from a style sheet, so by Qt itself on every machine: see where they are made.)
void Lightbox::colour()
{
    const Scheme &s = scheme();
    m_colouredFor = s.name;
    for (QLabel *heading : m_headings) {
        if (heading)
            heading->setStyleSheet("color: " + s.accent + "; font-weight: bold; padding-top: 6px;");
    }
    const QString sheet = QStringLiteral(
        "QSlider { min-height: 18px; }"
        "QSlider::groove:horizontal { height: 4px; background: rgba(255, 255, 255, 40); border-radius: 2px; }"
        "QSlider::sub-page:horizontal { background: %1; border-radius: 2px; }"
        "QSlider::handle:horizontal { background: %1; border: 1px solid %2; width: 12px; height: 12px; margin: -5px 0; border-radius: 2px; }"
        "QSlider::handle:horizontal:hover, QSlider::handle:horizontal:pressed { background: %3; }").arg(s.accent, s.ground, s.mark);
    for (QSlider *slider : m_sliders) {
        if (slider)
            slider->setStyleSheet(sheet);
    }
}

void Lightbox::changeEvent(QEvent *event)
{
    QWidget::changeEvent(event);
    // (other colours were picked in the settings: the window's style sheet changed, and that is said here)
    if (event->type() == QEvent::StyleChange && !m_colouredFor.isEmpty() && m_colouredFor != scheme().name)
        colour();
}

QRect Lightbox::pictureArea() const
{
    return QRect(70, 16, width() - 140 - (m_panel->isVisible() ? kPanelWidth + 12 : 0), qMax(50, m_name->y() - 28));
}

void Lightbox::arrange()
{
    const int w = width(), h = height();
    m_close->setGeometry(w - 52, 12, 40, 40);
    m_actions->adjustSize();
    const QSize actions = m_actions->sizeHint();
    m_actions->setGeometry((w - actions.width()) / 2, h - actions.height() - 18, actions.width(), actions.height());
    const int infoY = m_actions->y() - 34;
    m_name->adjustSize();
    m_counter->adjustSize();
    m_name->move(70, infoY);
    m_counter->move(w - 70 - m_counter->width(), infoY);
    // (the facts take what room there is between the name and the count, and are cut short if that is too little)
    const int from = m_name->x() + m_name->width() + 18, room = m_counter->x() - 18 - from;
    const QString whole = m_facts->property("whole").toString();
    m_facts->setText(room > 60 ? m_facts->fontMetrics().elidedText(whole, Qt::ElideRight, room) : QString());
    m_facts->setToolTip(whole);
    m_facts->setGeometry(from, infoY, qMax(0, room), m_name->height());
    const int mid = (16 + infoY) / 2;
    m_prev->setGeometry(12, mid - 40, 46, 80);
    m_next->setGeometry(w - 58, mid - 40, 46, 80);
    m_panel->setGeometry(w - 70 - kPanelWidth, 64, kPanelWidth, qMin(m_panel->sizeHint().height(), qMax(100, infoY - 80)));
}

void Lightbox::resizeEvent(QResizeEvent *)
{
    arrange();
}

void Lightbox::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.fillRect(rect(), QColor(0, 0, 0, 242));
    if (m_files.isEmpty())
        return;
    const FileInfo &f = m_files[m_index];
    const QRect area = pictureArea();
    p.setPen(QColor(colour::silver));
    const bool video = f.type == FileType::Video;
    const auto still = video ? m_had.constFind(f.filepath) : m_had.constEnd();
    if (!f.canThumbnail && (still == m_had.constEnd() || still->isNull())) {
        QFont big = font();
        big.setPixelSize(22);
        p.setFont(big);
        // (a video without a still: none was made yet, or there is no ffmpeg to make one)
        p.drawText(area, Qt::AlignCenter, video ? tr("Video: %1\n\nP plays it in your video player").arg(f.shown()) : f.shown());
        return;
    }
    const QImage *it = nullptr;
    const bool asItWas = m_beforeOn && showsAdjusted() && m_beforeOf == f.filepath && !m_beforeImage.isNull();
    if (video) {
        it = &*still;
    } else if (asItWas) {
        it = &m_beforeImage;    // the file as it is: not cleaned, no Look
    } else if (showsAdjusted()) {
        it = &m_adjusted;       // cleaned (if it was), with the sliders' Look on
    } else {
        const auto had = m_had.constFind(f.filepath);
        if (had == m_had.constEnd()) {
            p.drawText(area, Qt::AlignCenter, tr("Loading..."));
            return;
        }
        it = &*had;
    }
    if (it->isNull()) {
        p.drawText(area, Qt::AlignCenter, tr("This file has no picture that can be shown"));
        return;
    }
    const qreal dpr = devicePixelRatioF();
    const QString shown = f.filepath + (asItWas ? QStringLiteral("\nbefore") : QString());
    if (m_fittedOf != shown || m_fittedIn != area.size() || m_fitted.isNull()) {
        const QSize target = it->size().scaled(area.size() * dpr, Qt::KeepAspectRatio);
        const QImage fitted = target.width() < it->width() ? it->scaled(target, Qt::KeepAspectRatio, Qt::SmoothTransformation) : *it;
        m_fitted = QPixmap::fromImage(fitted);
        m_fitted.setDevicePixelRatio(dpr);
        m_fittedOf = shown;
        m_fittedIn = area.size();
    }
    const QSize size = m_fitted.size() / dpr;
    const QRect at(area.center() - QPoint(size.width() / 2, size.height() / 2), size);
    p.drawPixmap(at.topLeft(), m_fitted);
    if (video) {
        // what says it is a video, and that it plays: a triangle in a ring, and a line under it
        const int r = qBound(24, qMin(at.width(), at.height()) / 8, 64);
        const QPoint c = at.center();
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(QPen(Qt::white, 3));
        p.setBrush(QColor(0, 0, 0, 140));
        p.drawEllipse(c, r, r);
        p.setPen(Qt::NoPen);
        p.setBrush(Qt::white);
        const QPointF triangle[3] = {QPointF(c.x() - r * 0.3, c.y() - r * 0.45), QPointF(c.x() - r * 0.3, c.y() + r * 0.45), QPointF(c.x() + r * 0.5, c.y())};
        p.drawPolygon(triangle, 3);
        p.setRenderHint(QPainter::Antialiasing, false);
        p.setBrush(Qt::NoBrush);
    } else if (m_beforeOn && showsAdjusted()) {
        // which of the two is on the screen is said on it
        QFont tag = font();
        tag.setPixelSize(13);
        tag.setBold(true);
        p.setFont(tag);
        const QString text = asItWas ? tr("BEFORE") : tr("BEFORE...");
        const QRect box(at.left() + 10, at.top() + 10, p.fontMetrics().horizontalAdvance(text) + 16, 24);
        p.fillRect(box, QColor(0, 0, 0, 190));
        p.setPen(QColor(scheme().mark));
        p.drawText(box, Qt::AlignCenter, text);
    }
    // What was said of it is round it: red for culled, green for kept.
    if (f.culled || f.kept) {
        p.setPen(QPen(QColor(f.culled ? colour::danger : colour::lime), 4));
        p.setBrush(Qt::NoBrush);
        p.drawRect(QRect(area.center() - QPoint(size.width() / 2, size.height() / 2), size).adjusted(-3, -3, 2, 2));
    }
    // The magnifying glass: round the pointer, the place under it and those about it, from the
    // whole picture, each as large as m_zoom of the screen's dots. Until the whole picture is
    // here it is what is on the screen made larger, which is soft, and says so.
    if (m_loupe && !video && at.contains(m_pointer)) {
        askWhole();
        const bool whole = m_wholeOf == wholeKey() && !m_whole.isNull();
        const int r = qBound(90, qMin(width(), height()) / 5, 220);
        const QRect glass(m_pointer - QPoint(r, r), QSize(2 * r, 2 * r));
        const double u = (m_pointer.x() - at.left() + 0.5) / at.width(), v = (m_pointer.y() - at.top() + 0.5) / at.height();
        QPainterPath round;
        round.addEllipse(glass);
        p.save();
        p.setRenderHint(QPainter::Antialiasing);
        p.setClipPath(round);
        p.fillRect(glass, Qt::black);
        if (whole) {
            // (so many of the picture's places across the glass: one to m_zoom of the screen's own dots)
            const double across = 2.0 * r * dpr / m_zoom;
            const QRectF from(u * m_whole.width() - across / 2, v * m_whole.height() - across / 2, across, across);
            p.setRenderHint(QPainter::SmoothPixmapTransform, false);
            p.drawImage(QRectF(glass), m_whole, from);
        } else {
            const double across = 2.0 * r * dpr / (2.0 * m_zoom);
            const QRectF from(u * m_fitted.width() - across / 2, v * m_fitted.height() - across / 2, across, across);
            p.setRenderHint(QPainter::SmoothPixmapTransform, true);
            p.drawPixmap(QRectF(glass), m_fitted, from);
        }
        p.setClipping(false);
        p.setPen(QPen(QColor(scheme().accent), 2));
        p.setBrush(Qt::NoBrush);
        p.drawEllipse(glass);
        QFont tag = font();
        tag.setPixelSize(12);
        tag.setBold(true);
        p.setFont(tag);
        const QString text = whole ? QStringLiteral("%1%").arg(100 * m_zoom) : m_wholeOf == wholeKey() ? tr("no larger") : tr("reading the whole picture...");
        const QRect box(glass.center().x() - (p.fontMetrics().horizontalAdvance(text) + 14) / 2, glass.bottom() + 6, p.fontMetrics().horizontalAdvance(text) + 14, 20);
        p.fillRect(box, QColor(0, 0, 0, 200));
        p.setPen(QColor(scheme().mark));
        p.drawText(box, Qt::AlignCenter, text);
        p.restore();
    }
}

}  // namespace bb
