#include "lightbox.h"

#include "apps.h"
#include "clean.h"
#include "images.h"
#include "widgets.h"

#include <QDesktopServices>
#include <QDialog>
#include <QFileInfo>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QMenu>
#include <QLabel>
#include <QPainter>
#include <QPointer>
#include <QPushButton>
#include <QScreen>
#include <QSlider>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>

namespace bb {

struct SmallRaw {
    Grid srgb[3];       // linear sRGB
    RawFrame frame;     // (without its readings)
    double gain = 1;    // how bright it starts out
};

namespace {
const int kPanelWidth = 250;
// The sliders, in the order they are shown: each from -100 to 100.
const char *const kSliderNames[] = {QT_TRANSLATE_NOOP("bb::Lightbox", "Exposure"), QT_TRANSLATE_NOOP("bb::Lightbox", "Contrast"),
                                    QT_TRANSLATE_NOOP("bb::Lightbox", "Highlights"), QT_TRANSLATE_NOOP("bb::Lightbox", "Shadows"),
                                    QT_TRANSLATE_NOOP("bb::Lightbox", "Warmth"), QT_TRANSLATE_NOOP("bb::Lightbox", "Tint"),
                                    QT_TRANSLATE_NOOP("bb::Lightbox", "Vibrance"), QT_TRANSLATE_NOOP("bb::Lightbox", "Saturation")};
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
    m_clean = button(tr("Clean JPG (C)"));
    m_clean->setToolTip(tr("Takes the noise off a RAW file and undoes its blur, by what the sensor is: a JPEG in Exports"));
    m_adjust = button(tr("Adjust (A)"));
    m_adjust->setCheckable(true);
    m_adjust->setToolTip(tr("Light and colour for this RAW file: what Clean JPG then makes of it"));
    m_play = button(tr("Play (P)"), "primary");
    m_cull->setCheckable(true);
    m_keep->setCheckable(true);
    for (QPushButton *b : {m_cull, m_keep, m_gimp, m_darktable, m_quick, m_clean, m_adjust, m_play})
        row->addWidget(b);

    connect(m_close, &QPushButton::clicked, this, &Lightbox::shut);
    connect(m_prev, &QPushButton::clicked, this, [this] { step(-1); });
    connect(m_next, &QPushButton::clicked, this, [this] { step(1); });
    connect(m_cull, &QPushButton::clicked, this, [this] { mark(true); });
    connect(m_keep, &QPushButton::clicked, this, [this] { mark(false); });
    connect(m_gimp, &QPushButton::clicked, this, &Lightbox::openInGimp);
    connect(m_darktable, &QPushButton::clicked, this, &Lightbox::openInDarktable);
    connect(m_quick, &QPushButton::clicked, this, &Lightbox::quickJpg);
    connect(m_clean, &QPushButton::clicked, this, &Lightbox::cleanJpg);
    connect(m_play, &QPushButton::clicked, this, &Lightbox::play);
    connect(m_adjust, &QPushButton::clicked, this, [this](bool on) { adjust(on); });

