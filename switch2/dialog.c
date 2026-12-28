/* SPDX-License-Identifier: ISC
 * See dialog.h. Colors and proportions follow qlaunch-ext's dialogs.
 */
#include <math.h>

#include "dialog.h"
#include "highlight.h"
#include "render.h"

#define SCREEN_WIDTH 1280
#define SCREEN_HEIGHT 720

#define WINDOW_RADIUS 11

// The cursor's corners: those on the window's corners and the others.
#define CURSOR_OUTER_RADIUS 13
#define CURSOR_INNER_RADIUS 4

#define PROGRESS_WIDTH 400
#define PROGRESS_HEIGHT 8

// Mask texels across a corner.
#define MASK_SIZE (WINDOW_RADIUS * 4)

typedef struct {
    color_t window, text, line, accent, focus, track;
    uint8_t dim; // opacity of the black behind the box
} Palette;

static const Palette s_light = {
    .window = {.abgr = 0xffefefef},
    .text = {.abgr = 0xff101010},
    .line = {.abgr = 0xffa2a2a2},
    .accent = {.abgr = 0xffd86602},
    .focus = {.abgr = 0xfff8f8f8},
    .track = {.abgr = 0xffc8c8c8},
    .dim = 153,
};

static const Palette s_dark = {
    .window = {.abgr = 0xff2e2e2e},
    .text = {.abgr = 0xffe0e0e0},
    .line = {.abgr = 0xff6c6c6c},
    .accent = {.abgr = 0xffffcc20},
    .focus = {.abgr = 0xff3c3c3c},
    .track = {.abgr = 0xff606060},
    .dim = 204,
};

// The quarter circles: top left, top right, bottom left, bottom right.
static uint8_t s_masks[4][MASK_SIZE * MASK_SIZE * 4];
static bool s_has_masks;

static bool s_cancel_focused;

//-----------------------------------------------------------------------------
// Focus
//-----------------------------------------------------------------------------

void dialogResetFocus(void)
{
    s_cancel_focused = false;
}

void dialogMoveFocus(int direction)
{
    s_cancel_focused = direction < 0;
}

bool dialogCancelFocused(void)
{
    return s_cancel_focused;
}

//-----------------------------------------------------------------------------
// Rounded boxes
//-----------------------------------------------------------------------------

static void buildMasks(void)
{
    if (s_has_masks) {
        return;
    }

    for (int y = 0; y < MASK_SIZE; y++) {
        for (int x = 0; x < MASK_SIZE; x++) {
            const float distance = hypotf(MASK_SIZE - x - 0.5f, MASK_SIZE - y - 0.5f);
            float alpha = MASK_SIZE - distance + 0.5f;

            alpha = alpha < 0 ? 0 : alpha > 1 ? 1 : alpha;

            for (int corner = 0; corner < 4; corner++) {
                const int tx = (corner & 1) ? MASK_SIZE - 1 - x : x;
                const int ty = (corner & 2) ? MASK_SIZE - 1 - y : y;
                uint8_t *texel = &s_masks[corner][(ty * MASK_SIZE + tx) * 4];

                texel[0] = texel[1] = texel[2] = 255;
                texel[3] = (uint8_t)(alpha * 255.0f + 0.5f);
            }
        }
    }

    s_has_masks = true;
}

/// Fills a box with a radius for each corner, in the masks' order.
static void fillRounded(int x, int y, int width, int height, const int radius[4], uint32_t color)
{
    const int top = radius[0] > radius[1] ? radius[0] : radius[1];
    const int bottom = radius[2] > radius[3] ? radius[2] : radius[3];

    buildMasks();

    renderRect(x + radius[0], y, x + width - radius[1], y + top, color);
    renderRect(x, y + top, x + width, y + height - bottom, color);
    renderRect(x + radius[2], y + height - bottom, x + width - radius[3], y + height, color);

    for (int corner = 0; corner < 4; corner++) {
        const int r = radius[corner];
        if (r == 0) {
            continue;
        }

        const int cx = (corner & 1) ? x + width - r : x;
        const int cy = (corner & 2) ? y + height - r : y;

        renderImageScaled(s_masks[corner], MASK_SIZE, MASK_SIZE, cx, cy, r, r, RenderImageFormat_AlphaMask,
                          color);
    }
}

//-----------------------------------------------------------------------------
// Contents
//-----------------------------------------------------------------------------

