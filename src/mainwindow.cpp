#include "mainwindow.h"
#include "surface.h"
#include <thread>
#include <QDataStream>
#include <QJsonArray>
#include <QJsonObject>
#include "raw.h"

#include "cleaner.h"
#include "clean.h"

#include "apps.h"
#include "images.h"
#include "importpage.h"
#include "lightbox.h"
#include "updater.h"
#include "widgets.h"

#include <QApplication>
#include <QKeyEvent>
#include <QGuiApplication>
#include <QAbstractItemView>
#include <QSettings>
#include <QButtonGroup>
#include <QCheckBox>
#include <QComboBox>
#include <QContextMenuEvent>
#include <QMenu>
#include <QDesktopServices>
#include <QDialog>
#include <QDir>
#include <QEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QMouseEvent>
#include <QMovie>
#include <QPainter>
#include <QPlainTextEdit>
#include <QProcess>
#include <QProgressDialog>
#include <QPushButton>
#include <QScrollArea>
#include <QShortcut>
#include <QCursor>
#include <QPainterPath>
#include <QMap>
#include <QLocale>
#include <QRandomGenerator>
#include <QPointer>
#include <QStackedWidget>
#include <QStyledItemDelegate>
#include <QTextBrowser>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>
#include <QVariant>

namespace bb {

namespace {

const char *kSite = "https://lmsband.github.io/LMS/";
const int kCellW = 212, kCellH = 204;

QLabel *label(const QString &text, const char *role = nullptr)
{
    auto *l = new QLabel(text);
    if (role)
        l->setProperty("role", QString::fromLatin1(role));
    return l;
}

QWidget *toolbar(QHBoxLayout **row)
{
    auto *bar = new QWidget;
    bar->setObjectName("toolbar");
    bar->setAttribute(Qt::WA_StyledBackground);
    *row = new QHBoxLayout(bar);
    (*row)->setContentsMargins(20, 12, 20, 12);
    (*row)->setSpacing(14);
    return bar;
}

// A photo in the grid: its thumbnail on a card, its name under it, what was done to it in the corners.
class FileDelegate : public QStyledItemDelegate
{
public:
    explicit FileDelegate(FileModel *model, QObject *parent = nullptr) : QStyledItemDelegate(parent), m_model(model) {}
    QSize sizeHint(const QStyleOptionViewItem &, const QModelIndex &) const override { return QSize(kCellW, kCellH); }

    static void badge(QPainter *p, QRect *at, const QString &text, const QString &fill, const QString &ink, bool fromRight = false)
    {
        QFont small = p->font();
        small.setPixelSize(11);
        small.setBold(true);
        p->setFont(small);
        const int w = p->fontMetrics().horizontalAdvance(text) + 10;
        const QRect r = fromRight ? QRect(at->right() - w + 1, at->y(), w, 18) : QRect(at->x(), at->y(), w, 18);
        p->fillRect(r, QColor(fill));
        p->setPen(QColor(ink));
        p->drawText(r, Qt::AlignCenter, text);
        if (fromRight)
            at->setRight(r.left() - 4);
        else
            at->setLeft(r.right() + 4);
    }

    void paint(QPainter *p, const QStyleOptionViewItem &option, const QModelIndex &index) const override
    {
        if (index.row() >= m_model->files().size())
            return;
        const FileInfo &f = m_model->files()[index.row()];
        const QRect cell = option.rect.adjusted(4, 4, -4, -4);
        const bool hover = option.state & QStyle::State_MouseOver;
        p->save();
        p->setRenderHint(QPainter::SmoothPixmapTransform);
        p->fillRect(cell, QColor(scheme().card));
        p->setPen(QPen(QColor(f.culled ? QString::fromLatin1(colour::danger) : f.kept && m_model->keptEdges ? QString::fromLatin1(colour::lime)
                              : hover ? scheme().accent : scheme().bar), 3));
        p->drawRect(cell.adjusted(1, 1, -2, -2));
        // (the one a control surface's wheel has come to: ringed)
        const auto *view = qobject_cast<const QAbstractItemView *>(option.widget);
        if (view && view->currentIndex() == index) {
            p->setPen(QPen(QColor(scheme().mark), 3));
            p->drawRect(cell.adjusted(-2, -2, 1, 1));
        }

        const QRect picture(cell.x() + 10, cell.y() + 10, cell.width() - 20, cell.height() - 46);
        const bool video = f.type == FileType::Video;
        const QPixmap *pm = f.canThumbnail || video ? m_model->pixmap(index.row()) : nullptr;
        if ((f.canThumbnail || video) && !(video && pm && pm->isNull())) {      // (a video no still could be made of: as a file)
            if (pm && !pm->isNull()) {
                const QSize size = (pm->size() / pm->devicePixelRatio()).scaled(picture.size(), Qt::KeepAspectRatio);
                const QRect at(picture.center() - QPoint(size.width() / 2, size.height() / 2), size);
                p->setOpacity(f.culled ? 0.35 : 1.0);
                p->drawPixmap(at, *pm);
                p->setOpacity(1.0);
                if (video) {        // what says it is a video: a triangle in a ring
                    p->save();
                    p->setRenderHint(QPainter::Antialiasing);
                    const QPoint c = at.center();
                    p->setPen(QPen(Qt::white, 2));
                    p->setBrush(QColor(0, 0, 0, 140));
                    p->drawEllipse(c, 16, 16);
                    p->setPen(Qt::NoPen);
                    p->setBrush(Qt::white);
                    const QPointF triangle[3] = {QPointF(c.x() - 5, c.y() - 7), QPointF(c.x() - 5, c.y() + 7), QPointF(c.x() + 8, c.y())};
                    p->drawPolygon(triangle, 3);
                    p->restore();
                }
            } else {
                p->setPen(QColor(colour::gray));
                p->drawText(picture, Qt::AlignCenter, pm ? QStringLiteral("?") : QStringLiteral("..."));
            }
        } else {
            QFont big = option.font;
            big.setPixelSize(44);
            p->setFont(big);
            p->setPen(QColor(colour::silver));
            p->drawText(picture, Qt::AlignCenter, QString::fromUtf8(f.type == FileType::Video ? "\xF0\x9F\x8E\xAC" : "\xF0\x9F\x93\x84"));
        }

        QFont small = option.font;
        small.setPixelSize(12);
        p->setFont(small);
        p->setPen(QColor(colour::silver));
        const QRect nameRect(cell.x() + 10, cell.bottom() - 30, cell.width() - 20, 22);
        p->drawText(nameRect, Qt::AlignVCenter | Qt::AlignLeft, p->fontMetrics().elidedText(f.shown(), Qt::ElideMiddle, nameRect.width()));

        QRect edits(cell.x() + 8, cell.y() + 8, cell.width() - 16, 18);
        if (f.hasXcf)
            badge(p, &edits, "XCF", scheme().hot, colour::white);
        if (f.hasTif)
            badge(p, &edits, "TIF", scheme().mark, colour::black);
        if (f.hasDarktable)
            badge(p, &edits, "DT", scheme().accent, colour::black);
        if (m_model->cleaned(index.row())) {
            // cleaned: a little thumbs up, top right
            QRect up(cell.x() + 8, cell.y() + 8, cell.width() - 16, 18);
            badge(p, &up, QString::fromUtf8("\xF0\x9F\x91\x8D"), colour::lime, colour::black, true);
        }
        QRect state(cell.x() + 8, picture.bottom() - 18, cell.width() - 16, 18);
        const QPair<QString, QString> extra = m_model->badge(f.filepath);
        if (!extra.first.isEmpty())
            badge(p, &state, extra.first, scheme().mark, colour::black);
        if (f.culled)
            badge(p, &state, "CULLED", colour::danger, colour::white, true);
        else if (f.kept)
            badge(p, &state, "KEPT", colour::lime, colour::black, true);

        if (hover && !f.isExport) {
            QFont mark = option.font;
            mark.setPixelSize(16);
            mark.setBold(true);
            p->setFont(mark);
            const QRect cull = FileGrid::cullButton(option.rect), keep = FileGrid::keepButton(option.rect);
            p->fillRect(cull, QColor(colour::danger));
            p->fillRect(keep, QColor("#00a000"));
            p->setPen(Qt::white);
            p->drawText(cull, Qt::AlignCenter, QString::fromUtf8("\xE2\x9C\x95"));
            p->drawText(keep, Qt::AlignCenter, QString::fromUtf8("\xE2\x9C\x93"));
        }
        p->restore();
    }

private:
    FileModel *m_model;
};

}  // namespace

// ---- ProjectsPage ---------------------------------------------------------------------

ProjectsPage::ProjectsPage(Toaster *toaster, QWidget *parent) : QWidget(parent), m_toaster(toaster)
{
    auto *box = new QVBoxLayout(this);
    box->setContentsMargins(0, 0, 0, 0);
    box->setSpacing(0);
    QHBoxLayout *row;
    box->addWidget(toolbar(&row));
    row->addWidget(label(tr("Select a Project"), "h2"));
    row->addStretch();
    m_library = label(QString(), "help");
    row->addWidget(m_library);

    auto *scroll = new QScrollArea;
    scroll->setWidgetResizable(true);
    m_cards = new QWidget;
    m_flow = new FlowLayout(m_cards, 20, 16);
    scroll->setWidget(m_cards);
    box->addWidget(scroll, 1);
    m_empty = label(QString(), "stat");
    m_empty->setAlignment(Qt::AlignCenter);
    m_empty->setWordWrap(true);
    box->addWidget(m_empty, 1);
    m_empty->hide();
}

void ProjectsPage::reload()
{
    const QString library = libraryPath();
    m_library->setText(QDir::toNativeSeparators(library));
    m_flow->clear();
    m_cardList.clear();
    m_picked = -1;
    const bool there = QFileInfo(library).isDir();
    const QVector<ProjectSummary> projects = there ? Project::list(library) : QVector<ProjectSummary>();
    for (const ProjectSummary &project : projects) {
        auto *card = new QFrame;
        card->setProperty("role", "card");
        card->setProperty("path", project.path);
        card->setFixedSize(290, 132);
        card->setCursor(Qt::PointingHandCursor);
        card->setAttribute(Qt::WA_Hover);
        card->installEventFilter(this);
        auto *box = new QVBoxLayout(card);
        box->setContentsMargins(14, 10, 10, 10);
        box->setSpacing(6);
        auto *top = new QHBoxLayout;
        QLabel *title = label(project.name, "title");
        title->setToolTip(project.name);
        top->addWidget(title, 1);
        QPushButton *x = button(QString::fromUtf8("\xC3\x97"), "x");
        x->setFixedSize(24, 24);
        x->setToolTip(tr("Delete project"));
        const QString name = project.name, path = project.path;
        connect(x, &QPushButton::clicked, this, [this, name, path] { remove(name, path); });
        top->addWidget(x, 0, Qt::AlignTop);
        box->addLayout(top);
        auto *stats = new QHBoxLayout;
        stats->addWidget(label(tr("%n files", nullptr, project.totalFiles), "stat"));
        stats->addWidget(label(tr("%1 culled").arg(project.culledCount), "bad"));
        stats->addStretch();
        box->addLayout(stats);
        QLabel *notes = label(project.notes.simplified(), "help");
        notes->setWordWrap(true);
        notes->setMaximumHeight(34);
        box->addWidget(notes);
        box->addStretch();
        m_flow->addWidget(card);
        m_cardList.append(card);
    }
    m_empty->setText(!there ? tr("The library folder is not there:\n%1\n\nIs its drive plugged in? Settings says where the library is.").arg(QDir::toNativeSeparators(library))
                            : tr("No projects found\n\nImport makes one."));
    m_empty->setVisible(projects.isEmpty());
    m_cards->parentWidget()->parentWidget()->setVisible(!projects.isEmpty());
}

void ProjectsPage::roll(int by)
{
    if (m_cardList.isEmpty())
        return;
    if (m_picked >= 0 && m_picked < m_cardList.size())
        m_cardList[m_picked]->setStyleSheet(QString());
    m_picked = m_picked < 0 ? (by > 0 ? 0 : m_cardList.size() - 1) : (m_picked + (by > 0 ? 1 : -1) + m_cardList.size()) % m_cardList.size();
    QWidget *card = m_cardList[m_picked];
    card->setStyleSheet(QStringLiteral("QFrame[role=\"card\"] { border: 3px solid %1; }").arg(scheme().mark));
    if (auto *scroll = qobject_cast<QScrollArea *>(m_cards->parentWidget()->parentWidget()))
        scroll->ensureWidgetVisible(card);
}

void ProjectsPage::rollTo(bool last)
{
    if (m_cardList.isEmpty())
        return;
    if (m_picked >= 0 && m_picked < m_cardList.size())
        m_cardList[m_picked]->setStyleSheet(QString());
    m_picked = last ? m_cardList.size() - 1 : 1;
    roll(-1);       // (lit, and in view)
}

void ProjectsPage::openPicked()
{
    if (m_picked >= 0 && m_picked < m_cardList.size())
        emit opened(m_cardList[m_picked]->property("path").toString());
}

bool ProjectsPage::eventFilter(QObject *watched, QEvent *event)
{
    if (event->type() == QEvent::MouseButtonRelease && static_cast<QMouseEvent *>(event)->button() == Qt::LeftButton) {
        const QString path = watched->property("path").toString();
        if (!path.isEmpty()) {
            emit opened(path);
            return true;
        }
    }
    return QWidget::eventFilter(watched, event);
}

void ProjectsPage::remove(const QString &name, const QString &path)
{
    if (QMessageBox::question(this, tr("Delete project"),
                              tr("Are you sure you want to delete the entire project \"%1\"?\n\nThis will permanently delete all files and cannot be undone!").arg(name))
        != QMessageBox::Yes)
        return;
    if (QMessageBox::warning(this, tr("Delete project"), tr("FINAL WARNING: OK deletes \"%1\" and all its contents.").arg(name),
                             QMessageBox::Ok | QMessageBox::Cancel, QMessageBox::Cancel)
        != QMessageBox::Ok)
        return;
    QString error;
    if (Project::remove(path, &error))
        m_toaster->show(tr("Project \"%1\" deleted").arg(name), "success");
    else
        m_toaster->show(tr("Failed to delete project: %1").arg(error), "error");
    reload();
}

// ---- FileModel, FileGrid -----------------------------------------------------------------

FileModel::FileModel(Loader *loader, QObject *parent) : QAbstractListModel(parent), m_loader(loader), m_pixmaps(900)
{
    connect(loader, &Loader::thumbnailReady, this, [this](const QString &file, const QImage &image) {
        if (!m_waiting.remove(file))
            return;         // (of a project that was left meanwhile)
        // Kept at the size it is shown at, so a large project's worth of them fits in memory.
        QPixmap pixmap;
        const QSize most = QSize(kCellW - 28, kCellH - 54) * 2;
        if (!image.isNull())
            pixmap = QPixmap::fromImage(image.width() > most.width() || image.height() > most.height()
                                            ? image.scaled(most, Qt::KeepAspectRatio, Qt::SmoothTransformation) : image);
        m_pixmaps.insert(file, new QPixmap(pixmap));
        for (int row = 0; row < m_files.size(); ++row) {
            if (m_files[row].filepath == file) {
                emit dataChanged(index(row), index(row));
                break;
            }
        }
    });
}

void FileModel::setProject(const QString &path)
{
    if (path == m_project)
        return;
    m_project = path;
    m_pixmaps.clear();
    m_waiting.clear();
    m_cleaned.clear();
}

void FileModel::setFiles(const QVector<FileInfo> &files)
{
    bool same = files.size() == m_files.size();
    for (int i = 0; same && i < files.size(); ++i)
        same = files[i].filepath == m_files[i].filepath;
    if (same) {         // the same photos, marked differently: the grid stays where it is
        m_files = files;
        if (!files.isEmpty())
            emit dataChanged(index(0), index(files.size() - 1));
        return;
    }
    beginResetModel();
    m_files = files;
    endResetModel();
}

QVariant FileModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() >= m_files.size())
        return QVariant();
    const FileInfo &f = m_files[index.row()];
    if (role == Qt::DisplayRole)
        return f.shown();
    if (role == Qt::ToolTipRole) {
        const QString extra = m_badges.value(f.filepath).second;
        return QStringLiteral("%1\n%2").arg(f.shown(), formatSize(f.size)) + (extra.isEmpty() ? QString() : "\n" + extra);
    }
    return QVariant();
}

