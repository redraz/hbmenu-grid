/* SPDX-License-Identifier: ISC
 * Restarts kaiHEN without restarting the console.
 */
#pragma once

#include "../common/common.h"

// Asks first. hen is an open HEN homebrew session, which must stay open.
void reloadAsk(Service* hen);
// Once per frame: shows the progress and the outcome.
void reloadUpdate(void);
// While true, the reload has the screen: no other input or HEN request.
bool reloadIsActive(void);
// The old HEN is gone, and with it what hbmenu had from it: hbmenu can only
// close to the HOME Menu.
bool reloadMustExit(void);
void reloadExit(void);
