// See surface.h.
#include "surface.h"

#include <QDateTime>
#include <cstdlib>
#include <QFile>
#include <QRegularExpression>
#include <QSocketNotifier>

#include <QSettings>

#if defined(Q_OS_LINUX)
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <unistd.h>
#elif defined(Q_OS_MAC)
#include <CoreFoundation/CoreFoundation.h>
#include <CoreMIDI/CoreMIDI.h>
#include <QCoreApplication>
#include <QPointer>
#elif defined(Q_OS_WIN)
#include <windows.h>
#include <mmsystem.h>
#include <QCoreApplication>
#include <QPointer>
#include <QThread>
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

QString Surface::chosen()
{
    return QSettings().value("surface").toString();
}

void Surface::choose(const QString &name)
{
    QSettings().setValue("surface", name);
}

namespace {
// Whether a device of this name is the one wanted: the one chosen, or (none chosen) a known surface.
bool wanted(const QString &name)
{
    const QString picked = Surface::chosen();
    if (!picked.isEmpty())
        return name.compare(picked, Qt::CaseInsensitive) == 0;
    static const QRegularExpression known("qcon|mackie|mcu|x-touch|xtouch|platform m|faderport|behringer|icon", QRegularExpression::CaseInsensitiveOption);
    return known.match(name).hasMatch();
}

#if defined(Q_OS_LINUX)
// " 1 [V113           ]: USB-Audio - iCON QCON Pro G2 V1.13": each card, and its name
QVector<QPair<int, QString>> cards()
{
    QVector<QPair<int, QString>> out;
    QFile list("/proc/asound/cards");
    if (!list.open(QIODevice::ReadOnly))
        return out;
    static const QRegularExpression line(R"(^\s*(\d+)\s+\[[^\]]*\]:\s*\S+\s+-\s+(.*)$)");
    for (const QByteArray &raw : list.readAll().split('\n')) {
        const QRegularExpressionMatch m = line.match(QString::fromLatin1(raw));
        if (m.hasMatch() && QFile::exists(QStringLiteral("/dev/snd/midiC%1D0").arg(m.captured(1))))
            out.append({m.captured(1).toInt(), m.captured(2).trimmed()});
    }
    return out;
}
#elif defined(Q_OS_MAC)
QString nameOf(MIDIObjectRef object)
{
    CFStringRef name = nullptr;
    if (MIDIObjectGetStringProperty(object, kMIDIPropertyDisplayName, &name) != noErr || !name)
        return QString();
    const QString out = QString::fromCFString(name);
    CFRelease(name);
    return out;
}
#elif defined(Q_OS_WIN)
QString inName(UINT i)
{
    MIDIINCAPSW caps;
    return midiInGetDevCapsW(i, &caps, sizeof caps) == MMSYSERR_NOERROR ? QString::fromWCharArray(caps.szPname) : QString();
}
QString outName(UINT i)
{
    MIDIOUTCAPSW caps;
    return midiOutGetDevCapsW(i, &caps, sizeof caps) == MMSYSERR_NOERROR ? QString::fromWCharArray(caps.szPname) : QString();
}
#endif
}  // namespace

QStringList Surface::devices()
{
    QStringList names;
#if defined(Q_OS_LINUX)
    for (const auto &card : cards())
        names << card.second;
#elif defined(Q_OS_MAC)
    for (ItemCount i = 0, n = MIDIGetNumberOfSources(); i < n; ++i)
        names << nameOf(MIDIGetSource(i));
#elif defined(Q_OS_WIN)
    for (UINT i = 0, n = midiInGetNumDevs(); i < n; ++i)
        names << inName(i);
#endif
    names.removeAll(QString());
    names.removeDuplicates();
    return names;
}

#if defined(Q_OS_MAC)
// (CoreMIDI says what came in on a thread of its own: passed to the window's)
static void macRead(const MIDIPacketList *packets, void *self, void *)
{
    QByteArray bytes;
    const MIDIPacket *packet = &packets->packet[0];
    for (UInt32 i = 0; i < packets->numPackets; ++i) {
        bytes.append(reinterpret_cast<const char *>(packet->data), int(packet->length));
        packet = MIDIPacketNext(packet);
    }
    QPointer<Surface> surface(static_cast<Surface *>(self));
    QMetaObject::invokeMethod(qApp, [surface, bytes] {
        if (surface)
            surface->received(bytes);
    }, Qt::QueuedConnection);
}
#elif defined(Q_OS_WIN)
static void CALLBACK winRead(HMIDIIN, UINT message, DWORD_PTR self, DWORD_PTR param1, DWORD_PTR)
{
    if (message != MIM_DATA)
        return;         // (what the surface says of itself, at length, is not listened for)
    const int status = int(param1 & 0xFF), one = int((param1 >> 8) & 0x7F), two = int((param1 >> 16) & 0x7F);
    QByteArray bytes;
    bytes.append(char(status)).append(char(one));
    if ((status & 0xF0) != 0xC0 && (status & 0xF0) != 0xD0)
        bytes.append(char(two));
    QPointer<Surface> surface(reinterpret_cast<Surface *>(self));
    QMetaObject::invokeMethod(qApp, [surface, bytes] {
        if (surface)
            surface->received(bytes);
    }, Qt::QueuedConnection);
}
#endif

