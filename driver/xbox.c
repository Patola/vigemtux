/*
 * The Xbox 360 pad, in the form Wine's XInput driver expects.
 *
 * On Windows, ViGEmBus emulates the USB device and Microsoft's xusb22.sys makes
 * a pad out of it. Wine has its own driver for that job, winexinput.sys. It
 * takes a HID gamepad and provides the two views games know: the XInput one,
 * and the "IG_" HID device with Windows' odd axis layout for everybody else.
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include "driver.h"

#define REPORT_INPUT    1
#define REPORT_HAPTICS  2   /* feature: what the motors are */
#define REPORT_RUMBLE   3   /* output: how strong they should run */

/* The descriptor follows Wine's own pads closely, because not everything in
 * Wine goes by names: Windows.Gaming.Input takes the axes in the order in which
 * HID lists them, and counts on motors in the triggers. */

#define WAVEFORM_BUZZ   0x1004
#define WAVEFORM_RUMBLE 0x1005

#include <pshpack1.h>
struct xbox_input
{
    UCHAR id;
    LONG lx, ly, rx, ry;    /* 32 bits because Wine's scaling needs it */
    LONG left_trigger, right_trigger;
    UCHAR hat;              /* 1 is up, then clockwise; 0 is centred */
    USHORT buttons;
    UCHAR guide;
};

struct xbox_motor
{
    USHORT waveform;
    USHORT duration;
    ULONG cutoff_ms;
};

struct xbox_haptics
{
    UCHAR id;
    struct xbox_motor large, small, left_trigger, right_trigger;
};

struct xbox_rumble
{
    UCHAR id;
    USHORT large, small;
    USHORT left_trigger, right_trigger; /* a 360 pad has none, ignored */
};
#include <poppack.h>

C_ASSERT(sizeof(struct xbox_input) <= MAX_INPUT_REPORT);

#define LE32(x) (UCHAR)(x), (UCHAR)((ULONG)(x) >> 8), (UCHAR)((ULONG)(x) >> 16), (UCHAR)((ULONG)(x) >> 24)

/* One motor, as the HID haptics page describes it: which waveform it plays,
 * and an intensity to set. Wine's xinput looks for one with the "rumble"
 * waveform and one with the "buzz" waveform. */
#define MOTOR \
    0x05, 0x0E,             /* Usage Page (Haptics) */ \
    0x09, 0x01,             /* Usage (Simple Haptic Controller) */ \
    0xA1, 0x02,             /* Collection (Logical) */ \
    0x85, REPORT_HAPTICS, \
    0x09, 0x10,             /*   Usage (Waveform List) */ \
    0xA1, 0x04,             /*   Collection (Named Array) */ \
    0x0B, LE32(0x000A0003), /*     Usage (Ordinal: Instance 3), 1 and 2 are implied */ \
    0x15, 0x00,             /*     Logical Minimum (0) */ \
    0x27, LE32(0xFFFF),     /*     Logical Maximum (65535) */ \
    0x75, 0x10,             /*     Report Size (16) */ \
    0x95, 0x01,             /*     Report Count (1) */ \
    0xB1, 0x02,             /*     Feature (Data, Var, Abs) */ \
    0xC0,                   /*   End Collection */ \
    0x09, 0x11,             /*   Usage (Duration List) */ \
    0xA1, 0x04,             /*   Collection (Named Array) */ \
    0x0B, LE32(0x000A0003), /*     Usage (Ordinal: Instance 3) */ \
    0xB1, 0x02,             /*     Feature (Data, Var, Abs) */ \
    0xC0,                   /*   End Collection */ \
    0x09, 0x28,             /*   Usage (Waveform Cutoff Time) */ \
    0x66, 0x01, 0x10,       /*   Unit (Seconds) */ \
    0x55, 0x0D,             /*   Unit Exponent (-3) */ \
    0x27, LE32(0x7FFFFFFF), /*   Logical Maximum */ \
    0x75, 0x20,             /*   Report Size (32) */ \
    0xB1, 0x02,             /*   Feature (Data, Var, Abs) */ \
    0x65, 0x00,             /*   Unit (None) */ \
    0x55, 0x00,             /*   Unit Exponent (0) */ \
    0x85, REPORT_RUMBLE, \
    0x09, 0x23,             /*   Usage (Intensity) */ \
    0x27, LE32(0xFFFF),     /*   Logical Maximum (65535) */ \
    0x75, 0x10,             /*   Report Size (16) */ \
    0x91, 0x02,             /*   Output (Data, Var, Abs) */ \
    0xC0                    /* End Collection */

