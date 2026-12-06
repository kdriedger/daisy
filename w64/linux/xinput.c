/* XInput 1.4 on the Linux platform layer: an Xbox pad is an SDL gamepad, and a program that polls
 * slot 0 every frame gets the state Windows would have given it.
 *
 * The contract is small but exact, and it is what a game actually depends on: four slots, the
 * i-th connected pad is slot i, ERROR_DEVICE_NOT_CONNECTED when there is nothing there, a button
 * mask in the Xbox bit order, triggers scaled to a byte, thumbs as signed 16-bit with Y up, and a
 * packet number that only moves when the state does - so a polling loop can skip work.
 *
 * XInputEnable(FALSE) is not a mute: Windows makes every pad look disconnected until it is turned
 * back on, which is how a program pauses input during a menu. Same here.
 *
 * DAISY_XINPUT_VIRTUAL describes a pad on the command line ("a,start,du,lb,lx:32000,lt:32767") and
 * attaches a virtual joystick that SDL reports like any other. It exists because "what does A mean"
 * cannot be checked on a machine with no pad, and the point of the hook is that the answer still
 * comes from the same code a real pad takes - the fake only supplies inputs, it maps nothing.
 */
#include "w64.h"
#include <SDL3/SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define XUSER_MAX_COUNT 4
#define ERROR_BAD_ARGUMENTS 160
#define ERROR_DEVICE_NOT_CONNECTED 1167

#define XI_DPAD_UP 0x0001
#define XI_DPAD_DOWN 0x0002
#define XI_DPAD_LEFT 0x0004
#define XI_DPAD_RIGHT 0x0008
#define XI_START 0x0010
#define XI_BACK 0x0020
#define XI_LEFT_THUMB 0x0040
#define XI_RIGHT_THUMB 0x0080
#define XI_LEFT_SHOULDER 0x0100
#define XI_RIGHT_SHOULDER 0x0200
#define XI_GUIDE 0x0400
#define XI_A 0x1000
#define XI_B 0x2000
#define XI_X 0x4000
#define XI_Y 0x8000

typedef struct { uint16_t buttons; uint8_t lt, rt; int16_t lx, ly, rx, ry; } xipad;       /* XINPUT_GAMEPAD, 12 bytes */
typedef struct { uint32_t packet; xipad pad; } xistate;                                   /* XINPUT_STATE, 16 */
typedef struct { uint16_t lo, hi; } xivib;                                                /* XINPUT_VIBRATION */
typedef struct { uint8_t type, subtype; uint16_t flags; xipad pad; xivib vib; } xicaps;   /* XINPUT_CAPABILITIES */

static SDL_Gamepad *g_pad[XUSER_MAX_COUNT];
static SDL_JoystickID g_id[XUSER_MAX_COUNT];
static uint32_t g_packet[XUSER_MAX_COUNT];
static xipad g_last[XUSER_MAX_COUNT];
static int g_enabled = 1, g_ready;

static const struct { int sdl; uint16_t bit; } g_btn[] = {
    {SDL_GAMEPAD_BUTTON_DPAD_UP, XI_DPAD_UP},       {SDL_GAMEPAD_BUTTON_DPAD_DOWN, XI_DPAD_DOWN},
    {SDL_GAMEPAD_BUTTON_DPAD_LEFT, XI_DPAD_LEFT},   {SDL_GAMEPAD_BUTTON_DPAD_RIGHT, XI_DPAD_RIGHT},
    {SDL_GAMEPAD_BUTTON_START, XI_START},           {SDL_GAMEPAD_BUTTON_BACK, XI_BACK},
    {SDL_GAMEPAD_BUTTON_LEFT_STICK, XI_LEFT_THUMB}, {SDL_GAMEPAD_BUTTON_RIGHT_STICK, XI_RIGHT_THUMB},
    {SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, XI_LEFT_SHOULDER},
    {SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, XI_RIGHT_SHOULDER},
    {SDL_GAMEPAD_BUTTON_GUIDE, XI_GUIDE},
    {SDL_GAMEPAD_BUTTON_SOUTH, XI_A}, {SDL_GAMEPAD_BUTTON_EAST, XI_B},
    {SDL_GAMEPAD_BUTTON_WEST, XI_X},  {SDL_GAMEPAD_BUTTON_NORTH, XI_Y},
};

/* a trigger is an axis in SDL and a byte in XInput; a thumb is the same 16-bit number, Y flipped
 * because XInput counts up and SDL counts down */
static uint8_t trig(int v) { return (uint8_t)(v <= 0 ? 0 : v >= 32767 ? 255 : (v * 255 + 16383) / 32767); }
static int16_t thumb(int v) { return (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v); }

static const char *btn_name(int b) {
    static const char *n[] = {"a", "b", "x", "y", "back", "guide", "unused", "start", "ls", "rs",
                              "lb", "rb", "du", "dd", "dl", "dr"};
    return b >= 0 && b < 16 ? n[b] : 0;
}

/* the fake pad: inputs only, applied to a virtual joystick SDL then reports as a normal gamepad.
 * Two halves on purpose - the pad is described and attached here, but the inputs are set later,
 * because SDL delivers an axis as a motion event and a gamepad that does not exist yet hears
 * nothing: describe the pad at start, press its buttons once a gamepad is open on it. */
