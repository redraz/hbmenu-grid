/* SPDX-License-Identifier: ISC
 * Copyright 2026 ouncebrew
 */

#pragma once

#include "../common/common.h"

#define PLUGIN_FOLDER "sdmc:/kaihen/plugins"

//-----------------------------------------------------------------------------
// The menu
//-----------------------------------------------------------------------------

bool pluginsOpen(void);
void pluginsExit(void);
void pluginsUpdate(void);
void pluginsRefresh(void);

//-----------------------------------------------------------------------------
// Actions.
//-----------------------------------------------------------------------------

void pluginsActivate(const menuEntry_s* me);
void pluginsStop(const menuEntry_s* me);
void pluginsForceStop(const menuEntry_s* me);

//-----------------------------------------------------------------------------
// What to show
//-----------------------------------------------------------------------------

const char* pluginsMessage(void);
const char* pluginsStateText(const menuEntry_s* me);
bool pluginsIsStopped(const menuEntry_s* me);
