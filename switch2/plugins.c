/* SPDX-License-Identifier: ISC
 * Copyright 2026 ouncebrew
 */

#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <kaihen.h>

#include "plugins.h"
#include "reload.h"

#define MAX_PLUGINS 128

/// Bytes of name without NUL
#define NAME_LENGTH (HEN_PLUGIN_NAME_SIZE - 1)

#define PLUGIN_FILE_FORMAT PLUGIN_FOLDER "/%.*s/%.*s.%s"

#define PACKAGE_MAIN_OFFSET (16 + 2 * 24 + sizeof("main") + sizeof("main.npdm"))

#define STATE_POLL_NS 1000000000ull
#define ACTION_POLL_NS 100000000ull

typedef struct {
    char name[HEN_PLUGIN_NAME_SIZE];
    bool on_sd;
} FoundPlugin;

static Service s_hen;
static char s_message[256];
static u64 s_next_poll;

// last action
static bool s_busy;
static char s_active[HEN_PLUGIN_NAME_SIZE];
static HenPluginAction s_action;

//-----------------------------------------------------------------------------
// Helpers
//-----------------------------------------------------------------------------

static void setMessage(const char* format, ...)
{
    va_list arguments;

    va_start(arguments, format);
    vsnprintf(s_message, sizeof(s_message), format, arguments);
    va_end(arguments);
}

static void clearMessage(void)
{
    s_message[0] = 0;
}

static HenPluginName pluginName(const char* name)
{
    HenPluginName plugin = {0};

    snprintf(plugin.name, sizeof(plugin.name), "%.*s", NAME_LENGTH, name);

    return plugin;
}

static void pluginFilePath(char* path, size_t size, const char* name, const char* extension)
{
    snprintf(path, size, PLUGIN_FILE_FORMAT, NAME_LENGTH, name, NAME_LENGTH, name, extension);
}

//-----------------------------------------------------------------------------
// Changed files
//-----------------------------------------------------------------------------

/// Opens the .nso in the plugin's folder, or else the loose one.
static FILE* openPluginFile(const char* name)
{
    char path[256];

    pluginFilePath(path, sizeof(path), name, "nso");
    FILE* file = fopen(path, "rb");
    if (file) {
        return file;
    }

    snprintf(path, sizeof(path), PLUGIN_FOLDER "/%.*s.nso", NAME_LENGTH, name);

    return fopen(path, "rb");
}

/// Whether the program in the package differs from the .nso.
static bool packageDiffers(FILE* file, FILE* package)
{
    static u8 file_bytes[0x10000];
    static u8 package_bytes[0x10000];
    u64 packaged_size = 0;
    size_t count = 0;

    fseek(file, 0, SEEK_END);
    const long size = ftell(file);
    rewind(file);

    // The first entry's size field.
    fseek(package, 16 + 8, SEEK_SET);
    if (fread(&packaged_size, sizeof(packaged_size), 1, package) != 1) {
        return true;
    }

    if (size < 0 || packaged_size != (u64)size) {
        return true;
    }

    fseek(package, PACKAGE_MAIN_OFFSET, SEEK_SET);
    while ((count = fread(file_bytes, 1, sizeof(file_bytes), file)) > 0) {
        if (fread(package_bytes, 1, count, package) != count) {
            return true;
        }

        if (memcmp(file_bytes, package_bytes, count) != 0) {
            return true;
        }
    }

    return false;
}

static bool fileChanged(const char* name)
{
    char path[256];
    bool changed = false;

    FILE* file = openPluginFile(name);

    pluginFilePath(path, sizeof(path), name, "nsp");
    FILE* package = fopen(path, "rb");

    if (file && package) {
        changed = packageDiffers(file, package);
    }

    if (file) {
        fclose(file);
    }

    if (package) {
        fclose(package);
    }

    return changed;
}

//-----------------------------------------------------------------------------
// Finding plugins
//-----------------------------------------------------------------------------

static void addFound(FoundPlugin* found, int* count, const char* name, size_t length, bool on_sd)
{
    // layeredfs is part of HEN.
    if (length >= HEN_PLUGIN_NAME_SIZE || (length == 9 && !memcmp(name, "layeredfs", 9))) {
        return;
    }

    for (int i = 0; i < *count; i++) {
        if (strlen(found[i].name) == length && !memcmp(found[i].name, name, length)) {
            return;
        }
    }

    if (*count == MAX_PLUGINS) {
        return;
    }

    FoundPlugin* plugin = &found[(*count)++];
    memcpy(plugin->name, name, length);
    plugin->name[length] = 0;
    plugin->on_sd = on_sd;
}

static int compareFound(const void* a, const void* b)
{
    const char* left = ((const FoundPlugin*)a)->name;
    const char* right = ((const FoundPlugin*)b)->name;
    const int order = strcasecmp(left, right);

    return order ? order : strcmp(left, right);
}

