#include "nx_pointer.h"

#ifdef __SWITCH2__

#include <math.h>
#include <stdlib.h>

#include "nx_touch.h"
#include "../switch2/render.h"

#define AREA_WIDTH 1280
#define AREA_HEIGHT 720

// A Joy-Con 2 in mouse mode stands on its rail: gravity is on the X axis.
#define GRIP_MIN_ACCEL 0.85f
#define GRIP_MAX_ACCEL 1.15f
// Frames that mouse mode lasts after the grip is lost, against flicker.
#define GRIP_LINGER_FRAMES 15

#define STICK_DEADZONE 6000
#define STICK_SCROLL_SPEED 40 // pixels per frame at full tilt

// A left button that moves this far is a drag, not a click.
#define CLICK_MOVEMENT_GAP 20

#define CURSOR_RADIUS 13
#define CURSOR_COLOR 0x808080u
#define CURSOR_ALPHA 0x70
#define CURSOR_ALPHA_PRESSED 0xe0

#define NPAD_COUNT 8

// Gamepad buttons that give a hovered list back its usual scrolling.
#define GAMEPAD_ACTIONS (HidNpadButton_AnyLeft | HidNpadButton_AnyRight | \
                         HidNpadButton_AnyUp | HidNpadButton_AnyDown | \
                         HidNpadButton_ZL | HidNpadButton_ZR | \
                         HidNpadButton_A | HidNpadButton_B | \
                         HidNpadButton_X | HidNpadButton_Y | HidNpadButton_Minus)

enum {
    GripStyle_Dual,
    GripStyle_Left,
    GripStyle_Right,
    GripStyle_Count
};

static const u32 s_styles[GripStyle_Count] = {
    HidNpadStyleTag_NpadJoyDual,
    HidNpadStyleTag_NpadJoyLeft,
    HidNpadStyleTag_NpadJoyRight,
};

static PadPointer s_pointer;
static bool s_ready;
static bool s_hidsys;
static HidSixAxisSensorHandle s_sensors[NPAD_COUNT][GripStyle_Count][2];

static int s_linger;
static PadPointerSide s_side;     // the side in mouse mode, or None
static const menu_s* s_held_menu; // the menu whose list must stay where it is
static bool s_button_held;        // either mouse button, for the cursor

// The left button, from press to release.
static struct {
    bool active;
    bool moved;      // too far to be a click
    bool drags_list;
    int x, y;        // where it was pressed
    int last_x;
    int speed;       // of the drag, in the last frame
} s_press;

//-----------------------------------------------------------------------------
// Sensors
//-----------------------------------------------------------------------------

static int sensorCount(int style)
{
    return style == GripStyle_Dual ? 2 : 1;
}

static void startSensors(int id, int style)
{
    const int count = sensorCount(style);
    const HidNpadIdType npad = HidNpadIdType_No1 + id;

    if (R_FAILED(hidGetSixAxisSensorHandles(s_sensors[id][style], count, npad, s_styles[style]))) {
        return;
    }

    for (int i = 0; i < count; i++) {
        hidStartSixAxisSensor(s_sensors[id][style][i]);
    }
}

static void stopSensors(int id, int style)
{
    for (int i = 0; i < sensorCount(style); i++) {
        hidStopSixAxisSensor(s_sensors[id][style][i]);
    }
}

static HidSixAxisSensorState readSixAxis(HidSixAxisSensorHandle handle)
{
    HidSixAxisSensorState state = {0};

    hidGetSixAxisSensorStates(handle, &state, 1);

    // Exactly the resting default: the sensor input is not given to us yet.
    if (s_hidsys && state.acceleration.x == 0.f && state.acceleration.y == 0.f && state.acceleration.z == -1.f) {
        const u64 aruid = appletGetAppletResourceUserId();

        serviceDispatchIn(hidsysGetServiceSession(), 500, aruid);
        hidGetSixAxisSensorStates(handle, &state, 1);
    }

    return state;
}

/// Gets the sensor of the Joy-Con of one side on a controller, if it has one.
static bool getSensor(int id, bool left, HidSixAxisSensorHandle* handle)
{
    const u32 style_set = hidGetNpadStyleSet(HidNpadIdType_No1 + id);

    if (style_set & HidNpadStyleTag_NpadJoyDual) {
        *handle = s_sensors[id][GripStyle_Dual][left ? 0 : 1];
    } else if (left && (style_set & HidNpadStyleTag_NpadJoyLeft)) {
        *handle = s_sensors[id][GripStyle_Left][0];
    } else if (!left && (style_set & HidNpadStyleTag_NpadJoyRight)) {
        *handle = s_sensors[id][GripStyle_Right][0];
    } else {
        return false;
    }

    return true;
}

