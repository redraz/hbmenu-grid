/* SPDX-License-Identifier: ISC
 * See reload.h. A thread sends the requests, because the new HEN's session
 * answers only once it has started.
 */
#include <kaihen.h>

#include "reload.h"

#define NS_PER_SECOND 1000000000ull
/// How long HEN may take to begin a reload.
#define BEGIN_SECONDS 15
/// After this long without an end, give up on it.
#define STUCK_SECONDS 120
#define POLL_NS 50000000ull

typedef enum {
    Reload_Idle,
    Reload_Running,
    Reload_Failed, // the old HEN goes on
    Reload_Done,   // hbmenu must close
} ReloadState;

static Service* s_hen;
static Thread s_thread;
static bool s_has_thread;
static u64 s_start_tick;
static bool s_must_exit;

// Shared with the thread, under s_lock.
static Mutex s_lock;
static ReloadState s_state;
static char s_text[256];
static float s_progress;

//-----------------------------------------------------------------------------
// The thread
//-----------------------------------------------------------------------------

static void report(ReloadState state, float progress, const char* text)
{
    mutexLock(&s_lock);

    // The screen may have given up already.
    if (s_state == Reload_Running) {
        s_state = state;
        s_progress = progress;
        snprintf(s_text, sizeof(s_text), "%s", text);
    }

    mutexUnlock(&s_lock);
}

/// Follows the old HEN until it has exited. False when the reload failed.
static bool followOldHen(void)
{
    const u64 deadline = armGetSystemTick() + armNsToTicks(BEGIN_SECONDS * NS_PER_SECOND);
    HenReloadStatus status;
    char text[256];

    while (R_SUCCEEDED(henGetReloadStatus(s_hen, &status))) {
        if (status.phase == HenReloadPhase_None) {
            report(Reload_Failed, 0, "The reload was cancelled.");
            return false;
        }

        if (status.phase == HenReloadPhase_Failed) {
            snprintf(text, sizeof(text), "The reload failed (step %u, 0x%x).\nThe old kaiHEN is still running.",
                     status.stage, status.result);
            report(Reload_Failed, 0, text);
            return false;
        }

        const bool late = status.phase == HenReloadPhase_Waiting && armGetSystemTick() > deadline;
        if (late && R_SUCCEEDED(henCancelReload(s_hen))) {
            report(Reload_Failed, 0, "kaiHEN is busy. Nothing was reloaded.");
            return false;
        }

        report(Reload_Running, 0.05f + 0.07f * status.stage, "Reloading kaiHEN...");
        svcSleepThread(POLL_NS);
    }

    return true;
}

/// Follows the new HEN until it has finished.
static void followNewHen(Service* next)
{
    HenReloadStatus status = {0};
    char text[256];
    Result rc;

    while (R_SUCCEEDED(rc = henGetReloadStatus(next, &status)) &&
           status.phase != HenReloadPhase_Finished && status.phase != HenReloadPhase_Failed) {
        report(Reload_Running, 0.8f, "Starting the new kaiHEN...");
        svcSleepThread(POLL_NS);
    }

    if (R_FAILED(rc) || status.phase == HenReloadPhase_Failed) {
        snprintf(text, sizeof(text), "The new kaiHEN does not answer (0x%x).\nRestart the console.",
                 R_FAILED(rc) ? rc : status.result);
    } else if (status.stage == HenReloadStage_ReplaceRo || R_FAILED(status.result)) {
        snprintf(text, sizeof(text), "kaiHEN was reloaded, but a step failed (0x%x).\nRestart the console.",
                 status.result);
    } else {
        snprintf(text, sizeof(text), "kaiHEN was reloaded.\nPlugins: %u started, %u failed.",
                 status.plugins_started, status.plugins_failed);
    }

    report(Reload_Done, 1.0f, text);
}

