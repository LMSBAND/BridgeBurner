// A control surface: faders, knobs and a strip of screen, as a mixing desk has
// them, speaking Mackie Control over MIDI (an iCON QCon, a Mackie Control, a
// Behringer X-Touch...). The lightbox puts its sliders on the faders.
//
// On Linux the surface is its raw MIDI device (/dev/snd/midiC<card>D0), read
// and written as it is: nothing else is needed. Elsewhere there is none yet.
//
// What Mackie Control says, in little:
//   a fader moved      pitch bend on channel 0 to 7 (8: the master), 14 bits
//   a fader touched    note 0x68 + its strip, on and off
//   a knob turned      controller 0x10 + its strip: 1 to 63 one way, 65 to 127 the other
//   the wheel turned   controller 0x3C, the same way
//   a button           a note, on (127) and off (0)
//   the screen         a system-exclusive message: where (0 to 111, two rows of 56), and the letters
// and it is told the same things back: a pitch bend moves a motor fader.
#pragma once

#include <QByteArray>
#include <QObject>
#include <QString>
#include <QVector>

class QSocketNotifier;

namespace bb {

// What came in, taken apart.
struct SurfaceEvent {
    enum Kind { Fader, Touch, Knob, Button, Jog } kind = Button;
    int strip = 0;          // which fader or knob (0 to 8), or which button (its note)
    int value = 0;          // a fader: 0 to 16383; a touch or button: 1 down, 0 up; a knob: how many clicks, and which way
};
// MIDI as it comes, a few bytes at a time: every whole message in it, as an event. (Kept between calls: what is half said.)
class SurfaceParser
{
public:
    QVector<SurfaceEvent> feed(const QByteArray &bytes);

private:
    int m_status = 0;
    QByteArray m_data;
    bool m_exclusive = false;
};
QByteArray surfaceFader(int strip, int value);              // the message that moves a fader
QByteArray surfaceText(int row, int strip, const QString &text);    // ...that writes 7 letters over a strip, on the top row (0) or the bottom (1)

class Surface : public QObject
{
    Q_OBJECT
public:
    explicit Surface(QObject *parent = nullptr);
    ~Surface() override;
    static QString find(QString *name = nullptr);       // the device of the first surface there is ("": none)
    bool open();            // false: there is none, or another program has it (why() says)
    void close();
    bool isOpen() const { return m_fd >= 0; }
    QString why() const { return m_why; }
    QString name() const { return m_name; }
    void fader(int strip, int value);
    void text(int row, int strip, const QString &text);
    bool touched(int strip) const { return strip >= 0 && strip < 9 && m_touched[strip]; }
    void lamp(int note, bool on);       // a button's lamp
    enum { Up = 0x60, Down = 0x61, Left = 0x62, Right = 0x63, Select = 0x18, BankLeft = 0x2E, BankRight = 0x2F, ChannelLeft = 0x30, ChannelRight = 0x31, Rewind = 0x5B, Forward = 0x5C, Stop = 0x5D, Play = 0x5E, Record = 0x5F, Enter = 0x53 };

signals:
    void faderMoved(int strip, int value);
    void knobTurned(int strip, int clicks);
    void buttonPressed(int note);
    void wheelTurned(int clicks);
    void released(int strip);       // a fader let go of

private:
    void read();
    int m_fd = -1;
    QSocketNotifier *m_notifier = nullptr;
    SurfaceParser m_parser;
    bool m_touched[9] = {};
    // What each fader last said of itself, and when, and what it was last told: a fader is not
    // told to go where it is already (to within a step), nor told anything while a hand is on it
    // or has just been. Otherwise its motor fights the hand, and it feels rough.
    int m_heard[9] = {-1, -1, -1, -1, -1, -1, -1, -1, -1};
    qint64 m_heardAt[9] = {};
    int m_told[9] = {-1, -1, -1, -1, -1, -1, -1, -1, -1};
    QString m_why, m_name;
};

}  // namespace bb