static struct { int is_axis, idx, val; } g_fk[40];
static int g_nfk, g_fflow;
static SDL_Joystick *g_fjs;

static void xi_fake_attach(void) {
    const char *spec = getenv("DAISY_XINPUT_VIRTUAL");
    if (!spec || !*spec) return;
    SDL_VirtualJoystickDesc d; SDL_INIT_INTERFACE(&d);
    d.type = SDL_JOYSTICK_TYPE_GAMEPAD; d.naxes = 6; d.nbuttons = 16; d.name = "daisy virtual pad";
    SDL_JoystickID id = SDL_AttachVirtualJoystick(&d);
    if (!id) { fprintf(stderr, "xinput: DAISY_XINPUT_VIRTUAL: no virtual pad (%s)\n", SDL_GetError()); return; }
    char gs[33], map[768];
    SDL_GUIDToString(SDL_GetJoystickGUIDForID(id), gs, sizeof gs);
    snprintf(map, sizeof map, "%s,daisy virtual pad,a:b0,b:b1,x:b2,y:b3,back:b4,guide:b5,start:b7,"
             "leftstick:b8,rightstick:b9,leftshoulder:b10,rightshoulder:b11,dpup:b12,dpdown:b13,"
             "dpleft:b14,dpright:b15,lefttrigger:a4,righttrigger:a5,leftx:a0,lefty:a1,rightx:a2,righty:a3,",
             gs);
    SDL_AddGamepadMapping(map);         /* before the joystick is opened: a pad takes its mapping once */
    g_fjs = SDL_OpenJoystick(id);
    if (!g_fjs) { fprintf(stderr, "xinput: DAISY_XINPUT_VIRTUAL: cannot open the virtual pad (%s)\n", SDL_GetError()); return; }

    char buf[512];
    snprintf(buf, sizeof buf, "%s", spec);
    for (char *tok = strtok(buf, ","); tok; tok = strtok(0, ",")) {
        char name[16] = {0};
        int v1 = 0, v2 = 0, args = sscanf(tok, "%15[^:]:%d:%d", name, &v1, &v2), hit = 0;
        for (int b = 0; b < 16; b++)
            if (!strcmp(name, btn_name(b) ? btn_name(b) : "")) {
                if (g_nfk < 40) g_fk[g_nfk].is_axis = 0, g_fk[g_nfk].idx = b, g_fk[g_nfk].val = args < 2 || v1 != 0, g_nfk++;
                hit = 1;   /* "a" on its own means pressed */
            }
        int axis = !strcmp(name, "lx") ? 0 : !strcmp(name, "ly") ? 1 : !strcmp(name, "rx") ? 2 :
                   !strcmp(name, "ry") ? 3 : !strcmp(name, "lt") ? 4 : !strcmp(name, "rt") ? 5 : -1;
        if (!hit && axis >= 0 && args >= 2) {
            int raw = axis >= 4 ? 2 * v1 - 32767 : v1;   /* undo SDL's 0..32767 trigger mapping */
            if (g_nfk < 40) g_fk[g_nfk].is_axis = 1, g_fk[g_nfk].idx = axis, g_fk[g_nfk].val = raw, g_nfk++;
            hit = 1;
        }
        if (!hit) fprintf(stderr, "xinput: DAISY_XINPUT_VIRTUAL: did not understand %s\n", tok);
    }
}

static void xi_fake_apply(void) {
    for (int i = 0; i < g_nfk; i++)
        if (g_fk[i].is_axis) SDL_SetJoystickVirtualAxis(g_fjs, g_fk[i].idx, g_fk[i].val);
        else SDL_SetJoystickVirtualButton(g_fjs, g_fk[i].idx, g_fk[i].val);
}

static void xi_open(int slot, SDL_JoystickID id) {
    if (g_pad[slot] && g_id[slot] == id) return;
    if (g_pad[slot]) SDL_CloseGamepad(g_pad[slot]);
    g_pad[slot] = SDL_OpenGamepad(id);
    g_id[slot] = id;
    memset(&g_last[slot], 0, sizeof g_last[slot]);
    g_packet[slot] = 0;
}

/* the i-th connected pad is slot i, as on Windows: a pad that goes away renumbers the ones after it */
static void xi_sync(void) {
    if (!g_ready) {
        g_ready = 1;
        if (!SDL_WasInit(SDL_INIT_GAMEPAD) && !SDL_InitSubSystem(SDL_INIT_GAMEPAD))
            fprintf(stderr, "xinput: no gamepad support: %s\n", SDL_GetError());
        xi_fake_attach();
    }
    SDL_PumpEvents();
    int n = 0, live = 0;
    SDL_JoystickID *ids = SDL_GetGamepads(&n);
    for (int i = 0; i < n && live < XUSER_MAX_COUNT; i++, live++) xi_open(live, ids[i]);
    for (int s = live; s < XUSER_MAX_COUNT; s++)
        if (g_pad[s]) { SDL_CloseGamepad(g_pad[s]); g_pad[s] = 0; }
    if (g_fjs && !g_fflow && live) { g_fflow = 1; xi_fake_apply(); SDL_PumpEvents(); }
}