const QPixmap *FileModel::pixmap(int row)
{
    const QString &file = m_files[row].filepath;
    if (const QPixmap *had = m_pixmaps.object(file))
        return had;
    if (!m_waiting.contains(file)) {
        m_waiting.insert(file);
        m_loader->thumbnail(file, m_project);
    }
    return nullptr;
}

bool FileModel::cleaned(int row) const
{
    const FileInfo &f = m_files[row];
    if (f.type != FileType::Raw || f.isExport)
        return false;
    const auto had = m_cleaned.constFind(f.filepath);
    if (had != m_cleaned.constEnd())
        return *had;
    const bool is = hasKeptCleaning(f.filepath, m_project);
    m_cleaned.insert(f.filepath, is);
    return is;
}

void FileModel::cleanedNow(const QString &file)
{
    m_cleaned.remove(file);
    for (int row = 0; row < m_files.size(); ++row) {
        if (m_files[row].filepath == file)
            emit dataChanged(index(row), index(row));
    }
}

void FileModel::stale(const QString &file)
{
    m_pixmaps.remove(file);
    m_cleaned.remove(file);
    for (int row = 0; row < m_files.size(); ++row) {
        if (m_files[row].filepath == file)
            emit dataChanged(index(row), index(row));
    }
}

FileGrid::FileGrid(QWidget *parent) : QListView(parent)
{
    setViewMode(QListView::IconMode);
    setResizeMode(QListView::Adjust);
    setMovement(QListView::Static);
    setUniformItemSizes(true);
    setSelectionMode(QAbstractItemView::NoSelection);
    setEditTriggers(QAbstractItemView::NoEditTriggers);
    setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setSpacing(4);
    setMouseTracking(true);
    viewport()->setAttribute(Qt::WA_Hover);
    viewport()->setCursor(Qt::PointingHandCursor);
    setFocusPolicy(Qt::NoFocus);
}

QRect FileGrid::cullButton(const QRect &cell)
{
    return QRect(cell.right() - 68, cell.y() + 12, 28, 26);
}

QRect FileGrid::keepButton(const QRect &cell)
{
    return QRect(cell.right() - 38, cell.y() + 12, 28, 26);
}

void FileGrid::mouseReleaseEvent(QMouseEvent *event)
{
    const QModelIndex index = indexAt(event->pos());
    if (event->button() != Qt::LeftButton || !index.isValid())
        return;
    const QRect cell = visualRect(index);
    if (cullButton(cell).contains(event->pos()))
        emit cullClicked(index.row());
    else if (keepButton(cell).contains(event->pos()))
        emit keepClicked(index.row());
    else
        emit opened(index.row());
}

void FileGrid::contextMenuEvent(QContextMenuEvent *event)
{
    const QModelIndex index = indexAt(event->pos());
    if (index.isValid())
        emit menuAsked(index.row(), event->globalPos());
}

void FileGrid::mouseMoveEvent(QMouseEvent *event)
{
    QListView::mouseMoveEvent(event);
    viewport()->update();
}

void FileGrid::leaveEvent(QEvent *event)
{
    QListView::leaveEvent(event);
    viewport()->update();
}

// ---- DetailPage ----------------------------------------------------------------------------

// (the folder view has a lot in its two bars: its buttons smaller than elsewhere)
static const char *kSmallerButtons = "QPushButton { padding: 3px 9px; font-size: 12px; } QPushButton[kind=\"tab\"] { padding: 2px 8px; }"
                                     " QLineEdit, QComboBox { padding: 2px 4px; font-size: 12px; }";