bool Surface::open()
{
    if (m_open)
        return true;
    m_name.clear();
#if defined(Q_OS_LINUX)
    int card = -1;
    for (const auto &each : cards()) {
        if (wanted(each.second)) {
            card = each.first;
            m_name = each.second;
            break;
        }
    }
    if (card < 0) {
        m_why = QStringLiteral("no control surface is plugged in");
        return false;
    }
    m_fd = ::open(QFile::encodeName(QStringLiteral("/dev/snd/midiC%1D0").arg(card)).constData(), O_RDWR | O_NONBLOCK);
    if (m_fd < 0) {
        m_why = errno == EBUSY ? QStringLiteral("%1 is in use by another program").arg(m_name) : QStringLiteral("%1 could not be opened (%2)").arg(m_name, QString::fromLocal8Bit(std::strerror(errno)));
        return false;
    }
    m_notifier = new QSocketNotifier(m_fd, QSocketNotifier::Read, this);
    connect(m_notifier, &QSocketNotifier::activated, this, [this] { read(); });
    m_open = true;
    return true;
#elif defined(Q_OS_MAC)
    MIDIEndpointRef source = 0, destination = 0;
    for (ItemCount i = 0, n = MIDIGetNumberOfSources(); i < n && !source; ++i) {
        if (wanted(nameOf(MIDIGetSource(i)))) {
            source = MIDIGetSource(i);
            m_name = nameOf(source);
        }
    }
    for (ItemCount i = 0, n = MIDIGetNumberOfDestinations(); i < n && !destination; ++i) {
        if (nameOf(MIDIGetDestination(i)) == m_name || (m_name.isEmpty() && wanted(nameOf(MIDIGetDestination(i)))))
            destination = MIDIGetDestination(i);
    }
    if (!source) {
        m_why = QStringLiteral("no control surface is plugged in");
        return false;
    }
    MIDIClientRef client = 0;
    MIDIPortRef in = 0, out = 0;
    if (MIDIClientCreate(CFSTR("Bridge Burner"), nullptr, nullptr, &client) != noErr
        || MIDIInputPortCreate(client, CFSTR("from the surface"), macRead, this, &in) != noErr
        || MIDIOutputPortCreate(client, CFSTR("to the surface"), &out) != noErr
        || MIDIPortConnectSource(in, source, nullptr) != noErr) {
        if (client)
            MIDIClientDispose(client);
        m_why = QStringLiteral("%1 could not be opened").arg(m_name);
        return false;
    }
    m_client = client;
    m_in = in;
    m_out = out;
    m_source = source;
    m_destination = destination;
    m_open = true;
    return true;
#elif defined(Q_OS_WIN)
    UINT inAt = UINT(-1), outAt = UINT(-1);
    for (UINT i = 0, n = midiInGetNumDevs(); i < n; ++i) {
        if (wanted(inName(i))) {
            inAt = i;
            m_name = inName(i);
            break;
        }
    }
    for (UINT i = 0, n = midiOutGetNumDevs(); i < n; ++i) {
        // (the way out has the same name as the way in, or nearly: "MIDIOUT2 (iCON QCON...)" and the like)
        const QString name = outName(i);
        if (!m_name.isEmpty() && (name == m_name || name.contains(m_name, Qt::CaseInsensitive) || m_name.contains(name, Qt::CaseInsensitive))) {
            outAt = i;
            break;
        }
    }
    if (inAt == UINT(-1)) {
        m_why = QStringLiteral("no control surface is plugged in");
        return false;
    }
    HMIDIIN in = nullptr;
    if (midiInOpen(&in, inAt, DWORD_PTR(&winRead), DWORD_PTR(this), CALLBACK_FUNCTION) != MMSYSERR_NOERROR) {
        m_why = QStringLiteral("%1 is in use by another program").arg(m_name);
        return false;
    }
    midiInStart(in);
    HMIDIOUT out = nullptr;
    if (outAt != UINT(-1))
        midiOutOpen(&out, outAt, 0, 0, CALLBACK_NULL);
    m_inHandle = in;
    m_outHandle = out;
    m_open = true;
    return true;
#else
    m_why = QStringLiteral("control surfaces are not had on this system");
    return false;
#endif
}

