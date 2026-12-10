#include "raw.h"

#include "images.h"

#include <QDateTime>
#include <QFile>

#include <libraw/libraw.h>

#include <cmath>
#include <cstring>
#include <memory>

namespace bb {

struct RawFile::Private {
    QFile file;
    uchar *bytes = nullptr;
    std::unique_ptr<LibRaw> raw;            // (large: not for the stack)
    RawFrame frame;
    QString error;
    int flip = 0;                           // which way up, as LibRaw says it

    bool put(const Grid *mosaic);
    bool develop();
};

RawFile::RawFile(const QString &path) : d(new Private)
{
    // The file is handed over as bytes, not by name: a name with letters outside
    // the system's own set then needs nothing of LibRaw on any platform.
    d->file.setFileName(path);
    if (!d->file.open(QIODevice::ReadOnly)) {
        d->error = QStringLiteral("The file could not be opened");
        return;
    }
    const qint64 size = d->file.size();
    d->bytes = size > 0 ? d->file.map(0, size) : nullptr;
    if (!d->bytes) {
        d->error = QStringLiteral("The file could not be read");
        return;
    }
    std::unique_ptr<LibRaw> raw(new LibRaw);
    int rc = raw->open_buffer(d->bytes, size_t(size));
    if (rc == LIBRAW_SUCCESS)
        rc = raw->unpack();
    if (rc != LIBRAW_SUCCESS) {
        d->error = QString::fromLatin1(libraw_strerror(rc));
        return;
    }

    const libraw_image_sizes_t &s = raw->imgdata.sizes;
    const libraw_colordata_t &c = raw->imgdata.color;
    const ushort *readings = raw->imgdata.rawdata.raw_image;
    // filters: the pattern, two bits a photosite, for a Bayer sensor; a small number or none for any other kind.
    if (!readings || raw->imgdata.idata.filters < 1000 || raw->imgdata.idata.colors != 3 || s.width < 2 || s.height < 2) {
        d->error = QStringLiteral("Not a Bayer sensor's RAW file");
        return;
    }

    RawFrame &f = d->frame;
    f.width = s.width;
    f.height = s.height;
    f.mosaic.resize(f.width * f.height);
    const int perRow = s.raw_pitch ? int(s.raw_pitch / sizeof(ushort)) : s.raw_width;
    for (int row = 0; row < f.height; ++row)
        std::memcpy(f.mosaic.data() + row * f.width, readings + (row + s.top_margin) * perRow + s.left_margin, f.width * sizeof(quint16));
    for (int row = 0; row < 2; ++row) {
        for (int column = 0; column < 2; ++column) {
            const int which = raw->COLOR(row, column);      // 0 red, 1 green, 2 blue, 3 the other green
            f.colour[row][column] = which == 3 ? 1 : which;
            // Black is said in up to three parts: one for all, one a colour, one a place in a repeating block.
            float black = float(c.black) + float(c.cblack[which]);
            if (c.cblack[4] && c.cblack[5])
                black += float(c.cblack[6 + (row % c.cblack[4]) * c.cblack[5] + column % c.cblack[5]]);
            f.black[row][column] = black;
        }
    }
    f.white = float(c.maximum);
    const float *multipliers = c.cam_mul[1] > 0 ? c.cam_mul : c.pre_mul;
    for (int i = 0; i < 3; ++i)
        f.whiteBalance[i] = multipliers[1] > 0 ? multipliers[i] / multipliers[1] : 1.0f;
    // The colours: LibRaw's own table has them for the cameras it knows by name. A DNG
    // says them itself, perhaps for two lights: daylight's (D65, 21) if it is one of them.
    const float (*matrix)[3] = c.cam_xyz;
    if (matrix[0][0] == 0 && matrix[1][1] == 0) {
        const int daylight = c.dng_color[1].illuminant == 21 && c.dng_color[1].colormatrix[1][1] != 0 ? 1 : 0;
        matrix = c.dng_color[daylight].colormatrix;
    }
    for (int i = 0; i < 3; ++i) {
        for (int j = 0; j < 3; ++j)
            f.camXyz[i][j] = matrix[i][j];
    }
    f.iso = raw->imgdata.other.iso_speed;
    d->flip = s.flip;
    f.turn = s.flip == 3 ? 180 : s.flip == 5 ? 270 : s.flip == 6 ? 90 : 0;
    f.make = QString::fromLatin1(raw->imgdata.idata.make);
    f.model = QString::fromLatin1(raw->imgdata.idata.model);
    d->raw = std::move(raw);
}

RawFile::~RawFile()
{
    if (d->raw)
        d->raw->recycle();
    if (d->bytes)
        d->file.unmap(d->bytes);
}

bool RawFile::isOpen() const { return d->raw != nullptr; }
QString RawFile::error() const { return d->error; }
const RawFrame &RawFile::frame() const { return d->frame; }

// The readings LibRaw is to develop: a mosaic's (with black put back), or the file's own again.
bool RawFile::Private::put(const Grid *mosaic)
{
    if (!raw) {
        error = QStringLiteral("The file is not open");
        return false;
    }
    if (mosaic && (mosaic->w != frame.width || mosaic->h != frame.height)) {
        error = QStringLiteral("A mosaic of another size than the file's");
        return false;
    }
    const libraw_image_sizes_t &s = raw->imgdata.sizes;
    ushort *readings = raw->imgdata.rawdata.raw_image;
    const int perRow = s.raw_pitch ? int(s.raw_pitch / sizeof(ushort)) : s.raw_width;
    for (int row = 0; row < frame.height; ++row) {
        ushort *dst = readings + (row + s.top_margin) * perRow + s.left_margin;
        if (!mosaic) {
            std::memcpy(dst, frame.mosaic.constData() + row * frame.width, frame.width * sizeof(quint16));
            continue;
        }
        const float *src = mosaic->row(row);
        for (int column = 0; column < frame.width; ++column)
            dst[column] = ushort(qBound(0.0f, std::nearbyint(src[column] + frame.black[row & 1][column & 1]), 65535.0f));
    }
    return true;
}

bool RawFile::Private::develop()
{
    const int rc = raw->dcraw_process();
    if (rc != LIBRAW_SUCCESS)
        error = QString::fromLatin1(libraw_strerror(rc));
    return rc == LIBRAW_SUCCESS;
}

bool RawFile::linear(const Grid *mosaic, Grid rgb[3], bool half)
{
    if (!d->put(mosaic))
        return false;
    libraw_output_params_t &p = d->raw->imgdata.params;
    p.use_camera_wb = 1;
    p.no_auto_bright = 1;
    p.output_bps = 16;
    p.output_color = 0;             // the camera's own colours
    p.gamm[0] = p.gamm[1] = 1;      // no curve
    p.user_flip = 0;                // as the sensor has it
    p.adjust_maximum_thr = 0;       // full is what the file says is full, whatever is in the picture
    p.half_size = half ? 1 : 0;
    if (!d->develop())
        return false;
    int rc = 0;
    libraw_processed_image_t *made = d->raw->dcraw_make_mem_image(&rc);
    if (!made || made->type != LIBRAW_IMAGE_BITMAP || made->colors != 3 || made->bits != 16) {
        d->error = made ? QStringLiteral("Not the kind of picture that was asked for") : QString::fromLatin1(libraw_strerror(rc));
        if (made)
            LibRaw::dcraw_clear_mem(made);
        return false;
    }
    const int w = made->width, h = made->height;
    const ushort *data = reinterpret_cast<const ushort *>(made->data);
    for (int c = 0; c < 3; ++c)
        rgb[c] = Grid(w, h);
    shareOut(h, [&](int from, int to) {
        for (int y = from; y < to; ++y) {
            const ushort *src = data + size_t(y) * w * 3;
            for (int x = 0; x < w; ++x) {
                for (int c = 0; c < 3; ++c)
                    rgb[c].at(y, x) = float(src[3 * x + c]) / 65535.0f;
            }
        }
    });
    LibRaw::dcraw_clear_mem(made);
    return true;
}

QImage RawFile::picture(const Grid *mosaic)
{
    if (!d->put(mosaic))
        return QImage();
    libraw_output_params_t &p = d->raw->imgdata.params;
    p.use_camera_wb = 1;
    p.no_auto_bright = 0;
    p.output_bps = 8;
    p.output_color = 1;             // sRGB
    p.gamm[0] = 0.45;               // LibRaw's own curve
    p.gamm[1] = 4.5;
    p.user_flip = d->flip;          // upright
    p.adjust_maximum_thr = 0;
    p.half_size = 0;
    if (!d->develop())
        return QImage();
    int rc = 0;
    libraw_processed_image_t *made = d->raw->dcraw_make_mem_image(&rc);
    if (!made || made->type != LIBRAW_IMAGE_BITMAP || made->colors != 3 || made->bits != 8) {
        d->error = made ? QStringLiteral("Not the kind of picture that was asked for") : QString::fromLatin1(libraw_strerror(rc));
        if (made)
            LibRaw::dcraw_clear_mem(made);
        return QImage();
    }
    const QImage image = QImage(made->data, made->width, made->height, made->width * 3, QImage::Format_RGB888).copy();
    LibRaw::dcraw_clear_mem(made);
    return image;
}

float rawIso(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return 0;
    const qint64 size = file.size();
    uchar *bytes = size > 0 ? file.map(0, size) : nullptr;
    if (!bytes)
        return 0;
    float iso = 0;
    {
        std::unique_ptr<LibRaw> raw(new LibRaw);        // (it is a large thing: not for a thread's stack)
        if (raw->open_buffer(bytes, size_t(size)) == LIBRAW_SUCCESS)
            iso = raw->imgdata.other.iso_speed;
    }
    file.unmap(bytes);
    return iso;
}

PhotoFacts rawFacts(const QString &path)
{
    PhotoFacts facts;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return facts;
    const qint64 size = file.size();
    uchar *bytes = size > 0 ? file.map(0, size) : nullptr;
    if (!bytes)
        return facts;
    {
        std::unique_ptr<LibRaw> raw(new LibRaw);
        if (raw->open_buffer(bytes, size_t(size)) == LIBRAW_SUCCESS) {
            const auto &d = raw->imgdata;
            const QString make = QString::fromLatin1(d.idata.make).trimmed(), model = QString::fromLatin1(d.idata.model).trimmed();
            facts.camera = make.isEmpty() || model.startsWith(make.section(' ', 0, 0), Qt::CaseInsensitive) ? model : make + " " + model;
            facts.lens = QString::fromLatin1(d.lens.Lens).trimmed();
            if (facts.lens.isEmpty())
                facts.lens = QString::fromLatin1(d.lens.makernotes.Lens).trimmed();
            facts.iso = d.other.iso_speed;
            facts.shutter = d.other.shutter;
            facts.aperture = d.other.aperture;
            facts.focal = d.other.focal_len;
            if (d.other.timestamp > 0)
                facts.taken = QDateTime::fromSecsSinceEpoch(qint64(d.other.timestamp)).toString("yyyy-MM-dd HH:mm");
            // (how large the picture will be, worked out without reading it; it comes out turned upright)
            if (raw->adjust_sizes_info_only() == LIBRAW_SUCCESS) {
                facts.width = d.sizes.iwidth;
                facts.height = d.sizes.iheight;
            }
        }
    }
    file.unmap(bytes);
    return facts;
}

RawFrame readRaw(const QString &path, QString *error)
{
    const RawFile file(path);
    if (!file.isOpen() && error)
        *error = file.error();
    return file.isOpen() ? file.frame() : RawFrame();
}

}  // namespace bb