/// Text centered in the area above the buttons.
static void drawBody(const Palette *colors, const char *text, int x, int y, int width, int height)
{
    uint32_t text_width = 0, text_height = 0;

    GetTextDimensions(interuiregular18, text, &text_width, &text_height);

    if (text_width < (uint32_t)width && text_height < (uint32_t)height) {
        DrawText(interuiregular18, GetTextXCoordinate(interuiregular18, x + width / 2, text, 'c'),
                 y + (height - (int)text_height) / 2, colors->text, text);
    }
}

static void drawLabel(const Palette *colors, const char *label, int x, int y, int width, int height)
{
    DrawText(interuimedium20, GetTextXCoordinate(interuimedium20, x + width / 2, label, 'c'), y + height / 2 + 9,
             colors->accent, label);
}

/// A button along the bottom of the window. left and right say which of the
/// window's bottom corners it has.
static void drawButton(const Palette *colors, const char *label, int x, int y, int width, int height, bool left,
                       bool right, bool focused)
{
    if (focused) {
        const int radius[4] = {0, 0, left ? WINDOW_RADIUS : 0, right ? WINDOW_RADIUS : 0};

        fillRounded(x, y, width, height, radius, colors->focus.abgr);
    }

    drawLabel(colors, label, x, y, width, height);

    if (focused) {
        highlightDrawCorners(x, y, width, height, CURSOR_INNER_RADIUS,
                             left ? CURSOR_OUTER_RADIUS : CURSOR_INNER_RADIUS,
                             right ? CURSOR_OUTER_RADIUS : CURSOR_INNER_RADIUS);
    }
}

static void drawButtons(const Palette *colors, const MessageBox *box, int x, int y, int height)
{
    const int width = box->width;
    const int half = width / 2;

    renderRect(x, y, x + width, y + 1, colors->line.abgr);

    if (!box->confirm) {
        drawButton(colors, textGetString(StrId_MsgBox_OK), x, y + 1, width, height - 1, true, true, true);
        return;
    }

    const char *confirm = box->confirmLabel ? box->confirmLabel : textGetString(StrId_MsgBox_LaunchAnyway);

    renderRect(x + half, y + 1, x + half + 1, y + height, colors->line.abgr);

    // The focused button goes last: its cursor covers the lines around it.
    for (int pass = 0; pass < 2; pass++) {
        const bool focused = pass == 1;

        if (focused == s_cancel_focused) {
            drawButton(colors, textGetString(StrId_MsgBox_Cancel), x, y + 1, half, height - 1, true, false, focused);
        } else {
            drawButton(colors, confirm, x + half + 1, y + 1, width - half - 1, height - 1, false, true, focused);
        }
    }
}

static void drawProgress(const Palette *colors, int center, int y, float progress)
{
    const int radius[4] = {PROGRESS_HEIGHT / 2, PROGRESS_HEIGHT / 2, PROGRESS_HEIGHT / 2, PROGRESS_HEIGHT / 2};
    const int x = center - PROGRESS_WIDTH / 2;
    const float part = progress < 0 ? 0 : progress > 1 ? 1 : progress;
    const int filled = (int)(part * PROGRESS_WIDTH);
    char percent[32];

    fillRounded(x, y, PROGRESS_WIDTH, PROGRESS_HEIGHT, radius, colors->track.abgr);

    if (filled >= PROGRESS_HEIGHT) {
        fillRounded(x, y, filled, PROGRESS_HEIGHT, radius, colors->accent.abgr);
    }

    snprintf(percent, sizeof(percent), "%.02f%%", progress * 100);
    DrawText(interuiregular18, GetTextXCoordinate(interuiregular18, center, percent, 'c'), y + 36, colors->text,
             percent);
}

void dialogDraw(const MessageBox *box, const char *status, float progress)
{
    const Palette *colors = themeGlobalPreset == THEME_PRESET_DARK ? &s_dark : &s_light;
    const int radius[4] = {WINDOW_RADIUS, WINDOW_RADIUS, WINDOW_RADIUS, WINDOW_RADIUS};
    const int width = box->width;
    const int height = box->height;
    const int x = SCREEN_WIDTH / 2 - width / 2;
    const int y = SCREEN_HEIGHT / 2 - height / 2;
    // The theme sets the button row's height, and touch uses it too.
    const int row = -themeCurrent.layoutObjects[ThemeLayoutId_MsgBoxSeparator].posStart[1];

    renderRect(0, 0, SCREEN_WIDTH, SCREEN_HEIGHT, (uint32_t)colors->dim << 24);
    fillRounded(x, y, width, height, radius, colors->window.abgr);
    drawBody(colors, status ? status : box->text, x, y, width, height - row);

    if (!status) {
        drawButtons(colors, box, x, y + height - row, row);
    } else if (progress >= 0) {
        drawProgress(colors, x + width / 2, y + height - row, progress);
    }
}