DetailPage::DetailPage(Loader *loader, Toaster *toaster, Lightbox *lightbox, QWidget *parent)
    : QWidget(parent), m_loader(loader), m_toaster(toaster), m_lightbox(lightbox)
{
    auto *box = new QVBoxLayout(this);
    box->setContentsMargins(0, 0, 0, 0);
    box->setSpacing(0);
    QHBoxLayout *row;
    box->addWidget(toolbar(&row));
    QPushButton *back = button(QString::fromUtf8("\xE2\x86\x90 Back"));
    back->setObjectName("backButton");
    connect(back, &QPushButton::clicked, this, &DetailPage::back);
    row->addWidget(back);
    m_name = label(QString(), "h2");
    row->addWidget(m_name);
    row->addStretch();
    m_total = label(QString(), "stat");
    m_culled = label(QString(), "bad");
    m_kept = label(QString(), "good");
    for (QLabel *l : {m_total, m_culled, m_kept})
        row->addWidget(l);
    row->parentWidget()->setStyleSheet(kSmallerButtons);
    QPushButton *notes = button(tr("Notes"));
    QPushButton *deleteCulled = button(tr("Delete Culled"), "danger");
    notes->setObjectName("notesButton");
    deleteCulled->setObjectName("deleteCulled");
    row->addWidget(notes);
    row->addWidget(deleteCulled);
    connect(deleteCulled, &QPushButton::clicked, this, &DetailPage::deleteCulled);

    // the project's notes, put away until asked for
    m_notesPanel = new QWidget;
    m_notesPanel->setObjectName("notes");
    m_notesPanel->setAttribute(Qt::WA_StyledBackground);
    auto *notesBox = new QVBoxLayout(m_notesPanel);
    notesBox->setContentsMargins(20, 10, 20, 12);
    auto *notesHead = new QHBoxLayout;
    notesHead->addWidget(label(tr("Project Notes"), "h3"));
    notesHead->addStretch();
    QPushButton *closeNotes = button(QString::fromUtf8("\xC3\x97"), "x");
    closeNotes->setFixedSize(24, 24);
    notesHead->addWidget(closeNotes);
    notesBox->addLayout(notesHead);
    m_notes = new QPlainTextEdit;
    m_notes->setPlaceholderText(tr("Add notes about this project..."));
    m_notes->setFixedHeight(92);
    notesBox->addWidget(m_notes);
    QPushButton *saveNotes = button(tr("Save Notes"), "primary");
    notesBox->addWidget(saveNotes, 0, Qt::AlignLeft);
    box->addWidget(m_notesPanel);
    m_notesPanel->hide();
    connect(notes, &QPushButton::clicked, this, [this] { m_notesPanel->setVisible(!m_notesPanel->isVisible()); });
    connect(closeNotes, &QPushButton::clicked, m_notesPanel, &QWidget::hide);
    connect(saveNotes, &QPushButton::clicked, this, [this] {
        if (m_project.setNotes(m_notes->toPlainText()))
            m_toaster->show(tr("Notes saved!"), "success");
        else
            m_toaster->show(tr("Failed to save notes"), "error");
    });

    auto *filters = new QWidget;
    filters->setObjectName("filters");
    filters->setAttribute(Qt::WA_StyledBackground);
    auto *tabs = new QHBoxLayout(filters);
    tabs->setContentsMargins(20, 8, 20, 8);
    tabs->setSpacing(8);
    m_tabs = new QButtonGroup(this);
    m_tabs->setExclusive(false);    // (a state and a kind are lit together)
    m_exportsTab = nullptr;
    // In segments: what is in the three middle ones is taken together (Kept, RAW and Look-Alikes: the kept RAWs that have look-alikes)
    const QVector<QPair<QString, QString>> names = {{"all", tr("All")}, {"|", ""}, {"unassigned", tr("Unassigned")}, {"kept", tr("Kept")}, {"culled", tr("Culled")}, {"|", ""},
                                                    {"image", tr("Images")}, {"raw", tr("RAW")}, {"video", tr("Video")}, {"|", ""},
                                                    {"alike", tr("Look-Alikes")}, {"|", ""}, {"when", ""}, {"|", ""}, {"shuffle", ""}, {"|", ""},
                                                    {"exports", tr("Exports")}, {"looked", tr("Looked At")}};
    tabs->setSpacing(2);
    for (const auto &name : names) {
        if (name.first == "|") {
            auto *line = new QFrame;
            line->setFrameShape(QFrame::VLine);
            line->setStyleSheet("color: #808080;");
            line->setFixedWidth(2);
            tabs->addSpacing(10);
            tabs->addWidget(line);
            tabs->addSpacing(10);
            continue;
        }
        if (name.first == "when") {
            // a day, or an hour of it: taken together with the rest
            m_whenBox = dropdown();
            m_whenBox->setObjectName("when");
            m_whenBox->setFocusPolicy(Qt::NoFocus);
            m_whenBox->setToolTip(tr("Only the photos taken on a day, or in an hour of it (taken together with the other tabs)"));
            m_whenBox->setStyleSheet("QComboBox { padding: 1px 4px; }");
            tabs->addWidget(m_whenBox);
            connect(m_whenBox, QOverload<int>::of(&QComboBox::activated), this, [this](int index) { setWhen(m_whenBox->itemData(index).toString()); });
            continue;
        }
        if (name.first == "shuffle") {
            m_shuffle = button(tr("Shuffle"), "tab");
            m_shuffle->setObjectName("shuffle");
            m_shuffle->setCheckable(true);
            m_shuffle->setToolTip(tr("The photos shown in an order of their own, for a change; click again for the usual order"));
            tabs->addWidget(m_shuffle);
            connect(m_shuffle, &QPushButton::clicked, this, [this](bool on) { setShuffled(on); });
            continue;
        }
        QPushButton *tab = button(name.second, "tab");
        tab->setCheckable(true);
        tab->setProperty("filter", name.first);
        m_tabs->addButton(tab);
        tabs->addWidget(tab);
        connect(tab, &QPushButton::clicked, this, [this, tab] {
            // (a state or kind lit already, clicked again: let go of)
            const QString it = tab->property("filter").toString();
            if (m_filter == "all" && it == "alike" && m_alikeOn)
                setFilter("anyalike");
            else if (m_filter == "all" && (it == m_state || it == m_kind))
                setFilter(it == m_state ? "anystate" : "anykind");
            else
                setFilter(it);
        });
        if (name.first == "exports")
            m_exportsTab = tab;
        if (name.first == "kept") {
            m_keptEdges = button(tr("Green Edges"), "tab");
            m_keptEdges->setObjectName("keptEdges");
            m_keptEdges->setCheckable(true);
            m_keptEdges->setChecked(QSettings().value("kept_edges", true).toBool());
            m_keptEdges->setToolTip(tr("The kept photos edged in green, or not"));
            m_keptEdges->hide();
            tabs->addWidget(m_keptEdges);
            connect(m_keptEdges, &QPushButton::clicked, this, [this](bool on) {
                QSettings().setValue("kept_edges", on);
                show();
            });
        }
        if (name.first == "alike")
            tab->setToolTip(tr("Photos that are all basically the same, side by side: the sharpest, least noisy of each set first, marked BEST"));
    }
    tabs->addStretch();
    // Every photo that is shown (what the tab and the search let through), kept or culled at once.
    QPushButton *keepAll = button(tr("Keep All"), "success"), *cullAll = button(tr("Cull All"), "danger");
    keepAll->setObjectName("keepAll");
    cullAll->setObjectName("cullAll");
    keepAll->setToolTip(tr("Keeps every photo shown below: what the tab and the search let through"));
    cullAll->setToolTip(tr("Culls every photo shown below: what the tab and the search let through"));
    // (up in the bar with the project's name: the tabs' row has no room for them)
    row->insertSpacing(2, 24);
    row->insertWidget(3, keepAll);
    row->insertWidget(4, cullAll);
    connect(keepAll, &QPushButton::clicked, this, [this] { markShown(false); });
    connect(cullAll, &QPushButton::clicked, this, [this] { markShown(true); });
    m_cullRest = button(tr("Cull All but the Best"), "danger");
    m_cullRest->setObjectName("cullRest");
    m_cullRest->setToolTip(tr("Of each set of look-alikes shown, culls all but the one marked BEST (what you kept is left as it is)"));
    m_cullRest->hide();
    row->insertWidget(5, m_cullRest);
    connect(m_cullRest, &QPushButton::clicked, this, [this] { cullRest(); });
    auto *undo = new QShortcut(QKeySequence::Undo, this);
    undo->setContext(Qt::WidgetWithChildrenShortcut);
    connect(undo, &QShortcut::activated, this, [this] { undoMarks(); });
    m_alikeAgain = button(tr("Look Again"));
    m_alikeAgain->setObjectName("alikeAgain");
    m_alikeAgain->setToolTip(tr("Looks the photos over for look-alikes again, new ones too: the sets and their BEST made afresh"));
    m_alikeAgain->hide();
    row->insertWidget(6, m_alikeAgain);
    connect(m_alikeAgain, &QPushButton::clicked, this, [this] { alikeAgain(); });
    m_search = new QLineEdit;
    m_search->setObjectName("search");
    m_search->setPlaceholderText(tr("Search by name (Ctrl+F)"));
    m_search->setClearButtonEnabled(true);
    m_search->setFixedWidth(200);
    filters->setStyleSheet(kSmallerButtons);
    tabs->addWidget(m_search);
    connect(m_search, &QLineEdit::textChanged, this, [this] { show(); });
    auto *find = new QShortcut(QKeySequence::Find, this);
    connect(find, &QShortcut::activated, this, [this] {
        m_search->setFocus();
        m_search->selectAll();
    });
    box->addWidget(filters);

    m_model = new FileModel(loader, this);
    m_grid = new FileGrid;
    m_grid->setModel(m_model);
    m_grid->setItemDelegate(new FileDelegate(m_model, m_grid));
    box->addWidget(m_grid, 1);
    m_empty = label(tr("No files match the current filter"), "stat");
    m_empty->setAlignment(Qt::AlignCenter);
    box->addWidget(m_empty, 1);
    connect(m_grid, &FileGrid::opened, this, [this](int row) { m_lightbox->open(&m_project, m_model->files(), row); });
    connect(m_grid, &FileGrid::cullClicked, this, [this](int row) { mark(row, true); });
    connect(m_grid, &FileGrid::keepClicked, this, [this](int row) { mark(row, false); });
    connect(m_grid, &FileGrid::menuAsked, this, [this](int row, const QPoint &at) {
        const FileInfo f = m_model->files().value(row);
        if (f.filepath.isEmpty())
            return;
        QMenu *menu = photoMenu(this, f.filepath, f.canThumbnail, m_loader, m_toaster);
        if (f.isExport) {
            QAction *original = menu->addAction(tr("Go to Original"));
            original->setObjectName("goToOriginal");
            connect(original, &QAction::triggered, this, [this, f] { showOriginal(f.filepath); });
        }
        menu->popup(at);
    });
    connect(m_lightbox, &Lightbox::originalAsked, this, &DetailPage::showOriginal);

    // a photo adjusted in the lightbox: its thumbnail in the grid is the adjusted one
    connect(m_lightbox, &Lightbox::thumbnailChanged, this, [this](const QString &file) { m_model->stale(file); });
    connect(m_lightbox, &Lightbox::changed, this, [this] {
        // (the grid is behind the lightbox, and is shown again as the filter has it when that closes)
        m_culled->setText(tr("%1 culled").arg(m_project.culledCount()));
        m_kept->setText(tr("%1 kept").arg(m_project.keptCount()));
        emit marked();
    });
    connect(m_lightbox, &Lightbox::exported, this, [this] {
        m_project.load();
        if (m_lightbox->isOpen())
            m_exportsTab->setText(m_project.exports.isEmpty() ? tr("Exports") : tr("Exports (%1)").arg(m_project.exports.size()));
        else
            show();
    });
    connect(m_lightbox, &Lightbox::closed, this, [this] {
        m_project.load();
        show();
    });
}

bool DetailPage::open(const QString &path)
{
    Project project(path);
    if (!project.load())
        return false;
    m_project = project;
    m_model->setProject(path);
    m_name->setText(m_project.name());
    m_notes->setPlainText(m_project.notes());
    m_notesPanel->hide();
    m_search->clear();
    // Whatever has no thumbnail yet gets one now, behind what the grid asks for.
    for (const FileInfo &f : m_project.files) {
        if (f.canThumbnail || f.type == FileType::Video)
            m_loader->prepare(f.filepath, path);
    }
    setFilter("all");
    return true;
}

void DetailPage::refresh()
{
    if (!m_project.isOpen())
        return;
    QHash<QString, bool> edited;
    for (const FileInfo &f : m_project.files)
        edited.insert(f.filepath, f.hasDarktable);
    const QString path = m_project.path();
    if (!m_project.load()) {
        emit back();        // it is gone
        return;
    }
    for (const FileInfo &f : m_project.files) {
        // darktable changed what it looks like: its thumbnail is another one now
        if (f.hasDarktable || edited.value(f.filepath)) {
            if (!QFileInfo::exists(thumbnailFile(f.filepath, path)))
                m_model->stale(f.filepath);
        }
    }
    show();
}

void DetailPage::roll(int by)
{
    const int rows = m_model->rowCount();
    if (rows <= 0)
        return;
    const QModelIndex now = m_grid->currentIndex();
    const int to = !now.isValid() ? (by > 0 ? 0 : rows - 1) : qBound(0, now.row() + (by > 0 ? 1 : -1), rows - 1);
    const QModelIndex next = m_model->index(to, 0);
    m_grid->setCurrentIndex(next);
    m_grid->scrollTo(next);
    m_grid->viewport()->update();
}

void DetailPage::rollTo(bool last)
{
    const int rows = m_model->rowCount();
    if (rows <= 0)
        return;
    const QModelIndex to = m_model->index(last ? rows - 1 : 0, 0);
    m_grid->setCurrentIndex(to);
    m_grid->scrollTo(to);
    m_grid->viewport()->update();
}

void DetailPage::openPicked()
{
    if (m_grid->currentIndex().isValid())
        emit m_grid->opened(m_grid->currentIndex().row());
}

void DetailPage::setFilter(const QString &filter)
{
    // Looked At, asked for while it is up: the other order (the ones looked at longest first; then the latest first again).
    m_lookedLongest = filter == "looked" && m_filter == "looked" && !m_lookedLongest;
    static const QStringList states = {"unassigned", "kept", "culled"}, kinds = {"image", "raw", "video"};
    if (filter == "exports" || filter == "looked") {
        m_filter = filter;
    } else {
        // a state and a kind together: Kept and RAW, the kept RAWs; All, any of either
        if (m_filter != "all" || filter == "all")
            m_state.clear(), m_kind.clear(), m_alikeOn = false;
        m_filter = "all";
        if (states.contains(filter))
            m_state = filter;
        else if (kinds.contains(filter))
            m_kind = filter;
        else if (filter == "anystate")
            m_state.clear();
        else if (filter == "anykind")
            m_kind.clear();
        else if (filter == "alike")
            m_alikeOn = true;
        else if (filter == "anyalike")
            m_alikeOn = false;
    }
    for (QAbstractButton *tab : m_tabs->buttons()) {
        const QString name = tab->property("filter").toString();
        const bool it = m_filter != "all" ? name == m_filter
                        : name == "all" ? m_state.isEmpty() && m_kind.isEmpty() && !m_alikeOn
                                        : (name == m_state || name == m_kind || (name == "alike" && m_alikeOn));
        tab->setChecked(it);
        if (tab->property("filter").toString() == "looked") {
            tab->setText(!it ? tr("Looked At") : m_lookedLongest ? tr("Looked At: longest") : tr("Looked At: latest"));
            tab->setToolTip(tr("The photos you have looked at in the lightbox, the latest first. Click again for the ones you looked at longest."));
        }
    }
    show();
}

bool DetailPage::passes(const FileInfo &f) const
{
    return (m_state.isEmpty() || (m_state == "unassigned" && !f.culled && !f.kept) || (m_state == "kept" && f.kept) || (m_state == "culled" && f.culled))
           && (m_kind.isEmpty() || typeName(f.type) == m_kind) && (m_when.isEmpty() || takenOf(f).startsWith(m_when));
}

