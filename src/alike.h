// Photos that are all basically the same, and which of them is the one to keep.
//
// Done the way Jotter knows code it has seen before: several columns, each
// reading something of its own, and two photos taken as alike when enough of
// them agree. Of each photo:
//     layout   where its light and its colour are, on a coarse grid
//     edges    which way its edges run, and where
//     tone     how much of it is how bright
//     frame    its number in the camera's count, and when it was taken
//     touch    what is where, a small patch at a time, wherever the camera was pointed:
//              as Monty (github.com/thousandbrainsproject/tbp.monty) knows an object
//              by touching it. Every pose of the one photo over the other (moved
//              this way or that, nearer or further) is a hypothesis; each touch
//              (a patch, in a fixed order over the whole frame) is looked for where
//              each pose says it should be in the other: found, that pose gains;
//              something else there, it loses a little. Poses that fall well behind
//              are let go of as it goes, and a pair none of whose poses keeps up
//              is let go of early. A burst panned or zoomed a little still agrees.
// The first three do not care what is in it, only how it looks: a burst of
// the same bird, the same stage from the same seat. A set of alike photos is
// built a photo at a time, in the order they were taken: a photo joins the set
// it agrees with most (with at least half of what is in it already, so a slow
// pan does not walk one set into the next), or starts one of its own.
//
// And of each, the two things a set's best is picked by: how sharp it is
// where it is sharpest (read at half size, where the noise has mostly gone),
// and how much noise it has where it is flat.
#pragma once

#include <QImage>
#include <QString>
#include <QVector>

namespace bb {

struct AlikeReading {
    enum { Layout = 72, Edges = 48, Tone = 16, Cols = 16, Rows = 12, Cells = Cols * Rows };
    float layout[Layout] = {};
    float edges[Edges] = {};
    float tone[Tone] = {};
    // touch: of each patch, its light (its own mean and spread off), two of colour, how busy it is, and which way its edges run (four ways)
    float patch[Cells][8] = {};
    bool tall = false;              // (a portrait is never alike to a landscape)
    int frame = -1;                 // the number in its name ("pets_0773": 773), -1: none
    qint64 taken = 0;               // when, to the minute, in minutes; 0: not known
    float sharp = 0, noise = 0;
    bool ok = false;

    QByteArray toBytes() const;
    static AlikeReading fromBytes(const QByteArray &bytes);
};

// Of a picture of the photo, about 1200 across.
AlikeReading readAlike(const QImage &picture, const QString &name, const QString &taken);
// ...of the photo itself (a RAW file from the picture it holds): read at that size, and when it was taken
AlikeReading readAlikeOf(const QString &path);

struct AlikeDistances {
    float layout = 9, edges = 9, tone = 9;
    float touch = 0;                // the evidence of the best pose: of the touches it could make, how many found what was looked for
    bool nearFrame = false;         // its numbers within 10 of each other, or taken within 2 minutes
    int agree = 0;                  // how many columns agree
};
AlikeDistances alikeDistances(const AlikeReading &a, const AlikeReading &b);
bool alike(const AlikeReading &a, const AlikeReading &b);

// The sets of two or more, in the order the readings are given (best first in each).
QVector<QVector<int>> alikeSets(const QVector<AlikeReading> &readings);
// Why the first of a set is its best: "sharpest", "sharpest, least noise"...
QString whyBest(const QVector<AlikeReading> &readings, const QVector<int> &set);

}  // namespace bb
