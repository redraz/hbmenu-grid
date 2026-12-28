/* SPDX-License-Identifier: ISC
 * See highlight.h. The look follows qlaunch-ext's cursor.
 */
#include <math.h>

#include "highlight.h"
#include "render.h"

#define LINE_WIDTH 4
#define OUTER_RADIUS 11
#define SHADOW_SIZE 8
#define SHADOW_ALPHA 0.16f
#define SHADOW_COLOR 0x0d0000u // abgr
#define SEGMENT_LENGTH 4
#define TURN_SECONDS (400.0 / 60.0)

// Mask texels per logical pixel: enough for 4K.
#define MASK_SCALE 4
#define MAX_RADIUS 13
#define MAX_LINE_MASK (MAX_RADIUS * MASK_SCALE)
#define MAX_SHADOW_MASK ((MAX_RADIUS + SHADOW_SIZE) * MASK_SCALE)
// The radii that a frame or a dialog button uses.
#define MASK_SETS 3

/// Clockwise from the top, as 0xrrggbb.
static const uint32_t s_stops[] = {
    0xb190e7, 0xd2a3d9, 0xe2abd5, 0xe4add7, 0xd8a8e2, 0xddabe0, 0xf3b6d8, 0xf8b7d5, 0xefb3d7,
    0xdba9dc, 0xb999e4, 0x6d7cf1, 0x0b6df4, 0x0a6cf3, 0x0a6bef, 0x0a69eb, 0x0a69eb, 0x2d73ec,
    0x629af7, 0x7eb6ff, 0x93cbfe, 0x9fd9ff, 0xa0daff, 0xa2deff, 0xabe4ff, 0xa0daff, 0x8fc6ff,
    0x7ca5ff, 0x6a83fa, 0x6668f9, 0x7369fe, 0x7969ff, 0x786aff, 0x726afe, 0x656bfd, 0x807af4,
};

#define STOP_COUNT (sizeof(s_stops) / sizeof(s_stops[0]))

typedef struct {
    int radius; // 0 while the set is free
    // The four corners: top left, top right, bottom left, bottom right.
    uint8_t line[4][MAX_LINE_MASK * MAX_LINE_MASK * 4];
    uint8_t shadow[4][MAX_SHADOW_MASK * MAX_SHADOW_MASK * 4];
} MaskSet;

static MaskSet s_masks[MASK_SETS];

//-----------------------------------------------------------------------------
// Corner masks
//-----------------------------------------------------------------------------

/// The shadow's opacity at a distance outside the line.
static float shadowFalloff(float distance)
{
    if (distance <= 0 || distance >= SHADOW_SIZE) {
        return 0;
    }

    const float left = 1.0f - distance / SHADOW_SIZE;

    return SHADOW_ALPHA * left * left;
}

static void setTexel(uint8_t* mask, int size, int corner, int x, int y, float alpha)
{
    // The masks are built as the top left corner and mirrored.
    const int tx = (corner & 1) ? size - 1 - x : x;
    const int ty = (corner & 2) ? size - 1 - y : y;
    uint8_t* texel = &mask[(ty * size + tx) * 4];

    texel[0] = texel[1] = texel[2] = 255;
    texel[3] = (uint8_t)(alpha * 255.0f + 0.5f);
}

/// How much of a texel is inside a rounded corner, at a distance past its arc.
static float coverage(float past)
{
    const float inside = 0.5f - past * MASK_SCALE;

    return inside < 0 ? 0 : inside > 1 ? 1 : inside;
}

static void buildLineMask(MaskSet* set, int corner)
{
    const int size = set->radius * MASK_SCALE;
    const float inner_radius = set->radius - LINE_WIDTH;

    for (int y = 0; y < size; y++) {
        for (int x = 0; x < size; x++) {
            const float px = (x + 0.5f) / MASK_SCALE;
            const float py = (y + 0.5f) / MASK_SCALE;
            const float distance = hypotf(set->radius - px, set->radius - py);
            const float outer = coverage(distance - set->radius);
            // Below or right of the arc's start the line is straight.
            const bool in_hole = px >= LINE_WIDTH && py >= LINE_WIDTH;
            const float hole = in_hole ? coverage(distance - inner_radius) : 0;

            setTexel(set->line[corner], size, corner, x, y, outer * (1.0f - hole));
        }
    }
}

static void buildShadowMask(MaskSet* set, int corner)
{
    const int size = (set->radius + SHADOW_SIZE) * MASK_SCALE;

    for (int y = 0; y < size; y++) {
        for (int x = 0; x < size; x++) {
            const float px = (x + 0.5f) / MASK_SCALE;
            const float py = (y + 0.5f) / MASK_SCALE;
            const float distance = hypotf(set->radius + SHADOW_SIZE - px, set->radius + SHADOW_SIZE - py);
            const float alpha = shadowFalloff(distance - set->radius);

            setTexel(set->shadow[corner], size, corner, x, y, alpha);
        }
    }
}

/// The masks for a radius, built at its first use.
static const MaskSet* masksFor(int radius)
{
    MaskSet* set = s_masks;

    while (set < &s_masks[MASK_SETS - 1] && set->radius != 0 && set->radius != radius) {
        set++;
    }

    if (set->radius != radius) {
        set->radius = radius;

        for (int corner = 0; corner < 4; corner++) {
            buildLineMask(set, corner);
            buildShadowMask(set, corner);
        }
    }

    return set;
}

//-----------------------------------------------------------------------------
// Drawing
//-----------------------------------------------------------------------------

typedef struct {
    int x, y, width, height; // the line's outer box
    uint32_t color;          // abgr, or 0 for the gradient
    float turn;              // of the gradient
    int radius[4];           // of the outer corners, in the masks' order
} Ring;