    // The sliders: a panel down the right, out only when asked for and only for a RAW file.
    m_panel = new QWidget(this);
    m_panel->setObjectName("adjust");
    m_panel->setStyleSheet("#adjust { background: rgba(20, 20, 30, 235); border: 1px solid #404050; border-radius: 6px; } QLabel { color: #E0E0E0; }");
    m_panel->setAttribute(Qt::WA_StyledBackground);
    auto *column = new QVBoxLayout(m_panel);
    column->setContentsMargins(12, 10, 12, 12);
    column->setSpacing(2);
    for (int i = 0; i < Sliders; ++i) {
        if (i == 0 || i == 4) {
            QLabel *heading = new QLabel(i == 0 ? tr("Light") : tr("Colour"));
            heading->setStyleSheet("color: #00FFFF; font-weight: bold; padding-top: 6px;");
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
        column->addWidget(m_sliders[i]);
        connect(m_sliders[i], &QSlider::valueChanged, this, [this, i](int v) {
            m_values[i]->setText(i == 0 ? QString::number(v / 50.0, 'f', 2) : QString::number(v));
            lookChanged();
        });
    }
    QPushButton *reset = button(tr("Reset"));
    reset->setFocusPolicy(Qt::NoFocus);
    column->addSpacing(8);
    column->addWidget(reset);
    QPushButton *again = button(tr("Clean Again"));
    again->setObjectName("cleanAgain");
    again->setFocusPolicy(Qt::NoFocus);
    again->setToolTip(tr("The cleaning is kept in the project once it is done. This does it afresh."));
    column->addWidget(again);
    connect(again, &QPushButton::clicked, this, [this] {
        if (!m_files.isEmpty())
            startClean(currentFile(), true);
    });
    m_cleanNote = new QLabel;
    m_cleanNote->setObjectName("cleanNote");
    m_cleanNote->setWordWrap(true);
    m_cleanNote->setStyleSheet("color: #A0A0A0; font-size: 11px;");
    column->addWidget(m_cleanNote);
    connect(reset, &QPushButton::clicked, this, [this] { slidersTo(Look()); lookChanged(); });
    m_panel->hide();
    m_keep_soon = new QTimer(this);
    m_keep_soon->setSingleShot(true);
    m_keep_soon->setInterval(400);
    connect(m_keep_soon, &QTimer::timeout, this, &Lightbox::keepLook);
    connect(m_loader, &Loader::previewReady, this, [this](const QString &file, const QImage &image, int) {
        if (!isVisible())
            return;
        // Kept if it is the one shown or beside it; one that was asked for and passed by is let go.
        for (int i = qMax(0, m_index - 1); i <= qMin(m_files.size() - 1, m_index + 1); ++i) {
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
}

void Lightbox::shut()
{
    if (!isVisible())
        return;
    keepLook();
    hide();
    m_had.clear();
    m_fitted = QPixmap();
    m_small.reset();
    m_smallOf.clear();
    m_adjusted = QImage();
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
    if (f.type == FileType::Video || f.type == FileType::Other || m_had.contains(f.filepath))
        return;
    m_loader->preview(f.filepath, m_project->path(), m_bound, index);
}

void Lightbox::showCurrent()
{
    if (m_files.isEmpty())
        return;
    const FileInfo &f = m_files[m_index];
    const bool video = f.type == FileType::Video, photo = f.canThumbnail;
    m_name->setText(f.shown());
    m_counter->setText(QStringLiteral("%1 / %2").arg(m_index + 1).arg(m_files.size()));
    m_gimp->setVisible(photo);
    m_darktable->setVisible(photo);
    m_quick->setVisible(photo && !f.isExport);
    const bool raw = f.type == FileType::Raw && !f.isExport;
    m_clean->setVisible(raw);
    m_adjust->setVisible(raw);
    m_panel->setVisible(raw && m_adjust->isChecked());
    m_play->setVisible(video);
    m_cull->setVisible(!f.isExport);       // exports are not culled
    m_keep->setVisible(!f.isExport);
    m_cull->setChecked(f.culled);
    m_keep->setChecked(f.kept);
    m_prev->setVisible(m_index > 0);
    m_next->setVisible(m_index < m_files.size() - 1);
    m_editedAt = QFileInfo(sidecarPath(f.filepath)).lastModified();

    // The ones no longer beside it are let go; the ones beside it are read now, for when they are turned to.
    QSet<QString> near;
    for (int i = qMax(0, m_index - 1); i <= qMin(m_files.size() - 1, m_index + 1); ++i)
        near.insert(m_files[i].filepath);
    for (auto it = m_had.begin(); it != m_had.end();) {
        if (near.contains(it.key()))
            ++it;
        else
            it = m_had.erase(it);
    }
    ask(m_index);
    ask(m_index + 1);
    ask(m_index - 1);
    arrange();
    if (m_cleanOf != f.filepath)
        dropClean();            // (another photo's)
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
    m_busy = true;
    m_toaster->show(tr("Exporting %1...").arg(f.filename), "info");
    const Project project(m_project->path());
    auto out = std::make_shared<QString>();
    auto error = std::make_shared<QString>();
    m_loader->run(this, [=] { *out = project.quickJpg(f.filepath, error.get()); }, [=] {
        m_busy = false;
        if (out->isEmpty()) {
            m_toaster->show(error->isEmpty() ? tr("Quick JPG failed") : *error, "error");
            return;
        }
        m_toaster->show(tr("Exported %1 to Exports/").arg(QFileInfo(*out).fileName()), "success");
        emit exported();
    });
}

void Lightbox::cleanJpg()
{
    if (m_files.isEmpty() || m_busy)
        return;
    const FileInfo f = m_files[m_index];
    if (f.type != FileType::Raw || f.isExport)
        return;
    keepLook();
    if (m_cleanOf == f.filepath && !m_cleaned && m_cleanStop && !m_cleanStop->load()) {
        m_saveWhenClean = true;         // it is being cleaned now: saved when that is done
        m_toaster->show(tr("Still cleaning %1: it will be saved when that is done").arg(f.filename), "info");
        return;
    }
    m_busy = true;
    const std::shared_ptr<CleanedLight> held = m_cleanOf == f.filepath ? m_cleaned : nullptr;
    m_toaster->show(held ? tr("Saving %1...").arg(f.filename) : tr("Cleaning %1... this takes a little while").arg(f.filename), "info");
    const Project project(m_project->path());
    auto out = std::make_shared<QString>();
    auto error = std::make_shared<QString>();
    m_loader->run(this, [=] { *out = project.cleanJpg(f.filepath, error.get(), {}, held.get()); }, [=] {
        m_busy = false;
        if (out->isEmpty()) {
            m_toaster->show(error->isEmpty() ? tr("Clean JPG failed") : tr("Clean JPG: %1").arg(*error), "error");
            return;
        }
        m_toaster->show(tr("Cleaned %1 to Exports/").arg(QFileInfo(*out).fileName()), "success");
        emit exported();
    });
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
    double *to[Sliders] = {&l.exposure, &l.contrast, &l.highlights, &l.shadows, &l.warmth, &l.tint, &l.vibrance, &l.saturation};
    for (int i = 0; i < Sliders; ++i)
        *to[i] = m_sliders[i]->value() / (i == 0 ? 50.0 : 100.0);      // exposure: two stops either way
    return l;
}

void Lightbox::slidersTo(const Look &l)
{
    const double from[Sliders] = {l.exposure, l.contrast, l.highlights, l.shadows, l.warmth, l.tint, l.vibrance, l.saturation};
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
    if (m_cleanOf != file)
        startClean(file);
    if (m_smallOf == file && m_small) {
        render();
        return;
    }
    // Something to move the sliders on at once: the file as it is, small. The cleaned one takes its place when it is ready.
    m_small.reset();
    m_smallOf = file;
    m_adjusted = QImage();
    const Brightness mode = cleanBrightness();
    auto made = std::make_shared<std::shared_ptr<SmallRaw>>();
    m_loader->run(this, [=] {
        RawFile raw(file);
        Grid half[3];
        if (!raw.isOpen() || !raw.linear(nullptr, half, true))
            return;
        auto small = std::make_shared<SmallRaw>();
        const int by = qMax(1, qMax(half[0].w, half[0].h) / 1400);
        for (int c = 0; c < 3; ++c)
            small->srgb[c] = shrunk(half[c], by);
        small->frame = raw.frame();
        small->frame.mosaic.clear();
        toSrgb(small->srgb, small->frame);
        small->gain = baseGain(small->srgb, mode, mode == Brightness::Camera ? rawPreview(file, 512) : QImage());
        *made = small;
    }, [=] {
        if (m_smallOf != file || (m_cleaned && m_cleanOf == file))
            return;         // another photo has been turned to since, or the cleaned one is here already
        m_small = *made;
        if (!m_small)
            m_toaster->show(tr("This RAW file cannot be adjusted here"), "error");
        render();
    });
}

void Lightbox::dropClean()
{
    if (m_cleanStop)
        m_cleanStop->store(true);       // (one under way gives up at its next stage)
    m_cleanStop.reset();
    m_cleaned.reset();
    m_cleanOf.clear();
    m_saveWhenClean = false;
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
        if ((*light)->isNull())
            *light = std::make_shared<CleanedLight>(cleanLight(file, mode, said, stop.get(), project));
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
            m_saveWhenClean = false;
            return;         // (the sliders go on working on the file as it is)
        }
        m_cleaned = *light;
        m_small = *small;
        m_smallOf = file;
        m_cleanNote->setText(m_cleaned->blur > 0 ? tr("Cleaned and sharpened, and kept so in the project. Clean JPG (C) exports it.")
                                               : tr("Cleaned (too few clean edges to sharpen by), and kept so in the project. Clean JPG (C) exports it."));
        render();
        if (m_saveWhenClean) {
            m_saveWhenClean = false;
            cleanJpg();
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
    case Qt::Key_C: cleanJpg(); break;
    case Qt::Key_A: adjust(!m_adjust->isChecked()); break;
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
    const bool adjusted = m_adjustedOf == f.filepath && !m_adjusted.isNull() && (m_panel->isVisible() || (m_cleaned && m_cleanOf == f.filepath));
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
    if (!f.canThumbnail) {
        QFont big = font();
        big.setPixelSize(22);
        p.setFont(big);
        p.drawText(area, Qt::AlignCenter, f.type == FileType::Video ? tr("Video: %1\n\nP plays it in your video player").arg(f.shown()) : f.shown());
        return;
    }
    const QImage *it = nullptr;
    if (m_adjustedOf == f.filepath && !m_adjusted.isNull() && (m_panel->isVisible() || (m_cleaned && m_cleanOf == f.filepath))) {
        it = &m_adjusted;       // cleaned (once it is), with the sliders' Look on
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
    if (m_fittedOf != f.filepath || m_fittedIn != area.size() || m_fitted.isNull()) {
        const QSize target = it->size().scaled(area.size() * dpr, Qt::KeepAspectRatio);
        const QImage fitted = target.width() < it->width() ? it->scaled(target, Qt::KeepAspectRatio, Qt::SmoothTransformation) : *it;
        m_fitted = QPixmap::fromImage(fitted);
        m_fitted.setDevicePixelRatio(dpr);
        m_fittedOf = f.filepath;
        m_fittedIn = area.size();
    }
    const QSize size = m_fitted.size() / dpr;
    p.drawPixmap(area.center().x() - size.width() / 2, area.center().y() - size.height() / 2, m_fitted);
    if (f.culled) {
        p.setPen(QPen(QColor(colour::danger), 4));
        p.drawRect(QRect(area.center() - QPoint(size.width() / 2, size.height() / 2), size).adjusted(-3, -3, 2, 2));
    }
}

}  // namespace bb