static xipad xi_read(int slot) {
    SDL_Gamepad *g = g_pad[slot];
    xipad p; memset(&p, 0, sizeof p);
    for (unsigned i = 0; i < sizeof g_btn / sizeof g_btn[0]; i++)
        if (SDL_GetGamepadButton(g, g_btn[i].sdl)) p.buttons |= g_btn[i].bit;
    p.lt = trig(SDL_GetGamepadAxis(g, SDL_GAMEPAD_AXIS_LEFT_TRIGGER));
    p.rt = trig(SDL_GetGamepadAxis(g, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER));
    p.lx = thumb(SDL_GetGamepadAxis(g, SDL_GAMEPAD_AXIS_LEFTX));
    p.ly = thumb(-SDL_GetGamepadAxis(g, SDL_GAMEPAD_AXIS_LEFTY));
    p.rx = thumb(SDL_GetGamepadAxis(g, SDL_GAMEPAD_AXIS_RIGHTX));
    p.ry = thumb(-SDL_GetGamepadAxis(g, SDL_GAMEPAD_AXIS_RIGHTY));
    return p;
}

W64(xinput1_4, XInputGetState, uint32_t, uint32_t idx, xistate *st) {
    if (!st || idx >= XUSER_MAX_COUNT) return ERROR_BAD_ARGUMENTS;
    if (!g_enabled) return ERROR_DEVICE_NOT_CONNECTED;
    xi_sync();
    if (!g_pad[idx]) return ERROR_DEVICE_NOT_CONNECTED;
    xipad p = xi_read(idx);
    if (memcmp(&p, &g_last[idx], sizeof p)) { g_last[idx] = p; g_packet[idx]++; }
    st->packet = g_packet[idx];
    st->pad = p;
    return 0;
}

W64(xinput1_4, XInputSetState, uint32_t, uint32_t idx, xivib *vib) {
    if (!vib || idx >= XUSER_MAX_COUNT) return ERROR_BAD_ARGUMENTS;
    if (!g_enabled) return ERROR_DEVICE_NOT_CONNECTED;
    xi_sync();
    if (!g_pad[idx]) return ERROR_DEVICE_NOT_CONNECTED;
    SDL_RumbleGamepad(g_pad[idx], (uint16_t)(vib->lo * 257), (uint16_t)(vib->hi * 257), 0);   /* a pad without motors is not an error */
    return 0;
}

W64(xinput1_4, XInputGetCapabilities, uint32_t, uint32_t idx, uint32_t flags, xicaps *caps) {
    (void)flags;
    if (!caps || idx >= XUSER_MAX_COUNT) return ERROR_BAD_ARGUMENTS;
    xi_sync();
    if (!g_pad[idx]) return ERROR_DEVICE_NOT_CONNECTED;
    memset(caps, 0, sizeof *caps);
    caps->type = 1;                          /* XINPUT_DEVTYPE_GAMEPAD */
    caps->subtype = 1;                       /* XINPUT_DEVSUBTYPE_GAMEPAD: an SDL gamepad is a gamepad */
    caps->flags = 0;                         /* no FFB, no voice, no wireless - the honest answer */
    caps->pad.buttons = 0xf7ff;              /* every button above, which is all of the ones defined */
    caps->pad.lt = caps->pad.rt = 0xff;      /* a trigger is a full byte wide */
    caps->vib.lo = caps->vib.hi = 0xff;
    return 0;
}

W64(xinput1_4, XInputEnable, void, int32_t enable) { g_enabled = enable != 0; }

W64(xinput1_4, XInputGetKeystroke, uint32_t, uint32_t idx, uint32_t flags, void *k) {
    (void)idx; (void)flags; (void)k;
    return ERROR_DEVICE_NOT_CONNECTED;       /* XInput 1.4's deprecated keystroke queue: never has one */
}

W64(xinput1_4, XInputGetBatteryInformation, uint32_t, uint32_t idx, uint8_t devtype, uint8_t *out) {
    (void)devtype;
    if (!out || idx >= XUSER_MAX_COUNT) return ERROR_BAD_ARGUMENTS;
    xi_sync();
    if (!g_pad[idx]) return ERROR_DEVICE_NOT_CONNECTED;
    out[0] = 1; out[1] = 3;                  /* BATTERY_TYPE_WIRED, BATTERY_LEVEL_FULL */
    return 0;
}

W64(xinput1_4, XInputGetAudioDeviceIds, uint32_t, uint32_t idx, uint16_t *out, uint32_t *n, uint16_t *render, uint32_t *rn) {
    (void)idx; (void)out; (void)n; (void)render; (void)rn;
    return ERROR_DEVICE_NOT_CONNECTED;       /* a headset on the pad is not a device this port exposes */
}

W64(xinput1_4, XInputGetDSoundAudioDeviceGuids, uint32_t, uint32_t idx, void *render, void *capture) {
    (void)idx; (void)render; (void)capture;
    return ERROR_DEVICE_NOT_CONNECTED;
}