void DetailPage::show()
{
    if (m_takenOf != m_project.path() && m_project.isOpen()) {
        m_takenOf = m_project.path();
        m_taken.clear();
        m_when.clear();
        whenFill();
        if (!m_takenReading)
            readTaken();
    }
    // the look-alikes kept in the project: its tags
    if (m_alikeOf != m_project.path()) {
        m_alike.clear();
        m_alikeStamp.clear();
        m_sets.clear();
        m_why.clear();
        m_alikeOf = m_project.path();
        const QJsonObject kept = m_project.metadata.value("look_alikes").toObject();
        m_alikeRan = !kept.isEmpty();
        for (const QJsonValue &set : kept.value("sets").toArray()) {
            QStringList stems;
            for (const QJsonValue &stem : set.toArray())
                stems << stem.toString();
            if (stems.size() > 1)
                m_sets.append(stems);
        }
        const QJsonObject why = kept.value("why").toObject();
        for (auto it = why.begin(); it != why.end(); ++it)
            m_why.insert(it.key(), it.value().toString());
    }
    QVector<FileInfo> files;
    if (m_filter == "exports") {
        files = m_project.exports;
    } else if (m_filter == "looked") {
        // what was looked at in the lightbox (exports too): the latest first, or the longest
        const QHash<QString, Project::Looked> looked = m_project.looked();
        for (const QVector<FileInfo> *some : {&m_project.files, &m_project.exports}) {
            for (const FileInfo &f : *some) {
                if (looked.contains(f.filename))
                    files.append(f);
            }
        }
        const bool longest = m_lookedLongest;
        std::stable_sort(files.begin(), files.end(), [&](const FileInfo &a, const FileInfo &b) {
            const Project::Looked x = looked.value(a.filename), y = looked.value(b.filename);
            return longest ? x.seconds > y.seconds : x.at > y.at;
        });
    } else if (m_alikeOn) {
        // the sets, the best of each first; each photo's files (a RAW and its JPEG) together
        if (!m_alikeRan && !m_reading)
            readAlikes();               // (never looked for in this project)
        // (of each set, what the state and the kind let through; a set of which fewer than two photos are left, not shown)
        QHash<QString, QVector<FileInfo>> byStem;
        for (const FileInfo &f : m_project.files) {
            if (passes(f))
                byStem[stemOf(f.filename)].append(f);
        }
        for (const QStringList &set : m_sets) {
            int left = 0;
            for (const QString &stem : set)
                left += byStem.contains(stem);
            if (left < 2)
                continue;
            for (int k = 0; k < set.size(); ++k) {
                for (const FileInfo &f : byStem.value(set[k]))
                    files.append(f);
            }
        }
    } else {
        for (const FileInfo &f : m_project.files) {
            if (passes(f))
                files.append(f);
        }
    }
    const QString wanted = m_search->text().trimmed();
    if (!wanted.isEmpty()) {
        QVector<FileInfo> named;
        for (const FileInfo &f : files) {
            if (f.shown().contains(wanted, Qt::CaseInsensitive) || f.filename.contains(wanted, Qt::CaseInsensitive))
                named.append(f);
        }
        files = named;
    }
    {
        // the tags of the look-alikes, wherever the photos are shown: BEST OF n on the best of a set, ALIKE on the rest
        QHash<QString, int> setOf;
        for (int n = 0; n < m_sets.size(); ++n) {
            for (const QString &stem : m_sets[n])
                setOf.insert(stem, n);
        }
        QHash<QString, QPair<QString, QString>> badges;
        for (const FileInfo &f : files) {
            const QString stem = stemOf(f.filename);
            const auto at = setOf.constFind(stem);
            if (at == setOf.constEnd())
                continue;
            const QStringList &set = m_sets[*at];
            if (set[0] == stem)
                badges.insert(f.filepath, {tr("BEST OF %1").arg(set.size()), tr("The best of %n look-alikes: %1", nullptr, int(set.size())).arg(m_why.value(stem))});
            else
                badges.insert(f.filepath, {tr("ALIKE"), tr("One of %n look-alikes (Look-Alikes shows them together)", nullptr, int(set.size()))});
        }
        m_model->setBadges(badges);
    }
    m_keptEdges->setVisible(m_filter == "all" && m_state == "kept");
    m_model->keptEdges = !m_keptEdges->isVisible() || m_keptEdges->isChecked();
    if (m_seed && m_filter == "all") {
        // shuffled: by its stem (a RAW and its JPEG side by side); a set of look-alikes, by its best, together
        QHash<QString, QString> leader;
        if (m_alikeOn) {
            for (const QStringList &set : m_sets)
                for (const QString &stem : set)
                    leader.insert(stem, set[0]);
        }
        auto key = [&](const FileInfo &f) {
            const QString stem = stemOf(f.filename);
            return qHash(leader.value(stem, stem), uint(m_seed));
        };
        std::stable_sort(files.begin(), files.end(), [&](const FileInfo &a, const FileInfo &b) { return key(a) < key(b); });
    }
    m_model->setFiles(files);
    m_grid->setVisible(!files.isEmpty());
    m_empty->setVisible(files.isEmpty());
    const bool alikes = m_alikeOn && m_filter == "all";
    m_empty->setText(alikes && m_reading ? tr("Looking the photos over for look-alikes: %1 of %2...").arg(m_readCount ? m_readCount->load() : 0).arg(m_readOf)
                     : alikes ? tr("No look-alikes here: no two photos are basically the same")
                                           : tr("No files match the current filter"));
    m_cullRest->setVisible(alikes && !files.isEmpty());
    m_alikeAgain->setVisible(alikes && !m_reading);
    m_total->setText(tr("%n files", nullptr, m_project.files.size()));
    m_culled->setText(tr("%1 culled").arg(m_project.culledCount()));
    m_kept->setText(tr("%1 kept").arg(m_project.keptCount()));
    m_exportsTab->setText(m_project.exports.isEmpty() ? tr("Exports") : tr("Exports (%1)").arg(m_project.exports.size()));
}

void DetailPage::showOriginal(const QString &exportPath)
{
    const QString original = m_project.originalOf(exportPath);
    if (original.isEmpty()) {
        m_toaster->show(tr("The photo %1 was made from is not in this project").arg(QFileInfo(exportPath).fileName()), "error");
        return;
    }
    // among all the project's photos, in the lightbox
    m_search->clear();
    setFilter("all");
    const QVector<FileInfo> &files = m_model->files();
    for (int row = 0; row < files.size(); ++row) {
        if (files[row].filepath == original) {
            m_lightbox->open(&m_project, files, row);
            return;
        }
    }
}

void DetailPage::mark(int row, bool culled)
{
    if (row < 0 || row >= m_model->files().size() || m_model->files()[row].isExport)
        return;
    const QString filename = m_model->files()[row].filename;
    if (culled ? m_project.cull(filename) : m_project.keep(filename))
        m_toaster->show(culled ? tr("Marked as culled") : tr("Marked as kept"), culled ? "error" : "success");
    else
        m_toaster->show(tr("Failed to update file"), "error");
    show();
    emit marked();
}

void DetailPage::readAlikes()
{
    // what is read already, from the project (whatever has not changed since)
    const QString project = m_project.path(), store = thumbnailDir(project) + "/alike.dat";
    if (m_alike.isEmpty()) {
        QFile f(store);
        if (f.open(QIODevice::ReadOnly)) {
            QDataStream in(&f);
            QHash<QString, QPair<QString, QByteArray>> kept;
            in >> kept;
            for (auto it = kept.cbegin(); it != kept.cend(); ++it) {
                const AlikeReading r = AlikeReading::fromBytes(it.value().second);
                m_alike.insert(it.key(), r);
                m_alikeStamp.insert(it.key(), it.value().first);
            }
        }
    }
    // each photo once: from its JPEG if it has one (quicker), else from its RAW's own picture
    struct Job { QString stem, path, stamp; };
    QHash<QString, Job> jobs;
    for (const FileInfo &f : m_project.files) {
        if (f.type != FileType::Raw && f.type != FileType::Image)
            continue;
        const QString stem = stemOf(f.filename);
        Job &job = jobs[stem];
        if (job.path.isEmpty() || f.type == FileType::Image)
            job = Job{stem, f.filepath, QString::number(QFileInfo(f.filepath).lastModified().toMSecsSinceEpoch()) + ":" + QString::number(f.size)};
    }
    QVector<Job> todo;
    QHash<QString, AlikeReading> readings;
    for (const Job &job : jobs) {
        if (m_alikeStamp.value(job.stem) == job.stamp && m_alike.value(job.stem).ok)     // (one read the old way is read again)
            readings.insert(job.stem, m_alike.value(job.stem));
        else
            todo.append(job);
    }
    m_reading = true;
    m_readCount = std::make_shared<std::atomic<int>>(0);
    m_readOf = int(todo.size());
    auto count = m_readCount;
    auto fresh = std::make_shared<QVector<AlikeReading>>(todo.size());
    auto sets = std::make_shared<QVector<QStringList>>();
    auto why = std::make_shared<QHash<QString, QString>>();
    auto progress = new QTimer(this);
    connect(progress, &QTimer::timeout, this, [this] {
        if (m_alikeOn && m_reading)
            m_empty->setText(tr("Looking the photos over for look-alikes: %1 of %2...").arg(m_readCount->load()).arg(m_readOf));
    });
    progress->start(250);
    m_loader->run(this, [=] {
        std::atomic<int> next{0};
        std::vector<std::thread> pool;
        for (unsigned t = 0; t < std::max(2u, std::thread::hardware_concurrency()); ++t) {
            pool.emplace_back([&] {
                for (int i; (i = next++) < todo.size();) {
                    const QImage picture = loadImage(todo[i].path, 1200);
                    const PhotoFacts facts = isRawExt(extOf(todo[i].path)) ? rawFacts(todo[i].path) : jpegFacts(todo[i].path);
                    (*fresh)[i] = readAlike(picture, todo[i].stem, facts.taken);
                    ++*count;
                }
            });
        }
        for (auto &t : pool)
            t.join();
        // all of them, in the order they were taken; then the sets
        QHash<QString, AlikeReading> all = readings;
        for (int i = 0; i < todo.size(); ++i)
            all.insert(todo[i].stem, (*fresh)[i]);
        QStringList stems = all.keys();
        std::sort(stems.begin(), stems.end(), [&](const QString &a, const QString &b) {
            const AlikeReading &x = all[a], &y = all[b];
            return x.taken != y.taken ? x.taken < y.taken : a < b;
        });
        QVector<AlikeReading> ordered;
        for (const QString &stem : stems)
            ordered.append(all[stem]);
        for (const QVector<int> &set : alikeSets(ordered)) {
            QStringList named;
            for (int i : set)
                named << stems[i];
            why->insert(named[0], whyBest(ordered, set));
            sets->append(named);
        }
    }, [=] {
        progress->deleteLater();
        m_reading = false;
        if (m_project.path() != project)
            return;         // (left meanwhile)
        for (int i = 0; i < todo.size(); ++i) {
            m_alike.insert(todo[i].stem, (*fresh)[i]);
            m_alikeStamp.insert(todo[i].stem, todo[i].stamp);
        }
        m_sets = *sets;
        m_why = *why;
        m_alikeRan = true;
        QJsonArray keptSets;
        for (const QStringList &set : m_sets)
            keptSets.append(QJsonArray::fromStringList(set));
        QJsonObject keptWhy;
        for (auto it = m_why.cbegin(); it != m_why.cend(); ++it)
            keptWhy.insert(it.key(), it.value());
        QJsonObject metadata = loadMetadata(project);
        metadata["look_alikes"] = QJsonObject{{"looked", QDateTime::currentDateTime().toString(Qt::ISODate)}, {"sets", keptSets}, {"why", keptWhy}};
        if (saveMetadata(project, metadata))
            m_project.metadata["look_alikes"] = metadata["look_alikes"];
        if (!todo.isEmpty()) {
            QHash<QString, QPair<QString, QByteArray>> kept;
            for (auto it = m_alike.cbegin(); it != m_alike.cend(); ++it)
                kept.insert(it.key(), {m_alikeStamp.value(it.key()), it.value().toBytes()});
            QFile f(store);
            if (f.open(QIODevice::WriteOnly)) {
                QDataStream out(&f);
                out << kept;
            }
        }
        show();
    });
}

void DetailPage::setShuffled(bool on)
{
    m_seed = on ? QRandomGenerator::global()->generate() | 1 : 0;
    m_shuffle->setChecked(on);
    show();
}

QString DetailPage::takenOf(const FileInfo &f) const
{
    const QString taken = m_taken.value(f.filename);
    return !taken.isEmpty() ? taken : f.modified.toString("yyyy-MM-dd HH:mm");
}

