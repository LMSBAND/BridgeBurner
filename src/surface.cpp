// See surface.h.
#include "surface.h"

#include <QDateTime>
#include <cstdlib>
#include <QFile>
#include <QRegularExpression>
#include <QSocketNotifier>

#ifdef Q_OS_LINUX
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <unistd.h>
#endif

namespace bb {

QVector<SurfaceEvent> SurfaceParser::feed(const QByteArray &bytes)
{
    QVector<SurfaceEvent> events;
    for (const char c : bytes) {
        const int b = static_cast<unsigned char>(c);
        if (b >= 0xF8)
            continue;               // (the clock and its kin: they come in the middle of anything)
        if (b == 0xF0) {
            m_exclusive = true;     // (what the surface says of itself: passed over)
            continue;
        }
        if (m_exclusive) {
            if (b == 0xF7 || b >= 0x80)
                m_exclusive = false;
            if (b == 0xF7 || b < 0x80)
                continue;
        }
        if (b >= 0x80) {
            m_status = b;
            m_data.clear();
            continue;
        }
        if (!m_status)
            continue;
        m_data.append(char(b));
        const int kind = m_status & 0xF0, channel = m_status & 0x0F;
        const int needs = kind == 0xC0 || kind == 0xD0 ? 1 : 2;
        if (m_data.size() < needs)
            continue;
        const int one = static_cast<unsigned char>(m_data[0]), two = needs > 1 ? static_cast<unsigned char>(m_data[1]) : 0;
        m_data.clear();             // (the status stands: the next message may leave it out)
        SurfaceEvent e;
        if (kind == 0xE0 && channel <= 8) {
            e.kind = SurfaceEvent::Fader;
            e.strip = channel;
            e.value = one | two << 7;
            events.append(e);
        } else if ((kind == 0x90 || kind == 0x80) && one >= 0x68 && one <= 0x70) {
            e.kind = SurfaceEvent::Touch;
            e.strip = one - 0x68;
            e.value = kind == 0x90 && two > 0;
            events.append(e);
        } else if (kind == 0x90 || kind == 0x80) {
            e.kind = SurfaceEvent::Button;
            e.strip = one;
            e.value = kind == 0x90 && two > 0;
            events.append(e);
        } else if (kind == 0xB0 && one == 0x3C) {
            e.kind = SurfaceEvent::Jog;
            e.value = two & 0x40 ? -(two & 0x3F) : (two & 0x3F);
            events.append(e);
        } else if (kind == 0xB0 && one >= 0x10 && one <= 0x17) {
            e.kind = SurfaceEvent::Knob;
            e.strip = one - 0x10;
            e.value = two & 0x40 ? -(two & 0x3F) : (two & 0x3F);
            events.append(e);
        }
    }
    return events;
}

QByteArray surfaceFader(int strip, int value)
{
    const int v = qBound(0, value, 16383);
    QByteArray m;
    m.append(char(0xE0 | qBound(0, strip, 8))).append(char(v & 0x7F)).append(char(v >> 7));
    return m;
}

QByteArray surfaceText(int row, int strip, const QString &text)
{
    QByteArray m("\xF0\x00\x00\x66\x14\x12", 6);
    m.append(char(qBound(0, row, 1) * 56 + qBound(0, strip, 7) * 7));
    QByteArray letters = text.left(7).toLatin1().leftJustified(7, ' ');
    for (char &c : letters) {
        if (static_cast<unsigned char>(c) < 0x20 || static_cast<unsigned char>(c) > 0x7E)
            c = '?';                // (its screen has the plain letters only)
    }
    m.append(letters).append(char(0xF7));
    return m;
}

Surface::Surface(QObject *parent) : QObject(parent) {}

Surface::~Surface()
{
    close();
}

QString Surface::find(QString *name)
{
#ifdef Q_OS_LINUX
    QFile cards("/proc/asound/cards");
    if (!cards.open(QIODevice::ReadOnly))
        return QString();
    // " 1 [V113           ]: USB-Audio - iCON QCON Pro G2 V1.13"
    static const QRegularExpression line(R"(^\s*(\d+)\s+\[[^\]]*\]:\s*\S+\s+-\s+(.*)$)");
    static const QRegularExpression known("qcon|mackie|mcu|x-touch|xtouch|platform m|faderport", QRegularExpression::CaseInsensitiveOption);
    for (const QByteArray &raw : cards.readAll().split('\n')) {
        const QRegularExpressionMatch m = line.match(QString::fromLatin1(raw));
        if (!m.hasMatch() || !known.match(m.captured(2)).hasMatch())
            continue;
        const QString device = QStringLiteral("/dev/snd/midiC%1D0").arg(m.captured(1));
        if (QFile::exists(device)) {
            if (name)
                *name = m.captured(2).trimmed();
            return device;
        }
    }
#else
    Q_UNUSED(name);
#endif
    return QString();
}

bool Surface::open()
{
    if (isOpen())
        return true;
#ifdef Q_OS_LINUX
    const QString device = find(&m_name);
    if (device.isEmpty()) {
        m_why = QStringLiteral("no control surface is plugged in");
        return false;
    }
    m_fd = ::open(QFile::encodeName(device).constData(), O_RDWR | O_NONBLOCK);
    if (m_fd < 0) {
        m_why = errno == EBUSY ? QStringLiteral("%1 is in use by another program").arg(m_name) : QStringLiteral("%1 could not be opened (%2)").arg(m_name, QString::fromLocal8Bit(std::strerror(errno)));
        return false;
    }
    m_notifier = new QSocketNotifier(m_fd, QSocketNotifier::Read, this);
    connect(m_notifier, &QSocketNotifier::activated, this, [this] { read(); });
    return true;
#else
    m_why = QStringLiteral("control surfaces are for Linux only so far");
    return false;
#endif
}

void Surface::close()
{
    std::fill(m_told, m_told + 9, -1);
#ifdef Q_OS_LINUX
    delete m_notifier;
    m_notifier = nullptr;
    if (m_fd >= 0)
        ::close(m_fd);
#endif
    m_fd = -1;
}

void Surface::read()
{
#ifdef Q_OS_LINUX
    char buffer[256];
    for (;;) {
        const ssize_t n = ::read(m_fd, buffer, sizeof buffer);
        if (n <= 0) {
            if (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK)
                close();            // (unplugged)
            return;
        }
        for (const SurfaceEvent &e : m_parser.feed(QByteArray(buffer, int(n)))) {
            switch (e.kind) {
            case SurfaceEvent::Fader:
                if (e.strip < 9) {
                    m_heard[e.strip] = e.value;
                    m_heardAt[e.strip] = QDateTime::currentMSecsSinceEpoch();
                    // Said straight back, as it is: the fader's motor holds it wherever it was last
                    // told to be whenever it thinks no hand is on it, and its touch comes and goes
                    // under a hand (a few hundredths of a second at a time). Told where the hand
                    // has it, the motor goes with the hand instead of pulling against it.
                    const QByteArray back = surfaceFader(e.strip, e.value);
                    if (::write(m_fd, back.constData(), size_t(back.size())) >= 0)
                        m_told[e.strip] = e.value;
                }
                emit faderMoved(e.strip, e.value);
                break;
            case SurfaceEvent::Knob: emit knobTurned(e.strip, e.value); break;
            case SurfaceEvent::Jog: emit wheelTurned(e.value); break;
            case SurfaceEvent::Touch:
                if (e.strip < 9) {
                    m_touched[e.strip] = e.value;
                    if (!e.value)
                        emit released(e.strip);
                }
                break;
            case SurfaceEvent::Button:
                if (e.value)
                    emit buttonPressed(e.strip);
                break;
            }
        }
    }
#endif
}

void Surface::fader(int strip, int value)
{
#ifdef Q_OS_LINUX
    if (m_fd >= 0 && strip >= 0 && strip < 9) {
        if (m_touched[strip] || QDateTime::currentMSecsSinceEpoch() - m_heardAt[strip] < 700)
            return;         // (a hand is on it, or was a moment ago)
        if ((m_heard[strip] >= 0 && std::abs(value - m_heard[strip]) < 160) || value == m_told[strip])
            return;         // (it is there already: the slider's steps are coarser than the fader's)
        m_told[strip] = value;
        m_heard[strip] = -1;
        const QByteArray m = surfaceFader(strip, value);
        if (::write(m_fd, m.constData(), size_t(m.size())) < 0 && errno != EAGAIN)
            close();
    }
#else
    Q_UNUSED(strip);
    Q_UNUSED(value);
#endif
}

void Surface::lamp(int note, bool on)
{
#ifdef Q_OS_LINUX
    if (m_fd >= 0) {
        const char m[3] = {char(0x90), char(note & 0x7F), char(on ? 0x7F : 0)};
        if (::write(m_fd, m, 3) < 0 && errno != EAGAIN)
            close();
    }
#else
    Q_UNUSED(note);
    Q_UNUSED(on);
#endif
}

void Surface::text(int row, int strip, const QString &text)
{
#ifdef Q_OS_LINUX
    if (m_fd >= 0) {
        const QByteArray m = surfaceText(row, strip, text);
        if (::write(m_fd, m.constData(), size_t(m.size())) < 0 && errno != EAGAIN)
            close();
    }
#else
    Q_UNUSED(row);
    Q_UNUSED(strip);
    Q_UNUSED(text);
#endif
}

}  // namespace bb
