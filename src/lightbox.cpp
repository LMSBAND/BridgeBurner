#include "lightbox.h"

#include "apps.h"
#include "clean.h"
#include "images.h"
#include <QCryptographicHash>
#include "raw.h"
#include "surface.h"
#include "faces.h"
#include "widgets.h"

#include <QCoreApplication>
#include <cmath>
#include <QCheckBox>
#include <QComboBox>
#include <QDesktopServices>
#include <QDateTime>
#include <QDialog>
#include <QFileInfo>
#include <QGuiApplication>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QLineEdit>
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
#include <QScrollArea>
#include <QSettings>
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

// The meter: red, green and blue, how many dots at each level from black (left) to full
// (right), laid over one another so that where they agree it is white. A bar at either end
// when something is clipped there, and how much.
class Histogram : public QWidget
{
public:
    explicit Histogram(QWidget *parent = nullptr) : QWidget(parent)
    {
        setFixedHeight(66);
        setObjectName("histogram");
    }
    void setPicture(const QImage &picture)
    {
        m_tally = tallyOf(picture);
        setToolTip(m_tally.counted ? QCoreApplication::translate("bb::Lightbox", "Left: dark. Right: light. %1% of the picture is clipped to black, %2% is clipped full.")
                                         .arg(100 * m_tally.under, 0, 'f', 1).arg(100 * m_tally.over, 0, 'f', 1) : QString());
        update();
    }
    const Tally &tally() const { return m_tally; }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        p.fillRect(rect(), QColor(0, 0, 0, 170));
        if (!m_tally.counted)
            return;
        // (the two ends are left out of the scale: a clipped picture would flatten the rest)
        quint32 most = 1;
        for (int i = 2; i < 254; ++i)
            most = qMax(most, qMax(m_tally.red[i], qMax(m_tally.green[i], m_tally.blue[i])));
        const double w = width(), h = height() - 2;
        p.setRenderHint(QPainter::Antialiasing);
        p.setCompositionMode(QPainter::CompositionMode_Plus);
        p.setPen(Qt::NoPen);
        const quint32 *channels[3] = {m_tally.red, m_tally.green, m_tally.blue};
        const QColor colours[3] = {QColor(230, 60, 60), QColor(50, 200, 70), QColor(70, 110, 255)};
        for (int c = 0; c < 3; ++c) {
            QPainterPath shape;
            shape.moveTo(0, height());
            for (int i = 0; i < 256; ++i)
                shape.lineTo(w * (i + 0.5) / 256.0, height() - h * qMin(1.0, std::sqrt(double(channels[c][i]) / most)));
            shape.lineTo(w, height());
            shape.closeSubpath();
            p.setBrush(colours[c]);
            p.drawPath(shape);
        }
        p.setCompositionMode(QPainter::CompositionMode_SourceOver);
        p.setRenderHint(QPainter::Antialiasing, false);
        QFont small = font();
        small.setPixelSize(10);
        small.setBold(true);
        p.setFont(small);
        if (m_tally.under >= 0.0005) {
            p.fillRect(0, 0, 3, height(), QColor(60, 120, 255));
            p.setPen(QColor(140, 180, 255));
            p.drawText(QRect(6, 1, 80, 12), Qt::AlignLeft | Qt::AlignVCenter, QString::number(100 * m_tally.under, 'f', 1) + "%");
        }
        if (m_tally.over >= 0.0005) {
            p.fillRect(width() - 3, 0, 3, height(), QColor(255, 60, 60));
            p.setPen(QColor(255, 150, 150));
            p.drawText(QRect(width() - 86, 1, 80, 12), Qt::AlignRight | Qt::AlignVCenter, QString::number(100 * m_tally.over, 'f', 1) + "%");
        }
    }

private:
    Tally m_tally;
};

