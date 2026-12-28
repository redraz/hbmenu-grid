#pragma once

#include <switch.h>
#include "../common/common.h"

#ifdef __SWITCH2__

void pointerInit(void);
void pointerExit(void);

void pointerUpdate(const PadState* pad);
void pointerHandle(menu_s* menu, const PadState* pad, u64 keys_down);
void pointerDraw(void);

u64 pointerCapturedKeys(const menu_s* menu);
bool pointerHoldsList(const menu_s* menu);

#endif