void Surface::close()
{
    std::fill(m_told, m_told + 9, -1);
    if (!m_open)
        return;
    m_open = false;
#if defined(Q_OS_LINUX)
    delete m_notifier;
    m_notifier = nullptr;
    if (m_fd >= 0)
        ::close(m_fd);
    m_fd = -1;
#elif defined(Q_OS_MAC)
    if (m_client)
        MIDIClientDispose(MIDIClientRef(m_client));     // (its ports with it)
    m_client = m_in = m_out = m_source = m_destination = 0;
#elif defined(Q_OS_WIN)
    if (m_inHandle) {
        midiInStop(HMIDIIN(m_inHandle));
        midiInClose(HMIDIIN(m_inHandle));
    }
    if (m_outHandle)
        midiOutClose(HMIDIOUT(m_outHandle));
    m_inHandle = m_outHandle = nullptr;
#endif
}

bool Surface::send(const QByteArray &message)
{
    if (!m_open || message.isEmpty())
        return false;
#if defined(Q_OS_LINUX)
    if (::write(m_fd, message.constData(), size_t(message.size())) < 0 && errno != EAGAIN) {
        close();            // (unplugged)
        return false;
    }
    return true;
#elif defined(Q_OS_MAC)
    if (!m_destination)
        return false;
    Byte buffer[1024];
    MIDIPacketList *list = reinterpret_cast<MIDIPacketList *>(buffer);
    MIDIPacket *packet = MIDIPacketListInit(list);
    packet = MIDIPacketListAdd(list, sizeof buffer, packet, 0, ByteCount(message.size()), reinterpret_cast<const Byte *>(message.constData()));
    return packet && MIDISend(MIDIPortRef(m_out), MIDIEndpointRef(m_destination), list) == noErr;
#elif defined(Q_OS_WIN)
    if (!m_outHandle)
        return false;
    const auto *b = reinterpret_cast<const unsigned char *>(message.constData());
    if (b[0] != 0xF0) {
        // short messages, one after another (a fader's is three bytes; a lamp's three)
        for (int i = 0; i + 1 < message.size(); i += 3) {
            const DWORD packed = DWORD(b[i]) | DWORD(b[i + 1]) << 8 | (i + 2 < message.size() ? DWORD(b[i + 2]) << 16 : 0);
            midiOutShortMsg(HMIDIOUT(m_outHandle), packed);
        }
        return true;
    }
    // the screen's letters: a long message, given and waited for
    QByteArray copy = message;
    MIDIHDR header = {};
    header.lpData = copy.data();
    header.dwBufferLength = DWORD(copy.size());
    if (midiOutPrepareHeader(HMIDIOUT(m_outHandle), &header, sizeof header) != MMSYSERR_NOERROR)
        return false;
    midiOutLongMsg(HMIDIOUT(m_outHandle), &header, sizeof header);
    for (int i = 0; i < 200 && !(header.dwFlags & MHDR_DONE); ++i)
        QThread::usleep(250);
    midiOutUnprepareHeader(HMIDIOUT(m_outHandle), &header, sizeof header);
    return true;
#else
    Q_UNUSED(message);
    return false;
#endif
}

#if defined(Q_OS_LINUX)
void Surface::read()
{
    char buffer[256];
    for (;;) {
        const ssize_t n = ::read(m_fd, buffer, sizeof buffer);
        if (n <= 0) {
            if (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK)
                close();            // (unplugged)
            return;
        }
        received(QByteArray(buffer, int(n)));
    }
}
#endif

void Surface::received(const QByteArray &bytes)
{
    for (const SurfaceEvent &e : m_parser.feed(bytes)) {
        switch (e.kind) {
        case SurfaceEvent::Fader:
            if (e.strip < 9) {
                m_heard[e.strip] = e.value;
                m_heardAt[e.strip] = QDateTime::currentMSecsSinceEpoch();
                // Said straight back, as it is: the fader's motor holds it wherever it was last
                // told to be whenever it thinks no hand is on it, and its touch comes and goes
                // under a hand. Told where the hand has it, the motor goes with the hand.
                if (send(surfaceFader(e.strip, e.value)))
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

void Surface::fader(int strip, int value)
{
    if (!m_open || strip < 0 || strip >= 9)
        return;
    if (m_touched[strip] || QDateTime::currentMSecsSinceEpoch() - m_heardAt[strip] < 700)
        return;         // (a hand is on it, or was a moment ago)
    if ((m_heard[strip] >= 0 && std::abs(value - m_heard[strip]) < 160) || value == m_told[strip])
        return;         // (it is there already: the slider's steps are coarser than the fader's)
    m_told[strip] = value;
    m_heard[strip] = -1;
    send(surfaceFader(strip, value));
}

void Surface::lamp(int note, bool on)
{
    QByteArray m;
    m.append(char(0x90)).append(char(note & 0x7F)).append(char(on ? 0x7F : 0));
    send(m);
}

void Surface::text(int row, int strip, const QString &text)
{
    send(surfaceText(row, strip, text));
}

}  // namespace bb
