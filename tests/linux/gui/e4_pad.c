/* e4: gamepads. XInput is four slots, an error code per slot, a button mask in Xbox bit order, two
 * thumbs with Y up, two triggers as a byte, and a packet number that only moves when the state does.
 * None of that can be checked by "it did not crash", and none of it can be checked by a machine with
 * no pad plugged in - so the platform layer accepts a pad description (DAISY_XINPUT_VIRTUAL) and
 * attaches a virtual joystick that SDL reports like any other. This program then reads it through
 * exactly the code a real pad takes and compares against values written here by hand:
 *
 *   DAISY_XINPUT_VIRTUAL="a,b,start,du,lb,guide,lx:32000,ly:-12000,rx:-32768,lt:32767,rt:16384"
 *   buttons 0x3511, leftx 32000, lefty +12000, rightx -32768, left trigger 255, right trigger ~128
 *
 * Without that variable it is the no-pad lane: every entry point must say ERROR_DEVICE_NOT_CONNECTED,
 * an out-of-range slot or a null pointer must say ERROR_BAD_ARGUMENTS, and the two must not be
 * confused, because a game checks one and not the other.
 */
#include "win32mini.h"

#define EXPECT_BUTTONS 0x3511   /* A | B | START | DPAD_UP | LEFT_SHOULDER | GUIDE */

static int bad;
static void check(int cond, const char *what) {
    if (cond) printf("  ok   %s\n", what);
    else { printf("  FAIL %s\n", what); bad++; }
}

int main(void) {
    XINPUT_STATE st, st2;
    XINPUT_CAPABILITIES cap;
    XINPUT_VIBRATION vib;
    u8 bat[2] = {0, 0};
    u32 r;
    int i;

    r = XInputGetState(0, &st);
    printf("e4 lane: %s\n", r == 0 ? "pad" : r == ERROR_DEVICE_NOT_CONNECTED ? "none" : "other");

    if (r != ERROR_DEVICE_NOT_CONNECTED && r != 0) {
        printf("e4 FAIL 1 checks (GetState said %u)\n", r);
        return 1;
    }

    if (r) {
        /* ---- no pad: the not-connected contract, everywhere ---- */
        for (i = 0; i < XUSER_MAX_COUNT; i++)
            check(XInputGetState((u32)i, &st) == ERROR_DEVICE_NOT_CONNECTED, i ? "the next slot says not connected" :
                                                                                "slot 0 says ERROR_DEVICE_NOT_CONNECTED");
        check(XInputGetCapabilities(0, 0, &cap) == ERROR_DEVICE_NOT_CONNECTED, "capabilities say not connected");
        vib.lo = vib.hi = 0;
        check(XInputSetState(0, &vib) == ERROR_DEVICE_NOT_CONNECTED, "vibration says not connected");
        check(XInputGetBatteryInformation(0, 0, bat) == ERROR_DEVICE_NOT_CONNECTED, "battery says not connected");
        check(XInputGetState(XUSER_MAX_COUNT, &st) == ERROR_BAD_ARGUMENTS, "slot 4 is bad arguments, not not-connected");
        check(XInputGetState(0, 0) == ERROR_BAD_ARGUMENTS, "a null state is bad arguments");
        check(XInputGetCapabilities(0, 0, 0) == ERROR_BAD_ARGUMENTS, "null capabilities is bad arguments");
        check(XInputSetState(0, 0) == ERROR_BAD_ARGUMENTS, "null vibration is bad arguments");
        XInputEnable(1);                     /* turning pads on with none attached changes nothing */
        check(XInputGetState(0, &st) == ERROR_DEVICE_NOT_CONNECTED, "XInputEnable(1) does not invent a pad");
    } else {
        /* ---- a pad is there: the mapping, against values written down here ---- */
        printf("e4 buttons 0x%04x leftx %d lefty %d rightx %d left trigger %u right trigger %u packet %u\n",
               (unsigned)st.pad.buttons, st.pad.lx, st.pad.ly, st.pad.rx, st.pad.lt, st.pad.rt, st.packet);
        check(st.pad.buttons == EXPECT_BUTTONS, "A, B, start, dpad up, left shoulder and guide are the Xbox bits");
        check((st.pad.buttons & (XINPUT_GAMEPAD_X | XINPUT_GAMEPAD_Y | XINPUT_GAMEPAD_BACK |
                                 XINPUT_GAMEPAD_LEFT_THUMB | XINPUT_GAMEPAD_RIGHT_THUMB |
                                 XINPUT_GAMEPAD_RIGHT_SHOULDER | XINPUT_GAMEPAD_DPAD_DOWN)) == 0,
              "the buttons nobody pressed stay clear");
        check(st.pad.lx == 32000, "left stick X passes through as the same 16-bit number");
        check(st.pad.ly == 12000, "left stick Y is flipped, because XInput counts up and SDL counts down");
        check(st.pad.rx == -32768, "right stick X keeps the full negative end of its range");
        check(st.pad.ry == 0, "right stick Y at rest is 0");
        check(st.pad.lt == 255, "a trigger held all the way is 255");
        check(st.pad.rt >= 127 && st.pad.rt <= 128, "a trigger held halfway is a half-scale byte");

        st2.packet = 0; st2.pad.buttons = 0xffff;
        check(XInputGetState(0, &st2) == 0, "a second read succeeds");
        check(st2.packet == st.packet, "a pad that has not moved does not bump the packet number");
        check(st2.pad.buttons == st.pad.buttons && st2.pad.lx == st.pad.lx, "and reads back the same state");

        check(XInputGetState(1, &st2) == ERROR_DEVICE_NOT_CONNECTED, "slot 1 is empty: one pad is one slot");
        check(XInputGetState(XUSER_MAX_COUNT, &st2) == ERROR_BAD_ARGUMENTS, "slot 4 is still bad arguments");

        cap.type = 0; cap.subtype = 0; cap.flags = 1;
        check(XInputGetCapabilities(0, 0, &cap) == 0, "capabilities for the pad");
        check(cap.type == 1 && cap.subtype == 1 && cap.flags == 0, "it is a gamepad, and nothing fancier is claimed");
        check(cap.pad.buttons == 0xf7ff && cap.pad.lt == 0xff && cap.vib.lo == 0xff,
              "capabilities advertise every button, a full trigger and both motors");

        vib.lo = vib.hi = 0;
        check(XInputSetState(0, &vib) == 0, "vibration to a pad that has no motors is still accepted");

        check(XInputGetBatteryInformation(0, 0, bat) == 0 && bat[0] == 1 && bat[1] == 3, "battery reads as wired and full");

        XInputEnable(0);
        check(XInputGetState(0, &st2) == ERROR_DEVICE_NOT_CONNECTED, "XInputEnable(0) hides the pad from a polling loop");
        XInputEnable(1);
        check(XInputGetState(0, &st2) == 0 && st2.pad.buttons == EXPECT_BUTTONS, "XInputEnable(1) brings it back unchanged");
    }

    printf(bad ? "e4 FAIL %d checks\n" : "e4 ok\n", bad);
    return bad ? 1 : 0;
}

void mainCRTStartup(void) { int r = main(); ExitProcess((u32)r); }