void DetailPage::whenFill()
{
    const QSignalBlocker quiet(m_whenBox);
    m_whenBox->clear();
    m_whenBox->addItem(m_takenReading ? tr("Any time (reading when...)") : tr("Any time"), QString());
    QMap<QString, int> days, hours;
    for (const FileInfo &f : m_project.files) {
        const QString taken = takenOf(f);
        if (taken.size() < 13)
            continue;
        ++days[taken.left(10)];
        ++hours[taken.left(13)];
    }
    const QLocale locale;
    for (auto day = days.cbegin(); day != days.cend(); ++day) {
        const QDate date = QDate::fromString(day.key(), "yyyy-MM-dd");
        m_whenBox->addItem(QStringLiteral("%1 (%2)").arg(locale.toString(date, "ddd d MMM yyyy")).arg(day.value()), day.key());
        int inDay = 0;
        for (auto hour = hours.lowerBound(day.key()); hour != hours.cend() && hour.key().startsWith(day.key()); ++hour)
            ++inDay;
        if (inDay < 2)
            continue;           // (one hour of it: the day says as much)
        for (auto hour = hours.lowerBound(day.key()); hour != hours.cend() && hour.key().startsWith(day.key()); ++hour) {
            const int h = hour.key().mid(11, 2).toInt();
            m_whenBox->addItem(QStringLiteral("      %1:00 - %2:00 (%3)").arg(h, 2, 10, QChar('0')).arg((h + 1) % 24, 2, 10, QChar('0')).arg(hour.value()), hour.key());
        }
    }
    m_whenBox->setCurrentIndex(qMax(0, m_whenBox->findData(m_when)));
}

void DetailPage::readTaken()
{
    const QString project = m_project.path(), store = thumbnailDir(project) + "/taken.dat";
    QHash<QString, QPair<QString, QString>> kept;
    {
        QFile f(store);
        if (f.open(QIODevice::ReadOnly)) {
            QDataStream in(&f);
            in >> kept;
        }
    }
    struct Job { QString name, path, stamp; bool raw; };
    QVector<Job> todo;
    QHash<QString, QString> known;
    for (const FileInfo &f : m_project.files) {
        if (f.type != FileType::Raw && f.type != FileType::Image)
            continue;
        const QString stamp = QString::number(f.modified.toMSecsSinceEpoch()) + ":" + QString::number(f.size);
        const auto had = kept.constFind(f.filename);
        if (had != kept.constEnd() && had->first == stamp)
            known.insert(f.filename, had->second);
        else
            todo.append({f.filename, f.filepath, stamp, f.type == FileType::Raw});
    }
    m_taken = known;
    if (todo.isEmpty()) {
        whenFill();
        return;
    }
    m_takenReading = true;
    whenFill();
    auto found = std::make_shared<QVector<QString>>(todo.size());
    m_loader->run(this, [=] {
        std::atomic<int> next{0};
        std::vector<std::thread> pool;
        for (unsigned t = 0; t < std::max(2u, std::thread::hardware_concurrency()); ++t) {
            pool.emplace_back([&] {
                for (int i; (i = next++) < todo.size();)
                    (*found)[i] = todo[i].raw ? rawFacts(todo[i].path).taken : jpegFacts(todo[i].path).taken;
            });
        }
        for (auto &t : pool)
            t.join();
    }, [=] {
        m_takenReading = false;
        if (m_project.path() != project)
            return;         // (left meanwhile)
        QHash<QString, QPair<QString, QString>> all;
        for (auto it = m_taken.cbegin(); it != m_taken.cend(); ++it)
            all.insert(it.key(), {QString(), it.value()});
        for (auto it = kept.cbegin(); it != kept.cend(); ++it)
            if (m_taken.contains(it.key()))
                all[it.key()].first = it.value().first;
        for (int i = 0; i < todo.size(); ++i) {
            m_taken.insert(todo[i].name, (*found)[i]);
            all.insert(todo[i].name, {todo[i].stamp, (*found)[i]});
        }
        QFile f(store);
        if (f.open(QIODevice::WriteOnly)) {
            QDataStream out(&f);
            out << all;
        }
        whenFill();
        show();
    });
}

void DetailPage::rememberMarks(const QString &what)
{
    const QJsonObject now = loadMetadata(m_project.path());
    m_undo.append({m_project.path(), what, now.value("culled_files"), now.value("kept_files")});
    if (m_undo.size() > 20)
        m_undo.removeFirst();
}

bool DetailPage::undoMarks()
{
    while (!m_undo.isEmpty() && m_undo.last().project != m_project.path())
        m_undo.removeLast();        // (another project's)
    if (m_undo.isEmpty()) {
        m_toaster->show(tr("Nothing to take back"), "info");
        return false;
    }
    const Marks was = m_undo.takeLast();
    QJsonObject metadata = loadMetadata(was.project);
    metadata["culled_files"] = was.culled.isUndefined() ? QJsonArray() : was.culled;
    metadata["kept_files"] = was.kept.isUndefined() ? QJsonArray() : was.kept;
    if (!saveMetadata(was.project, metadata)) {
        m_toaster->show(tr("Failed to update the photos"), "error");
        return false;
    }
    refresh();
    m_toaster->show(tr("%1 taken back").arg(was.what), "success");
    emit marked();
    return true;
}

void DetailPage::alikeAgain()
{
    if (m_reading)
        return;
    readAlikes();
    show();
}

void DetailPage::cullRest()
{
    // of each set shown: all but its best, and not what was kept
    QSet<QString> best;
    for (const QStringList &set : m_sets)
        best.insert(set[0]);
    QStringList names;
    int sets = 0;
    QSet<QString> seen;
    for (const FileInfo &f : m_model->files()) {
        const QString stem = stemOf(f.filename);
        if (best.contains(stem) && !seen.contains(stem)) {
            seen.insert(stem);
            ++sets;
        }
        if (!best.contains(stem) && !f.kept && !f.culled && !f.isExport)
            names << f.filename;
    }
    if (names.isEmpty()) {
        m_toaster->show(tr("Nothing to cull: the rest are kept or culled already"), "info");
        return;
    }
    QMessageBox box(this);
    box.setWindowTitle(tr("Cull All but the Best"));
    box.setText(tr("Cull %n file(s): all but the best of each of the %1 sets shown? What you kept is left as it is.", nullptr, names.size()).arg(sets));
    QPushButton *yes = box.addButton(tr("Cull %1").arg(names.size()), QMessageBox::AcceptRole);
    yes->setObjectName("cullRestYes");
    box.addButton(QMessageBox::Cancel);
    box.exec();
    if (box.clickedButton() != yes)
        return;
    rememberMarks(tr("Cull All but the Best"));
    if (m_project.markAll(names, true))
        m_toaster->show(tr("Culled %n photo(s). Ctrl+Z takes it back", nullptr, names.size()), "error");
    else
        m_toaster->show(tr("Failed to update the photos"), "error");
    show();
    emit marked();
}

void DetailPage::markShown(bool culled)
{
    QStringList names, others;      // every photo shown; and those of them that are marked the other way now
    for (const FileInfo &f : m_model->files()) {
        if (f.isExport)
            continue;
        names << f.filename;
        if (culled ? f.kept : f.culled)
            others << f.filename;
    }
    if (names.isEmpty()) {
        m_toaster->show(tr("No photos are shown to mark"), "info");
        return;
    }
    // What was already decided the other way is not undone without asking.
    if (!others.isEmpty()) {
        QMessageBox box(this);
        box.setWindowTitle(culled ? tr("Cull All") : tr("Keep All"));
        box.setText(culled ? tr("%1 of the %2 photos shown are kept. Cull those too?").arg(others.size()).arg(names.size())
                           : tr("%1 of the %2 photos shown are culled. Keep those too?").arg(others.size()).arg(names.size()));
        QPushButton *all = box.addButton(culled ? tr("Cull all %1").arg(names.size()) : tr("Keep all %1").arg(names.size()), QMessageBox::AcceptRole);
        QPushButton *rest = names.size() > others.size()
                                ? box.addButton(tr("Only the other %1").arg(names.size() - others.size()), QMessageBox::ActionRole) : nullptr;
        box.addButton(QMessageBox::Cancel);
        all->setObjectName("markAll");
        if (rest)
            rest->setObjectName("markRest");
        box.exec();
        if (box.clickedButton() == rest && rest) {
            const QSet<QString> skip(others.begin(), others.end());
            QStringList fewer;
            for (const QString &name : names) {
                if (!skip.contains(name))
                    fewer << name;
            }
            names = fewer;
        } else if (box.clickedButton() != all) {
            return;
        }
    }
    rememberMarks(culled ? tr("Cull All") : tr("Keep All"));
    if (m_project.markAll(names, culled))
        m_toaster->show(culled ? tr("Culled %n photo(s). Ctrl+Z takes it back", nullptr, names.size()) : tr("Kept %n photo(s). Ctrl+Z takes it back", nullptr, names.size()), culled ? "error" : "success");
    else
        m_toaster->show(tr("Failed to update the photos"), "error");
    show();
    emit marked();
}

void DetailPage::deleteCulled()
{
    const int count = m_project.culledCount();
    if (count == 0) {
        m_toaster->show(tr("No culled files to delete"), "info");
        return;
    }
    if (QMessageBox::question(this, tr("Delete Culled"),
                              tr("Are you sure you want to permanently delete %n culled files? This cannot be undone!", nullptr, count))
        != QMessageBox::Yes)
        return;
    const Project::Deleted gone = m_project.deleteCulled();
    if (gone.errors.isEmpty())
        m_toaster->show(tr("Deleted %n files", nullptr, gone.deleted.size()), "success");
    else
        m_toaster->show(tr("Deleted %1, %2 could not be: %3").arg(gone.deleted.size()).arg(gone.errors.size()).arg(gone.errors.first()), "error");
    show();
}

// ---- SettingsPage ---------------------------------------------------------------------------