/// Whether the Joy-Con of this side, on any of the pad's controllers, is held as a mouse.
static bool isBeingUsed(const PadState* pad, PadPointerSide side)
{
    const bool left = side == PadPointerSide_Left;

    for (int id = 0; id < NPAD_COUNT; id++) {
        HidSixAxisSensorHandle handle;

        if (!(pad->id_mask & BIT(id)) || !getSensor(id, left, &handle)) {
            continue;
        }

        // Gravity points opposite ways on the two rails.
        float x = readSixAxis(handle).acceleration.x;
        if (!left) {
            x = -x;
        }

        if (x >= GRIP_MIN_ACCEL && x <= GRIP_MAX_ACCEL) {
            return true;
        }
    }

    return false;
}

//-----------------------------------------------------------------------------
// The list
//-----------------------------------------------------------------------------

static bool listScrolls(const menu_s* menu)
{
    return menu->nEntries > themeCurrent.layoutObjects[ThemeLayoutId_MenuListTiles].posEnd[0];
}

/// Whether a message box or the NetLoader is over the list.
static bool listCovered(void)
{
    return menuIsMsgBoxOpen() || menuIsNetloaderActive();
}

/// Whether y is in the row of entries.
static bool inListRow(int y)
{
    const ThemeLayoutObject* layoutobj = &themeCurrent.layoutObjects[ThemeLayoutId_MenuList];

    return y > layoutobj->posStart[1] && y < layoutobj->posStart[1] + layoutobj->size[1];
}

/// Selects the entry under the pointer.
static void hover(menu_s* menu)
{
    const ThemeLayoutObject* layoutobj = &themeCurrent.layoutObjects[ThemeLayoutId_MenuList];

    if (listCovered() || menu->slideSpeed != 0 || !inListRow(s_pointer.y)) {
        return;
    }

    for (int i = 0; i < menu->nEntries; i++) {
        const int x = layoutobj->posStart[0] + i * layoutobj->posEnd[0] + menu->xPos;

        if (s_pointer.x >= x && s_pointer.x <= x + layoutobj->size[0]) {
            menu->curEntry = i;
            s_held_menu = menu;
            break;
        }
    }
}

/// Scrolls the list with the stick.
static void scroll(menu_s* menu, const PadState* pad)
{
    const HidAnalogStickState stick = padGetStickPos(pad, s_side == PadPointerSide_Left ? 0 : 1);
    // Down and right go forward in the list.
    const int tilt = abs(stick.y) > abs(stick.x) ? stick.y : -stick.x;

    if (abs(tilt) < STICK_DEADZONE || !listScrolls(menu) || listCovered()) {
        return;
    }

    s_held_menu = NULL;

    const ThemeLayoutObject* layoutobj = &themeCurrent.layoutObjects[ThemeLayoutId_MenuList];
    const int entries_count = themeCurrent.layoutObjects[ThemeLayoutId_MenuListTiles].posEnd[0];
    const int min_x = -(menu->nEntries - entries_count) * layoutobj->posEnd[0];
    const bool at_end = (tilt > 0 && menu->xPos >= 0) || (tilt < 0 && menu->xPos <= min_x);

    menu->slideSpeed = at_end ? 0 : tilt * STICK_SCROLL_SPEED / JOYSTICK_MAX;
}

//-----------------------------------------------------------------------------
// Buttons
//-----------------------------------------------------------------------------

static void leftClick(menu_s* menu, int x, int y)
{
    s_held_menu = NULL;
    menu->slideSpeed = 0;
    handleTap(menu, x, y);
}

static void rightClick(void)
{
    s_held_menu = NULL;

    if (menuIsMsgBoxOpen() && !menuIsNetloaderActive()) {
        menuCloseMsgBox();
    } else {
        launchMenuBackTask();
    }
}

static void leftPress(menu_s* menu)
{
    s_press.active = true;
    s_press.moved = false;
    s_press.x = s_pointer.x;
    s_press.y = s_pointer.y;
    s_press.last_x = s_pointer.x;
    s_press.speed = 0;
    s_press.drags_list = listScrolls(menu) && !listCovered() && inListRow(s_press.y);

    // Stop a sliding list, and keep it still under the button.
    menu->slideSpeed = 0;
    s_held_menu = menu;
}

/// The list follows the pointer, as it follows a finger.
static void leftDrag(menu_s* menu)
{
    if (abs(s_pointer.x - s_press.x) > CLICK_MOVEMENT_GAP ||
        abs(s_pointer.y - s_press.y) > CLICK_MOVEMENT_GAP) {
        s_press.moved = true;
    }

    if (!s_press.moved || !s_press.drags_list) {
        return;
    }

    s_press.speed = s_pointer.x - s_press.last_x;
    s_press.last_x = s_pointer.x;
    menu->slideSpeed = s_press.speed;
    s_held_menu = menu;
}

static void leftRelease(menu_s* menu)
{
    s_press.active = false;

    if (!s_press.moved) {
        leftClick(menu, s_press.x, s_press.y);
        return;
    }

    // Let go of the list, which slides on if it was still moving.
    s_held_menu = NULL;
    if (s_press.drags_list) {
        menu->slideSpeed = s_press.speed;
    }
}