namespace {
const int kPanelWidth = 300;

// A RAW file as it is, small enough to develop again as a slider moves. Null if it cannot be read.
std::shared_ptr<SmallRaw> readSmall(const QString &file, Brightness mode)
{
    if (!isRawExt(extOf(file))) {       // a JPEG (or another picture): its light, small, as it was
        const CleanedLight light = pictureLight(file, 1400);
        if (light.isNull())
            return nullptr;
        auto small = std::make_shared<SmallRaw>();
        for (int c = 0; c < 3; ++c)
            small->srgb[c] = light.srgb[c];
        small->frame = light.frame;
        small->gain = 1;
        return small;
    }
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
                                    QT_TRANSLATE_NOOP("bb::Lightbox", "Black point"), QT_TRANSLATE_NOOP("bb::Lightbox", "White point"),
                                    QT_TRANSLATE_NOOP("bb::Lightbox", "Film"), QT_TRANSLATE_NOOP("bb::Lightbox", "Vignette"),
                                    QT_TRANSLATE_NOOP("bb::Lightbox", "Warmth"), QT_TRANSLATE_NOOP("bb::Lightbox", "Tint"),
                                    QT_TRANSLATE_NOOP("bb::Lightbox", "Vibrance"), QT_TRANSLATE_NOOP("bb::Lightbox", "Saturation")};
const int kFirstOfColour = 8;       // (the sliders before it are the light's)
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
    // Side by side, and whether the photo as it was is made as bright as the edit: at the top of the left.
    m_compareBox = new QWidget(this);
    m_compareBox->setObjectName("compareBox");
    m_compareBox->setAttribute(Qt::WA_StyledBackground);
    m_compareBox->setStyleSheet("#compareBox { background: rgba(20, 20, 30, 220); border: 1px solid #404050; border-radius: 6px; } QCheckBox { color: #E0E0E0; }");
    {
        auto *column = new QVBoxLayout(m_compareBox);
        column->setContentsMargins(8, 0, 8, 8);
        column->setSpacing(6);

    }
    {
        m_spotBox = new QWidget;
        m_spotBox->setObjectName("spotBox");
        auto *spot = new QVBoxLayout(m_spotBox);
        spot->setContentsMargins(0, 8, 0, 0);
        spot->setSpacing(2);
        m_spotName = new QLabel;
        m_spotName->setObjectName("spotName");
        m_spotName->setStyleSheet("color: " + scheme().accent + "; font-weight: bold;");
        spot->addWidget(m_spotName);
        const char *const names[4] = {QT_TR_NOOP("Light"), QT_TR_NOOP("Detail"), QT_TR_NOOP("Eye light"), QT_TR_NOOP("Eye detail")};
        for (int k = 0; k < 4; ++k) {
            auto *line = new QHBoxLayout;
            line->setSpacing(6);
            QLabel *name = new QLabel(tr(names[k]));
            name->setStyleSheet("color: #E0E0E0;");
            name->setFixedWidth(84);
            line->addWidget(name);
            m_spotSliders[k] = new QSlider(Qt::Horizontal);
            m_spotSliders[k]->setObjectName(QStringLiteral("spot%1").arg(k));
            m_spotSliders[k]->setRange(-100, 100);
            m_spotSliders[k]->setFocusPolicy(Qt::NoFocus);
            line->addWidget(m_spotSliders[k], 1);
            m_spotValues[k] = new QLabel("0");
            m_spotValues[k]->setStyleSheet("color: #E0E0E0;");
            m_spotValues[k]->setFixedWidth(28);
            m_spotValues[k]->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
            line->addWidget(m_spotValues[k]);
            spot->addLayout(line);
            connect(m_spotSliders[k], &QSlider::valueChanged, this, [this, k](int v) {
                m_spotValues[k]->setText(QString::number(v));
                if (m_spotAt < 0 || m_spotAt >= int(m_spots.size()))
                    return;
                double *to[4] = {&m_spots[size_t(m_spotAt)].light, &m_spots[size_t(m_spotAt)].detail, &m_spots[size_t(m_spotAt)].eyeLight, &m_spots[size_t(m_spotAt)].eyeDetail};
                *to[k] = v / 100.0;
                lookChanged();
            });
        }
        QLabel *hint = new QLabel(tr("Click another face to pick it, or beside it to let go"));
        hint->setWordWrap(true);
        hint->setStyleSheet("color: #A0A0A0; font-size: 10px;");
        spot->addWidget(hint);
        m_compareBox->layout()->addWidget(m_spotBox);
        m_spotBox->hide();
    }
    m_compareBox->hide();
    m_guide = new QLabel(this);
    m_guide->setObjectName("guide");
    m_guide->setWordWrap(true);
    m_guide->setTextFormat(Qt::RichText);
    m_guide->setAlignment(Qt::AlignLeft | Qt::AlignTop);
    m_guide->setAttribute(Qt::WA_TransparentForMouseEvents);
    m_guide->setText(tr("<b>Magnify</b> (Z)<br>"
                        "Click: hold the glass there<br>Click again: let it go<br>Wheel: closer, or back<br><br>"
                        "<b>Revive</b> (dust and specks)<br>"
                        "Right click: revive a spot<br>Shift + drag: draw round a larger one<br>"
                        "Shift: show the revived spots<br>Shift + right click: take one off<br><br>"
                        "<b>Spotlight</b>: click a face (with Magnify off) for its own light and detail, and its eyes'<br><br>"
                        "<b>Undo</b> Ctrl+Z &nbsp; <b>Redo</b> Ctrl+Y<br><br>"
                        "<b>Side by side</b> (S): before on the left; with the glass, both look at one place<br>"
                        "<b>Before</b> (B): cropped, as bright<br><b>Shift+B</b>: as the camera had it<br><br>"
                        "<b>Crop</b> (R): Level and quarter turns there &nbsp; <b>Thirds</b> (T)<br>"
                        "<b>Clip</b> (L) &nbsp; <b>Clean</b> (C) &nbsp; double click a slider: back to nought<br><br>"
                        "<b>Quick JPG</b> (J): with the glass in it, if it is held<br><br>"
                        "<b>H</b>: hide this (and again to show it)"));
    m_guide->hide();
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
    // (what is in the panel scrolls, in a window too short for it: squeezed, its rows ran into each other)
    auto *outer = new QVBoxLayout(m_panel);
    outer->setContentsMargins(0, 0, 0, 0);
    auto *scroller = new QScrollArea;
    scroller->setObjectName("adjustScroll");
    scroller->setFrameShape(QFrame::NoFrame);
    scroller->setWidgetResizable(true);
    scroller->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroller->setStyleSheet("QScrollArea, QScrollArea > QWidget > QWidget#adjustInner { background: transparent; }");
    outer->addWidget(scroller);
    m_panelInner = new QWidget;
    m_panelInner->setObjectName("adjustInner");
    // (as wide as the panel lets it be, never wider: its sliders give way, its rows do not run off the edge)
    m_panelInner->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    scroller->setWidget(m_panelInner);
    auto *column = new QVBoxLayout(m_panelInner);
    column->setContentsMargins(12, 10, 12, 12);
    column->setSpacing(2);
    // The sliders are drawn by Qt's own Fusion style on every machine, not by the machine's:
    // Qt 5's Mac style draws several sliders in one window as if they were one on newer
    // macOS (QTBUG-98093, QTBUG-109177; seen on an Apple-silicon Mac with 3.3.0).
    QStyle *plain = QStyleFactory::create("Fusion");
    if (plain)
        plain->setParent(this);
    {
        auto *top = new QHBoxLayout;
        top->addStretch();
        m_detach = button(tr("Detach"));
        m_detach->setObjectName("detach");
        m_detach->setFocusPolicy(Qt::NoFocus);
        m_detach->setStyleSheet("QPushButton { padding: 1px 8px; min-width: 0; font-size: 11px; }");
        m_detach->setToolTip(tr("This panel in a window of its own, to put anywhere (another screen too). Again, or close that window, to put it back."));
        top->addWidget(m_detach);
        column->addLayout(top);
        connect(m_detach, &QPushButton::clicked, this, [this] { detach(!m_panelWindow); });
    }
    m_histogram = new Histogram;
    column->addWidget(m_histogram);
    // Each section folds away under its heading (a click on it), and is kept so: the panel has
    // to fit a laptop's screen.
    QVBoxLayout *rows = column;
    const auto section = [&](int n, const QString &name) {
        auto *heading = new QPushButton;
        heading->setObjectName(QStringLiteral("heading%1").arg(n));
        heading->setFocusPolicy(Qt::NoFocus);
        heading->setCursor(Qt::PointingHandCursor);
        m_headings[n] = heading;
        column->addWidget(heading);
        auto *body = new QWidget;
        body->setObjectName(QStringLiteral("section%1").arg(n));
        rows = new QVBoxLayout(body);
        rows->setContentsMargins(0, 0, 0, 0);
        rows->setSpacing(2);
        column->addWidget(body);
        const auto show = [this, heading, body, name, n](bool open) {
            body->setVisible(open);
            heading->setText((open ? QStringLiteral("\u25BE ") : QStringLiteral("\u25B8 ")) + name);
            QSettings().setValue(QStringLiteral("fold_%1").arg(n), !open);
        };
        show(!QSettings().value(QStringLiteral("fold_%1").arg(n), false).toBool());
        connect(heading, &QPushButton::clicked, this, [this, body, show] {
            show(!body->isVisible());
            arrange();
        });
    };
    for (int i = 0; i < Sliders; ++i) {
        if (i == 0 || i == kFirstOfColour)
            section(i == 0 ? 0 : 1, i == 0 ? tr("Light") : tr("Colour"));
        // (one line a slider: its name, the slider, its number. Two lines each did not fit a laptop's screen.)
        auto *line = new QHBoxLayout;
        line->setSpacing(8);
        QLabel *name = new QLabel(tr(kSliderNames[i]));
        name->setFixedWidth(92);
        line->addWidget(name);
        m_sliders[i] = new QSlider(Qt::Horizontal);
        m_sliders[i]->setObjectName(QStringLiteral("slider%1").arg(i));
        m_sliders[i]->setRange(-100, 100);
        m_sliders[i]->setPageStep(10);
        m_sliders[i]->setFocusPolicy(Qt::NoFocus);          // the keys stay the lightbox's
        if (plain)
            m_sliders[i]->setStyle(plain);
        line->addWidget(m_sliders[i], 1);
        m_values[i] = new QLabel("0");
        m_values[i]->setFixedWidth(38);
        m_values[i]->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        line->addWidget(m_values[i]);
        rows->addLayout(line);
        connect(m_sliders[i], &QSlider::valueChanged, this, [this, i](int v) {
            m_values[i]->setText(i == 0 ? QString::number(v / 50.0, 'f', 2) : QString::number(v));
            lookChanged();
            surfaceShow();
        });
    }
    // The mixer: a band of colour picked from eight, and three sliders for it.
    {
        section(2, tr("Mixer"));
        auto *bands = new QHBoxLayout;
        bands->setSpacing(3);
        static const char *const shown[Look::Bands] = {"#e04848", "#ea8a32", "#e2d042", "#44b356", "#3fc3c3", "#4474e6", "#8d55d6", "#d653b4"};
        for (int i = 0; i < Look::Bands; ++i) {
            m_mixBands[i] = new QPushButton;
            m_mixBands[i]->setObjectName(QStringLiteral("mixBand%1").arg(i));
            m_mixBands[i]->setCheckable(true);
            m_mixBands[i]->setFocusPolicy(Qt::NoFocus);
            m_mixBands[i]->setFixedHeight(20);
            m_mixBands[i]->setProperty("shown", QString::fromLatin1(shown[i]));
            m_mixBands[i]->setToolTip(tr("The %1 in the picture").arg(tr(Look::bandName(i))));
            m_mixBands[i]->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
            bands->addWidget(m_mixBands[i], 1);
            connect(m_mixBands[i], &QPushButton::clicked, this, [this, i] { mixBand(i); });
        }
        rows->addLayout(bands);
        const char *const names[4] = {QT_TR_NOOP("Hue"), QT_TR_NOOP("Colour"), QT_TR_NOOP("Light"), QT_TR_NOOP("Contrast")};
        for (int k = 0; k < 4; ++k) {
            auto *line = new QHBoxLayout;
            line->setSpacing(8);
            QLabel *name = new QLabel(tr(names[k]));
            name->setFixedWidth(92);
            line->addWidget(name);
            m_mixSliders[k] = new QSlider(Qt::Horizontal);
            m_mixSliders[k]->setObjectName(QStringLiteral("mix%1").arg(k));
            m_mixSliders[k]->setRange(-100, 100);
            m_mixSliders[k]->setPageStep(10);
            m_mixSliders[k]->setFocusPolicy(Qt::NoFocus);
            if (plain)
                m_mixSliders[k]->setStyle(plain);
            line->addWidget(m_mixSliders[k], 1);
            m_mixValues[k] = new QLabel("0");
            m_mixValues[k]->setFixedWidth(38);
            m_mixValues[k]->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
            line->addWidget(m_mixValues[k]);
            rows->addLayout(line);
            connect(m_mixSliders[k], &QSlider::valueChanged, this, [this, k](int v) {
                m_mixValues[k]->setText(QString::number(v));
                m_mix[m_mixBand][k] = v / 100.0;
                mixState();
                lookChanged();
                surfaceShow();
            });
        }
    }
    QPushButton *reset = button(tr("Reset"));
    reset->setFocusPolicy(Qt::NoFocus);
    column->addSpacing(8);
    m_before = button(tr("Before (B)"));
    m_before->setObjectName("before");
    m_before->setCheckable(true);
    m_before->setFocusPolicy(Qt::NoFocus);
    m_before->setToolTip(tr("The photo as it was: not cleaned, nothing done to its light and colour. Again to come back."));
    m_compareButton = button(tr("Side (S)"));
    m_compareButton->setObjectName("compare");
    m_compareButton->setCheckable(true);
    m_compareButton->setFocusPolicy(Qt::NoFocus);
    m_compareButton->setToolTip(tr("Side by side: the photo as it was on the left, the edit on the right"));
    m_matchBox = new QCheckBox(tr("As bright"));
    m_matchBox->setObjectName("matchLight");
    m_matchBox->setFocusPolicy(Qt::NoFocus);
    m_matchBox->setStyleSheet("QCheckBox { color: #E0E0E0; }");
    m_matchBox->setToolTip(tr("Side by side, the photo as it was made as bright as the edit, so what is compared is the rest"));
    m_matchLight = QSettings().value("compare_match", true).toBool();
    m_matchBox->setChecked(m_matchLight);
    auto *buttons = new QGridLayout;    // (three to a row: the panel has to fit a small window too)
    buttons->setSpacing(6);
    buttons->addWidget(reset, 0, 0);
    buttons->addWidget(m_before, 0, 1);
    buttons->addWidget(m_compareButton, 0, 2);
    column->addLayout(buttons);
    connect(m_before, &QPushButton::clicked, this, [this](bool on) { before(on); });
    m_cropButton = button(tr("Crop (R)"));
    m_cropButton->setObjectName("crop");
    m_cropButton->setCheckable(true);
    m_cropButton->setFocusPolicy(Qt::NoFocus);
    m_cropButton->setToolTip(tr("Shows the whole photo with the part that is kept marked. Pull its corners and sides, drag it about, or drag "
                                "beside it to mark another part. The list below holds it to a shape (Shift: the photo's own). "
                                "A click beside it keeps all of the photo. Again (R) to be done."));
    connect(m_cropButton, &QPushButton::clicked, this, [this](bool on) { crop(on); });
    m_cropShape = dropdown();
    m_cropShape->setObjectName("cropShape");
    m_cropShape->setFocusPolicy(Qt::NoFocus);
    m_cropShape->setToolTip(tr("The shape the crop is held to"));
    m_cropShape->addItem(tr("Any shape"), 0.0);
    m_cropShape->addItem(tr("The photo's shape"), -1.0);
    for (const auto &each : {qMakePair(QStringLiteral("1 : 1"), 1.0), qMakePair(QStringLiteral("3 : 2"), 1.5), qMakePair(QStringLiteral("2 : 3"), 2.0 / 3),
                             qMakePair(QStringLiteral("4 : 3"), 4.0 / 3), qMakePair(QStringLiteral("3 : 4"), 0.75), qMakePair(QStringLiteral("5 : 4"), 1.25),
                             qMakePair(QStringLiteral("4 : 5"), 0.8), qMakePair(QStringLiteral("16 : 9"), 16.0 / 9), qMakePair(QStringLiteral("9 : 16"), 9.0 / 16)})
        m_cropShape->addItem(each.first, each.second);
    m_cropShape->hide();
    connect(m_cropShape, QOverload<int>::of(&QComboBox::activated), this, [this](int index) { holdCropTo(m_cropShape->itemData(index).toDouble()); });
    m_clip = button(tr("Clip (L)"));
    m_clip->setObjectName("clipping");
    m_clip->setCheckable(true);
    m_clip->setFocusPolicy(Qt::NoFocus);
    m_clip->setToolTip(tr("Paints what is clipped over the photo: red where a colour is full, blue where nothing is left."));
    buttons->addWidget(m_cropButton, 1, 0);
    buttons->addWidget(m_clip, 1, 1);
    buttons->addWidget(m_matchBox, 1, 2);
    // (the theme's padding is for buttons with room: three to a row it ate their names)
    for (QPushButton *b : {reset, m_before, m_compareButton, m_cropButton, m_clip})
        b->setStyleSheet("QPushButton { padding: 4px 2px; min-width: 0; }");
    m_matchBox->setStyleSheet("QCheckBox { color: #E0E0E0; font-size: 11px; spacing: 4px; }");
    connect(m_compareButton, &QPushButton::clicked, this, [this](bool on) { compare(on); });
    connect(m_matchBox, &QCheckBox::toggled, this, [this](bool on) {
        m_matchLight = on;
        QSettings().setValue("compare_match", on);
        makeBefore();
    });
    column->addWidget(m_cropShape);
    // While cropping: the level (a horizon set straight, a tenth of a degree a step) and quarter turns.
    m_levelRow = new QWidget;
    {
        auto *line = new QHBoxLayout(m_levelRow);
        line->setContentsMargins(0, 2, 0, 2);
        line->setSpacing(6);
        QLabel *name = new QLabel(tr("Level"));
        name->setFixedWidth(44);
        line->addWidget(name);
        m_level = new QSlider(Qt::Horizontal);
        m_level->setObjectName("level");
        m_level->setRange(-450, 450);
        m_level->setPageStep(10);
        m_level->setFocusPolicy(Qt::NoFocus);
        if (plain)
            m_level->setStyle(plain);
        m_level->setToolTip(tr("Turns the photo to set a horizon level, a tenth of a degree a step. Double click: back to level."));
        line->addWidget(m_level, 1);
        QLabel *degrees = new QLabel(QStringLiteral("0.0\u00B0"));
        degrees->setFixedWidth(46);
        degrees->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        line->addWidget(degrees);
        QPushButton *left = button(QStringLiteral("\u21BA")), *right = button(QStringLiteral("\u21BB"));
        left->setObjectName("turnLeft");
        right->setObjectName("turnRight");
        for (QPushButton *b : {left, right}) {
            b->setFocusPolicy(Qt::NoFocus);
            b->setStyleSheet("QPushButton { padding: 0; min-width: 30px; max-width: 30px; font-size: 16px; }");
            line->addWidget(b);
        }
        left->setToolTip(tr("A quarter turn to the left"));
        right->setToolTip(tr("A quarter turn to the right"));
        connect(left, &QPushButton::clicked, this, [this] { turnBy(-1); });
        connect(right, &QPushButton::clicked, this, [this] { turnBy(1); });
        connect(m_level, &QSlider::valueChanged, this, [this, degrees](int v) {
            degrees->setText(QString::number(v / 10.0, 'f', 1) + QStringLiteral("\u00B0"));
            m_angle = v / 10.0;
            lookChanged();
        });
    }
    column->addWidget(m_levelRow);
    m_levelRow->hide();
    connect(m_clip, &QPushButton::clicked, this, [this](bool on) { clipping(on); });
    // The settings last made on other photos, to step back through: each is put on this one's sliders.
    m_recentBack = button(QStringLiteral("<"));
    m_recentForth = button(QStringLiteral(">"));
    m_recentBack->setObjectName("recentBack");
    m_recentForth->setObjectName("recentForth");
    m_recentName = new QLabel;
    m_recentName->setObjectName("recentName");
    m_recentName->setAlignment(Qt::AlignCenter);
    m_recentName->setStyleSheet("color: #A0A0A0; font-size: 11px;");
    auto *recently = new QHBoxLayout;
    recently->setSpacing(6);
    for (QPushButton *b : {m_recentBack, m_recentForth}) {
        b->setFocusPolicy(Qt::NoFocus);
        b->setFixedWidth(40);
        b->setStyleSheet("QPushButton { padding: 0; min-width: 40px; max-width: 40px; font-size: 18px; font-weight: bold; }");      // (the theme's padding left no room for the arrow)
    }
    m_recentBack->setToolTip(tr("The settings you last made on another photo, put on this one. Again for the ones before."));
    m_recentForth->setToolTip(tr("Forward again, as far as this photo's own settings"));
    // (the arrows either side of which order they go in; whose settings are on the sliders, under them)
    recently->addWidget(m_recentBack);
    recently->addWidget(m_recentForth);
    column->addLayout(recently);
    column->addWidget(m_recentName);
    m_profiles = dropdown();
    m_profiles->setObjectName("profiles");
    m_profiles->setFocusPolicy(Qt::NoFocus);
    m_profiles->setToolTip(tr("Light and colour settings kept under a name, to put on any photo"));
    column->addWidget(m_profiles);
    connect(m_profiles, QOverload<int>::of(&QComboBox::activated), this, [this](int index) { profilePicked(index); });
    profilesFill();
    m_recentOrder = button(tr("Latest"));
    m_recentOrder->setObjectName("recentOrder");
    m_recentOrder->setFocusPolicy(Qt::NoFocus);
    m_recentOrder->setToolTip(tr("Which settings ◀ steps back through: the latest made, the most used this session, or the latest used this session"));
    recently->insertWidget(1, m_recentOrder, 1);
    connect(m_recentOrder, &QPushButton::clicked, this, [this] {
        m_recentHow = (m_recentHow + 1) % 3;
        recentFill();
    });
    connect(m_recentBack, &QPushButton::clicked, this, [this] { recent(1); });
    connect(m_recentForth, &QPushButton::clicked, this, [this] { recent(-1); });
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
    if (QSettings().value("panel_detached", false).toBool()) {
        detach(true);
        showPanel(false);
    }
    colour();
    for (QSlider *slider : findChildren<QSlider *>())
        slider->installEventFilter(this);
    mixBand(0);
    m_panel->hide();
    m_thumbSoon = new QTimer(this);
    m_thumbSoon->setSingleShot(true);
    m_thumbSoon->setInterval(900);
    connect(m_thumbSoon, &QTimer::timeout, this, &Lightbox::keepThumbnail);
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

// How long the photo that was up was looked at: kept if it was a look and not a passing by.
void Lightbox::noteLooked()
{
    if (!m_lookedAt.isEmpty() && m_project && m_lookedFor.isValid() && m_lookedFor.elapsed() >= 1000)
        m_project->noteLooked(m_lookedAt, m_lookedFor.elapsed() / 1000.0);
    m_lookedAt.clear();
}

void Lightbox::shut()
{
    if (!isVisible())
        return;
    noteLooked();
    keepLook();
    surfaceOn(false);
    if (m_panelWindow)
        m_panelWindow->hide();      // (a window of its own: it does not go with the lightbox by itself)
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

// The adjusted picture last made of a photo, kept in the project: what is shown of it at once,
// while its adjustments are put on again (and not the camera's own picture, then the adjusted one).
static QString adjustedPicture(const QString &file, const QString &projectPath)
{
    return previewDir(projectPath) + "/" + stemOf(file) + "_"
           + QString::fromLatin1(QCryptographicHash::hash(file.toUtf8(), QCryptographicHash::Md5).toHex().left(10)) + "_adjusted.jpg";
}

void Lightbox::ask(int index)
{
    if (index < 0 || index >= m_files.size())
        return;
    const FileInfo &f = m_files[index];
    if (f.type == FileType::Other || m_had.contains(f.filepath))
        return;         // (a video is asked for too: a still of it)
    const QString adjusted = adjustedPicture(f.filepath, m_project->path());
    if ((f.type == FileType::Raw || f.type == FileType::Image) && !f.isExport && QFileInfo::exists(adjusted) && !m_project->look(f.filepath).isPlain()) {
        const QString file = f.filepath;
        auto image = std::make_shared<QImage>();
        m_loader->run(this, [=] { image->load(adjusted); }, [=] {
            if (image->isNull()) {
                m_loader->preview(file, m_project->path(), m_bound, index);
                return;
            }
            m_had.insert(file, *image);
            if (file == currentFile()) {
                m_fittedOf.clear();
                update();
            }
        });
        return;
    }
    m_loader->preview(f.filepath, m_project->path(), m_bound, index);
}

void Lightbox::showCurrent()
{
    if (m_files.isEmpty())
        return;
    const FileInfo &f = m_files[m_index];
    const bool video = f.type == FileType::Video, photo = f.canThumbnail;
    if (m_lookedAt != f.filename) {
        noteLooked();
        m_lookedAt = f.filename;
        m_lookedFor.start();
    }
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
    // (unless they were put away in the settings)
    const bool editors = QSettings().value("show_editors", true).toBool();
    m_gimp->setVisible(photo && editors);
    m_darktable->setVisible(photo && editors);
    m_quick->setVisible(photo && !f.isExport);
    const bool raw = f.type == FileType::Raw && !f.isExport;
    const bool adjustable = (raw || f.type == FileType::Image) && !f.isExport;     // (a JPEG too: the sliders, not the cleaning)
    m_adjust->setVisible(adjustable);
    showPanel(adjustable && m_adjust->isChecked());
    m_cleanButton->setVisible(raw);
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
    m_wholeBefore = QImage();
    m_wholeBeforeOf.clear();
    m_found.clear();
    m_foundOf.clear();
    pickSpot(-1);
    m_fittedBefore = QPixmap();
    m_fittedBeforeOf.clear();
    m_hasLook = adjustable && m_project && !m_project->look(f.filepath).isPlain();
    m_cropping = false;
    m_cropButton->setChecked(false);
    m_cropShape->hide();
    m_cropDrag = NoDrag;
    m_beforeOn = false;         // (each photo is come to as it now is)
    m_before->setChecked(false);
    cleanState();
    surfaceOn(m_panel->isVisible());
    if (m_panel->isVisible()) {
        slidersTo(m_project->look(f.filepath));
        m_own = m_project->look(f.filepath);
        remember(f.filepath, m_own);
        recentFill();
        loadSmall();
    } else if (raw && m_cleanOf != f.filepath && hasKeptCleaning(f.filepath, m_project->path())) {
        startClean(f.filepath);         // cleaned before: it is read back, and shown cleaned
    } else if (m_hasLook) {
        loadSmall();                    // adjusted before: shown so, the sliders out or not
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
    // The magnifying glass, if it is held on the picture: it goes into the export as it is on the screen.
    Project::Glass glass;
    if (m_loupe && m_pinned && (raw || f.type == FileType::Image) && showsAdjusted()) {
        const QRect photo = photoRect();
        const int r = qBound(90, qMin(width(), height()) / 5, 220);
        glass.x = m_pinAt.x();
        glass.y = m_pinAt.y();
        glass.wide = double(r) / qMax(1, photo.width());
        glass.from = r * devicePixelRatioF() / m_zoom;
    }
    m_loader->run(this, [=] { *out = project.quickJpg(f.filepath, error.get(), held.get(), as, glass.wide > 0 ? &glass : nullptr); }, [=] {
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
    return m_adjustedOf == file && !m_adjusted.isNull() && (m_panel->isVisible() || m_hasLook || (m_cleaned && m_cleanOf == file));
}

// ---- light and colour ---------------------------------------------------------------------

void Lightbox::adjust(bool on)
{
    if (m_files.isEmpty())
        return;
    const FileInfo &f = m_files[m_index];
    const bool adjustable = (f.type == FileType::Raw || f.type == FileType::Image) && !f.isExport;
    m_adjust->setChecked(on && adjustable);
    showPanel(on && adjustable);
    if (m_panel->isVisible())
        profilesFill();         // (saved meanwhile, perhaps, on another photo)
    surfaceOn(m_panel->isVisible());
    if (!m_panel->isVisible())
        keepLook();
    arrange();
    if (m_panel->isVisible()) {
        slidersTo(m_project->look(f.filepath));
        m_own = m_project->look(f.filepath);
        remember(f.filepath, m_own);
        recentFill();
        loadSmall();
    }
    m_fittedOf.clear();
    update();
}

Look Lightbox::slidersLook() const
{
    Look l;
    double *to[Sliders] = {&l.exposure, &l.contrast, &l.highlights, &l.shadows, &l.blacks, &l.whites, &l.film, &l.vignette, &l.warmth, &l.tint, &l.vibrance, &l.saturation};
    for (int i = 0; i < Sliders; ++i)
        *to[i] = m_sliders[i]->value() / (i == 0 ? 50.0 : 100.0);      // exposure: two stops either way
    std::copy(m_crop, m_crop + 4, l.crop);
    l.quarter = m_quarter;
    l.angle = m_angle;
    l.heal = m_heal;
    l.spotlights = m_spots;
    for (int i = 0; i < Look::Bands; ++i)
        std::copy(m_mix[i], m_mix[i] + 4, l.mix[i]);
    return l;
}

void Lightbox::slidersTo(const Look &l)
{
    std::copy(l.crop, l.crop + 4, m_crop);
    m_quarter = l.quarter;
    m_angle = l.angle;
    if (m_level) {
        const QSignalBlocker quiet(m_level);
        m_level->setValue(qRound(l.angle * 10));
    }
    m_heal = l.heal;
    m_spots = l.spotlights;
    mergeSpots();
    for (int i = 0; i < Look::Bands; ++i)
        std::copy(l.mix[i], l.mix[i] + 4, m_mix[i]);
    mixBand(m_mixBand);
    const struct Shown {
        Lightbox *box;
        ~Shown() { box->surfaceShow(); }        // (once the sliders are where the Look has them)
    } shown{this};
    const double from[Sliders] = {l.exposure, l.contrast, l.highlights, l.shadows, l.blacks, l.whites, l.film, l.vignette, l.warmth, l.tint, l.vibrance, l.saturation};
    for (int i = 0; i < Sliders; ++i) {
        const QSignalBlocker quiet(m_sliders[i]);
        m_sliders[i]->setValue(qRound(from[i] * (i == 0 ? 50.0 : 100.0)));
        m_values[i]->setText(i == 0 ? QString::number(m_sliders[i]->value() / 50.0, 'f', 2) : QString::number(m_sliders[i]->value()));
    }
}

// The light and colour of another photo's settings on this one. What is this photo's alone
// (its crop, its healed spots) stays as it is.
void Lightbox::used(const QString &name)
{
    if (name.isEmpty())
        return;
    ++m_usedTimes[name];
    m_usedLast[name] = QDateTime::currentMSecsSinceEpoch();
}

void Lightbox::recentFill()
{
    m_recent.clear();
    const QString mine = m_files.isEmpty() ? QString() : QFileInfo(currentFile()).fileName();
    for (const auto &each : m_project ? m_project->recentLooks() : QVector<QPair<QString, Look>>()) {
        if (each.first == mine)
            continue;
        if (m_recentHow > 0 && !m_usedTimes.contains(each.first))
            continue;       // (this session's only)
        m_recent.append(each);
    }
    if (m_recentHow == 1)
        std::stable_sort(m_recent.begin(), m_recent.end(), [this](const QPair<QString, Look> &a, const QPair<QString, Look> &b) { return m_usedTimes.value(a.first) > m_usedTimes.value(b.first); });
    else if (m_recentHow == 2)
        std::stable_sort(m_recent.begin(), m_recent.end(), [this](const QPair<QString, Look> &a, const QPair<QString, Look> &b) { return m_usedLast.value(a.first) > m_usedLast.value(b.first); });
    m_recentOrder->setText(m_recentHow == 0 ? tr("Latest") : m_recentHow == 1 ? tr("Most used") : tr("This session"));
    m_recentAt = -1;
    recentState();
}

// ---- profiles --------------------------------------------------------------------------------

static Look lightAndColour(Look look)
{
    // (what a profile keeps: not where things are in the photo, which are that photo's own)
    std::fill(look.crop, look.crop + 4, 0.0);
    look.crop[2] = look.crop[3] = 1;
    look.quarter = 0;
    look.angle = 0;
    look.heal.clear();
    look.spotlights.clear();
    return look;
}

bool Lightbox::saveProfile(const QString &name, const Look &look)
{
    if (name.trimmed().isEmpty())
        return false;
    QSettings settings;
    QJsonObject all = QJsonDocument::fromJson(settings.value("profiles").toByteArray()).object();
    all[name.trimmed()] = lightAndColour(look).toJson();
    settings.setValue("profiles", QJsonDocument(all).toJson(QJsonDocument::Compact));
    return true;
}

QStringList Lightbox::profileNames()
{
    QStringList names = QJsonDocument::fromJson(QSettings().value("profiles").toByteArray()).object().keys();
    names.sort(Qt::CaseInsensitive);
    return names;
}

Look Lightbox::profile(const QString &name)
{
    return Look::fromJson(QJsonDocument::fromJson(QSettings().value("profiles").toByteArray()).object().value(name).toObject());
}

void Lightbox::profilesFill()
{
    const QSignalBlocker quiet(m_profiles);
    m_profiles->clear();
    m_profiles->addItem(tr("Profiles..."), QString());
    for (const QString &name : profileNames())
        m_profiles->addItem(tr("Use: %1").arg(name), name);
    m_profiles->addItem(tr("Save these settings as a profile..."), QStringLiteral("\nsave"));
    if (!profileNames().isEmpty())
        m_profiles->addItem(tr("Delete a profile..."), QStringLiteral("\ndelete"));
    m_profiles->setCurrentIndex(0);
}

void Lightbox::putOn(Look look)
{
    look = lightAndColour(look);
    std::copy(m_crop, m_crop + 4, look.crop);
    look.quarter = m_quarter;
    look.angle = m_angle;
    look.heal = m_heal;
    look.spotlights = m_spots;
    slidersTo(look);
    lookChanged();
}

void Lightbox::useProfile(const QString &name)
{
    putOn(profile(name));
    m_toaster->show(tr("Profile %1 put on").arg(name), "success");
}

void Lightbox::profilePicked(int index)
{
    const QString what = m_profiles->itemData(index).toString();
    m_profiles->setCurrentIndex(0);
    if (what == "\nsave") {
        bool ok = false;
        const QString name = QInputDialog::getText(this, tr("Save a Profile"), tr("A name for these light and colour settings:"), QLineEdit::Normal, QString(), &ok);
        if (ok && saveProfile(name, slidersLook())) {
            m_toaster->show(tr("Saved as profile %1").arg(name.trimmed()), "success");
            profilesFill();
        }
    } else if (what == "\ndelete") {
        bool ok = false;
        const QString name = QInputDialog::getItem(this, tr("Delete a Profile"), tr("Which profile?"), profileNames(), 0, false, &ok);
        if (ok && !name.isEmpty()) {
            QSettings settings;
            QJsonObject all = QJsonDocument::fromJson(settings.value("profiles").toByteArray()).object();
            all.remove(name);
            settings.setValue("profiles", QJsonDocument(all).toJson(QJsonDocument::Compact));
            profilesFill();
        }
    } else if (!what.isEmpty()) {
        useProfile(what);
    }
}

void Lightbox::recent(int by)
{
    const int to = qBound(-1, m_recentAt + by, m_recent.size() - 1);
    if (to == m_recentAt)
        return;
    m_recentAt = to;
    Look look = to < 0 ? m_own : m_recent[to].second;
    if (to >= 0)
        used(m_recent[to].first);
    std::copy(m_crop, m_crop + 4, look.crop);
    look.quarter = m_quarter;
    look.angle = m_angle;
    look.heal = m_heal;
    look.spotlights = m_spots;
    slidersTo(look);
    recentState();
    lookChanged();
}

// ---- the control surface ------------------------------------------------------------------
// Its eight faders are eight of the sliders: the light's first; with its bank buttons, the
// colour's four and the mixer's four. The middle of a fader is a slider's nought. Its screen
// names each over its fader and says what it is at; its knobs move a slider a step at a time;
// its eight Select buttons pick the mixer's band (the lit one); its wheel turns the photos.

QSlider *Lightbox::surfaceSlider(int strip) const
{
    if (strip < 0 || strip > 7)
        return nullptr;
    return m_bank == 0 ? m_sliders[strip] : strip < 4 ? m_sliders[8 + strip] : m_mixSliders[strip - 4];
}

void Lightbox::surfaceShow(int only)
{
    if (!m_surface || !m_surface->isOpen() || !isVisible() || !m_panel->isVisible())
        return;
    static const char *const light[8] = {"Exposur", "Contrst", "Highlts", "Shadows", "Black", "White", "Film", "Vignett"};
    static const char *const colour[8] = {"Warmth", "Tint", "Vibranc", "Saturat", "Hue", "Col", "Lig", "Con"};
    for (int strip = 0; strip < 8; ++strip) {
        if (only >= 0 && strip != only)
            continue;
        const QSlider *slider = surfaceSlider(strip);
        QString name = QString::fromLatin1(m_bank == 0 ? light[strip] : colour[strip]);
        if (m_bank == 1 && strip >= 4)
            name = QString::fromLatin1(Look::bandName(m_mixBand)).left(3) + " " + name.left(3);     // "gre Hue": which band it is for
        const QString value = m_bank == 0 && strip == 0 ? QString::number(slider->value() / 50.0, 'f', 2) : QString::number(slider->value());
        if (!m_surface->touched(strip))     // (a fader that is held is the hand's, not the motor's)
            m_surface->fader(strip, qRound((slider->value() + 100) / 200.0 * 16383));
        m_surface->text(0, strip, name);
        m_surface->text(1, strip, value);
    }
    if (only < 0) {
        for (int i = 0; i < Look::Bands; ++i)
            m_surface->lamp(Surface::Select + i, i == m_mixBand);
    }
}

void Lightbox::surfaceOn(bool on)
{
    if (!m_surface || !m_surface->isOpen())
        return;
    if (on) {
        surfaceShow();
        return;
    }
    for (int strip = 0; strip < 8; ++strip) {
        m_surface->text(0, strip, QString());
        m_surface->text(1, strip, QString());
        m_surface->lamp(Surface::Select + strip, false);
    }
}

void Lightbox::setSurface(Surface *surface)
{
    m_surface = surface;
    if (!surface)
        return;
    connect(surface, &Surface::faderMoved, this, [this](int strip, int value) {
        if (isVisible() && m_panel->isVisible()) {
            if (QSlider *slider = surfaceSlider(strip))
                slider->setValue(qRound(value / 16383.0 * 200 - 100));
        }
    });
    connect(surface, &Surface::released, this, [this](int strip) { surfaceShow(strip); });
    connect(surface, &Surface::knobTurned, this, [this](int strip, int clicks) {
        if (isVisible() && m_panel->isVisible()) {
            if (QSlider *slider = surfaceSlider(strip))
                slider->setValue(slider->value() + clicks);
        }
    });
    connect(surface, &Surface::wheelTurned, this, [this](int clicks) {
        if (isVisible())
            step(clicks > 0 ? 1 : -1);      // the wheel: the next photo, or the one before
    });
    connect(surface, &Surface::buttonPressed, this, [this](int note) {
        if (!isVisible())
            return;
        if (note == Surface::Left && m_panel->isVisible()) {
            recent(1);          // the arrows: back and forth through other photos' settings
        } else if (note == Surface::Right && m_panel->isVisible()) {
            recent(-1);
        } else if (note == Surface::Left) {
            step(-1);           // (the sliders away: the photo before, and the next)
        } else if (note == Surface::Right) {
            step(1);
        } else if (note == Surface::Rewind) {
            step(-m_index);     // the first photo of the reel
        } else if (note == Surface::Forward) {
            step(int(m_files.size()) - 1 - m_index);    // ...and the last
        } else if (note == Surface::Stop) {
            shut();
        } else if (note == Surface::Record) {
            adjust(!m_adjust->isChecked());     // Record: the sliders out, or away
        } else if (note == Surface::Play && !m_play->isVisible()) {
            // Play again, on a photo: back to the gallery (a moment on, so the window does not take the same press as one to open it)
            QTimer::singleShot(0, this, [this] { shut(); });
        } else if (note == Surface::Play || note == Surface::Enter) {
            play();
        } else if (!m_panel->isVisible()) {
            return;
        } else if (note == Surface::BankLeft || note == Surface::BankRight || note == Surface::ChannelLeft || note == Surface::ChannelRight) {
            m_bank = 1 - m_bank;
            surfaceShow();
        } else if (note >= Surface::Select && note < Surface::Select + Look::Bands) {
            mixBand(note - Surface::Select);        // a Select button: that band of the mixer
            m_bank = 1;
            surfaceShow();
        }
    });
}

// ---- spotlights -----------------------------------------------------------------------------

void Lightbox::findFaces()
{
    if (!m_small || m_foundOf == m_smallOf)
        return;
    m_foundOf = m_smallOf;
    m_found.clear();
    // (how light each place is, as the sensor has the picture: the face finder turns it upright itself)
    const Grid *rgb = m_small->srgb;
    Grid light(rgb[0].w, rgb[0].h);
    for (size_t i = 0; i < light.v.size(); ++i)
        light.v[i] = 0.2126f * rgb[0].v[i] + 0.7152f * rgb[1].v[i] + 0.0722f * rgb[2].v[i];
    const int turn = m_small->frame.turn, w = light.w, h = light.h;
    for (const Face &face : facesIn(light, turn, 0.0f)) {
        // its square's middle, as a share of the upright picture
        const double cx = face.x + face.size / 2, cy = face.y + face.size / 2;
        Look::Spotlight s;
        s.x = turn == 90 ? 1 - cy / h : turn == 270 ? cy / h : turn == 180 ? 1 - cx / w : cx / w;
        s.y = turn == 90 ? cx / w : turn == 270 ? 1 - cx / w : turn == 180 ? 1 - cy / h : cy / h;
        s.size = face.size / double(turn == 90 || turn == 270 ? h : w);
        m_found.push_back(s);
    }
    mergeSpots();
    update();
}

void Lightbox::setFoundFaces(const std::vector<Look::Spotlight> &found)
{
    m_found = found;
    m_foundOf = m_smallOf;
    mergeSpots();
}

// What the Look has, and beside it every face found that it does not have yet.
void Lightbox::mergeSpots()
{
    std::vector<Look::Spotlight> kept;
    for (const Look::Spotlight &s : m_spots) {
        if (s.asks())
            kept.push_back(s);
    }
    for (const Look::Spotlight &f : m_found) {
        const bool there = std::any_of(kept.begin(), kept.end(), [&](const Look::Spotlight &s) {
            return std::hypot(s.x - f.x, s.y - f.y) < 0.5 * std::max(s.size, f.size);
        });
        if (!there)
            kept.push_back(f);
    }
    m_spots = kept;
    if (m_spotAt >= int(m_spots.size()))
        pickSpot(-1);
}

QRectF Lightbox::spotRect(const Look::Spotlight &s) const
{
    const QRect at = photoRect();
    const double x0 = m_cropping ? 0 : m_crop[0], y0 = m_cropping ? 0 : m_crop[1];
    const double wide = m_cropping ? 1 : qMax(1e-6, m_crop[2] - m_crop[0]), tall = m_cropping ? 1 : qMax(1e-6, m_crop[3] - m_crop[1]);
    const double side = s.size * turnedScale() / wide * at.width();
    const QPointF place = turnedOf(s.x, s.y);
    const QPointF middle(at.left() + (place.x() - x0) / wide * at.width(), at.top() + (place.y() - y0) / tall * at.height());
    return QRectF(middle - QPointF(side / 2, side / 2), QSizeF(side, side));
}

int Lightbox::spotUnder(const QPoint &at) const
{
    for (int i = 0; i < int(m_spots.size()); ++i) {
        if (spotRect(m_spots[size_t(i)]).contains(at))
            return i;
    }
    return -1;
}

void Lightbox::pickSpot(int at)
{
    m_spotAt = at >= 0 && at < int(m_spots.size()) ? at : -1;
    m_spotBox->setVisible(m_spotAt >= 0);
    if (m_spotAt >= 0) {
        const Look::Spotlight &s = m_spots[size_t(m_spotAt)];
        m_spotName->setText(tr("Face %1 of %2").arg(m_spotAt + 1).arg(m_spots.size()));
        const double from[4] = {s.light, s.detail, s.eyeLight, s.eyeDetail};
        for (int k = 0; k < 4; ++k) {
            const QSignalBlocker quiet(m_spotSliders[k]);
            m_spotSliders[k]->setValue(qRound(from[k] * 100));
            m_spotValues[k]->setText(QString::number(m_spotSliders[k]->value()));
        }
    }
    arrange();
    update();
}

QSizeF Lightbox::uprightSize() const
{
    if (!m_small || m_small->srgb[0].isNull())
        return QSizeF(3, 2);
    const bool side = m_small->frame.turn == 90 || m_small->frame.turn == 270;
    const double w = m_small->srgb[0].w, h = m_small->srgb[0].h;
    return side ? QSizeF(h, w) : QSizeF(w, h);
}

QPointF Lightbox::turnedOf(double ux, double uy) const
{
    Look l;
    l.quarter = m_quarter;
    l.angle = m_angle;
    return l.toTurned(QPointF(ux, uy), uprightSize().width(), uprightSize().height());
}

QPointF Lightbox::uprightOf(QPointF turned) const
{
    Look l;
    l.quarter = m_quarter;
    l.angle = m_angle;
    return l.fromTurned(turned, uprightSize().width(), uprightSize().height());
}

double Lightbox::turnedScale() const
{
    Look l;
    l.quarter = m_quarter;
    l.angle = m_angle;
    return l.turnedScale(uprightSize().width(), uprightSize().height());
}

void Lightbox::turnBy(int quarters)
{
    m_quarter = ((m_quarter + quarters) % 4 + 4) % 4;
    // (the crop was of the picture as it lay: turned, it is turned with it)
    double c[4];
    std::copy(m_crop, m_crop + 4, c);
    for (int k = 0; k < (quarters % 4 + 4) % 4; ++k) {
        const double turned[4] = {1 - c[3], c[0], 1 - c[1], c[2]};
        std::copy(turned, turned + 4, c);
    }
    std::copy(c, c + 4, m_crop);
    lookChanged();
}

// The project's thumbnail of the shown photo, as it now is: made from the picture made here, if
// anything was done to it (adjusted, or cleaned); if nothing is, the one the camera made, again.
void Lightbox::keepThumbnail()
{
    if (m_files.isEmpty() || !m_project || m_adjustedOf != currentFile() || m_adjusted.isNull())
        return;
    const QString file = currentFile(), path = thumbnailFile(file, m_project->path());
    keepLook();
    const bool done = !m_project->look(file).isPlain() || (m_cleaned && m_cleanOf == file) || hasKeptCleaning(file, m_project->path());
    const QImage small = m_adjusted.scaled(ThumbnailSize, ThumbnailSize, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    const QString mark = path + ".adjusted";
    const QString whole = adjustedPicture(file, m_project->path());
    if (done) {
        if (!saveJpeg(small, path, ThumbnailQuality))
            return;
        QFile(mark).open(QIODevice::WriteOnly);
        saveJpeg(m_adjusted, whole, 90);
        m_had.insert(file, m_adjusted);
    } else if (QFileInfo::exists(mark)) {
        QFile::remove(path);        // (put back as it was: the camera's again, made afresh)
        QFile::remove(mark);
        QFile::remove(whole);
        m_had.remove(file);
        ask(m_index);
    } else {
        return;
    }
    emit thumbnailChanged(file);
}

void Lightbox::showPanel(bool on)
{
    if (m_panelWindow)
        m_panelWindow->setVisible(on && isVisible());
    m_panel->setVisible(on);
}

void Lightbox::detach(bool out)
{
    if (out == (m_panelWindow != nullptr))
        return;
    const bool shown = m_panel->isVisible() || (m_panelWindow && m_adjust->isChecked());
    QSettings settings;
    if (out) {
        m_panelWindow = new QWidget(this, Qt::Window);
        m_panelWindow->setObjectName("adjustWindow");
        m_panelWindow->setWindowTitle(tr("Adjust - Bridge Burner"));
        auto *layout = new QVBoxLayout(m_panelWindow);
        layout->setContentsMargins(0, 0, 0, 0);
        m_panel->setParent(m_panelWindow);
        layout->addWidget(m_panel);
        m_panelWindow->installEventFilter(this);
        if (!m_panelWindow->restoreGeometry(settings.value("panel_window").toByteArray())) {
            m_panelWindow->resize(kPanelWidth + 30, qMin(900, height()));
            m_panelWindow->move(mapToGlobal(QPoint(width() - kPanelWidth - 60, 40)));
        }
        m_detach->setText(tr("Dock"));
    } else {
        settings.setValue("panel_window", m_panelWindow->saveGeometry());
        m_panel->setParent(this);
        m_panelWindow->removeEventFilter(this);
        m_panelWindow->deleteLater();
        m_panelWindow = nullptr;
        m_detach->setText(tr("Detach"));
    }
    settings.setValue("panel_detached", out);
    showPanel(shown);
    m_panel->raise();
    arrange();
    m_fittedOf.clear();
    m_fittedBeforeOf.clear();
    update();
}

bool Lightbox::eventFilter(QObject *watched, QEvent *event)
{
    if (m_panelWindow && watched == m_panelWindow) {
        if (event->type() == QEvent::Close) {
            event->ignore();
            QTimer::singleShot(0, this, [this] { detach(false); });     // (its window closed: the panel back in the lightbox)
            return true;
        }
        if (event->type() == QEvent::KeyPress) {
            keyPressEvent(static_cast<QKeyEvent *>(event));       // (its keys are the lightbox's: B, Z, Ctrl+Z...)
            return true;
        }
        if (event->type() == QEvent::Move || event->type() == QEvent::Resize)
            QSettings().setValue("panel_window", m_panelWindow->saveGeometry());
    }
    if (event->type() == QEvent::MouseButtonDblClick) {
        if (auto *slider = qobject_cast<QSlider *>(watched)) {
            slider->setValue(0);        // a double click on a slider: back to nought
            return true;
        }
    }
    return QWidget::eventFilter(watched, event);
}

void Lightbox::mixBand(int band)
{
    m_mixBand = qBound(0, band, int(Look::Bands) - 1);
    for (int k = 0; k < 4; ++k) {
        const QSignalBlocker quiet(m_mixSliders[k]);
        m_mixSliders[k]->setValue(qRound(m_mix[m_mixBand][k] * 100));
        m_mixValues[k]->setText(QString::number(m_mixSliders[k]->value()));
    }
    mixState();
    surfaceShow();
}

// Each band's button in its own colour: the one picked ringed, one that asks for something marked.
void Lightbox::mixState()
{
    for (int i = 0; i < Look::Bands; ++i) {
        const bool asks = m_mix[i][0] != 0 || m_mix[i][1] != 0 || m_mix[i][2] != 0 || m_mix[i][3] != 0;
        m_mixBands[i]->setChecked(i == m_mixBand);
        m_mixBands[i]->setText(asks ? QStringLiteral("\u2022") : QString());
        m_mixBands[i]->setStyleSheet(QStringLiteral("QPushButton { background: %1; color: #000000; font-weight: bold; border: 2px solid %2; border-radius: 3px; padding: 0; min-width: 0; }")
                                         .arg(m_mixBands[i]->property("shown").toString(), i == m_mixBand ? QStringLiteral("#FFFFFF") : QStringLiteral("transparent")));
    }
}

void Lightbox::remember(const QString &file, const Look &look)
{
    Past &past = m_past[file];
    if (past.at >= 0 && past.looks[past.at].toJson() == look.toJson())
        return;
    past.looks.resize(past.at + 1);     // (what was undone and not done again is let go)
    past.looks.append(look);
    if (past.looks.size() > 300)
        past.looks.removeFirst();
    past.at = past.looks.size() - 1;
}

void Lightbox::stepBack(int by)
{
    if (!m_panel->isVisible() || m_files.isEmpty())
        return;
    keepLook();         // (what the sliders were just moved to is the newest of them)
    Past &past = m_past[currentFile()];
    const int to = past.at - by;
    if (to < 0 || to >= past.looks.size()) {
        m_toaster->show(by > 0 ? tr("Nothing more to undo on this photo") : tr("Nothing more to redo on this photo"), "info");
        return;
    }
    past.at = to;
    slidersTo(past.looks[to]);
    m_stepping = true;
    lookChanged();
    keepLook();
    m_stepping = false;
    m_toaster->show(by > 0 ? tr("Undone (%1 more)").arg(to) : tr("Redone (%1 more)").arg(past.looks.size() - 1 - to), "info");
}

void Lightbox::recentState()
{
    m_recentBack->setEnabled(m_recentAt < m_recent.size() - 1);
    m_recentName->setToolTip(QString());
    m_recentForth->setEnabled(m_recentAt >= 0);
    m_recentName->setText(m_recentAt < 0 ? (m_recent.isEmpty() ? (m_recentHow == 0 ? tr("no other settings yet") : tr("none used yet this session")) : tr("this photo's own settings"))
                                         : tr("as %1").arg(stemOf(m_recent[m_recentAt].first)));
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
    if (m_lookOf == currentFile())
        m_hasLook = !m_lookWaiting.isPlain();
    if (!m_stepping)
        remember(m_lookOf, m_lookWaiting);
    used(QFileInfo(m_lookOf).fileName());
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
void Lightbox::before(bool on, bool asShot)
{
    m_beforeAsShot = asShot;
    m_beforeOn = on && showsAdjusted();
    m_before->setChecked(m_beforeOn);
    makeBefore();
    arrange();
    m_fittedOf.clear();
    update();
}

void Lightbox::compare(bool on)
{
    m_compare = on && m_panel->isVisible();
    m_compareButton->setChecked(m_compare);
    makeBefore();
    m_fittedOf.clear();
    m_fittedBeforeOf.clear();
    update();
}

// How light a finished picture is on the whole, as the light was (not as the screen has it).
static double meanLight(const QImage &picture)
{
    if (picture.isNull())
        return 0;
    const QImage rgb = picture.convertToFormat(QImage::Format_RGB32);
    const int step = qMax(1, qMax(rgb.width(), rgb.height()) / 300);
    double sum = 0;
    long n = 0;
    const auto linear = [](int v) { return std::pow(v / 255.0, 2.2); };
    for (int y = 0; y < rgb.height(); y += step) {
        const QRgb *line = reinterpret_cast<const QRgb *>(rgb.constScanLine(y));
        for (int x = 0; x < rgb.width(); x += step, ++n)
            sum += 0.2126 * linear(qRed(line[x])) + 0.7152 * linear(qGreen(line[x])) + 0.0722 * linear(qBlue(line[x]));
    }
    return n ? sum / n : 0;
}

// The photo as it was: the file as it is, nothing done to its light and colour, but cropped as
// the edit is and (unless that is not wanted) as bright on the whole as the edit. Made again
// when the edit changes, one at a time.
void Lightbox::makeBefore()
{
    if (!(m_beforeOn || (m_compare && m_panel->isVisible())) || m_files.isEmpty() || !showsAdjusted())
        return;
    const QString file = currentFile();
    const bool asShot = m_beforeOn && m_beforeAsShot;
    const bool match = !asShot && (m_beforeOn || m_matchLight);
    Look look;
    if (!asShot) {
        std::copy(m_crop, m_crop + 4, look.crop);
        look.quarter = m_quarter;
        look.angle = m_angle;
    }
    const double editLight = match ? meanLight(m_adjusted) : 0;
    const QString key = file + QStringLiteral("\n%1 %2 %3 %4 %5 %6 %7 %8").arg(look.crop[0]).arg(look.crop[1]).arg(look.crop[2]).arg(look.crop[3]).arg(match).arg(editLight, 0, 'g', 4).arg(look.quarter).arg(look.angle);
    if (key == m_beforeOf)
        return;
    if (m_beforeBusy) {
        m_beforeAgain = true;
        return;
    }
    m_beforeBusy = true;
    loadPlain(file, [this, file, key, look, match, editLight] {
        if (currentFile() != file || m_plainOf != file || !m_plain) {
            m_beforeBusy = false;
            return;
        }
        const std::shared_ptr<SmallRaw> plain = m_plain;
        auto image = std::make_shared<QImage>();
        auto used = std::make_shared<Look>(look);
        m_loader->run(this, [=] {
            QImage made = developed(plain->srgb, plain->frame, plain->gain, *used);
            const double light = match ? meanLight(made) : 0;
            if (match && light > 1e-6 && editLight > 1e-6) {
                used->exposure = qBound(-4.0, std::log2(editLight / light), 4.0);
                made = developed(plain->srgb, plain->frame, plain->gain, *used);
            }
            *image = made;
        }, [=] {
            m_beforeBusy = false;
            if (currentFile() == file) {
                m_beforeImage = *image;
                m_beforeOf = key;
                m_beforeLook = *used;
                m_fittedOf.clear();
                m_fittedBeforeOf.clear();
                update();
            }
            if (m_beforeAgain) {
                m_beforeAgain = false;
                makeBefore();
            }
        });
    });
}

// The photo as it was, whole, for the glass on the left side by side.
void Lightbox::askWholeBefore()
{
    if (!m_loupe || m_wholeBeforeBusy || m_files.isEmpty() || m_beforeOf.isEmpty())
        return;
    const QString file = currentFile(), key = m_beforeOf + "\nwhole";
    if (key == m_wholeBeforeOf || !m_beforeOf.startsWith(file + "\n"))
        return;
    m_wholeBeforeBusy = true;
    auto image = std::make_shared<QImage>();
    auto plain = std::make_shared<std::shared_ptr<CleanedLight>>(m_plainWholeOf == file ? m_plainWhole : nullptr);
    const Look look = m_beforeLook;
    const Brightness mode = cleanBrightness();
    m_loader->run(this, [=] {
        if (!*plain)
            *plain = std::make_shared<CleanedLight>(plainLight(file, mode));
        if (!(*plain)->isNull())
            *image = developed((*plain)->srgb, (*plain)->frame, (*plain)->gain, look);
    }, [=] {
        m_wholeBeforeBusy = false;
        if (currentFile() != file)
            return;
        m_plainWhole = *plain;
        m_plainWholeOf = file;
        m_wholeBefore = *image;
        m_wholeBeforeOf = key;
        update();
    });
}

// What the panel says of the shown file's cleaning when nothing else is saying it, and what its button is for.
void Lightbox::cleanState()
{
    const QString file = currentFile();
    const bool cleaned = m_cleaned && m_cleanOf == file, cleaning = m_cleanOf == file && cleaningNow();
    m_cleanButton->setEnabled(!cleaning);
    m_cleanButton->setText(cleaning ? tr("Cleaning...") : cleaned ? tr("Clean Again") : tr("Clean (C)"));
    if (!m_files.isEmpty() && m_files[m_index].type != FileType::Raw)
        m_cleanNote->setText(tr("You should really be shooting RAW... A JPEG is the camera's finished picture: there is less light here "
                                "to bring back, and cleaning is for RAW files."));
    else if (!cleaned && !cleaning && (m_cleanOf != file || m_cleanOf.isEmpty()))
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
    findFaces();
    if (m_rendering) {
        m_renderAgain = true;       // once this one is done: the sliders have moved on
        return;
    }
    m_rendering = true;
    const std::shared_ptr<SmallRaw> small = m_small;
    const Look look = shownLook();
    const QString file = m_smallOf;
    auto image = std::make_shared<QImage>();
    m_loader->run(this, [=] { *image = developed(small->srgb, small->frame, small->gain, look); }, [=] {
        m_rendering = false;
        if (file == currentFile()) {
            m_adjusted = *image;
            m_adjustedOf = file;
            m_fittedOf.clear();
            update();
            makeBefore();
            m_thumbSoon->start();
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
    case Qt::Key_G:
        if (m_gimp->isVisible())
            openInGimp();
        break;
    case Qt::Key_D:
        if (m_darktable->isVisible())
            openInDarktable();
        break;
    case Qt::Key_J: quickJpg(); break;
    case Qt::Key_C: clean(); break;
    case Qt::Key_A: adjust(!m_adjust->isChecked()); break;
    case Qt::Key_B: before(!m_beforeOn, event->modifiers() & Qt::ShiftModifier); break;       // (Shift: as the camera had it)
    case Qt::Key_S:
        if (m_panel->isVisible())
            compare(!m_compare);
        break;
    case Qt::Key_Z:
        if (event->modifiers() & Qt::ControlModifier)
            stepBack(event->modifiers() & Qt::ShiftModifier ? -1 : 1);      // undo, and with Shift redo
        else
            magnify(!m_loupe);
        break;
    case Qt::Key_Y:
        if (event->modifiers() & Qt::ControlModifier)
            stepBack(-1);
        break;
    case Qt::Key_Shift: update(); break;        // (the healed spots are ringed while it is held)
    case Qt::Key_L: clipping(!m_clipping); break;
    case Qt::Key_T:         // the thirds over the photo
        m_thirds = !m_thirds;
        update();
        break;
    case Qt::Key_H:         // the guide down the left: put away, or out again (and kept so)
        QSettings().setValue("show_guide", !QSettings().value("show_guide", true).toBool());
        arrange();
        m_fittedOf.clear();
        update();
        break;
    case Qt::Key_R:
        if (m_panel->isVisible())
            crop(!m_cropping);
        break;
    case Qt::Key_P:
    case Qt::Key_Return:
    case Qt::Key_Enter: play(); break;
    default: QWidget::keyPressEvent(event);
    }
}

// Where in the shown picture a place of the lightbox is. Under the magnifying glass it is the
// place the glass shows there, not the one it covers.
QPointF Lightbox::pictureShare(const QPoint &at, bool *onIt) const
{
    const QRect photo = photoRect();
    *onIt = photo.contains(at);
    QPointF share((at.x() - photo.left() + 0.5) / qMax(1, photo.width()), (at.y() - photo.top() + 0.5) / qMax(1, photo.height()));
    if (m_loupe && !m_whole.isNull() && (m_wholeOf == wholeKey() || m_wholeOf.startsWith(currentFile() + "\n"))) {
        const QPoint middle = m_pinned ? QPoint(photo.left() + int(m_pinAt.x() * photo.width()), photo.top() + int(m_pinAt.y() * photo.height())) : m_pointer;
        const int r = qBound(90, qMin(width(), height()) / 5, 220);
        const QPoint off = at - middle;
        if (photo.contains(middle) && off.x() * off.x() + off.y() * off.y() <= r * r) {
            const double each = devicePixelRatioF() / m_zoom;       // (of the whole picture's dots to one of the lightbox's)
            const QPointF centre((middle.x() - photo.left() + 0.5) / photo.width(), (middle.y() - photo.top() + 0.5) / photo.height());
            share = QPointF(centre.x() + off.x() * each / m_whole.width(), centre.y() + off.y() * each / m_whole.height());
            *onIt = share.x() >= 0 && share.x() <= 1 && share.y() >= 0 && share.y() <= 1;
        }
    }
    return share;
}

// How wide a dot of the lightbox is in the picture that is shown (as a share of its width): under the glass, less.
static double shareOfADot(const QRect &photo, bool underGlass, double each, int wholeWidth)
{
    return underGlass && wholeWidth > 0 ? each / wholeWidth : 1.0 / qMax(1, photo.width());
}

void Lightbox::healAt(const QPoint &at, double radius)
{
    bool onIt = false;
    const QPointF share = pictureShare(at, &onIt);
    if (!onIt || m_heal.size() >= 500)
        return;
    // (in the whole, uncropped picture: what is shown may be a part of it)
    const bool part = !m_cropping;
    const double across = part ? m_crop[2] - m_crop[0] : 1.0;
    const double tx = part ? m_crop[0] + share.x() * across : share.x(), ty = part ? m_crop[1] + share.y() * (m_crop[3] - m_crop[1]) : share.y();
    const QRect photo = photoRect();
    const QPointF plain((at.x() - photo.left() + 0.5) / qMax(1, photo.width()), (at.y() - photo.top() + 0.5) / qMax(1, photo.height()));
    const bool underGlass = qAbs(plain.x() - share.x()) > 1e-9 || qAbs(plain.y() - share.y()) > 1e-9;
    const double r = radius >= 3 ? radius * shareOfADot(photo, underGlass, devicePixelRatioF() / m_zoom, m_whole.width()) * across : 0.005 * turnedScale();
    // (kept where it is in the upright picture, before any turn or level: the healing is done there)
    const QPointF up = uprightOf(QPointF(tx, ty));
    m_heal.push_back(Look::Spot{up.x(), up.y(), qBound(0.0008, r / turnedScale(), 0.25)});
    lookChanged();
}

bool Lightbox::unhealAt(const QPoint &at)
{
    bool onIt = false;
    const QPointF share = pictureShare(at, &onIt);
    if (!onIt)
        return false;
    const bool part = !m_cropping;
    const double x = part ? m_crop[0] + share.x() * (m_crop[2] - m_crop[0]) : share.x(), y = part ? m_crop[1] + share.y() * (m_crop[3] - m_crop[1]) : share.y();
    // (across and down are not the same length: how far apart two places are is taken in widths)
    const QRect photo = photoRect();
    const double tall = photo.width() > 0 ? double(photo.height()) / photo.width() * (part ? (m_crop[2] - m_crop[0]) / (m_crop[3] - m_crop[1]) : 1.0) : 0.67;
    for (size_t i = m_heal.size(); i-- > 0;) {      // (the latest first: it is the one on top)
        const QPointF there = turnedOf(m_heal[i].x, m_heal[i].y);
        const double r = m_heal[i].r * turnedScale();
        const double dx = there.x() - x, dy = (there.y() - y) * tall;
        if (dx * dx + dy * dy <= r * r * 1.5) {
            m_heal.erase(m_heal.begin() + long(i));
            m_toaster->show(tr("The revived spot is taken off"), "info");
            lookChanged();
            return true;
        }
    }
    return false;
}

void Lightbox::keyReleaseEvent(QKeyEvent *event)
{
    if (event->key() == Qt::Key_Shift)
        update();       // (the healed spots were ringed while it was held)
    QWidget::keyReleaseEvent(event);
}

void Lightbox::contextMenuEvent(QContextMenuEvent *event)
{
    if (m_files.isEmpty())
        return;
    // While the sliders are out, a right click on the picture heals the spot under it, at the usual
    // size (a circle drawn with Shift heals one of another size). With Shift, on a healed spot: that
    // one is taken off. (Ctrl+Z takes the last one off too.)
    if (m_panel->isVisible() && showsAdjusted() && !m_beforeOn && !m_cropping) {
        bool onIt = false;
        pictureShare(event->pos(), &onIt);
        if (onIt) {
            if (event->modifiers() & Qt::ShiftModifier)
                unhealAt(event->pos());
            else
                healAt(event->pos(), 0);
            return;
        }
    }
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

QRect Lightbox::photoRect() const
{
    const QRect area = pictureArea();
    if (m_fitted.isNull())
        return area;
    const QSize size = m_fitted.size() / m_fitted.devicePixelRatio();
    return QRect(area.center() - QPoint(size.width() / 2, size.height() / 2), size);
}

// The Look what is on the screen is developed with: the sliders' while they are out (the
// whole photo while it is being cropped), the one kept with the file otherwise.
Look Lightbox::shownLook() const
{
    if (!m_panel->isVisible())
        return m_project ? m_project->look(currentFile()) : Look();
    Look look = slidersLook();
    if (m_cropping) {
        const double all[4] = {0, 0, 1, 1};
        std::copy(all, all + 4, look.crop);
    }
    return look;
}

void Lightbox::crop(bool on)
{
    m_cropping = on && m_panel->isVisible();
    m_cropButton->setChecked(m_cropping);
    m_cropShape->setVisible(m_cropping);
    m_levelRow->setVisible(m_cropping);
    m_cropDrag = NoDrag;
    setCursor(m_cropping ? Qt::CrossCursor : m_loupe ? Qt::CrossCursor : Qt::ArrowCursor);
    arrange();
    m_fittedOf.clear();
    render();           // (the whole photo while cropping; what is kept of it after)
    update();
}

// The shape the crop is held to, in the crop's own terms: its share of the photo's width over
// its share of the height. (The photo's own shape is 1; a square is the photo's height over its width.)
double Lightbox::cropShares(bool shift) const
{
    const QRect photo = photoRect();
    const double shape = photo.height() > 0 ? double(photo.width()) / photo.height() : 1.5;
    if (m_cropRatio < 0 || (m_cropRatio == 0 && shift))
        return 1.0;
    return m_cropRatio > 0 ? m_cropRatio / shape : 0.0;
}

void Lightbox::holdCropTo(double ratio)
{
    m_cropRatio = ratio;
    const double k = cropShares(false);
    if (k > 0) {
        // the largest of that shape inside what is kept now, about its middle
        double w = m_crop[2] - m_crop[0], h = m_crop[3] - m_crop[1];
        const double cx = 0.5 * (m_crop[0] + m_crop[2]), cy = 0.5 * (m_crop[1] + m_crop[3]);
        if (w / h > k)
            w = h * k;
        else
            h = w / k;
        const double kept[4] = {cx - w / 2, cy - h / 2, cx + w / 2, cy + h / 2};
        std::copy(kept, kept + 4, m_crop);
        lookChanged();
    }
    update();
}

// The crop as the mouse now has it: a new one drawn from where it was pressed, the old one
// moved, or one or two of its edges pulled, held to its shape if it is held to one.
void Lightbox::dragCrop(const QPointF &to, bool shift)
{
    const double least = 0.03, k = cropShares(shift);
    double x0 = m_cropWas[0], y0 = m_cropWas[1], x1 = m_cropWas[2], y1 = m_cropWas[3];
    if (m_cropDrag == MoveCrop) {
        const double dx = qBound(-x0, to.x() - m_cropStart.x(), 1 - x1), dy = qBound(-y0, to.y() - m_cropStart.y(), 1 - y1);
        const double moved[4] = {x0 + dx, y0 + dy, x1 + dx, y1 + dy};
        std::copy(moved, moved + 4, m_crop);
        return;
    }
    int edges = m_cropEdges;
    if (m_cropDrag == NewCrop) {
        x0 = x1 = m_cropStart.x();
        y0 = y1 = m_cropStart.y();
        edges = (to.x() < m_cropStart.x() ? Left : Right) | (to.y() < m_cropStart.y() ? Top : Bottom);
    }
    const double px = qBound(0.0, to.x(), 1.0), py = qBound(0.0, to.y(), 1.0);
    if (edges & Left)
        x0 = qMin(px, x1 - least);
    if (edges & Right)
        x1 = qMax(px, x0 + least);
    if (edges & Top)
        y0 = qMin(py, y1 - least);
    if (edges & Bottom)
        y1 = qMax(py, y0 + least);
    if (k > 0) {
        double w = x1 - x0, h = y1 - y0;
        const bool across = edges & (Left | Right), down = edges & (Top | Bottom);
        if (across && down) {       // a corner: the one opposite stays where it is
            w = qMax(w, h * k);
            const double roomAcross = (edges & Left) ? x1 : 1 - x0, roomDown = (edges & Top) ? y1 : 1 - y0;
            w = qMin(w, qMin(roomAcross, roomDown * k));
            h = w / k;
            if (edges & Left)
                x0 = x1 - w;
            else
                x1 = x0 + w;
            if (edges & Top)
                y0 = y1 - h;
            else
                y1 = y0 + h;
        } else if (across) {        // a side: it grows and shrinks about its middle the other way
            const double cy = 0.5 * (m_cropWas[1] + m_cropWas[3]);
            h = qMin(w / k, 2 * qMin(cy, 1 - cy));
            w = h * k;
            if (edges & Left)
                x0 = x1 - w;
            else
                x1 = x0 + w;
            y0 = cy - h / 2;
            y1 = cy + h / 2;
        } else if (down) {
            const double cx = 0.5 * (m_cropWas[0] + m_cropWas[2]);
            w = qMin(h * k, 2 * qMin(cx, 1 - cx));
            h = w / k;
            if (edges & Top)
                y0 = y1 - h;
            else
                y1 = y0 + h;
            x0 = cx - w / 2;
            x1 = cx + w / 2;
        }
    }
    const double pulled[4] = {x0, y0, x1, y1};
    std::copy(pulled, pulled + 4, m_crop);
}

void Lightbox::mouseReleaseEvent(QMouseEvent *event)
{
    if (event->button() == Qt::LeftButton && m_healDrawing) {
        m_healDrawing = false;
        const QPoint across = m_healTo - m_healFrom;
        healAt(m_healFrom, std::sqrt(double(across.x() * across.x() + across.y() * across.y())));
        update();
        return;
    }
    if (event->button() != Qt::LeftButton || !m_cropping || m_cropDrag == NoDrag)
        return;
    if (m_cropDrag == NewCrop && !m_cropMoved) {        // a click beside what is kept, without a drag: all of it again
        const double all[4] = {0, 0, 1, 1};
        std::copy(all, all + 4, m_crop);
    }
    m_cropDrag = NoDrag;
    lookChanged();
    update();
}

void Lightbox::mousePressEvent(QMouseEvent *event)
{
    if (event->button() != Qt::LeftButton)
        return;
    // A click beside the photo puts the lightbox away.
    const QRect photo = photoRect();
    const bool video = !m_files.isEmpty() && m_files[m_index].type == FileType::Video;
    const QPointF share((event->pos().x() - photo.left()) / double(qMax(1, photo.width())), (event->pos().y() - photo.top()) / double(qMax(1, photo.height())));
    // Shift and a click (or a circle drawn round it): the spot there is healed.
    if ((event->modifiers() & Qt::ShiftModifier) && m_panel->isVisible() && showsAdjusted() && !m_beforeOn && !m_cropping && !video) {
        bool onIt = false;
        pictureShare(event->pos(), &onIt);
        if (onIt) {
            m_healDrawing = true;
            m_healFrom = m_healTo = event->pos();
            update();
            return;
        }
    }
    if (m_cropping && showsAdjusted() && photo.adjusted(-12, -12, 12, 12).contains(event->pos())) {
        // What of the crop is under the mouse: an edge or a corner (pulled), its inside (moved), or the rest of the photo (a new one).
        const QRectF kept(photo.left() + m_crop[0] * photo.width(), photo.top() + m_crop[1] * photo.height(),
                          (m_crop[2] - m_crop[0]) * photo.width(), (m_crop[3] - m_crop[1]) * photo.height());
        const QPointF at = event->pos();
        const double reach = 10;
        const bool beside = at.x() > kept.left() - reach && at.x() < kept.right() + reach && at.y() > kept.top() - reach && at.y() < kept.bottom() + reach;
        int edges = 0;
        if (beside) {
            edges |= qAbs(at.x() - kept.left()) <= reach ? Left : qAbs(at.x() - kept.right()) <= reach ? Right : 0;
            edges |= qAbs(at.y() - kept.top()) <= reach ? Top : qAbs(at.y() - kept.bottom()) <= reach ? Bottom : 0;
        }
        Look now;
        std::copy(m_crop, m_crop + 4, now.crop);
        m_cropDrag = edges ? ResizeCrop : (kept.contains(at) && now.isCropped()) ? MoveCrop : NewCrop;
        m_cropEdges = edges;
        m_cropStart = QPointF(qBound(0.0, share.x(), 1.0), qBound(0.0, share.y(), 1.0));
        std::copy(m_crop, m_crop + 4, m_cropWas);
        m_cropMoved = false;
        update();
        return;
    }
    if (m_panel->isVisible() && showsAdjusted() && !m_loupe && !m_cropping && !video && !(event->modifiers() & Qt::ShiftModifier) && photo.contains(event->pos())) {
        pickSpot(spotUnder(event->pos()));
        return;
    }
    if (m_loupe && !video && m_compare && m_panel->isVisible() && !m_beforeOn && !m_pinned && beforeRect().contains(event->pos()) && !m_fittedBefore.isNull()) {
        const QRect left = beforeRect();
        m_pinned = true;
        m_pinAt = QPointF((event->pos().x() - left.left() + 0.5) / left.width(), (event->pos().y() - left.top() + 0.5) / left.height());
        update();
        return;
    }
    if (m_loupe && !video && (photo.contains(event->pos()) || m_pinned)) {
        // The magnifying glass stays where it is clicked, for the sliders to be moved under it; a click again lets it go.
        m_pinned = !m_pinned && photo.contains(event->pos());
        m_pinAt = share;
        update();
        return;
    }
    // (not while the sliders are out: a click that missed a slider or the crop would throw the work away. The X, or Esc, then.)
    if (!photo.contains(event->pos()) && event->pos().y() < m_name->y() - 8 && !m_panel->isVisible())
        shut();
    else if (photo.contains(event->pos()) && !m_files.isEmpty() && m_files[m_index].type == FileType::Video)
        play();         // a click on a video's still plays it
}

void Lightbox::clipping(bool on)
{
    m_clipping = on;
    m_clip->setChecked(on);
    m_fittedOf.clear();         // (what is clipped is found when the picture is fitted)
    update();
}

// ---- the magnifying glass -----------------------------------------------------------------

void Lightbox::magnify(bool on)
{
    const bool can = !m_files.isEmpty() && m_files[m_index].canThumbnail && m_files[m_index].type != FileType::Video;
    m_loupe = on && can;
    m_magnify->setChecked(m_loupe);
    setCursor(m_loupe ? Qt::CrossCursor : Qt::ArrowCursor);
    m_pinned = false;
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
    if ((f.type != FileType::Raw && f.type != FileType::Image) || f.isExport)
        return f.filepath;
    const bool asItWas = m_beforeOn && showsAdjusted(), cleaned = !asItWas && m_cleaned && m_cleanOf == f.filepath;
    const Look look = asItWas ? m_beforeLook : shownLook();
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
    if ((f.type != FileType::Raw && f.type != FileType::Image) || f.isExport) {
        work = [=] { *image = loadImage(file, 0); };
    } else {
        const bool asItWas = m_beforeOn && showsAdjusted();
        const std::shared_ptr<CleanedLight> cleaned = !asItWas && m_cleaned && m_cleanOf == file ? m_cleaned : nullptr;
        const Look look = asItWas ? m_beforeLook : shownLook();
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
    if (m_healDrawing) {
        m_healTo = m_pointer;
        update();
    }
    if (m_cropping && m_cropDrag != NoDrag) {
        const QRect photo = photoRect();
        const QPointF to((m_pointer.x() - photo.left()) / double(qMax(1, photo.width())), (m_pointer.y() - photo.top()) / double(qMax(1, photo.height())));
        if (m_cropMoved || qAbs(to.x() - m_cropStart.x()) * photo.width() > 3 || qAbs(to.y() - m_cropStart.y()) * photo.height() > 3) {
            m_cropMoved = true;
            dragCrop(to, event->modifiers() & Qt::ShiftModifier);
        }
        update();
    }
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
    for (QPushButton *heading : m_headings) {
        if (heading)
            heading->setStyleSheet("QPushButton { color: " + s.accent + "; font-weight: bold; padding: 6px 0 0 0; background: transparent; border: none; text-align: left; min-width: 0; }");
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
    for (QSlider *slider : m_mixSliders) {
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
    const QRect full = fullPictureArea();
    if (!m_compare || !m_panel->isVisible() || m_beforeOn)
        return full;
    const int half = (full.width() - 12) / 2;
    return QRect(full.left() + half + 12, full.top(), full.width() - half - 12, full.height());       // (side by side: the edit on the right)
}

QRect Lightbox::compareArea() const
{
    const QRect full = fullPictureArea();
    return QRect(full.left(), full.top(), (full.width() - 12) / 2, full.height());
}

QRect Lightbox::beforeRect() const
{
    const QRect area = compareArea();
    if (m_fittedBefore.isNull())
        return area;
    const QSize size = m_fittedBefore.size() / m_fittedBefore.devicePixelRatio();
    return QRect(area.center() - QPoint(size.width() / 2, size.height() / 2), size);
}

QRect Lightbox::fullPictureArea() const
{
    // (while adjusting, the guide down the left and the sliders down the right take their room)
    // (in a window too narrow for the guide, the side-by-side box sits over the corner instead: the photo keeps its room)
    const int left = m_panel->isVisible() && m_guide->isVisible() ? 70 + 240 + 12 : 70;
    const bool docked = m_panel->isVisible() && !m_panelWindow;
    return QRect(left, 16, width() - left - 70 - (docked ? kPanelWidth + 30 : 0), qMax(50, m_name->y() - 28));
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
    // (the meter is the first thing to go where the window is too short for the whole panel; then it scrolls)
    m_histogram->setVisible(true);
    const int tall = qMax(100, infoY - 80);
    if (m_panelInner->sizeHint().height() > tall)
        m_histogram->setVisible(false);
    if (!m_panelWindow) {
        // (when it has to scroll, its scroll bar is given room of its own: it took it from the rows, which then ran off its edge)
        m_panelInner->layout()->activate();
        const int bar = m_panelInner->sizeHint().height() + 2 > tall ? 18 : 0;
        m_panel->setGeometry(w - 70 - kPanelWidth - bar, 64, kPanelWidth + bar, qMin(m_panelInner->sizeHint().height() + 2, tall));
    }
    // the guide: while adjusting, in a window wide enough to give it room
    m_compareBox->setVisible(m_panel->isVisible() && m_spotAt >= 0);       // (the spotlight's sliders, when a face is picked)
    if (m_compareBox->isVisible()) {
        m_compareBox->setFixedWidth(240);
        m_compareBox->adjustSize();
        m_compareBox->move(70, 64);
        m_compareBox->raise();
    }
    const bool guide = m_panel->isVisible() && w >= 1300 && QSettings().value("show_guide", true).toBool();      // (a narrower one gives the photo the room)
    m_guide->setVisible(guide);
    if (guide) {
        m_guide->setStyleSheet(QStringLiteral("QLabel#guide { color: #C8C8C8; font-size: 11px; background: rgba(20, 20, 30, 200); "
                                              "border: 1px solid #404050; border-radius: 6px; padding: 8px; }"));
        m_guide->setFixedWidth(240);
        m_guide->adjustSize();
        m_guide->move(70, 64 + (m_compareBox->isVisible() ? m_compareBox->height() + 10 : 0));
        m_guide->raise();
    }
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
    const bool asItWas = m_beforeOn && showsAdjusted() && m_beforeOf.startsWith(f.filepath + "\n") && !m_beforeImage.isNull();
    // Side by side: the photo as it was in the left half, as it is made for it.
    const bool sideBySide = m_compare && m_panel->isVisible() && !m_beforeOn && showsAdjusted() && !video;
    QRect beforeAt;
    if (sideBySide) {
        const QRect left = compareArea();
        const qreal ratio = devicePixelRatioF();
        if (m_beforeOf.startsWith(f.filepath + "\n") && !m_beforeImage.isNull()) {
            if (m_fittedBeforeOf != m_beforeOf || m_fittedBeforeIn != left.size() || m_fittedBefore.isNull()) {
                const QSize target = m_beforeImage.size().scaled(left.size() * ratio, Qt::KeepAspectRatio);
                m_fittedBefore = QPixmap::fromImage(target.width() < m_beforeImage.width() ? m_beforeImage.scaled(target, Qt::KeepAspectRatio, Qt::SmoothTransformation) : m_beforeImage);
                m_fittedBefore.setDevicePixelRatio(ratio);
                m_fittedBeforeOf = m_beforeOf;
                m_fittedBeforeIn = left.size();
            }
            beforeAt = beforeRect();
            p.drawPixmap(beforeAt.topLeft(), m_fittedBefore);
        } else {
            p.drawText(left, Qt::AlignCenter, tr("Loading..."));
        }
        QFont tag = font();
        tag.setPixelSize(13);
        tag.setBold(true);
        p.setFont(tag);
        const QRect where = beforeAt.isNull() ? left : beforeAt;
        const QString text = m_matchLight ? tr("BEFORE (as bright)") : tr("BEFORE");
        const QRect box(where.left() + 10, where.top() + 10, p.fontMetrics().horizontalAdvance(text) + 16, 24);
        p.fillRect(box, QColor(0, 0, 0, 190));
        p.setPen(QColor(scheme().mark));
        p.drawText(box, Qt::AlignCenter, text);
        p.setPen(QColor(colour::silver));
    }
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
    const QString shown = f.filepath + (asItWas ? QStringLiteral("\nbefore\n") + m_beforeOf : QString());
    if (m_fittedOf != shown || m_fittedIn != area.size() || m_fitted.isNull()) {
        const QSize target = it->size().scaled(area.size() * dpr, Qt::KeepAspectRatio);
        const QImage fitted = target.width() < it->width() ? it->scaled(target, Qt::KeepAspectRatio, Qt::SmoothTransformation) : *it;
        m_fitted = QPixmap::fromImage(fitted);
        m_fitted.setDevicePixelRatio(dpr);
        m_fittedOf = shown;
        m_fittedIn = area.size();
        if (!video && m_panel->isVisible())
            m_histogram->setPicture(fitted);
        m_clipped = QPixmap();
        if (m_clipping && !video) {
            const QImage rgb = fitted.convertToFormat(QImage::Format_RGB32);
            QImage over(rgb.size(), QImage::Format_ARGB32_Premultiplied);
            over.fill(Qt::transparent);
            bool any = false;
            for (int y = 0; y < rgb.height(); ++y) {
                const QRgb *from = reinterpret_cast<const QRgb *>(rgb.constScanLine(y));
                QRgb *to = reinterpret_cast<QRgb *>(over.scanLine(y));
                for (int x = 0; x < rgb.width(); ++x) {
                    if (clippedOver(from[x])) {
                        to[x] = qRgba(255, 30, 30, 255);
                        any = true;
                    } else if (clippedUnder(from[x])) {
                        to[x] = qRgba(40, 110, 255, 255);
                        any = true;
                    }
                }
            }
            if (any) {
                m_clipped = QPixmap::fromImage(over);
                m_clipped.setDevicePixelRatio(dpr);
            }
        }
    }
    const QSize size = m_fitted.size() / dpr;
    const QRect at(area.center() - QPoint(size.width() / 2, size.height() / 2), size);
    p.drawPixmap(at.topLeft(), m_fitted);
    if (m_clipping && !m_clipped.isNull())
        p.drawPixmap(at.topLeft(), m_clipped);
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
    // While cropping: the part that is kept (or the one being drawn), the rest dimmed.
    if (m_cropping && showsAdjusted() && !video) {
        const double x0 = m_crop[0], y0 = m_crop[1], x1 = m_crop[2], y1 = m_crop[3];
        const QRect kept(at.left() + int(x0 * at.width()), at.top() + int(y0 * at.height()), int((x1 - x0) * at.width()), int((y1 - y0) * at.height()));
        QRegion rest(at);
        rest -= kept;
        p.save();
        p.setClipRegion(rest);
        p.fillRect(at, QColor(0, 0, 0, 150));
        p.restore();
        p.setPen(QPen(QColor(scheme().accent), 2));
        p.setBrush(Qt::NoBrush);
        p.drawRect(kept.adjusted(0, 0, -1, -1));
        // (the thirds, over what is kept)
        p.setPen(QPen(QColor(255, 255, 255, 110), 1));
        for (int k = 1; k <= 2; ++k) {
            p.drawLine(QPointF(kept.left() + kept.width() * k / 3.0, kept.top()), QPointF(kept.left() + kept.width() * k / 3.0, kept.bottom()));
            p.drawLine(QPointF(kept.left(), kept.top() + kept.height() * k / 3.0), QPointF(kept.right(), kept.top() + kept.height() * k / 3.0));
        }
        // (what can be pulled: the corners and the middles of the sides)
        p.setBrush(QColor(scheme().accent));
        p.setPen(QPen(QColor(scheme().ground), 1));
        for (int i = 0; i < 3; ++i) {
            for (int j = 0; j < 3; ++j) {
                if (i == 1 && j == 1)
                    continue;
                p.drawRect(QRect(kept.left() + i * (kept.width() - 1) / 2 - 4, kept.top() + j * (kept.height() - 1) / 2 - 4, 8, 8));
            }
        }
    }
    QPoint glassAt = m_pinned ? QPoint(at.left() + int(m_pinAt.x() * at.width()), at.top() + int(m_pinAt.y() * at.height())) : m_pointer;
    if (sideBySide && !m_pinned && beforeAt.contains(m_pointer))        // (over the photo as it was: the same place of the edit)
        glassAt = QPoint(at.left() + int((m_pointer.x() - beforeAt.left() + 0.5) / beforeAt.width() * at.width()),
                         at.top() + int((m_pointer.y() - beforeAt.top() + 0.5) / beforeAt.height() * at.height()));
    // One glass: about `centre` on the photo at `photo`, from `whole` if it is here (else `fitted`, made larger).
    const auto drawGlass = [&](const QPoint &centre, const QRect &photo, const QImage &whole, bool haveWhole, const QPixmap &fitted, const QString &said) {
        const int r = qBound(90, qMin(width(), height()) / 5, 220);
        const QRect glass(centre - QPoint(r, r), QSize(2 * r, 2 * r));
        const double u = (centre.x() - photo.left() + 0.5) / photo.width(), v = (centre.y() - photo.top() + 0.5) / photo.height();
        QPainterPath round;
        round.addEllipse(glass);
        p.save();
        p.setRenderHint(QPainter::Antialiasing);
        p.setClipPath(round);
        p.fillRect(glass, Qt::black);
        if (haveWhole) {
            // (so many of the picture's places across the glass: one to m_zoom of the screen's own dots)
            const double across = 2.0 * r * dpr / m_zoom;
            const QRectF from(u * whole.width() - across / 2, v * whole.height() - across / 2, across, across);
            p.setRenderHint(QPainter::SmoothPixmapTransform, false);
            p.drawImage(QRectF(glass), whole, from);
        } else if (!fitted.isNull()) {
            const double across = 2.0 * r * dpr / (2.0 * m_zoom);
            const QRectF from(u * fitted.width() - across / 2, v * fitted.height() - across / 2, across, across);
            p.setRenderHint(QPainter::SmoothPixmapTransform, true);
            p.drawPixmap(QRectF(glass), fitted, from);
        }
        p.setClipping(false);
        p.setPen(QPen(QColor(scheme().accent), 2));
        p.setBrush(Qt::NoBrush);
        p.drawEllipse(glass);
        QFont tag = font();
        tag.setPixelSize(12);
        tag.setBold(true);
        p.setFont(tag);
        const QRect box(glass.center().x() - (p.fontMetrics().horizontalAdvance(said) + 14) / 2, glass.bottom() + 6, p.fontMetrics().horizontalAdvance(said) + 14, 20);
        p.fillRect(box, QColor(0, 0, 0, 200));
        p.setPen(QColor(scheme().mark));
        p.drawText(box, Qt::AlignCenter, said);
        p.restore();
    };
    if (m_loupe && !video && !m_cropping && at.contains(glassAt)) {
        askWhole();
        // (while the whole picture is being made again after a change, the one from before the change
        // goes on being shown: the glass does not fall back to the soft picture and jump)
        const bool whole = !m_whole.isNull() && (m_wholeOf == wholeKey() || m_wholeOf.startsWith(f.filepath + "\n"));
        const QString text = whole ? QStringLiteral("%1%").arg(100 * m_zoom) + (m_pinned ? tr("  (held: click to let go)") : QString()) : m_wholeOf == wholeKey() ? tr("no larger") : tr("reading the whole picture...");
        drawGlass(glassAt, at, m_whole, whole, m_fitted, text);
        // Side by side: a second glass, on the same place of the photo as it was.
        if (sideBySide && !beforeAt.isNull()) {
            askWholeBefore();
            const QPoint there(beforeAt.left() + int((glassAt.x() - at.left() + 0.5) / at.width() * beforeAt.width()),
                               beforeAt.top() + int((glassAt.y() - at.top() + 0.5) / at.height() * beforeAt.height()));
            const bool wholeBefore = !m_wholeBefore.isNull() && m_wholeBeforeOf.startsWith(f.filepath + "\n");
            drawGlass(there, beforeAt, m_wholeBefore, wholeBefore, m_fittedBefore, wholeBefore ? tr("before") : tr("reading the whole picture..."));
        }
    }
    // The thirds over the photo (T), while adjusting
    if (m_thirds && m_panel->isVisible() && showsAdjusted() && !video && !m_cropping) {
        p.save();
        p.setPen(QPen(QColor(0, 0, 0, 90), 3));
        for (int pass = 0; pass < 2; ++pass) {
            for (int k = 1; k <= 2; ++k) {
                p.drawLine(QPointF(at.left() + at.width() * k / 3.0, at.top()), QPointF(at.left() + at.width() * k / 3.0, at.bottom()));
                p.drawLine(QPointF(at.left(), at.top() + at.height() * k / 3.0), QPointF(at.right(), at.top() + at.height() * k / 3.0));
            }
            p.setPen(QPen(QColor(255, 255, 255, 150), 1));
        }
        p.restore();
    }
    // Spotlights: the face under the pointer ringed thinly, the one picked more; while the glass is not out.
    if (m_panel->isVisible() && showsAdjusted() && !video && !m_cropping && !m_beforeOn && !m_loupe) {
        const int under = spotUnder(m_pointer);
        p.save();
        p.setRenderHint(QPainter::Antialiasing);
        p.setBrush(Qt::NoBrush);
        for (int i = 0; i < int(m_spots.size()); ++i) {
            if (i != under && i != m_spotAt)
                continue;
            const QRectF r = spotRect(m_spots[size_t(i)]);
            const QRectF oval(r.center() - QPointF(0.62 * r.width(), 0.8 * r.height()), QSizeF(1.24 * r.width(), 1.6 * r.height()));
            p.setPen(QPen(QColor(0, 0, 0, 160), i == m_spotAt ? 4 : 3));
            p.drawEllipse(oval);
            p.setPen(QPen(QColor(scheme().accent), i == m_spotAt ? 2 : 1, i == m_spotAt ? Qt::SolidLine : Qt::DashLine));
            p.drawEllipse(oval);
        }
        p.restore();
    }
    // The healed spots (while Shift is held), and the circle being drawn round one: over everything, the glass too.
    if (m_panel->isVisible() && showsAdjusted() && !video && !m_cropping && (m_healDrawing || (QGuiApplication::keyboardModifiers() & Qt::ShiftModifier))) {
        p.save();
        p.setRenderHint(QPainter::Antialiasing);
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(QColor(scheme().accent), 1));
        const double x0 = m_crop[0], y0 = m_crop[1], wide = qMax(1e-6, m_crop[2] - m_crop[0]), tall = qMax(1e-6, m_crop[3] - m_crop[1]);
        // (where the glass is out over the picture, a spot under it is ringed as the glass shows it: there, and that large)
        const bool glassOut = m_loupe && !m_whole.isNull() && at.contains(glassAt) && (m_wholeOf == wholeKey() || m_wholeOf.startsWith(f.filepath + "\n"));
        const int glassR = qBound(90, qMin(width(), height()) / 5, 220);
        const double each = devicePixelRatioF() / m_zoom;      // (of the whole picture's dots to one of the lightbox's)
        const QPointF glassShare((glassAt.x() - at.left() + 0.5) / at.width(), (glassAt.y() - at.top() + 0.5) / at.height());
        for (const Look::Spot &spot : m_heal) {
            const QPointF place = turnedOf(spot.x, spot.y);
            const QPointF share((place.x() - x0) / wide, (place.y() - y0) / tall);
            QPointF c(at.left() + share.x() * at.width(), at.top() + share.y() * at.height());
            double r = qMax(3.0, spot.r * turnedScale() / wide * at.width());
            if (glassOut) {
                const QPointF inGlass(glassAt.x() + (share.x() - glassShare.x()) * m_whole.width() / each,
                                      glassAt.y() + (share.y() - glassShare.y()) * m_whole.height() / each);
                const QPointF off = inGlass - QPointF(glassAt);
                if (off.x() * off.x() + off.y() * off.y() <= double(glassR) * glassR) {
                    c = inGlass;
                    r = qMax(3.0, spot.r * turnedScale() / wide * m_whole.width() / each);
                } else if (std::hypot(c.x() - glassAt.x(), c.y() - glassAt.y()) <= glassR) {
                    continue;       // (hidden by the glass, but not among what it shows: not drawn over it)
                }
            }
            if (at.contains(c.toPoint()))
                p.drawEllipse(c, r, r);
        }
        if (m_healDrawing) {
            const QPoint across = m_healTo - m_healFrom;
            const double r = std::sqrt(double(across.x() * across.x() + across.y() * across.y()));
            if (r >= 3) {
                // a pentagram in its circle, point down: what is in the circle is healed
                QPainterPath star;
                for (int i = 0; i <= 5; ++i) {
                    const double angle = M_PI / 2 + i * 4 * M_PI / 5;     // (every second point of five: the star's lines)
                    const QPointF at(m_healFrom.x() + r * std::cos(angle), m_healFrom.y() + r * std::sin(angle));
                    if (i == 0)
                        star.moveTo(at);
                    else
                        star.lineTo(at);
                }
                star.addEllipse(QPointF(m_healFrom), r, r);
                p.setPen(QPen(QColor(0, 0, 0, 200), 4));       // (dark under light: it shows on any picture)
                p.drawPath(star);
                p.setPen(QPen(QColor(scheme().mark), 2));
                p.drawPath(star);
            }
        }
        p.restore();
    }
}

}  // namespace bb