SettingsPage::SettingsPage(Loader *loader, Toaster *toaster, QWidget *parent) : QWidget(parent), m_loader(loader), m_toaster(toaster)
{
    auto *outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->setSpacing(0);
    QHBoxLayout *row;
    outer->addWidget(toolbar(&row));
    row->addWidget(label(tr("Settings"), "h2"));
    row->addStretch();
    auto *scroll = new QScrollArea;
    scroll->setWidgetResizable(true);
    auto *inner = new QWidget;
    auto *box = new QVBoxLayout(inner);
    box->setContentsMargins(24, 20, 24, 20);
    box->setSpacing(8);
    scroll->setWidget(inner);
    outer->addWidget(scroll, 1);

    box->addWidget(label(tr("Library Location"), "h3"));
    auto *line = new QHBoxLayout;
    m_library = new QLineEdit;
    m_library->setMaximumWidth(620);
    line->addWidget(m_library);
    QPushButton *browse = button(tr("Browse"));
    line->addWidget(browse);
    line->addStretch();
    box->addLayout(line);
    QPushButton *save = button(tr("Save"), "primary");
    box->addWidget(save, 0, Qt::AlignLeft);
    box->addWidget(label(tr("Where your photo projects are stored"), "help"));
    connect(browse, &QPushButton::clicked, this, [this] {
        const QString path = pickFolder(this, tr("Library Location"), m_library->text());
        if (!path.isEmpty())
            m_library->setText(path);
    });
    connect(save, &QPushButton::clicked, this, [this] {
        const QString path = m_library->text().trimmed();
        QString error;
        if (path.isEmpty()) {
            m_toaster->show(tr("Please enter a path"), "error");
        } else if (setLibraryPath(path, &error)) {
            m_toaster->show(tr("Library path saved!"), "success");
            emit libraryChanged();
        } else {
            m_toaster->show(error, "error");
        }
    });

    box->addSpacing(16);
    box->addWidget(label(tr("FFmpeg Status"), "h3"));
    m_ffmpeg = label(tr("Checking..."), "help");
    m_ffmpeg->setWordWrap(true);
    box->addWidget(m_ffmpeg);

    box->addSpacing(16);
    box->addWidget(label(tr("Quick JPG of a RAW File"), "h3"));
    auto *bright = new QHBoxLayout;
    bright->addWidget(label(tr("Brightness"), "stat"));
    m_brightness = dropdown();
    m_brightness->setObjectName("cleanBrightness");
    m_brightness->addItem(tr("As the camera showed it"), int(Brightness::Camera));
    m_brightness->addItem(tr("Brightened to fill the range"), int(Brightness::Fill));
    m_brightness->addItem(tr("As the sensor counted it"), int(Brightness::Sensor));
    bright->addWidget(m_brightness);
    bright->addStretch();
    box->addLayout(bright);
    QLabel *brightHelp = label(tr("How bright a RAW file that was cleaned or adjusted here starts out, before any adjusting. \"As the camera "
                                  "showed it\" matches the JPEG the camera put in the RAW file, so a picture taken dark stays dark."), "help");
    brightHelp->setWordWrap(true);
    box->addWidget(brightHelp);
    m_sideBySide = new QCheckBox(tr("Also save the original beside it (name_sidebyside.jpg)"));
    m_sideBySide->setObjectName("cleanSideBySide");
    box->addWidget(m_sideBySide);
    connect(m_brightness, QOverload<int>::of(&QComboBox::activated), this, [this](int index) {
        setCleanBrightness(Brightness(m_brightness->itemData(index).toInt()));
    });
    connect(m_sideBySide, &QCheckBox::toggled, this, [](bool on) { setCleanSideBySide(on); });

    box->addSpacing(16);
    box->addWidget(label(tr("Clean in the Background"), "h3"));
    auto *behind = new QHBoxLayout;
    m_background = new QCheckBox(tr("Clean the kept RAW files of the open project taken at"));
    m_background->setObjectName("backgroundClean");
    behind->addWidget(m_background);
    m_backgroundIso = dropdown();
    m_backgroundIso->setObjectName("backgroundCleanIso");
    for (int iso : {400, 800, 1600, 3200, 6400, 12800})
        m_backgroundIso->addItem(tr("ISO %1 and above").arg(iso), iso);
    behind->addWidget(m_backgroundIso);
    behind->addStretch();
    box->addLayout(behind);
    QLabel *behindHelp = label(tr("While a project is open, the photos you have kept that are noisy are cleaned one after another without being "
                                  "asked: come to later, they are clean already. Culled photos, and those you have not decided on, are left alone. "
                                  "It uses the whole processor while it works, gives way to a cleaning you ask for, and each cleaned file takes a "
                                  "couple of times the RAW file's size in the project's folder."), "help");
    behindHelp->setWordWrap(true);
    box->addWidget(behindHelp);
    connect(m_background, &QCheckBox::toggled, this, [this](bool on) {
        if (on == backgroundClean())
            return;         // (set from the settings, not by a click)
        setBackgroundClean(on);
        emit backgroundChanged();
    });
    connect(m_backgroundIso, QOverload<int>::of(&QComboBox::activated), this, [this](int index) {
        setBackgroundCleanIso(m_backgroundIso->itemData(index).toInt());
        emit backgroundChanged();
    });

    box->addSpacing(16);
    box->addWidget(label(tr("Control Surface"), "h3"));
    box->addWidget(label(tr("Any surface that speaks Mackie Control, plugged in by USB: its faders are the Adjust sliders, its wheel and buttons go round the window."), "muted"));
    auto *surfaceRow = new QHBoxLayout;
    m_surfaces = dropdown();
    m_surfaces->setObjectName("surfaces");
    m_surfaces->setMinimumWidth(320);
    surfaceRow->addWidget(m_surfaces);
    QPushButton *rescan = button(tr("Look Again"));
    rescan->setObjectName("surfacesAgain");
    surfaceRow->addWidget(rescan);
    surfaceRow->addStretch();
    box->addLayout(surfaceRow);
    connect(rescan, &QPushButton::clicked, this, [this] { surfacesFill(); emit surfaceChosen(); });
    connect(m_surfaces, QOverload<int>::of(&QComboBox::activated), this, [this](int index) {
        Surface::choose(m_surfaces->itemData(index).toString());
        emit surfaceChosen();
    });
    surfacesFill();

    box->addSpacing(16);
    box->addWidget(label(tr("Other Programs"), "h3"));
    m_editors = new QCheckBox(tr("Show the Open in GIMP and Open in darktable buttons"));
    m_editors->setObjectName("showEditors");
    box->addWidget(m_editors);
    connect(m_editors, &QCheckBox::toggled, this, [](bool on) { QSettings().setValue("show_editors", on); });
    auto *adobe = new QHBoxLayout;
    QPushButton *connectAdobe = button(tr("Connect to Adobe products"));
    connectAdobe->setObjectName("connectAdobe");
    adobe->addWidget(connectAdobe);
    adobe->addStretch();
    box->addLayout(adobe);
    connect(connectAdobe, &QPushButton::clicked, this, [this] {
        QMessageBox box(this);
        box.setObjectName("yaRight");
        box.setWindowTitle(tr("Connect to Adobe products"));
        box.setText(tr("ya right"));
        box.exec();
    });

    box->addSpacing(16);
    box->addWidget(label(tr("Colours"), "h3"));
    auto *colours = new QHBoxLayout;
    m_colours = dropdown();
    m_colours->setObjectName("colours");
    for (const Scheme &each : schemes())
        m_colours->addItem(each.name);
    m_colours->setSizeAdjustPolicy(QComboBox::AdjustToContents);
    m_colours->setMinimumWidth(220);
    colours->addWidget(m_colours);
    colours->addStretch();
    box->addLayout(colours);
    box->addWidget(label(tr("The colours of the window. Kept stays green and culled stays red in all of them."), "help"));
    connect(m_colours, QOverload<int>::of(&QComboBox::activated), this, [this](int index) { emit coloursPicked(m_colours->itemText(index)); });

    box->addSpacing(16);
    box->addWidget(label(tr("Keyboard Shortcuts"), "h3"));
    QLabel *keys = label(tr("<table cellspacing='6'>"
                            "<tr><td><b>&larr; / &rarr;</b></td><td>Navigate images</td></tr>"
                            "<tr><td><b>X</b></td><td>Mark as culled</td></tr>"
                            "<tr><td><b>K</b></td><td>Keep</td></tr>"
                            "<tr><td><b>Space</b></td><td>Toggle cull</td></tr>"
                            "<tr><td><b>Esc</b></td><td>Close lightbox</td></tr>"
                            "<tr><td><b>G</b></td><td>Open in GIMP</td></tr>"
                            "<tr><td><b>D</b></td><td>Open in darktable</td></tr>"
                            "<tr><td><b>J</b></td><td>Quick JPG export</td></tr>"
                            "<tr><td><b>A</b></td><td>Adjust light and colour (RAW)</td></tr>"
                            "<tr><td><b>C</b></td><td>Clean: noise off, blur undone (RAW)</td></tr>"
                            "<tr><td><b>B</b></td><td>Before: the photo as it was, and back (RAW)</td></tr>"
                            "<tr><td><b>P</b></td><td>Play a video</td></tr></table>"), "stat");
    keys->setTextFormat(Qt::RichText);
    box->addWidget(keys);

    box->addSpacing(16);
    box->addWidget(label(tr("About"), "h3"));
    box->addWidget(label(tr("Bridge Burner v%1").arg(BB_VERSION), "stat"));
    box->addWidget(label(tr("The open-source photo culling tool for photographers who cancelled Adobe."), "stat"));
    QPushButton *updates = button(tr("Check for Updates..."));
    updates->setObjectName("updates");
    box->addWidget(updates, 0, Qt::AlignLeft);
    connect(updates, &QPushButton::clicked, this, &SettingsPage::updatesAsked);
    box->addStretch();
}

void SettingsPage::reload()
{
    m_library->setText(QDir::toNativeSeparators(libraryPath()));
    m_brightness->setCurrentIndex(m_brightness->findData(int(cleanBrightness())));
    m_sideBySide->setChecked(cleanSideBySide());
    m_editors->setChecked(QSettings().value("show_editors", true).toBool());
    m_colours->setCurrentIndex(qMax(0, m_colours->findText(scheme().name)));
    {
        const QSignalBlocker quiet(m_background);
        m_background->setChecked(backgroundClean());
    }
    int at = m_backgroundIso->findData(backgroundCleanIso());
    if (at < 0) {       // (one that was set by hand)
        m_backgroundIso->addItem(tr("ISO %1 and above").arg(backgroundCleanIso()), backgroundCleanIso());
        at = m_backgroundIso->count() - 1;
    }
    m_backgroundIso->setCurrentIndex(at);
    auto version = std::make_shared<QString>();
    m_loader->run(this, [=] { *version = ffmpegVersion(); }, [=] {
        m_ffmpeg->setText(version->isEmpty() ? tr("FFmpeg not found - video conversion will not work") : *version);
    });
}

// ---- MainWindow -------------------------------------------------------------------------------

MainWindow::MainWindow(QWidget *parent) : QMainWindow(parent)
{
    initResources();
    setWindowTitle(tr("Bridge Burner"));
    resize(1280, 860);
    setScheme(QSettings().value("colours").toString());
    setStyleSheet(theme());
    auto *central = new QWidget;
    setCentralWidget(central);
    auto *box = new QVBoxLayout(central);
    box->setContentsMargins(0, 0, 0, 0);
    box->setSpacing(0);
    m_loader = new Loader(this);
    m_toaster = new Toaster(this);

    // the header: the shakebot, the name, where to go
    auto *header = new QWidget;
    header->setObjectName("header");
    header->setAttribute(Qt::WA_StyledBackground);
    auto *head = new QHBoxLayout(header);
    head->setContentsMargins(20, 10, 20, 10);
    head->setSpacing(10);
    auto *bot = new QPushButton;
    bot->setFlat(true);
    bot->setCursor(Qt::PointingHandCursor);
    bot->setFocusPolicy(Qt::NoFocus);
    bot->setToolTip(tr("LMS - lmsband.github.io/LMS"));
    bot->setStyleSheet("background: transparent; border: none; padding: 0;");
    bot->setFixedSize(52, 52);
    auto *botPicture = new QLabel(bot);
    auto *movie = new QMovie(":/shakebot.gif", QByteArray(), this);
    movie->setScaledSize(QSize(52, 52));
    botPicture->setMovie(movie);
    botPicture->setGeometry(0, 0, 52, 52);
    botPicture->setAttribute(Qt::WA_TransparentForMouseEvents);
    movie->start();
    connect(bot, &QPushButton::clicked, this, [] { QDesktopServices::openUrl(QUrl(QString::fromLatin1(kSite))); });
    head->addWidget(bot);
    head->addStretch(1);
    QLabel *logo = new QLabel(QString::fromUtf8("\xF0\x9F\x94\xA5 Bridge Burner \xF0\x9F\x94\xA5"));
    logo->setObjectName("logo");
    head->addWidget(logo);
    head->addStretch(1);
    m_navProjects = button(tr("Projects"), "nav");
    m_navImport = button(tr("Import"), "nav");
    QPushButton *settings = button(tr("Settings"), "nav");
    settings->setObjectName("settingsButton");
    QPushButton *help = button(tr("Help"), "nav"), *notice = button(tr("Notice"), "nav");
    m_navRow = {m_navProjects, m_navImport, settings, help, notice};
    for (QPushButton *b : {m_navProjects, m_navImport}) {
        b->setCheckable(true);
        head->addWidget(b);
    }
    head->addWidget(settings);
    head->addWidget(help);
    head->addWidget(notice);
    box->addWidget(header);

    m_stack = new QStackedWidget;
    box->addWidget(m_stack, 1);
    const QString madeFor = tr("Made for Mom with love by the B Man");
    QLabel *footer = new QLabel(madeFor);
    footer->setObjectName("footer");
    footer->setAlignment(Qt::AlignCenter);
    box->addWidget(footer);
    // What is being cleaned behind the window's back is said at its foot.
    m_cleaner = new BackgroundCleaner(this);
    connect(m_cleaner, &BackgroundCleaner::said, footer, [footer, madeFor](const QString &text) {
        footer->setText(text.isEmpty() ? madeFor : madeFor + QStringLiteral("   |   ") + text);
    });

    m_lightbox = new Lightbox(m_loader, m_toaster, central);
    // A control surface, if there is one: the lightbox's sliders on its faders; and its wheel
    // rolls through what is listed here, Play opens the one it has come to, Stop goes back.
    // It is had only while this window is the one in use: another program may want it.
    m_surface = new Surface(this);
    m_lightbox->setSurface(m_surface);
    // Outside the lightbox: Up and Down go from the photos (or projects) to the rows of buttons
    // above them and back; the wheel, Rewind and Forward go along a row; Play or Enter presses
    // what is there (Record: a photo, straight into adjusting it).
    connect(m_surface, &Surface::wheelTurned, this, [this](int clicks) {
        if (!m_lightbox->isOpen())
            surfaceMove(0, clicks);
    });
    connect(m_surface, &Surface::buttonPressed, this, [this](int note) {
        if (m_lightbox->isOpen())
            return;
        switch (note) {
        case Surface::Up: surfaceMove(1, 0); break;
        case Surface::Down: surfaceMove(-1, 0); break;
        case Surface::Left: surfaceMove(0, -1); break;
        case Surface::Right: surfaceMove(0, 1); break;
        case Surface::Rewind:
        case Surface::Forward:
            // the first photo (or project) there is, or the last: down among them
            surfaceMove(-m_surfaceRow, 0);
            if (m_stack->currentWidget() == m_detail)
                m_detail->rollTo(note == Surface::Forward);
            else if (m_stack->currentWidget() == m_projects)
                m_projects->rollTo(note == Surface::Forward);
            break;
        case Surface::Play:
        case Surface::Enter: surfacePress(); break;
        case Surface::Record:
            if (m_stack->currentWidget() == m_detail && m_surfaceRow == 0) {
                m_detail->openPicked();
                if (m_lightbox->isOpen()) {
                    QKeyEvent press(QEvent::KeyPress, Qt::Key_A, Qt::NoModifier);
                    QApplication::sendEvent(m_lightbox, &press);
                }
            }
            break;
        case Surface::Stop:
            if (m_stack->currentWidget() == m_detail)
                showView("projects");
            break;
        default: break;
        }
    });
    connect(qApp, &QGuiApplication::applicationStateChanged, this, [this](Qt::ApplicationState state) {
        if (state == Qt::ApplicationActive && m_surface->open())
            m_lightbox->surfaceRefresh();
        else if (state == Qt::ApplicationInactive)
            m_surface->close();
    });
    QTimer::singleShot(0, this, [this] { m_surface->open(); });
    // The arrow keys and Enter, outside the lightbox, go round the window as a control surface's
    // buttons do: Up and Down between the photos and the rows of buttons above them, Left and
    // Right along a row, Enter presses what is there (see eventFilter).
    qApp->installEventFilter(this);
    m_projects = new ProjectsPage(m_toaster);
    m_detail = new DetailPage(m_loader, m_toaster, m_lightbox);
    m_import = new ImportPage(m_loader, m_toaster);
    // The settings are not a place to go to: like Help, they come up over wherever one is, and
    // going away from them leaves that as it was.
    m_settings = new SettingsPage(m_loader, m_toaster);
    connect(m_settings, &SettingsPage::surfaceChosen, this, [this] {
        m_surface->close();
        if (m_surface->open())
            m_lightbox->surfaceRefresh();
    });
    m_settingsDialog = new QDialog(this);
    m_settingsDialog->setObjectName("settingsDialog");
    m_settingsDialog->setWindowTitle(tr("Bridge Burner Settings"));
    m_settingsDialog->resize(820, 720);
    {
        auto *inside = new QVBoxLayout(m_settingsDialog);
        inside->setContentsMargins(3, 3, 3, 12);
        inside->addWidget(m_settings, 1);
        QPushButton *close = button(tr("Close"), "primary");
        close->setObjectName("settingsClose");
        inside->addWidget(close, 0, Qt::AlignCenter);
        connect(close, &QPushButton::clicked, m_settingsDialog, &QDialog::accept);
    }
    for (QWidget *page : QVector<QWidget *>{m_projects, m_detail, m_import})
        m_stack->addWidget(page);

    // Projects, from Import, goes back to where one was: the project that was open, as it was
    // left, if one was; from the project itself it goes to the list of them.
    connect(m_navProjects, &QPushButton::clicked, this, [this] {
        if (m_stack->currentWidget() == m_import && m_cameFrom == "detail" && m_detail->isOpen()) {
            m_detail->refresh();        // (something may have been imported into it)
            showView("detail");
        } else {
            showView("projects");
        }
    });
    connect(m_navImport, &QPushButton::clicked, this, [this] { showView("import"); });
    connect(settings, &QPushButton::clicked, this, &MainWindow::showSettings);
    connect(m_detail, &DetailPage::marked, m_cleaner, &BackgroundCleaner::marksChanged);
    connect(m_cleaner, &BackgroundCleaner::cleaned, m_detail, &DetailPage::cleanedNow);     // (its thumbs up)
    connect(help, &QPushButton::clicked, this, &MainWindow::showHelp);
    connect(notice, &QPushButton::clicked, this, &MainWindow::showNotice);
    connect(m_projects, &ProjectsPage::opened, this, &MainWindow::openProject);
    connect(m_detail, &DetailPage::back, this, [this] { showView("projects"); });
    connect(m_settings, &SettingsPage::libraryChanged, this, [this] { m_projects->reload(); });
    connect(m_settings, &SettingsPage::updatesAsked, this, &MainWindow::checkForUpdates);
    connect(m_settings, &SettingsPage::backgroundChanged, m_cleaner, &BackgroundCleaner::settingsChanged);
    // Another scheme of colours: the style sheet again, and what is painted by hand (the pictures' cells) again.
    connect(m_settings, &SettingsPage::coloursPicked, this, [this](const QString &name) {
        setScheme(name);
        QSettings().setValue("colours", scheme().name);
        setStyleSheet(theme());
        for (QWidget *w : findChildren<QWidget *>())
            w->update();
    });
    connect(m_import, &ImportPage::imported, this, [this] { m_projects->reload(); });
    showView("projects");
}

