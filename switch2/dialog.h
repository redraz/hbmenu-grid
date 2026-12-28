/* SPDX-License-Identifier: ISC
 * Message boxes drawn as Switch 2 dialogs: a rounded window, buttons split off
 * by thin lines, and the selection cursor on the focused one.
 */
#pragma once

#include "../common/common.h"

// A confirmation box has Cancel on the left and its confirm choice on the right.
// The confirm choice has the focus when the box opens.
void dialogResetFocus(void);
void dialogMoveFocus(int direction);
bool dialogCancelFocused(void);

// Draws the box in the middle of the screen. status replaces the box's text and
// takes its buttons away; progress is below zero when there is no bar.
void dialogDraw(const MessageBox *box, const char *status, float progress);
