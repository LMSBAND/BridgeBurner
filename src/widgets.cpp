#include "widgets.h"

#include "apps.h"

#include "config.h"
#include "images.h"

#include <memory>
#include <QStorageInfo>
#include <QFileDialog>
#include <QListView>
#include <QComboBox>
#include <QColor>
#include <QUrl>
#include <QMimeData>
#include <QMenu>
#include <QGuiApplication>
#include <QFileInfo>
#include <QDir>
#include <QClipboard>
#include <QEvent>
#include <QFontMetrics>
#include <QLabel>
#include <QPointer>
#include <QPushButton>
#include <QRunnable>
#include <QThread>
#include <QTimer>
#include <QVariant>
#include <QWidget>

static void bbResources()
{
    Q_INIT_RESOURCE(resources);
}

namespace bb {

void initResources()
{
    bbResources();
}

namespace colour {
const char *const teal = "#008080", *const cyan = "#00FFFF", *const magenta = "#FF00FF", *const yellow = "#FFFF00", *const lime = "#00FF00",
           *const silver = "#C0C0C0", *const gray = "#808080", *const black = "#000000", *const white = "#FFFFFF";
const char *const bg = "#1a1a2e", *const bgSecondary = "#16213e", *const card = "#0f3460", *const danger = "#ff4444";
}

const QVector<Scheme> &schemes()
{
    static const QVector<Scheme> all = {
        //                    ground     panel      card       bar        accent     hot        mark       button     well       ink
        {"LMS",              "#1a1a2e", "#16213e", "#0f3460", "#008080", "#00FFFF", "#FF00FF", "#FFFF00", "#C0C0C0", "#000000", "#00FF00"},
        {"Black and White",  "#000000", "#141414", "#222222", "#303030", "#FFFFFF", "#707070", "#FFFFFF", "#D0D0D0", "#000000", "#FFFFFF"},
        {"Autumn",           "#24140a", "#331c0d", "#45260f", "#8f3b12", "#f4a836", "#b02a1f", "#ffe0a3", "#dcc9ac", "#140a04", "#f4c063"},
        {"Halloween",        "#0b0b0b", "#170f20", "#241433", "#4a148c", "#ff7a00", "#7b2cbf", "#a7ff3c", "#c9c9c9", "#000000", "#a7ff3c"},
        {"Winter Solstice",  "#0b1728", "#11233c", "#17304f", "#24527d", "#bfe6ff", "#5a5fc7", "#ffffff", "#dde8f2", "#050c16", "#8dffcf"},
        {"Summer Solstice",  "#0b3a53", "#0e4a69", "#125a7d", "#c85a00", "#ffd23f", "#e23e6b", "#fff3b0", "#ffe7bd", "#062434", "#ffd23f"},
    };
    return all;
}

static int g_scheme = 0;

const Scheme &scheme()
{
    return schemes()[g_scheme];
}

void setScheme(const QString &name)
{
    g_scheme = 0;
    for (int i = 0; i < schemes().size(); ++i)
        if (schemes()[i].name.compare(name, Qt::CaseInsensitive) == 0)
            g_scheme = i;
}

QString theme()
{
    // Written out in the first scheme's colours; in another each is that
    // scheme's colour for the same thing. (Green on black is what is typed
    // where something is typed; green anywhere else says "kept" or "good",
    // and stays green.)
    QString sheet = QStringLiteral(R"(
* { font-family: "Courier New", "Courier Prime", "Liberation Mono", "DejaVu Sans Mono", monospace; font-size: 14px; }
QWidget { background: #1a1a2e; color: #00FFFF; }
QLabel { background: transparent; }
QLabel[role="h2"] { font-size: 20px; font-weight: bold; color: #FFFF00; }
QLabel[role="h3"] { font-size: 16px; font-weight: bold; color: #FF00FF; }
QLabel[role="help"] { color: #C0C0C0; font-size: 12px; }
QLabel[role="warn"] { color: #FFFF00; font-weight: bold; }
QLabel[role="bad"] { color: #ff4444; font-weight: bold; }
QLabel[role="good"] { color: #00FF00; font-weight: bold; }
QLabel[role="stat"] { color: #C0C0C0; }
#header { background: qlineargradient(x1:0, y1:0, x2:1, y2:0, stop:0 #008080, stop:1 #16213e); border-bottom: 3px solid #00FFFF; }
#logo { font-size: 26px; font-weight: bold; color: #FFFF00; }
#footer { background: #16213e; color: #C0C0C0; border-top: 3px solid #00FFFF; padding: 6px; font-size: 12px; }
#toolbar, #filters { background: #16213e; border-bottom: 2px solid #808080; }
#notes { background: #16213e; border-bottom: 2px solid #808080; }
QFrame[role="card"] { background: #0f3460; border: 3px solid #008080; }
QFrame[role="card"]:hover { border-color: #00FFFF; }
QFrame[role="step"] { background: #16213e; border: 3px solid #808080; }
QFrame[role="day"] { background: #0f3460; border: 3px solid #808080; }
QFrame[role="day"][picked="true"] { border-color: #00FF00; }
QFrame[role="card"] QLabel[role="title"] { font-size: 16px; font-weight: bold; color: #FFFF00; }
QPushButton { background: #C0C0C0; color: #000000; border: 2px outset #C0C0C0; padding: 6px 14px; font-weight: bold; }
QPushButton:hover { background: #00FFFF; }
QPushButton:pressed { border-style: inset; }
QPushButton:disabled { background: #808080; color: #404040; }
QPushButton[kind="primary"] { background: #FF00FF; color: #FFFFFF; border-color: #FF00FF; }
QPushButton[kind="primary"]:hover { background: #FFFF00; color: #000000; }
QPushButton[kind="danger"] { background: #ff4444; color: #FFFFFF; border-color: #ff4444; }
QPushButton[kind="danger"]:hover, QPushButton[kind="danger"]:checked { background: #FFFFFF; color: #ff4444; }
QPushButton[kind="success"] { background: #00a000; color: #FFFFFF; border-color: #00a000; }
QPushButton[kind="success"]:hover, QPushButton[kind="success"]:checked { background: #00FF00; color: #000000; }
QPushButton[kind="nav"] { background: transparent; color: #FFFFFF; border: 2px solid #FFFFFF; }
QPushButton[kind="nav"]:hover { background: #FF00FF; }
QPushButton[kind="nav"]:checked { background: #00FFFF; color: #000000; border-color: #00FFFF; }
QPushButton[kind="tab"] { background: #16213e; color: #C0C0C0; border: 2px solid #808080; padding: 4px 12px; }
QPushButton[kind="tab"]:hover { color: #00FFFF; border-color: #00FFFF; }
QPushButton[kind="tab"]:checked { background: #FF00FF; color: #FFFFFF; border-color: #FF00FF; }
QPushButton[kind="link"] { background: transparent; color: #C0C0C0; border: none; text-decoration: underline; }
QPushButton[kind="x"] { background: #ff4444; color: #FFFFFF; border: none; padding: 0; font-size: 16px; }
QPushButton[kind="x"]:hover { background: #FFFFFF; color: #ff4444; }
QPushButton[kind="arrow"] { background: rgba(0, 0, 0, 120); color: #00FFFF; border: 2px solid #00FFFF; font-size: 28px; padding: 0; }
QPushButton[kind="arrow"]:hover { background: #00FFFF; color: #000000; }
QLineEdit, QPlainTextEdit, QComboBox { background: #000000; color: #00FF00; border: 3px inset #808080; padding: 5px; selection-background-color: #FF00FF; }
QComboBox { combobox-popup: 0; }
QComboBox QAbstractItemView { background: #000000; color: #00FF00; selection-background-color: #FF00FF; selection-color: #FFFFFF;
                              border: 2px solid #00FFFF; outline: 0; padding: 2px; }
QComboBox QAbstractItemView::item { min-height: 26px; padding: 2px 8px; }
QCheckBox, QRadioButton { background: transparent; spacing: 8px; }
QCheckBox::indicator { width: 14px; height: 14px; border: 2px solid #C0C0C0; background: #000000; }
QCheckBox::indicator:hover { border-color: #00FFFF; }
QCheckBox::indicator:checked { background: #00FF00; border-color: #00FF00; }
QProgressBar { background: #000000; border: 3px inset #808080; height: 22px; text-align: center; color: #FFFFFF; }
QProgressBar::chunk { background: #FF00FF; }
QScrollArea, QListView { border: none; }
QScrollBar:vertical { background: #16213e; width: 16px; }
QScrollBar::handle:vertical { background: #008080; min-height: 30px; border: 2px outset #008080; }
QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height: 0; }
QScrollBar:horizontal { background: #16213e; height: 16px; }
QScrollBar::handle:horizontal { background: #008080; min-width: 30px; border: 2px outset #008080; }
QScrollBar::add-line:horizontal, QScrollBar::sub-line:horizontal { width: 0; }
QDialog { border: 3px solid #00FFFF; }
QTextBrowser { background: #16213e; color: #C0C0C0; border: none; }
QToolTip { background: #000000; color: #00FFFF; border: 1px solid #00FFFF; }
)");
    const Scheme &to = scheme(), &from = schemes().first();
    if (&to == &from)
        return sheet;
    sheet.replace(QLatin1String("background: #000000; color: #00FF00"), QLatin1String("background: @well; color: @ink"));
    // (a heading is written in the colour of what is picked, where that can be read on the ground)
    sheet.replace(QLatin1String("font-weight: bold; color: #FF00FF; }"), QLatin1String("font-weight: bold; color: @loud; }"));
    const QVector<QPair<QString, QString>> colours = {
        {from.ground, to.ground}, {from.panel, to.panel}, {from.card, to.card}, {from.bar, to.bar}, {from.accent, to.accent},
        {from.hot, to.hot}, {from.mark, to.mark}, {from.button, to.button}, {"@well", to.well}, {"@ink", to.ink},
        {"@loud", qGray(QColor(to.hot).rgb()) < 120 ? to.accent : to.hot},
    };
    QString out;
    out.reserve(sheet.size());
    for (int i = 0; i < sheet.size();) {            // in one pass: a colour put in is not taken for one to be changed
        bool put = false;
        for (const auto &colour : colours) {
            if (sheet.midRef(i, colour.first.size()).compare(colour.first, Qt::CaseInsensitive) == 0) {
                out += colour.second;
                i += colour.first.size();
                put = true;
                break;
            }
        }
        if (!put)
            out += sheet[i++];
    }
    return out;
}

QList<QUrl> driveUrls()
{
    QList<QUrl> drives;
    for (const QStorageInfo &volume : QStorageInfo::mountedVolumes()) {
        if (!volume.isValid() || !volume.isReady())
            continue;
        const QString at = volume.rootPath();
#ifdef Q_OS_WIN
        drives.append(QUrl::fromLocalFile(at));        // C:\, D:\ ...
#else
        // (the drives people plug in, or mount for themselves: not the system's own pieces)
        if (at.startsWith("/media/") || at.startsWith("/run/media/") || at.startsWith("/mnt/") || at.startsWith("/Volumes/"))
            drives.append(QUrl::fromLocalFile(at));
#endif
    }
    return drives;
}

QString pickFolder(QWidget *parent, const QString &title, const QString &from)
{
    QFileDialog dialog(parent, title, from.isEmpty() ? QDir::homePath() : from);
    dialog.setFileMode(QFileDialog::Directory);
    dialog.setOption(QFileDialog::ShowDirsOnly, true);
    QList<QUrl> side{QUrl::fromLocalFile(QDir::homePath())};
    side += driveUrls();
    dialog.setSidebarUrls(side);
    if (dialog.exec() != QDialog::Accepted || dialog.selectedFiles().isEmpty())
        return QString();
    return dialog.selectedFiles().first();
}

QComboBox *dropdown()
{
    auto *box = new QComboBox;
    auto *list = new QListView(box);
    box->setView(list);
    list->setAutoFillBackground(true);
    if (QWidget *let = list->window()) {        // (the window the list is let down in)
        let->setAttribute(Qt::WA_TranslucentBackground, false);
        let->setAttribute(Qt::WA_NoSystemBackground, false);
        let->setAutoFillBackground(true);
    }
    return box;
}

QPushButton *button(const QString &text, const char *kind)
{
    auto *b = new QPushButton(text);
    if (kind)
        b->setProperty("kind", QString::fromLatin1(kind));
    b->setCursor(Qt::PointingHandCursor);
    b->setFocusPolicy(Qt::NoFocus);
    return b;
}

// ---- FlowLayout ---------------------------------------------------------------------

FlowLayout::FlowLayout(QWidget *parent, int margin, int spacing) : QLayout(parent)
{
    setContentsMargins(margin, margin, margin, margin);
    setSpacing(spacing);
}

FlowLayout::~FlowLayout()
{
    while (QLayoutItem *item = takeAt(0))
        delete item;
}

void FlowLayout::clear()
{
    while (QLayoutItem *item = takeAt(0)) {
        delete item->widget();
        delete item;
    }
}

void FlowLayout::setGeometry(const QRect &rect)
{
    QLayout::setGeometry(rect);
    arrange(rect, true);
}

QSize FlowLayout::minimumSize() const
{
    QSize size;
    for (const QLayoutItem *item : m_items)
        size = size.expandedTo(item->minimumSize());
    const QMargins m = contentsMargins();
    return size + QSize(m.left() + m.right(), m.top() + m.bottom());
}

int FlowLayout::arrange(const QRect &rect, bool apply) const
{
    const QMargins m = contentsMargins();
    const QRect area = rect.adjusted(m.left(), m.top(), -m.right(), -m.bottom());
    int x = area.x(), y = area.y(), row = 0;
    for (QLayoutItem *item : m_items) {
        const QSize size = item->sizeHint();
        if (x + size.width() > area.right() + 1 && row > 0) {
            x = area.x();
            y += row + spacing();
            row = 0;
        }
        if (apply)
            item->setGeometry(QRect(QPoint(x, y), size));
        x += size.width() + spacing();
        row = qMax(row, size.height());
    }
    return y + row - rect.y() + m.bottom();
}

// ---- Toaster ----------------------------------------------------------------------------

Toaster::Toaster(QWidget *window) : QObject(window), m_window(window)
{
    window->installEventFilter(this);
}

void Toaster::show(const QString &message, const QString &kind)
{
    const QString edge = kind == "success" ? QString::fromLatin1(colour::lime) : kind == "error" ? QString::fromLatin1(colour::danger)
                         : kind == "warning" ? scheme().mark : scheme().accent;
    auto *toast = new QLabel(message, m_window);
    toast->setStyleSheet(QStringLiteral("background: #000000; color: %1; border: 3px solid %1; padding: 10px 16px; font-weight: bold;").arg(edge));
    toast->setWordWrap(true);
    QFont bold = toast->font();
    bold.setBold(true);
    toast->setFixedWidth(qMin(460, QFontMetrics(bold).horizontalAdvance(message) + 50));
    toast->adjustSize();
    toast->show();
    toast->raise();
    m_toasts.append(toast);
    while (m_toasts.size() > 4)         // culling fast makes many: the last few are the news
        m_toasts.takeFirst()->deleteLater();
    place();
    QTimer::singleShot(3000, toast, [this, toast] {     // (not, if it was put away before its time: the timer goes with it)
        m_toasts.removeOne(toast);
        toast->deleteLater();
        place();
    });
}

void Toaster::place()
{
    int y = m_window->height() - 50;
    for (int i = m_toasts.size() - 1; i >= 0; --i) {
        QLabel *toast = m_toasts[i];
        y -= toast->height() + 8;
        toast->move(m_window->width() - toast->width() - 20, y);
        toast->raise();
    }
}

bool Toaster::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == m_window && event->type() == QEvent::Resize)
        place();
    return QObject::eventFilter(watched, event);
}

// ---- Loader -----------------------------------------------------------------------------

namespace {
class Task : public QRunnable
{
public:
    explicit Task(std::function<void()> work) : m_work(std::move(work)) {}
    void run() override { m_work(); }

private:
    std::function<void()> m_work;
};
}  // namespace

Loader::Loader(QObject *parent) : QObject(parent)
{
    m_pool.setMaxThreadCount(qBound(2, QThread::idealThreadCount() - 1, 6));
    m_urgent.setMaxThreadCount(2);
}

Loader::~Loader()
{
    m_pool.clear();
    m_urgent.clear();
    m_pool.waitForDone();
    m_urgent.waitForDone();
}

void Loader::thumbnail(const QString &file, const QString &projectPath)
{
    m_pool.start(new Task([this, file, projectPath] {
        const QString path = bb::thumbnail(file, projectPath);
        const QImage image = path.isEmpty() ? QImage() : QImage(path);
        QMetaObject::invokeMethod(this, [this, file, image] { emit thumbnailReady(file, image); }, Qt::QueuedConnection);
    }), 1);
}

void Loader::prepare(const QString &file, const QString &projectPath)
{
    m_pool.start(new Task([file, projectPath] { bb::thumbnail(file, projectPath); }), 0);
}

void Loader::prepareView(const QString &file, const QString &projectPath, int bound)
{
    m_pool.start(new Task([file, projectPath, bound] {
        const bool video = isVideoExt(extOf(file));
        if (!QFileInfo::exists(previewFile(file, projectPath, video ? qMin(bound, int(VideoStillSize)) : bound)))
            bb::preview(file, projectPath, bound);
    }), -1);
}

void Loader::sample(const QString &file)
{
    m_pool.start(new Task([this, file] {
        const QImage image = loadImage(file, 160);
        QMetaObject::invokeMethod(this, [this, file, image] { emit sampleReady(file, image); }, Qt::QueuedConnection);
    }), 1);
}

void Loader::preview(const QString &file, const QString &projectPath, int bound, int serial)
{
    m_urgent.start(new Task([this, file, projectPath, bound, serial] {
        const QImage image = bb::preview(file, projectPath, bound);
        QMetaObject::invokeMethod(this, [this, file, image, serial] { emit previewReady(file, image, serial); }, Qt::QueuedConnection);
    }));
}

void Loader::run(QObject *owner, std::function<void()> work, std::function<void()> then)
{
    const QPointer<QObject> still(owner);
    m_urgent.start(new Task([this, still, work, then] {
        work();
        QMetaObject::invokeMethod(this, [still, then] {
            if (still)
                then();
        }, Qt::QueuedConnection);
    }));
}

// ---- a photo's menu -------------------------------------------------------------------------

QMenu *photoMenu(QWidget *parent, const QString &filepath, bool isPicture, Loader *loader, Toaster *toaster, const QImage &shown)
{
    auto *menu = new QMenu(parent);
    menu->setAttribute(Qt::WA_DeleteOnClose);
    const QString name = QFileInfo(filepath).fileName();
    QAction *copy = menu->addAction(QObject::tr("Copy"));
    copy->setObjectName("copy");
    QObject::connect(copy, &QAction::triggered, loader, [=] {
        // The file, for a folder to be pasted into; and the picture, for anything that takes pictures.
        auto image = std::make_shared<QImage>(shown);
        loader->run(loader, [=] {
            if (isPicture && image->isNull())
                *image = loadImage(filepath);
        }, [=] {
            auto *data = new QMimeData;
            data->setUrls({QUrl::fromLocalFile(filepath)});
            if (!image->isNull())
                data->setImageData(*image);
            QGuiApplication::clipboard()->setMimeData(data);
            toaster->show(QObject::tr("Copied %1").arg(name), "success");
        });
    });
    QAction *path = menu->addAction(QObject::tr("Copy Path"));
    path->setObjectName("copyPath");
    QObject::connect(path, &QAction::triggered, loader, [=] {
        QGuiApplication::clipboard()->setText(QDir::toNativeSeparators(filepath));
        toaster->show(QObject::tr("Copied the path of %1").arg(name), "success");
    });
    menu->addSeparator();
    QAction *folder = menu->addAction(QObject::tr("Open Containing Folder"));
    folder->setObjectName("openFolder");
    QObject::connect(folder, &QAction::triggered, loader, [=] {
        auto ok = std::make_shared<bool>(false);
        loader->run(loader, [=] { *ok = showInFolder(filepath); }, [=] {
            if (!*ok)
                toaster->show(QObject::tr("The folder could not be opened"), "error");
        });
    });
    return menu;
}

}  // namespace bb
