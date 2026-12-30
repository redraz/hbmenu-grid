#pragma once

#include <switch.h>
#include "../common/common.h"

struct touchInfo_s {
    bool gestureInProgress;
    HidTouchState firstTouch;
    HidTouchState prevTouch;
    bool isTap;
    int initMenuXPos;
    int initMenuIndex;
    int lastSlideSpeed;
    bool gridScrollGesture;
    int gridStartTop;
    int lastTouchY;
};

void touchInit(void);
void handleTouch(menu_s* menu);
void handleTap(menu_s* menu, int x1, int y1);
bool checkInsideTextLayoutObject(ThemeLayoutId id, int x, int y);