/// Adds the plugin that an entry of the plugin folder is, if it is one.
static void addFolderEntry(FoundPlugin* found, int* count, const char* name)
{
    const size_t length = strlen(name);
    char path[320];
    struct stat info;

    // Hidden entries (macOS ._ files, .DS_Store) are never plugins.
    if (name[0] == '.' || !strcmp(name, "__MACOSX")) {
        return;
    }

    snprintf(path, sizeof(path), PLUGIN_FOLDER "/%s", name);

    if (stat(path, &info) == 0 && S_ISDIR(info.st_mode)) {
        // A plugin's folder: /kaihen/plugins/<name>/<name>.nso.
        pluginFilePath(path, sizeof(path), name, "nso");
        if (length <= NAME_LENGTH && fileExists(path)) {
            addFound(found, count, name, length, true);
        }
    } else if (length > 4 && !strcmp(name + length - 4, ".nso")) {
        // A loose <name>.nso. kaiHEN moves it into the plugin's folder when the plugin starts.
        addFound(found, count, name, length - 4, true);
    }
}

static void findOnSd(FoundPlugin* found, int* count)
{
    const struct dirent* entry;

    DIR* folder = opendir(PLUGIN_FOLDER);
    if (!folder) {
        return;
    }

    while ((entry = readdir(folder))) {
        addFolderEntry(found, count, entry->d_name);
    }

    closedir(folder);
}

/// Running plugins whose file is gone can still be stopped.
static void findRunning(FoundPlugin* found, int* count)
{
    HenPluginName running;

    for (u32 i = 0; R_SUCCEEDED(henGetRunningPluginName(&s_hen, i, &running)); i++) {
        const size_t length = strnlen(running.name, sizeof(running.name));

        addFound(found, count, running.name, length, false);
    }
}

static int findPlugins(FoundPlugin* found)
{
    int count = 0;

    findOnSd(found, &count);
    findRunning(found, &count);
    qsort(found, count, sizeof(found[0]), compareFound);

    return count;
}

//-----------------------------------------------------------------------------
// The list
//-----------------------------------------------------------------------------

/// Asks HEN which of the listed plugins run.
static void updateStates(void)
{
    HenPluginName name;

    // Index zero makes HEN drop the plugins that have exited.
    henGetRunningPluginName(&s_hen, 0, &name);

    for (menuEntry_s* me = menuGetCurrent()->firstEntry; me; me = me->next) {
        const HenPluginName plugin = pluginName(me->name);
        HenPluginProcess process;

        if (R_SUCCEEDED(henGetPluginProcess(&s_hen, &plugin, &process))) {
            me->plugin_state = process.state;
        }
    }
}

/// Replaces the current menu with the plugins.
static void buildList(const FoundPlugin* found, int count)
{
    menuListBegin(PLUGIN_FOLDER);

    for (int i = 0; i < count; i++) {
        menuEntry_s* me = menuCreateEntry(ENTRY_TYPE_PLUGIN);
        if (!me) {
            break;
        }

        snprintf(me->name, sizeof(me->name), "%.*s", NAME_LENGTH, found[i].name);
        me->plugin_on_sd = found[i].on_sd;
        menuListAdd(me);
    }

    menuListEnd();
}

static void checkChangedFiles(menu_s* menu)
{
    for (menuEntry_s* me = menu->firstEntry; me; me = me->next) {
        me->plugin_changed = me->plugin_on_sd &&
            me->plugin_state != HenPluginState_Stopped &&
            fileChanged(me->name);
    }
}

/// Selects the named plugin, or else the entry at index or the last one.
static void selectEntry(menu_s* menu, const char* name, int index)
{
    int i = 0;

    for (menuEntry_s* me = menu->firstEntry; me; me = me->next, i++) {
        if (!strcmp(me->name, name)) {
            index = i;
        }
    }

    if (index >= menu->nEntries) {
        index = menu->nEntries - 1;
    }

    menu->curEntry = index > 0 ? index : 0;
}

/// Reads the plugin folder again. A plugin menu that is already shown keeps
/// its selection and position.
static void reloadList(void)
{
    static FoundPlugin found[MAX_PLUGINS];
    char selected[HEN_PLUGIN_NAME_SIZE] = {0};
    int x_pos = 0;
    int index = 0;

    // Remember the selection.
    menu_s* menu = menuGetCurrent();
    if (!strcmp(menu->dirname, PLUGIN_FOLDER)) {
        int i = 0;

        for (menuEntry_s* me = menu->firstEntry; me; me = me->next, i++) {
            if (i == menu->curEntry) {
                snprintf(selected, sizeof(selected), "%.*s", NAME_LENGTH, me->name);
            }
        }

        x_pos = menu->xPos;
        index = menu->curEntry;
    }

    // Build the new list.
    const int count = findPlugins(found);
    buildList(found, count);

    menu = menuGetCurrent();
    updateStates();
    checkChangedFiles(menu);

    // Restore the selection.
    selectEntry(menu, selected, index);
    menu->xPos = x_pos;
}

