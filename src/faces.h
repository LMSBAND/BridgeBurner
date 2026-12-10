// Faces, found: so that the cleaning can go easy on them.
//
// A face is told from what is not one the way Jotter tells code it has seen
// before, which is the way the Thousand Brains Project's Monty tells an object
// it touches (github.com/thousandbrainsproject/tbp.monty), in little. A face
// is 12 x 12 places, from the brow to the chin and from cheek to cheek. Of
// each place three columns each keep a reading of their own:
//     light   how light the place is beside what is about it (five steps)
//     tilt    which way the light climbs there, of eight ways, or that it
//             does not climb at all
//     spot    whether the place is a dark spot, a light one, or neither
// None of the three reads a colour, or how light anything is outright: a face
// under a red lamp reads as one in daylight does.
//
// Every square of the picture, at every size, is a hypothesis: that a face
// lies just there. Each of its places is one touch, and what a column reads
// at it is evidence for or against, by as much as that reading at that place
// was found to tell (faces_model.h: learned from faces and from what is not
// a face, and then again from its own mistakes). The columns' evidence is
// added up; a square with enough is a face; and the squares that say so
// about the same face, a place this way or that and a size up or down, are
// counted, because a real face is said by many and a chance likeness by one.
//
// What it knows is a face seen from the front, upright or nearly, and no
// smaller than a twelfth of the picture's longer side (one further off than
// that is not looked for: a cleaning does not show on it). A face in profile
// it does not know.
#pragma once

#include "grid.h"

#include <vector>

namespace bb {

struct Face {
    float x = 0, y = 0, size = 0;       // the square from brow to chin, in the grid's own places (as the grid lies, not turned upright)
    float evidence = 0;                 // of the square that said it best
    int agreeing = 0;                   // how many squares said it
    bool sideways = false;              // the grid lies on its side: the face is wider than tall in it
};

// The faces in a picture. stabilised: how light each place is, as the cleaning
// has it (clean.h: the colours' stabilised readings, averaged), so that the
// noise is as large everywhere: `noise` at each place. turn: degrees clockwise
// to turn it upright.
//
// The columns read how places stand to those about them, and where nothing is
// there but noise, noise is what they read: every so often it reads like a
// face. So a face is only taken for one if its places differ from each other
// by a good deal more than the noise alone would have them differ.
std::vector<Face> facesIn(const Grid &stabilised, int turn = 0, float noise = 0.5f);

// The picture as the finder looks at it: upright, its lightest place 1, and so
// many places along its longer side. (For learning from: tools/learn_faces.py.)
Grid faceSight(const Grid &stabilised, int turn, int longSide);

// How much of a face each place of a w x h picture is: 1 on one, 0 away from
// any, and a soft edge between. (An oval, a little larger than the square:
// the forehead and the chin are the face's too.)
Grid faceMask(const std::vector<Face> &faces, int w, int h);

}  // namespace bb