void SettingsPage::surfacesFill()
{
    const QSignalBlocker quiet(m_surfaces);
    m_surfaces->clear();
    m_surfaces->addItem(tr("Found by its name (QCon, Mackie, X-Touch...)"), QString());
    const QString picked = Surface::chosen();
    QStringList names = Surface::devices();
    if (!picked.isEmpty() && !names.contains(picked))
        names.prepend(picked);      // (chosen, and not plugged in now)
    for (const QString &name : names)
        m_surfaces->addItem(name, name);
    m_surfaces->setCurrentIndex(qMax(0, m_surfaces->findData(picked)));
}

QVector<QVector<QPushButton *>> MainWindow::surfaceRows() const
{
    QVector<QVector<QPushButton *>> rows;
    if (m_stack->currentWidget() == m_detail) {
        QVector<QPushButton *> tabs;        // the filter's tabs, and Keep All and Cull All beside them
        for (QPushButton *b : m_detail->findChildren<QPushButton *>()) {
            if (b->isVisible() && b->property("filter").isValid())
                tabs.append(b);
        }
        std::sort(tabs.begin(), tabs.end(), [](QPushButton *a, QPushButton *b) { return a->mapToGlobal(QPoint()).x() < b->mapToGlobal(QPoint()).x(); });
        rows.append(tabs);
        QVector<QPushButton *> top;
        for (const char *name : {"backButton", "keepAll", "cullAll", "cullRest", "alikeAgain", "notesButton", "deleteCulled"}) {
            if (QPushButton *b = m_detail->findChild<QPushButton *>(name); b && b->isVisible())
                top.append(b);
        }
        rows.append(top);
    }
    rows.append(m_navRow);
    return rows;
}

void MainWindow::surfaceMove(int rows, int along)
{
    const QVector<QVector<QPushButton *>> buttons = surfaceRows();
    if (rows) {
        m_surfaceRow = qBound(0, m_surfaceRow + rows, buttons.size());
        m_surfaceAt = m_surfaceRow == 0 ? -1 : 0;
    }
    if (along && m_surfaceRow == 0) {
        if (m_stack->currentWidget() == m_detail)
            m_detail->roll(along);
        else if (m_stack->currentWidget() == m_projects)
            m_projects->roll(along);
    } else if (along) {
        const int n = buttons[m_surfaceRow - 1].size();
        m_surfaceAt = n ? (m_surfaceAt + (along > 0 ? 1 : -1) + n) % n : -1;
    }
    // the button come to: ringed
    if (m_surfaceLit) {
        m_surfaceLit->setStyleSheet(QString());
        m_surfaceLit = nullptr;
    }
    if (m_surfaceRow > 0 && m_surfaceAt >= 0 && m_surfaceAt < buttons[m_surfaceRow - 1].size()) {
        m_surfaceLit = buttons[m_surfaceRow - 1][m_surfaceAt];
        m_surfaceLit->setStyleSheet(QStringLiteral("QPushButton { border: 3px solid %1; }").arg(scheme().mark));
    }
}

void MainWindow::surfacePress()
{
    if (m_surfaceRow == 0) {
        if (m_stack->currentWidget() == m_detail)
            m_detail->openPicked();
        else if (m_stack->currentWidget() == m_projects)
            m_projects->openPicked();
        return;
    }
    QPointer<QPushButton> it = m_surfaceLit;
    if (!it)
        return;
    it->click();
    // the ring stays on the row it was on, on what was pressed (Import, a tab...), wherever that is now;
    // if it is not there any more (Back), down among the photos
    if (m_surfaceLit) {
        m_surfaceLit->setStyleSheet(QString());
        m_surfaceLit = nullptr;
    }
    const QVector<QVector<QPushButton *>> rows = surfaceRows();
    for (int r = 0; it && r < rows.size(); ++r) {
        const int at = int(rows[r].indexOf(it.data()));
        if (at >= 0) {
            m_surfaceRow = r + 1;
            m_surfaceAt = at;
            surfaceMove(0, 0);      // (lit)
            return;
        }
    }
    m_surfaceRow = 0;
    m_surfaceAt = -1;
}

// ---- the loupe ---------------------------------------------------------------------------

namespace {
const int kLoupeRadius = 120;
const double kLoupeZoom = 2.2;
}

Loupe::Loupe(QMainWindow *window) : QWidget(window), m_window(window)
{
    setAttribute(Qt::WA_TransparentForMouseEvents);
    setAttribute(Qt::WA_NoSystemBackground);
    hide();
    m_follow = new QTimer(this);
    m_follow->setInterval(30);
    connect(m_follow, &QTimer::timeout, this, [this] {
        const QPoint at = m_window->mapFromGlobal(QCursor::pos());
        if (!m_window->rect().contains(at)) {
            if (!m_under.isNull()) {
                m_under = QPixmap();
                update();
            }
            return;
        }
        // what is under it, read from the window beneath (the glass is no part of that)
        const int side = int(2 * kLoupeRadius / kLoupeZoom) + 2;
        QWidget *beneath = m_window->centralWidget();
        const QPoint inside = beneath->mapFrom(m_window, at);
        m_under = beneath->grab(QRect(inside - QPoint(side / 2, side / 2), QSize(side, side)));
        m_at = at;
        update();
    });
}

void Loupe::toggle()
{
    if (isVisible()) {
        m_follow->stop();
        hide();
        return;
    }
    setGeometry(m_window->rect());
    raise();
    show();
    m_follow->start();
}

void Loupe::paintEvent(QPaintEvent *)
{
    if (m_under.isNull())
        return;
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    p.setRenderHint(QPainter::SmoothPixmapTransform);
    const QRect ring(m_at - QPoint(kLoupeRadius, kLoupeRadius), QSize(2 * kLoupeRadius, 2 * kLoupeRadius));
    QPainterPath round;
    round.addEllipse(ring);
    p.setClipPath(round);
    p.fillRect(ring, Qt::black);
    p.drawPixmap(ring, m_under);
    p.setClipping(false);
    p.setPen(QPen(QColor(scheme().accent), 3));
    p.drawEllipse(ring);
}

bool MainWindow::eventFilter(QObject *watched, QEvent *event)
{
    // Z, outside the lightbox and anything typed in: the loupe over the window, or away
    if (event->type() == QEvent::KeyPress && !m_lightbox->isOpen() && isActiveWindow()) {
        const auto *key = static_cast<QKeyEvent *>(event);
        auto *widget = qobject_cast<QWidget *>(watched);
        if (key->key() == Qt::Key_Z && !(key->modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier)) && widget
            && widget->window() == this && !qobject_cast<QLineEdit *>(widget) && !qobject_cast<QPlainTextEdit *>(widget) && !widget->inherits("QComboBox")) {
            if (!m_loupe)
                m_loupe = new Loupe(this);
            m_loupe->toggle();
            return true;
        }
    }
    if (event->type() != QEvent::KeyPress || m_lightbox->isOpen() || !isActiveWindow())
        return QMainWindow::eventFilter(watched, event);
    auto *widget = qobject_cast<QWidget *>(watched);
    if (!widget || widget->window() != this)
        return QMainWindow::eventFilter(watched, event);       // (a dialog over it: its keys are its own)
    const auto *key = static_cast<QKeyEvent *>(event);
    const int k = key->key();
    if (key->modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier))
        return QMainWindow::eventFilter(watched, event);
    const bool across = k == Qt::Key_Left || k == Qt::Key_Right, upDown = k == Qt::Key_Up || k == Qt::Key_Down, enter = k == Qt::Key_Return || k == Qt::Key_Enter;
    if (!across && !upDown && !enter)
        return QMainWindow::eventFilter(watched, event);
    // In the notes, in a list being picked from, and (for Left, Right and Enter) in the search, the keys are their own.
    if (qobject_cast<QPlainTextEdit *>(widget) || widget->inherits("QComboBox") || widget->inherits("QAbstractItemView") && widget->window() != this)
        return QMainWindow::eventFilter(watched, event);
    if (qobject_cast<QLineEdit *>(widget) && (enter || (across && m_surfaceRow == 0)))
        return QMainWindow::eventFilter(watched, event);
    if (qobject_cast<QLineEdit *>(widget))
        centralWidget()->setFocus();        // (out of the search: the arrows are the window's now)
    if (enter)
        surfacePress();
    else if (across)
        surfaceMove(0, k == Qt::Key_Right ? 1 : -1);
    else
        surfaceMove(k == Qt::Key_Up ? 1 : -1, 0);
    return true;
}