//-----------------------------------------------------------------------------
// Actions
//-----------------------------------------------------------------------------

static const char* stageText(u32 stage)
{
    switch (stage) {
    case HenPluginStage_OpenProcessManager:
        return "opening the process manager";
    case HenPluginStage_Package:
        return "reading the file";
    case HenPluginStage_Stop:
        return "stopping the plugin";
    case HenPluginStage_Launch:
        return "creating the process";
    case HenPluginStage_Restore:
        return "restoring the loader";
    case HenPluginStage_Start:
        return "starting the process";
    case HenPluginStage_Handoff:
        return "connecting the plugin";
    case HenPluginStage_Ready:
        return "waiting for the plugin";
    default:
        return "preparing";
    }
}

static const char* actionText(HenPluginAction action)
{
    switch (action) {
    case HenPluginAction_Start:
        return "Starting";
    case HenPluginAction_Stop:
        return "Stopping";
    case HenPluginAction_ForceStop:
        return "Force stopping";
    case HenPluginAction_ForceRestart:
        return "Force restarting";
    default:
        return "Restarting";
    }
}

static void showFailure(Result rc, u32 stage)
{
    switch (rc) {
    case KAIHEN_RESULT_BAD_PLUGIN_FILE:
        setMessage("%s: The plugin file is damaged.", s_active);
        break;
    case KAIHEN_RESULT_PLUGIN_EXITED:
        setMessage("%s: The plugin crashed.", s_active);
        break;
    case KAIHEN_RESULT_PLUGIN_BUSY:
        setMessage("%s: Try again in a moment. (1)", s_active);
        break;
    case KAIHEN_RESULT_PLUGIN_UNKNOWN:
        setMessage("%s: Restart the console (2)", s_active);
        break;
    case KAIHEN_RESULT_PLUGIN_STILL_RUNNING:
        setMessage("%s: Plugin is still exiting (3)", s_active);
        break;
    default:
        setMessage("%s: failed while %s (%04u-%04u, 0x%x).", s_active, stageText(stage),
                   2000 + R_MODULE(rc), R_DESCRIPTION(rc), rc);
        break;
    }
}

static void showSuccess(u32 outcome)
{
    switch (outcome) {
    case HenPluginOutcome_Stopped:
        setMessage("%s stopped.", s_active);
        break;
    case HenPluginOutcome_NotReady:
        setMessage("%s runs, but didn't signal ready (4)", s_active);
        break;
    case HenPluginOutcome_TooManyServices:
        setMessage("%s can't run (5)", s_active);
        break;
    default:
        setMessage("%s started.", s_active);
        break;
    }
}

static void setTarget(const char* name)
{
    snprintf(s_active, sizeof(s_active), "%.*s", NAME_LENGTH, name);
}

/// Runs s_action on the plugin of s_active.
static void runAction(void)
{
    const HenPluginName plugin = pluginName(s_active);

    const Result rc = henRunPluginAction(&s_hen, &plugin, s_action);
    if (R_FAILED(rc)) {
        showFailure(rc, HenPluginStage_None);
        return;
    }

    s_busy = true;
    s_next_poll = 0;
    setMessage("%s %s...", actionText(s_action), s_active);
}

/// Starts an action that needs no question.
static void beginAction(const menuEntry_s* me, HenPluginAction action)
{
    setTarget(me->name);
    s_action = action;
    runAction();
}

static void forceConfirmed(void* arg)
{
    (void)arg;

    if (!s_busy) {
        runAction();
    }
}

/// Asks before forcing s_action on the plugin of s_active.
static void askForce(const char* question, HenPluginAction action)
{
    const bool restart = action == HenPluginAction_ForceRestart;

    s_action = action;
    menuCreateConfirmMsgBox(780, 300, question, forceConfirmed, NULL);
    menuSetConfirmLabel(restart ? "Force restart" : "Force stop");
}

/// The last action left the plugin running.
static void askForceStillRunning(void)
{
    const bool restart = s_action == HenPluginAction_Restart;
    char question[160];

    snprintf(question, sizeof(question), "%s is still running.\nIt may still be cleaning up.", s_active);
    askForce(question, restart ? HenPluginAction_ForceRestart : HenPluginAction_ForceStop);
}

static void finishAction(const HenPluginActionStatus* status, Result rc)
{
    s_busy = false;

    if (R_FAILED(rc)) {
        showFailure(rc, HenPluginStage_None);
    } else if (R_FAILED(status->result)) {
        showFailure(status->result, status->stage);
    } else {
        showSuccess(status->outcome);
    }

    reloadList();

    if (R_SUCCEEDED(rc) && status->result == KAIHEN_RESULT_PLUGIN_STILL_RUNNING) {
        askForceStillRunning();
    }
}