#define TRIGGER_MOTOR(axis) \
    0x05, 0x01,             /* Usage Page (Generic Desktop) */ \
    0x09, axis,             /* Usage */ \
    0xA1, 0x00,             /* Collection (Physical) */ \
    MOTOR, \
    0xC0                    /* End Collection */

static const UCHAR report_descriptor[] =
{
    0x05, 0x01,             /* Usage Page (Generic Desktop) */
    0x09, 0x05,             /* Usage (Gamepad) */
    0xA1, 0x01,             /* Collection (Application) */
    0x85, REPORT_INPUT,

    0x17, LE32(-32768),     /*   Logical Minimum */
    0x27, LE32(32767),      /*   Logical Maximum */
    0x75, 0x20,             /*   Report Size (32) */
    0x95, 0x02,             /*   Report Count (2) */
    0x09, 0x01,             /*   Usage (Pointer) */
    0xA1, 0x00,             /*   Collection (Physical) */
    0x09, 0x30,             /*     Usage (X) */
    0x09, 0x31,             /*     Usage (Y) */
    0x81, 0x02,             /*     Input (Data, Var, Abs) */
    0xC0,                   /*   End Collection */
    0x09, 0x01,             /*   Usage (Pointer) */
    0xA1, 0x00,             /*   Collection (Physical) */
    0x09, 0x33,             /*     Usage (Rx) */
    0x09, 0x34,             /*     Usage (Ry) */
    0x81, 0x02,             /*     Input (Data, Var, Abs) */
    0xC0,                   /*   End Collection */

    0x15, 0x00,             /*   Logical Minimum (0) */
    0x26, 0xFF, 0x00,       /*   Logical Maximum (255) */
    0x95, 0x01,             /*   Report Count (1), two at once are listed in reverse */
    0x09, 0x32,             /*   Usage (Z) */
    0x81, 0x02,             /*   Input (Data, Var, Abs) */
    0x09, 0x35,             /*   Usage (Rz) */
    0x81, 0x02,             /*   Input (Data, Var, Abs) */

    0x09, 0x39,             /*   Usage (Hat Switch) */
    0x15, 0x01,             /*   Logical Minimum (1) */
    0x25, 0x08,             /*   Logical Maximum (8) */
    0x75, 0x08,             /*   Report Size (8) */
    0x95, 0x01,             /*   Report Count (1) */
    0x81, 0x42,             /*   Input (Data, Var, Abs, Null State) */

    0x05, 0x09,             /*   Usage Page (Button) */
    0x19, 0x01,             /*   Usage Minimum (1) */
    0x29, 0x10,             /*   Usage Maximum (16) */
    0x15, 0x00,             /*   Logical Minimum (0) */
    0x25, 0x01,             /*   Logical Maximum (1) */
    0x75, 0x01,             /*   Report Size (1) */
    0x95, 0x10,             /*   Report Count (16) */
    0x81, 0x02,             /*   Input (Data, Var, Abs) */

    0x06, 0x00, 0xFF,       /*   Usage Page (Vendor) */
    0x19, 0x01,             /*   Usage Minimum (1) */
    0x29, 0x08,             /*   Usage Maximum (8) */
    0x95, 0x08,             /*   Report Count (8) */
    0x81, 0x02,             /*   Input (Data, Var, Abs) */

    MOTOR,                  /* large, on the left */
    MOTOR,                  /* small, on the right */
    TRIGGER_MOTOR(0x32),    /* Z */
    TRIGGER_MOTOR(0x35),    /* Rz */
    0xC0                    /* End Collection */
};

/* In the order of the buttons in the report. */
static const USHORT button_order[] =
{
    XUSB_A, XUSB_B, XUSB_X, XUSB_Y,
    XUSB_LEFT_SHOULDER, XUSB_RIGHT_SHOULDER,
    XUSB_BACK, XUSB_START,
    XUSB_LEFT_THUMB, XUSB_RIGHT_THUMB,
};

static UCHAR hat_position(USHORT buttons)
{
    int x = !!(buttons & XUSB_DPAD_RIGHT) - !!(buttons & XUSB_DPAD_LEFT);
    int y = !!(buttons & XUSB_DPAD_DOWN) - !!(buttons & XUSB_DPAD_UP);
    static const UCHAR positions[3][3] = /* [y][x] */
    {
        { 8, 1, 2 },
        { 7, 0, 3 },
        { 6, 5, 4 },
    };

    return positions[y + 1][x + 1];
}