static uint32_t mix(uint32_t a, uint32_t b, float part, int shift)
{
    const float from = (a >> shift) & 0xff;
    const float to = (b >> shift) & 0xff;

    return (uint32_t)(from + (to - from) * part);
}

/// The line's color where the point is, as abgr.
static uint32_t colorAt(const Ring* ring, float x, float y)
{
    if (ring->color) {
        return ring->color;
    }

    const float dx = x - (ring->x + ring->width * 0.5f);
    // The gradient is stretched with the box.
    const float dy = (y - (ring->y + ring->height * 0.5f)) * ring->width / ring->height;

    float t = atan2f(dx, -dy) / (float)M_TAU - ring->turn;
    t = (t - floorf(t)) * STOP_COUNT;

    const int i = (int)t;
    const uint32_t a = s_stops[i % STOP_COUNT];
    const uint32_t b = s_stops[(i + 1) % STOP_COUNT];
    const float part = t - i;

    return 0xff000000u | mix(a, b, part, 0) << 16 | mix(a, b, part, 8) << 8 | mix(a, b, part, 16);
}

static void lineSegment(const Ring* ring, int x, int y, int width, int height)
{
    renderRect(x, y, x + width, y + height, colorAt(ring, x + width * 0.5f, y + height * 0.5f));
}

static void drawShadow(const Ring* ring)
{
    const int* r = ring->radius;
    const int x = ring->x, y = ring->y;
    const int right = x + ring->width, bottom = y + ring->height;

    for (int d = 0; d < SHADOW_SIZE; d++) {
        const uint32_t color = SHADOW_COLOR | (uint32_t)(shadowFalloff(d + 0.5f) * 255.0f) << 24;

        renderRect(x + r[0], y - d - 1, right - r[1], y - d, color);
        renderRect(x + r[2], bottom + d, right - r[3], bottom + d + 1, color);
        renderRect(x - d - 1, y + r[0], x - d, bottom - r[2], color);
        renderRect(right + d, y + r[1], right + d + 1, bottom - r[3], color);
    }

    for (int corner = 0; corner < 4; corner++) {
        const MaskSet* set = masksFor(r[corner]);
        const int size = r[corner] + SHADOW_SIZE;
        const int left = (corner & 1) ? right - r[corner] : x - SHADOW_SIZE;
        const int top = (corner & 2) ? bottom - r[corner] : y - SHADOW_SIZE;

        renderImageScaled(set->shadow[corner], size * MASK_SCALE, size * MASK_SCALE, left, top, size, size,
                          RenderImageFormat_AlphaMask, 0xff000000u | SHADOW_COLOR);
    }
}

/// One straight side between two corners, in short pieces for the gradient.
static void drawEdge(const Ring* ring, int from, int to, int across, bool horizontal)
{
    for (int at = from; at < to; at += SEGMENT_LENGTH) {
        const int length = to - at < SEGMENT_LENGTH ? to - at : SEGMENT_LENGTH;

        if (horizontal) {
            lineSegment(ring, at, across, length, LINE_WIDTH);
        } else {
            lineSegment(ring, across, at, LINE_WIDTH, length);
        }
    }
}

static void drawEdges(const Ring* ring)
{
    const int* r = ring->radius;
    const int x = ring->x, y = ring->y;
    const int right = x + ring->width, bottom = y + ring->height;

    drawEdge(ring, x + r[0], right - r[1], y, true);
    drawEdge(ring, x + r[2], right - r[3], bottom - LINE_WIDTH, true);
    drawEdge(ring, y + r[0], bottom - r[2], x, false);
    drawEdge(ring, y + r[1], bottom - r[3], right - LINE_WIDTH, false);
}

static void drawCorners(const Ring* ring)
{
    for (int corner = 0; corner < 4; corner++) {
        const int r = ring->radius[corner];
        const int x = (corner & 1) ? ring->x + ring->width - r : ring->x;
        const int y = (corner & 2) ? ring->y + ring->height - r : ring->y;
        const uint32_t color = colorAt(ring, x + r * 0.5f, y + r * 0.5f);

        renderImageScaled(masksFor(r)->line[corner], r * MASK_SCALE, r * MASK_SCALE, x, y, r, r,
                          RenderImageFormat_AlphaMask, color);
    }
}

static void drawRing(int x, int y, int width, int height, uint32_t color, int top, int bottom_left,
                     int bottom_right)
{
    const double turns = armTicksToNs(armGetSystemTick()) / 1e9 / TURN_SECONDS;
    const Ring ring = {
        .x = x - LINE_WIDTH,
        .y = y - LINE_WIDTH,
        .width = width + 2 * LINE_WIDTH,
        .height = height + 2 * LINE_WIDTH,
        .color = color,
        .turn = turns - floor(turns),
        .radius = {top, top, bottom_left, bottom_right},
    };

    drawShadow(&ring);
    drawEdges(&ring);
    drawCorners(&ring);
}

void highlightDraw(int x, int y, int width, int height)
{
    drawRing(x, y, width, height, 0, OUTER_RADIUS, OUTER_RADIUS, OUTER_RADIUS);
}

void highlightDrawCorners(int x, int y, int width, int height, int top, int bottom_left, int bottom_right)
{
    drawRing(x, y, width, height, 0, top, bottom_left, bottom_right);
}

void highlightDrawFrame(int x, int y, int width, int height, color_t color)
{
    drawRing(x, y, width, height, color.abgr | 0xff000000u, OUTER_RADIUS, OUTER_RADIUS, OUTER_RADIUS);
}