static void pollAction(void)
{
    HenPluginActionStatus status;

    const Result rc = henGetPluginActionStatus(&s_hen, &status);
    if (R_FAILED(rc) || status.phase == HenPluginActionPhase_Finished) {
        finishAction(&status, rc);
    }
}

/// Says so when there is nothing to stop.
static bool checkRunning(const menuEntry_s* me)
{
    if (!pluginsIsStopped(me)) {
        return true;
    }

    setMessage("%.*s is not running.", NAME_LENGTH, me->name);

    return false;
}

//-----------------------------------------------------------------------------
// Connection
//-----------------------------------------------------------------------------

static Result connectToHen(void)
{
    Service ro;
    Service hen = {0};
    HenPluginActionStatus status;

    Result rc = kaihenGetRoSession(&ro);
    if (R_SUCCEEDED(rc)) {
        rc = kaihenOpenHomebrewSession(&ro, &hen);
    }

    // Checks that this HEN has the plugin commands.
    if (R_SUCCEEDED(rc)) {
        rc = henGetPluginActionStatus(&hen, &status);
    }

    if (R_SUCCEEDED(rc)) {
        s_hen = hen;
    } else if (serviceIsActive(&hen)) {
        serviceClose(&hen);
    }

    return rc;
}

static void showConnectFailure(Result rc)
{
    char text[160];

    if (rc == KAIHEN_RESULT_UNKNOWN_COMMAND) {
        snprintf(text, sizeof(text), "This kaiHEN cannot start or stop plugins.\nPlease update kaiHEN.");
    } else {
        snprintf(text, sizeof(text), "Could not connect to kaiHEN (0x%x).", rc);
    }

    menuCreateMsgBox(780, 300, text);
}

//-----------------------------------------------------------------------------
// The menu
//-----------------------------------------------------------------------------

bool pluginsOpen(void)
{
    if (!serviceIsActive(&s_hen)) {
        const Result rc = connectToHen();
        if (R_FAILED(rc)) {
            showConnectFailure(rc);
            return false;
        }
    }

    if (!s_busy) {
        clearMessage();
    }

    s_next_poll = 0;
    reloadList();

    return true;
}

void pluginsExit(void)
{
    if (serviceIsActive(&s_hen)) {
        serviceClose(&s_hen);
    }
}

void pluginsUpdate(void)
{
    const u64 now = armTicksToNs(armGetSystemTick());

    if (now < s_next_poll) {
        return;
    }

    if (s_busy) {
        pollAction();
    } else {
        updateStates();
    }

    s_next_poll = now + (s_busy ? ACTION_POLL_NS : STATE_POLL_NS);
}

void pluginsRefresh(void)
{
    if (s_busy) {
        return;
    }

    clearMessage();
    reloadList();
}

//-----------------------------------------------------------------------------
// Buttons
//-----------------------------------------------------------------------------

void pluginsReloadHen(void)
{
    if (!s_busy) {
        reloadAsk(&s_hen);
    }
}

void pluginsActivate(const menuEntry_s* me)
{
    if (s_busy) {
        return;
    }

    if (!me->plugin_on_sd) {
        setMessage("%.*s: its .nso is no longer in its folder in /kaihen/plugins.", NAME_LENGTH, me->name);
        return;
    }

    beginAction(me, pluginsIsStopped(me) ? HenPluginAction_Start : HenPluginAction_Restart);
}

void pluginsStop(const menuEntry_s* me)
{
    if (s_busy || !checkRunning(me)) {
        return;
    }

    beginAction(me, HenPluginAction_Stop);
}

void pluginsForceStop(const menuEntry_s* me)
{
    char question[160];

    if (s_busy || !checkRunning(me)) {
        return;
    }

    setTarget(me->name);
    snprintf(question, sizeof(question), "Force stop %s?\nIt gets no chance to clean up.", s_active);
    askForce(question, HenPluginAction_ForceStop);
}

//-----------------------------------------------------------------------------
// What to show
//-----------------------------------------------------------------------------

const char* pluginsMessage(void)
{
    return s_message;
}

bool pluginsIsStopped(const menuEntry_s* me)
{
    return me->plugin_state == HenPluginState_Stopped;
}

const char* pluginsStateText(const menuEntry_s* me)
{
    switch (me->plugin_state) {
    case HenPluginState_Running:
        if (!me->plugin_on_sd) {
            return "Running (file deleted)";
        }

        return me->plugin_changed ? "Running (new file)" : "Running";
    case HenPluginState_Unknown:
        return "Unknown";
    case HenPluginState_Closing:
        return "Closing";
    default:
        return "Stopped";
    }
}
