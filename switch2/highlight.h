/* SPDX-License-Identifier: ISC
 * Tile frames in the Switch 2 style: a rounded line over a soft shadow. The
 * selection highlight's line has a slowly turning gradient.
 */
#pragma once

#include "../common/common.h"

// Both draw around the box, in logical coordinates. Draw them after the box's
// contents: they round off its corners.
void highlightDraw(int x, int y, int width, int height);
// The highlight with its own outer radius for the top and each bottom corner.
void highlightDrawCorners(int x, int y, int width, int height, int top, int bottom_left, int bottom_right);
// The frame of a box that is not selected.
void highlightDrawFrame(int x, int y, int width, int height, color_t color);