static void reloadThread(void* arg)
{
    (void)arg;
    Service next = {0};
    char text[256];

    const Result rc = henReloadFromApplication(s_hen, &next);
    if (R_FAILED(rc)) {
        if (rc == KAIHEN_RESULT_UNKNOWN_COMMAND) {
            snprintf(text, sizeof(text), "This kaiHEN cannot reload itself.\nRestart the console.");
        } else {
            snprintf(text, sizeof(text), "kaiHEN cannot reload now (0x%x).", rc);
        }

        report(Reload_Failed, 0, text);
        return;
    }

    if (followOldHen()) {
        followNewHen(&next);
    }

    svcCloseHandle(next.session);
}

//-----------------------------------------------------------------------------
// The screen
//-----------------------------------------------------------------------------

/// Gives the HOME Button and sleep back, or takes them.
static void holdConsole(bool hold)
{
    if (hold) {
        appletBeginBlockingHomeButtonShortAndLongPressed(0);
    } else {
        appletEndBlockingHomeButtonShortAndLongPressed();
    }

    appletSetAutoSleepDisabled(hold);
}

static void joinThread(void)
{
    if (!s_has_thread) {
        return;
    }

    threadWaitForExit(&s_thread);
    threadClose(&s_thread);
    s_has_thread = false;
}

static void showOutcome(const char* text)
{
    menuMsgBoxSetNetloaderState(false, NULL, false, 0);
    menuCloseMsgBox();
    menuCreateMsgBox(780, 300, text);
}

static bool startThread(void)
{
    if (R_FAILED(threadCreate(&s_thread, reloadThread, NULL, NULL, 0x20000, 0x2c, -2))) {
        return false;
    }

    if (R_FAILED(threadStart(&s_thread))) {
        threadClose(&s_thread);
        return false;
    }

    s_has_thread = true;
    return true;
}

static void startReload(void* arg)
{
    (void)arg;

    s_state = Reload_Running;
    s_progress = 0;
    snprintf(s_text, sizeof(s_text), "Reloading kaiHEN...");
    s_start_tick = armGetSystemTick();
    holdConsole(true);

    if (!startThread()) {
        s_state = Reload_Idle;
        holdConsole(false);
        showOutcome("Could not start the reload.");
        return;
    }

    // The NetLoader's box has a progress bar and no buttons.
    menuCreateMsgBox(780, 300, "");
}

void reloadAsk(Service* hen)
{
    s_hen = hen;
    menuCreateConfirmMsgBox(780, 300,
                            "Reload kaiHEN?\nPlugins will restart and hbmenu will close",
                            startReload, NULL);
    menuSetConfirmLabel("Reload");
}

void reloadUpdate(void)
{
    char text[256];

    if (!reloadIsActive() || s_must_exit) {
        return;
    }

    mutexLock(&s_lock);

    // A stuck thread is left alone: it ends with the process.
    if (s_state == Reload_Running &&
        armGetSystemTick() - s_start_tick > armNsToTicks(STUCK_SECONDS * NS_PER_SECOND)) {
        s_state = Reload_Done;
        s_has_thread = false;
        snprintf(s_text, sizeof(s_text), "kaiHEN did not restart.\nRestart the console.");
    }

    const ReloadState state = s_state;
    const float progress = s_progress;
    snprintf(text, sizeof(text), "%s", s_text);

    mutexUnlock(&s_lock);

    if (state == Reload_Running) {
        menuMsgBoxSetNetloaderState(true, text, true, progress);
        return;
    }

    joinThread();
    holdConsole(false);
    showOutcome(text);

    if (state == Reload_Done) {
        s_must_exit = true;
    } else {
        s_state = Reload_Idle;
    }
}

bool reloadIsActive(void)
{
    // Only the main thread sets Idle, and no other value becomes it.
    return s_state != Reload_Idle;
}

bool reloadMustExit(void)
{
    return s_must_exit;
}

void reloadExit(void)
{
    if (s_state != Reload_Running) {
        joinThread();
    }
}
