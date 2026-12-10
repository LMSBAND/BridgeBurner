// Sharpening as undoing the lens, as far as what is wrong at each place allows.
//
// Three things are measured, none set:
//
//   the blur      Nothing in a picture is drawn sharper than the lens and
//                 sensor can draw a step. Every clean, strong edge is fitted
//                 with a blurred step and says how wide its blur is; the
//                 sharpest of them are the camera's.
//   what is wrong What the cleaning left behind, and what one colour a
//                 photosite cost: each as one draw of it, made by putting the
//                 picture through the same again (see clean.cpp).
//   the picture   What there is at each place and scale beyond that.
//
// The blur is undone by Richardson and Lucy's method, which is the one for
// photon counts: its corrections are in proportion to the light there, so a
// bright edge does not ring into the dark beside it. What it would add is
// then split by scale, and at each place and scale let through as far as what
// is there is picture and not what is wrong.
#pragma once

#include "grid.h"

#include <vector>

namespace bb {

Grid gaussian(const Grid &x, double sigma);         // blurred: out to 4 sigma, the edges mirrored
Grid boxMean(const Grid &x, int radius);            // the mean over a square of 2 radius + 1, the edges mirrored

// The blur (a Gaussian's sigma, in pixels) each clean step edge in L was drawn with.
// noise: how far off a reading of L is at each place.
std::vector<float> edgeWidths(const Grid &L, const Grid &noise);
// The camera's blur: the 2nd in a hundred of those. 0 if fewer than 50 edges spoke. edges: how many did.
double blurOf(const Grid &L, const Grid &noise, int *edges = nullptr);

Grid richardsonLucy(const Grid &L, double sigma, int rounds = 20);
// L with a blur of sigma undone as far as what is wrong with it allows.
// wrong: one draw of each thing L is off by, taken as independent.
Grid sharpened(const Grid &L, double sigma, const std::vector<const Grid *> &wrong);

}  // namespace bb
