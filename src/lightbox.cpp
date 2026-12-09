#include "lightbox.h"

#include "apps.h"
#include "images.h"
#include "widgets.h"

#include <QDesktopServices>
#include <QDialog>
#include <QFileInfo>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QPainter>
#include <QPushButton>
#include <QScreen>
#include <QUrl>
#include <QVBoxLayout>

namespace bb {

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
    m_play = button(tr("Play (P)"), "primary");
    m_cull->setCheckable(true);
    m_keep->setCheckable(true);
    for (QPushButton *b : {m_cull, m_keep, m_gimp, m_darktable, m_quick, m_play})
        row->addWidget(b);

    connect(m_close, &QPushButton::clicked, this, &Lightbox::shut);
    connect(m_prev, &QPushButton::clicked, this, [this] { step(-1); });
    connect(m_next, &QPushButton::clicked, this, [this] { step(1); });
    connect(m_cull, &QPushButton::clicked, this, [this] { mark(true); });
    connect(m_keep, &QPushButton::clicked, this, [this] { mark(false); });
    connect(m_gimp, &QPushButton::clicked, this, &Lightbox::openInGimp);
    connect(m_darktable, &QPushButton::clicked, this, &Lightbox::openInDarktable);
    connect(m_quick, &QPushButton::clicked, this, &Lightbox::quickJpg);
    connect(m_play, &QPushButton::clicked, this, &Lightbox::play);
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
    hide();
    m_had.clear();
    m_fitted = QPixmap();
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
    update();
}

void Lightbox::step(int by)
{
    const int to = m_index + by;
    if (to < 0 || to >= m_files.size())
        return;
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
    case Qt::Key_P:
    case Qt::Key_Return:
    case Qt::Key_Enter: play(); break;
    default: QWidget::keyPressEvent(event);
    }
}

void Lightbox::mousePressEvent(QMouseEvent *event)
{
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
    return QRect(70, 16, width() - 140, qMax(50, m_name->y() - 28));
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
    const auto it = m_had.constFind(f.filepath);
    if (it == m_had.constEnd()) {
        p.drawText(area, Qt::AlignCenter, tr("Loading..."));
        return;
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