void xbox_translate(const struct xusb_report *report, UCHAR *out)
{
    struct xbox_input *input = (struct xbox_input *)out;
    ULONG i;

    input->id = REPORT_INPUT;
    input->lx = report->lx;
    input->ly = report->ly;
    input->rx = report->rx;
    input->ry = report->ry;
    input->left_trigger = report->left_trigger;
    input->right_trigger = report->right_trigger;
    input->hat = hat_position(report->buttons);
    input->guide = !!(report->buttons & XUSB_GUIDE);
    input->buttons = 0;
    for (i = 0; i < ARRAY_SIZE(button_order); i++)
        if (report->buttons & button_order[i]) input->buttons |= 1 << i;

    /* Before Wine 10.13, "up" was the lowest value of a stick instead of the
     * highest, and the guide button was number 11 instead of apart. */
    if (wine.old_gamepad_layout)
    {
        input->ly = -input->ly - 1;
        input->ry = -input->ry - 1;
        if (input->guide) input->buttons |= 1 << 10;
        input->guide = 0;
    }
}

static void xbox_reset(struct pad *pad)
{
    static const struct xusb_report neutral;

    xbox_translate(&neutral, pad->report);
}

static BOOLEAN xbox_same_buttons(const UCHAR *a, const UCHAR *b)
{
    const struct xbox_input *x = (const struct xbox_input *)a, *y = (const struct xbox_input *)b;

    return x->hat == y->hat && x->buttons == y->buttons && x->guide == y->guide;
}

static NTSTATUS xbox_get_feature(struct pad *pad, HID_XFER_PACKET *packet, ULONG_PTR *size)
{
    static const struct xbox_haptics haptics =
    {
        .id = REPORT_HAPTICS,
        .large = { .waveform = WAVEFORM_RUMBLE, .cutoff_ms = 1000 },
        .small = { .waveform = WAVEFORM_BUZZ, .cutoff_ms = 1000 },
        .left_trigger = { .waveform = WAVEFORM_RUMBLE, .cutoff_ms = 1000 },
        .right_trigger = { .waveform = WAVEFORM_RUMBLE, .cutoff_ms = 1000 },
    };

    if (packet->reportId != REPORT_HAPTICS) return STATUS_INVALID_PARAMETER;
    if (packet->reportBufferLen < sizeof(haptics)) return STATUS_BUFFER_TOO_SMALL;
    memcpy(packet->reportBuffer, &haptics, sizeof(haptics));
    *size = sizeof(haptics);
    return STATUS_SUCCESS;
}

static BOOLEAN xbox_set_output(struct pad *pad, const HID_XFER_PACKET *packet, struct output *output)
{
    const struct xbox_rumble *rumble = (const struct xbox_rumble *)packet->reportBuffer;

    if (packet->reportId != REPORT_RUMBLE || packet->reportBufferLen < sizeof(*rumble)) return FALSE;
    output->large_motor = rumble->large >> 8;
    output->small_motor = rumble->small >> 8;
    return TRUE;
}

static const struct pad_interface interfaces[] =
{
    /* What Wine's xinput opens, and what everything else opens. */
    { L"HID#VID_%04X&PID_%04X&XI_00#", XINPUT_CLASS },
    { L"HID#VID_%04X&PID_%04X&IG_00#", HID_CLASS },
};

const struct pad_type xbox_pad_type =
{
    .target_type = VIGEM_TARGET_XBOX360,
    .name = L"Controller (XBOX 360 For Windows)",
    .manufacturer = L"Microsoft Corporation",
    .default_vid = 0x045E,
    .default_pid = 0x028E,
    .version = 0x0114,
    .compatible_ids = L"WINEBUS\\WINE_COMP_XINPUT\0WINEBUS\\WINE_COMP_HID\0",
    .interfaces = interfaces,
    .interface_count = ARRAY_SIZE(interfaces),
    .report_descriptor = report_descriptor,
    .report_descriptor_size = sizeof(report_descriptor),
    .input_size = sizeof(struct xbox_input),
    .same_buttons = xbox_same_buttons,
    .reset = xbox_reset,
    .get_feature = xbox_get_feature,
    .set_output = xbox_set_output,
};