void MainWindow::showView(const QString &view)
{
    if (m_loupe && m_loupe->isVisible())
        m_loupe->raise();
    if (m_surfaceLit) {
        m_surfaceLit->setStyleSheet(QString());
        m_surfaceLit = nullptr;
    }
    m_surfaceRow = 0;
    m_surfaceAt = -1;
    m_lightbox->shut();
    m_navProjects->setChecked(view == "projects" || view == "detail");
    m_navImport->setChecked(view == "import");
    if (view == "projects") {
        m_projects->reload();
        m_stack->setCurrentWidget(m_projects);
    } else if (view == "detail") {
        m_stack->setCurrentWidget(m_detail);
    } else if (view == "import") {
        if (m_stack->currentWidget() != m_import)
            m_cameFrom = m_stack->currentWidget() == m_detail ? "detail" : "projects";
        m_import->shown();
        m_stack->setCurrentWidget(m_import);
    }
}

void MainWindow::showSettings()
{
    m_settings->reload();
    m_settingsDialog->open();       // (over the window, which stays as it is behind it)
}

void MainWindow::openProject(const QString &path)
{
    if (m_detail->open(path)) {
        showView("detail");
        m_cleaner->setProject(path);
    } else
        m_toaster->show(tr("Failed to load project"), "error");
}

void MainWindow::showHelp()
{
    QDialog dialog(this);
    dialog.setWindowTitle(tr("Bridge Burner Help"));
    dialog.resize(700, 640);
    auto *box = new QVBoxLayout(&dialog);
    auto *text = new QTextBrowser;
    text->setOpenExternalLinks(true);
    text->setHtml(tr(
        "<h2 style='color:%2'>Bridge Burner Help</h2>"
        "<h3 style='color:%3'>Quick Start</h3><ol>"
        "<li><b>Import:</b> Click Import, select your SD card or folder, scan, and import your photos</li>"
        "<li><b>Browse:</b> Click a project to see all your photos in a grid</li>"
        "<li><b>Cull:</b> Click a photo to open the lightbox, press X to mark for deletion, K to keep</li>"
        "<li><b>Delete:</b> When done culling, click \"Delete Culled\" to remove rejected photos</li></ol>"
        "<h3 style='color:%3'>Keyboard Shortcuts (Lightbox)</h3><table cellspacing='6'>"
        "<tr><td><b>&larr; / &rarr;</b></td><td>Previous / Next photo</td></tr>"
        "<tr><td><b>X</b></td><td>Mark as culled (reject)</td></tr>"
        "<tr><td><b>K</b></td><td>Keep</td></tr>"
        "<tr><td><b>Space</b></td><td>Toggle cull status</td></tr>"
        "<tr><td><b>G</b></td><td>Open in GIMP (RAW files go as a TIFF)</td></tr>"
        "<tr><td><b>D</b></td><td>Open in darktable</td></tr>"
        "<tr><td><b>J</b></td><td>Quick JPG: the photo as it now is, full size, to Exports/ (a RAW file cleaned or adjusted here as "
        "Bridge Burner has it; otherwise with its darktable edits)</td></tr>"
        "<tr><td><b>A</b></td><td>Adjust a RAW file's light and colour: kept with the photo, and what Quick JPG then makes of it</td></tr>"
        "<tr><td><b>C</b></td><td>Clean a RAW file: its noise taken off and its blur undone. It takes a while, once, and is kept</td></tr>"
        "<tr><td><b>B</b></td><td>Before: the photo as it was, and back again</td></tr>"
        "<tr><td><b>P</b></td><td>Play a video in your video player (or click its picture)</td></tr>"
        "<tr><td><b>Esc</b></td><td>Close lightbox</td></tr></table>"
        "<h3 style='color:%3'>Import Features</h3><ul>"
        "<li><b>Date Preview:</b> Click \"Preview by Date\" to see photos grouped by date, then select which dates to import</li>"
        "<li><b>GoPro Conversion:</b> Automatically detects GoPro files and converts to editing-friendly formats (DNxHD, ProRes)</li>"
        "<li><b>File Renaming:</b> All files are renamed with your prefix (e.g., vacation_0001.jpg)</li>"
        "<li><b>RAW+JPEG:</b> RAW and JPEG files are organized into separate folders</li></ul>"
        "<h3 style='color:%3'>Open in GIMP</h3>"
        "<p>Press G on a RAW file to convert it to TIFF and open in GIMP. Requires GIMP 3, and darktable for the RAW to TIFF conversion.</p>"
        "<h3 style='color:%3'>Tips</h3><ul>"
        "<li>Use the filter tabs (All, Unassigned, Kept, Culled, Images, RAW, Video, Exports) to focus your review</li>"
        "<li>Photos edited in darktable show as edited (DT), and are shown again whenever you change the edit</li>"
        "<li>Add notes to projects to remember what you shot</li>"
        "<li>The library location in Settings is where all your projects are stored</li></ul>"
        "<p>Bridge Burner v%1 | <a style='color:%4' href='https://github.com/LMSBAND/BridgeBurner'>GitHub</a></p>").arg(BB_VERSION, scheme().mark, qGray(QColor(scheme().hot).rgb()) < 120 ? scheme().accent : scheme().hot, scheme().accent));
    box->addWidget(text);
    auto *foot = new QHBoxLayout;
    QPushButton *updates = button(tr("Check for Updates..."));
    bool check = false;
    connect(updates, &QPushButton::clicked, &dialog, [&] {
        check = true;
        dialog.accept();
    });
    foot->addWidget(updates);
    foot->addStretch();
    QPushButton *close = button(tr("Close"), "primary");
    connect(close, &QPushButton::clicked, &dialog, &QDialog::accept);
    foot->addWidget(close);
    box->addLayout(foot);
    dialog.exec();
    if (check)
        checkForUpdates();
}

// Check for Updates: ask where releases are published whether there is a newer
// Bridge Burner, and put it in place of this one if this one can be replaced
// (the AppImage; what the Windows installer put in). See updater.h.
void MainWindow::checkForUpdates()
{
    const QString mine = QStringLiteral(BB_VERSION), title = tr("Bridge Burner");
    QProgressDialog progress(tr("Looking for a newer Bridge Burner..."), tr("Cancel"), 0, 0, this);
    progress.setWindowModality(Qt::WindowModal);
    progress.setMinimumDuration(500);
    progress.setValue(0);
    const Tick alive = [&] {
        QCoreApplication::processEvents();
        return !progress.wasCanceled();
    };
    Update update;
    QString why;
    const bool asked = lookForUpdate(&update, &why, alive);
    progress.reset();
    if (!asked) {
        if (!why.isEmpty())
            QMessageBox::warning(this, title, tr("Could not look for a newer Bridge Burner:\n%1").arg(why));
        return;
    }
    if (!update.newer) {
        QMessageBox::information(this, title, tr("Bridge Burner %1 is the newest there is.").arg(mine));
        return;
    }
    if (!update.replaceable) {
        if (QMessageBox::question(this, title, tr("Bridge Burner %1 is out (this is %2). Open the page it can be downloaded from?").arg(update.version, mine))
            == QMessageBox::Yes)
            QDesktopServices::openUrl(QUrl(update.page));
        return;
    }
    if (QMessageBox::question(this, title, tr("Bridge Burner %1 is out (this is %2). Install it now?").arg(update.version, mine)) != QMessageBox::Yes)
        return;

    QProgressDialog loading(tr("Downloading Bridge Burner %1...").arg(update.version), tr("Cancel"), 0, 100, this);
    loading.setWindowModality(Qt::WindowModal);
    loading.setMinimumDuration(0);
    loading.setValue(0);
    const QString target = updateTarget();
    const Tick fetching = [&] {
        if (update.size > 0)
            loading.setValue(int(qBound<qint64>(0, QFileInfo(target).size() * 100 / update.size, 99)));
        QCoreApplication::processEvents();
        return !loading.wasCanceled();
    };
    QString file;
    const bool fetched = fetchUpdate(update, &file, &why, fetching);
    loading.reset();
    if (!fetched) {
        if (!why.isEmpty())
            QMessageBox::warning(this, title, tr("Could not download Bridge Burner %1:\n%2").arg(update.version, why));
        return;
    }
#ifdef Q_OS_WIN
    // The installer replaces the program's files, so this Bridge Burner has to be gone first.
    QProcess::startDetached(file, {});
    QCoreApplication::quit();
#else
    if (putInPlace(file, &why))
        QMessageBox::information(this, title, tr("Bridge Burner %1 is in place. It starts the next time Bridge Burner is opened.").arg(update.version));
    else
        QMessageBox::warning(this, title, why);
#endif
}

void MainWindow::showNotice()
{
    QDialog dialog(this);
    dialog.setWindowTitle(tr("Notice"));
    auto *box = new QVBoxLayout(&dialog);
    box->setContentsMargins(36, 28, 36, 28);
    box->setSpacing(14);
    auto *bot = new QLabel;
    auto *movie = new QMovie(":/shakebot.gif", QByteArray(), &dialog);
    movie->setScaledSize(QSize(120, 120));
    bot->setMovie(movie);
    movie->start();
    box->addWidget(bot, 0, Qt::AlignHCenter);
    QLabel *head = new QLabel(tr("THEY ARE TRYING TO\nSTEAL YOUR COMPUTER"));
    head->setAlignment(Qt::AlignCenter);
    head->setStyleSheet("font-size: 28px; font-weight: bold; color: " + scheme().mark + ";");
    box->addWidget(head);
    QLabel *text = new QLabel(tr("The algorithms in our favorite software are decades old. "
                                 "A mathematical model is a truth about the world, not a copyrightable product. "
                                 "Our digital products are all Turing machines replicating our favorite physical machines, with math. "
                                 "You do not have to stay a slave to subscription software. "
                                 "Install Linux. Build your own tools. Believe in yourself."));
    text->setWordWrap(true);
    text->setFixedWidth(520);
    text->setStyleSheet("color: " + scheme().button + "; font-size: 15px;");
    box->addWidget(text, 0, Qt::AlignHCenter);
    QLabel *cta = new QLabel(tr("INSTALL LINUX NOW."));
    cta->setAlignment(Qt::AlignCenter);
    // (what is under the mouse elsewhere is the loud colour here, where it is bright enough to be read on the ground)
    cta->setStyleSheet("font-size: 22px; font-weight: bold; color: " + (qGray(QColor(scheme().hot).rgb()) < 120 ? scheme().accent : scheme().hot) + ";");
    box->addWidget(cta);
    QPushButton *link = button("lmsband.github.io/LMS", "link");
    link->setStyleSheet("color: " + scheme().accent + ";");
    connect(link, &QPushButton::clicked, this, [] { QDesktopServices::openUrl(QUrl(QString::fromLatin1(kSite))); });
    box->addWidget(link, 0, Qt::AlignHCenter);
    QPushButton *close = button(tr("Close"));
    connect(close, &QPushButton::clicked, &dialog, &QDialog::accept);
    box->addWidget(close, 0, Qt::AlignHCenter);
    dialog.exec();
}

void MainWindow::resizeEvent(QResizeEvent *event)
{
    QMainWindow::resizeEvent(event);
    if (m_loupe)
        m_loupe->setGeometry(rect());
    if (m_lightbox && centralWidget())
        m_lightbox->setGeometry(centralWidget()->rect());
}

// Back in this window: darktable or GIMP may have been at the photos meanwhile.
void MainWindow::changeEvent(QEvent *event)
{
    QMainWindow::changeEvent(event);
    if (event->type() == QEvent::ActivationChange && isActiveWindow() && m_stack && m_stack->currentWidget() == m_detail) {
        QTimer::singleShot(0, this, [this] {
            if (m_lightbox->isOpen())
                m_lightbox->reload();
            else
                m_detail->refresh();
        });
    }
}

}  // namespace bb