/// The Joy-Con was lifted: a press in progress is not a click.
static void cancelPress(void)
{
    if (s_press.active) {
        s_held_menu = NULL;
    }

    s_press.active = false;
    s_button_held = false;
}

//-----------------------------------------------------------------------------
// Frame
//-----------------------------------------------------------------------------

void pointerInit(void)
{
    s_ready = R_SUCCEEDED(padPointerInitialize(&s_pointer, AREA_WIDTH, AREA_HEIGHT));
    if (!s_ready) {
        return;
    }

    s_hidsys = R_SUCCEEDED(hidsysInitialize());

    for (int id = 0; id < NPAD_COUNT; id++) {
        for (int style = 0; style < GripStyle_Count; style++) {
            startSensors(id, style);
        }
    }
}

void pointerExit(void)
{
    if (!s_ready) {
        return;
    }

    for (int id = 0; id < NPAD_COUNT; id++) {
        for (int style = 0; style < GripStyle_Count; style++) {
            stopSensors(id, style);
        }
    }

    if (s_hidsys) {
        hidsysExit();
    }

    padPointerExit(&s_pointer);
    s_ready = false;
}

void pointerUpdate(const PadState* pad)
{
    if (!s_ready) {
        return;
    }

    padPointerUpdate(&s_pointer, pad);

    if (s_pointer.active && isBeingUsed(pad, s_pointer.side)) {
        s_linger = GRIP_LINGER_FRAMES;
    } else if (s_linger > 0) {
        s_linger--;
    }

    s_side = s_pointer.active && s_linger > 0 ? s_pointer.side : PadPointerSide_None;
}

void pointerHandle(menu_s* menu, const PadState* pad, u64 keys_down)
{
    if (keys_down & GAMEPAD_ACTIONS) {
        s_held_menu = NULL;
    }

    if (s_side == PadPointerSide_None) {
        cancelPress();
        return;
    }

    const bool left = s_side == PadPointerSide_Left;
    const u64 left_button = left ? HidNpadButton_L : HidNpadButton_R;
    const u64 right_button = left ? HidNpadButton_ZL : HidNpadButton_ZR;
    const u64 down = padGetButtonsDown(pad);
    const u64 held = padGetButtons(pad);

    s_button_held = (held & (left_button | right_button)) != 0;

    if (s_press.active) {
        leftDrag(menu);
        if (!(held & left_button)) {
            leftRelease(menu);
        }

        return;
    }

    scroll(menu, pad);
    if (s_pointer.delta_x || s_pointer.delta_y) {
        hover(menu);
    }

    if (down & left_button) {
        leftPress(menu);
    } else if (down & right_button) {
        rightClick();
    }
}

u64 pointerCapturedKeys(const menu_s* menu)
{
    if (s_side == PadPointerSide_None) {
        return 0;
    }

    const bool left = s_side == PadPointerSide_Left;
    u64 keys = left ? (HidNpadButton_L | HidNpadButton_ZL) : (HidNpadButton_R | HidNpadButton_ZR);

    // The stick is the scroll wheel. A list that fits the screen has nothing
    // to scroll, so there it keeps moving the selection.
    if (!listScrolls(menu)) {
        return keys;
    }

    if (left) {
        keys |= HidNpadButton_StickLLeft | HidNpadButton_StickLUp |
                HidNpadButton_StickLRight | HidNpadButton_StickLDown;
    } else {
        keys |= HidNpadButton_StickRLeft | HidNpadButton_StickRUp |
                HidNpadButton_StickRRight | HidNpadButton_StickRDown;
    }

    return keys;
}

bool pointerHoldsList(const menu_s* menu)
{
    return s_held_menu == menu;
}

//-----------------------------------------------------------------------------
// Cursor
//-----------------------------------------------------------------------------

/// A span of one of the cursor's rows, its ends covering part of a pixel.
static void cursorRow(float x0, float x1, int y, uint32_t alpha)
{
    const int left = (int)ceilf(x0);
    const int right = (int)floorf(x1);
    const uint32_t left_alpha = (uint32_t)(alpha * (left - x0));
    const uint32_t right_alpha = (uint32_t)(alpha * (x1 - right));

    renderRect(left, y, right, y + 1, CURSOR_COLOR | (alpha << 24));
    renderRect(left - 1, y, left, y + 1, CURSOR_COLOR | (left_alpha << 24));
    renderRect(right, y, right + 1, y + 1, CURSOR_COLOR | (right_alpha << 24));
}

/// A translucent circle around the pointer, more opaque while clicking.
void pointerDraw(void)
{
    if (s_side == PadPointerSide_None) {
        return;
    }

    const uint32_t alpha = s_button_held ? CURSOR_ALPHA_PRESSED : CURSOR_ALPHA;

    for (int row = -CURSOR_RADIUS; row < CURSOR_RADIUS; row++) {
        const float dy = row + 0.5f;
        const float half = sqrtf(CURSOR_RADIUS * CURSOR_RADIUS - dy * dy);

        cursorRow(s_pointer.x - half, s_pointer.x + half, s_pointer.y + row, alpha);
    }
}

#endif
