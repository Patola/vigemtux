/*
 * Tests the driver from both ends: as the program that feeds pads, through the
 * driver's own interface, and as the game that reads them, through XInput,
 * Windows.Gaming.Input, Raw Input and HID. tests/run.sh runs it in a scratch
 * prefix.
 *
 * Other game controllers may be present, since Wine shows the user's own ones
 * in every prefix. So pads are recognised by the values they were given.
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winioctl.h>
#include <setupapi.h>
#include <hidsdi.h>
#include <xinput.h>
#define COBJMACROS
#include <initguid.h>
#include <roapi.h>
#include <winstring.h>
#define WIDL_using_Windows_Foundation_Collections
#define WIDL_using_Windows_Gaming_Input
#include <windows.gaming.input.h>
#include <stdio.h>
#include <stdlib.h>
#include <wchar.h>

#include "../driver/vigem_api.h"

#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))

static const GUID vigem_interface = VIGEM_INTERFACE_GUID;
static const GUID hid_interface = {0x4d1e55b2,0xf16f,0x11cf,{0x88,0xcb,0x00,0x11,0x11,0x00,0x00,0x30}};
static int checks, failures;
static const char *section;

static void check_(int line, BOOL ok, const char *format, ...)
{
    va_list args;

    checks++;
    if (ok) return;
    failures++;
    printf("  FAIL %s, line %d: ", section, line);
    va_start(args, format);
    vprintf(format, args);
    va_end(args);
    printf("\n");
}
#define check(...) check_(__LINE__, __VA_ARGS__)

static double now(void)
{
    LARGE_INTEGER count, frequency;

    QueryPerformanceCounter(&count);
    QueryPerformanceFrequency(&frequency);
    return count.QuadPart * 1000.0 / frequency.QuadPart;
}

/* ---- the feeding side ---- */

static WCHAR bus_path[512];

static HANDLE open_bus(void)
{
    return CreateFileW(bus_path, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                       OPEN_EXISTING, FILE_FLAG_OVERLAPPED, NULL);
}

static int find_bus(void)
{
    char buffer[1024];
    SP_DEVICE_INTERFACE_DETAIL_DATA_W *detail = (SP_DEVICE_INTERFACE_DETAIL_DATA_W *)buffer;
    SP_DEVICE_INTERFACE_DATA iface = { sizeof(iface) };
    HDEVINFO set = SetupDiGetClassDevsW(&vigem_interface, NULL, NULL, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    int count = 0;

    detail->cbSize = sizeof(*detail);
    while (SetupDiEnumDeviceInterfaces(set, NULL, &vigem_interface, count, &iface))
    {
        if (SetupDiGetDeviceInterfaceDetailW(set, &iface, detail, sizeof(buffer), NULL, NULL))
            wcscpy(bus_path, detail->DevicePath);
        count++;
    }
    SetupDiDestroyDeviceInfoList(set);
    return count;
}

/* A request that may stay pending. */
struct pending
{
    HANDLE bus;
    OVERLAPPED overlapped;
    DWORD error;
    UCHAR data[128];
};

static void start(struct pending *p, HANDLE bus, DWORD code, const void *data, DWORD in, DWORD out)
{
    memset(p, 0, sizeof(*p));
    p->bus = bus;
    p->overlapped.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    memcpy(p->data, data, in);
    DeviceIoControl(bus, code, p->data, in, p->data, out, NULL, &p->overlapped);
}

/* Returns WAIT_TIMEOUT if it is still pending, and leaves it like that. Like
 * ViGEmClient, this always waits for the event, even if the request seemed to
 * fail at once: the driver has to answer in a way that sets it. */
static DWORD finish(struct pending *p, DWORD timeout, DWORD *returned)
{
    DWORD count = 0;

    if (WaitForSingleObject(p->overlapped.hEvent, timeout)) return WAIT_TIMEOUT;
    p->error = GetOverlappedResult(p->bus, &p->overlapped, &count, FALSE) ? 0 : GetLastError();
    CloseHandle(p->overlapped.hEvent);
    if (returned) *returned = count;
    return p->error;
}

static void cancel(struct pending *p)
{
    CancelIoEx(p->bus, &p->overlapped);
    finish(p, 5000, NULL);
}

static DWORD request(HANDLE bus, DWORD code, void *data, DWORD in, DWORD out)
{
    struct pending p;
    DWORD error;

    start(&p, bus, code, data, in, out);
    if ((error = finish(&p, 35000, NULL)) == WAIT_TIMEOUT) check(FALSE, "ioctl %08lx never ends", code);
    if (!error && out) memcpy(data, p.data, out);
    return error;
}

static DWORD plug(HANDLE bus, ULONG serial, ULONG type, USHORT vid, USHORT pid)
{
    struct vigem_plugin plugin = { { sizeof(plugin), serial }, type, vid, pid };

    return request(bus, IOCTL_VIGEM_PLUGIN_TARGET, &plugin, sizeof(plugin), 0);
}

static DWORD serial_request(HANDLE bus, DWORD code, ULONG serial)
{
    struct vigem_header header = { sizeof(header), serial };

    return request(bus, code, &header, sizeof(header), 0);
}
#define unplug(bus, serial) serial_request(bus, IOCTL_VIGEM_UNPLUG_TARGET, serial)
#define wait_ready(bus, serial) serial_request(bus, IOCTL_VIGEM_WAIT_DEVICE_READY, serial)

static DWORD submit(HANDLE bus, ULONG serial, const struct xusb_report *report)
{
    struct xusb_submit submit = { { sizeof(submit), serial }, *report };

    return request(bus, IOCTL_XUSB_SUBMIT_REPORT, &submit, sizeof(submit), 0);
}

static DWORD user_index(HANDLE bus, ULONG serial, ULONG *index)
{
    struct xusb_user_index data = { { sizeof(data), serial }, 0xdead };
    DWORD error = request(bus, IOCTL_XUSB_GET_USER_INDEX, &data, sizeof(data), sizeof(data));

    *index = data.user_index;
    return error;
}

static void start_notification(struct pending *p, HANDLE bus, ULONG serial)
{
    struct xusb_notification data = { { sizeof(data), serial }, 0, 0, 0 };

    start(p, bus, IOCTL_XUSB_REQUEST_NOTIFICATION, &data, sizeof(data), sizeof(data));
}

/* ---- the game's side ---- */

static DWORD (WINAPI *xinput_get)(DWORD, XINPUT_STATE *);
static DWORD (WINAPI *xinput_set)(DWORD, XINPUT_VIBRATION *);
static DWORD (WINAPI *xinput_caps)(DWORD, DWORD, XINPUT_CAPABILITIES *);
#define BUSY_ROUNDS 60
static USHORT buttons_mask = 0xF7FF; /* there is no button for 0x0800 */

static void load_xinput(const char *name)
{
    HMODULE module = LoadLibraryA(name);

    /* number 100 is XInputGetStateEx, which has the guide button too */
    if (!(xinput_get = (void *)GetProcAddress(module, (char *)100)))
    {
        xinput_get = (void *)GetProcAddress(module, "XInputGetState");
        buttons_mask &= ~XUSB_GUIDE;
    }
    xinput_set = (void *)GetProcAddress(module, "XInputSetState");
    xinput_caps = (void *)GetProcAddress(module, "XInputGetCapabilities");
}

/* Which player has its left stick at this position? -1 for none. */
static int find_player(SHORT lx, DWORD timeout)
{
    double end = now() + timeout;
    XINPUT_STATE state;
    int i;

    do
    {
        for (i = 0; i < XUSER_MAX_COUNT; i++)
            if (!xinput_get(i, &state) && abs(state.Gamepad.sThumbLX - lx) <= 1) return i;
        Sleep(1);
    }
    while (now() < end);
    return -1;
}

static BOOL player_gone(int player, SHORT lx, DWORD timeout)
{
    double end = now() + timeout;
    XINPUT_STATE state;

    do
    {
        if (xinput_get(player, &state) || abs(state.Gamepad.sThumbLX - lx) > 1) return TRUE;
        Sleep(1);
    }
    while (now() < end);
    return FALSE;
}

static BOOL close_to(const XINPUT_GAMEPAD *got, const struct xusb_report *sent)
{
    return got->wButtons == sent->buttons && got->bLeftTrigger == sent->left_trigger &&
           got->bRightTrigger == sent->right_trigger && abs(got->sThumbLX - sent->lx) <= 1 &&
           abs(got->sThumbLY - sent->ly) <= 1 && abs(got->sThumbRX - sent->rx) <= 1 &&
           abs(got->sThumbRY - sent->ry) <= 1;
}

/* Send a state and wait for the game to see exactly that. */
static BOOL arrives(HANDLE bus, ULONG serial, int player, const struct xusb_report *report)
{
    double end = now() + 1000;
    XINPUT_STATE state = {0};

    if (submit(bus, serial, report)) return FALSE;
    do
    {
        if (!xinput_get(player, &state) && close_to(&state.Gamepad, report)) return TRUE;
        Sleep(0);
    }
    while (now() < end);
    printf("  sent %04x %d %d %d %d %d %d, got %04x %d %d %d %d %d %d\n", report->buttons,
           report->left_trigger, report->right_trigger, report->lx, report->ly, report->rx, report->ry,
           state.Gamepad.wButtons, state.Gamepad.bLeftTrigger, state.Gamepad.bRightTrigger, state.Gamepad.sThumbLX,
           state.Gamepad.sThumbLY, state.Gamepad.sThumbRX, state.Gamepad.sThumbRY);
    return FALSE;
}

static HANDLE open_hid(const WCHAR *part_of_path)
{
    char buffer[1024];
    SP_DEVICE_INTERFACE_DETAIL_DATA_W *detail = (SP_DEVICE_INTERFACE_DETAIL_DATA_W *)buffer;
    SP_DEVICE_INTERFACE_DATA iface = { sizeof(iface) };
    HDEVINFO set = SetupDiGetClassDevsW(&hid_interface, NULL, NULL, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    HANDLE file = INVALID_HANDLE_VALUE;
    DWORD i;

    detail->cbSize = sizeof(*detail);
    for (i = 0; SetupDiEnumDeviceInterfaces(set, NULL, &hid_interface, i, &iface); i++)
    {
        if (!SetupDiGetDeviceInterfaceDetailW(set, &iface, detail, sizeof(buffer), NULL, NULL)) continue;
        wcsupr(detail->DevicePath);
        if (!wcsstr(detail->DevicePath, part_of_path)) continue;
        file = CreateFileW(detail->DevicePath, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                           NULL, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, NULL);
        break;
    }
    SetupDiDestroyDeviceInfoList(set);
    return file;
}

static DWORD read_hid(HANDLE file, UCHAR *report, DWORD size, DWORD timeout)
{
    OVERLAPPED overlapped = {0};
    DWORD count = 0;

    overlapped.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!ReadFile(file, report, size, NULL, &overlapped) && GetLastError() != ERROR_IO_PENDING) count = 0;
    else
    {
        if (WaitForSingleObject(overlapped.hEvent, timeout)) CancelIoEx(file, &overlapped);
        if (!GetOverlappedResult(file, &overlapped, &count, TRUE)) count = 0;
    }
    CloseHandle(overlapped.hEvent);
    return count;
}

/* ---- tests ---- */

static void test_interface(void)
{
    struct vigem_check_version version = { sizeof(version), VIGEM_COMMON_VERSION };
    static const struct { DWORD code, in, out; } calls[] =
    {
        { IOCTL_VIGEM_CHECK_VERSION, sizeof(struct vigem_check_version), 0 },
        { IOCTL_VIGEM_PLUGIN_TARGET, sizeof(struct vigem_plugin), 0 },
        { IOCTL_VIGEM_UNPLUG_TARGET, sizeof(struct vigem_header), 0 },
        { IOCTL_VIGEM_WAIT_DEVICE_READY, sizeof(struct vigem_header), 0 },
        { IOCTL_XUSB_REQUEST_NOTIFICATION, sizeof(struct xusb_notification), sizeof(struct xusb_notification) },
        { IOCTL_XUSB_SUBMIT_REPORT, sizeof(struct xusb_submit), 0 },
        { IOCTL_XUSB_GET_USER_INDEX, sizeof(struct xusb_user_index), sizeof(struct xusb_user_index) },
        { IOCTL_DS4_SUBMIT_REPORT, sizeof(struct ds4_submit), 0 },
        { IOCTL_DS4_SUBMIT_REPORT, sizeof(struct ds4_submit_ex), 0 },
        { IOCTL_DS4_REQUEST_NOTIFICATION, sizeof(struct ds4_notification), sizeof(struct ds4_notification) },
        { IOCTL_DS4_AWAIT_OUTPUT_AVAILABLE, sizeof(struct ds4_await_output), sizeof(struct ds4_await_output) },
    };
    HANDLE bus = open_bus();
    ULONG data[32], index;
    DWORD error, i, size;

    check(bus != INVALID_HANDLE_VALUE, "can't open the bus, error %lu", GetLastError());
    error = request(bus, IOCTL_VIGEM_CHECK_VERSION, &version, sizeof(version), 0);
    check(!error, "version 1 refused, error %lu", error);
    version.version = 2;
    error = request(bus, IOCTL_VIGEM_CHECK_VERSION, &version, sizeof(version), 0);
    check(error == ERROR_NOT_SUPPORTED, "version 2: error %lu", error);

    /* Nothing with a wrong size may get through. */
    for (i = 0; i < ARRAY_SIZE(calls); i++)
    {
        for (size = 0; size <= sizeof(data); size++)
        {
            if (size == calls[i].in) continue;
            if (calls[i].code == IOCTL_DS4_SUBMIT_REPORT &&
                (size == sizeof(struct ds4_submit) || size == sizeof(struct ds4_submit_ex))) continue;
            memset(data, 0, sizeof(data));
            data[0] = size;
            data[1] = 1;
            error = request(bus, calls[i].code, data, size, 0);
            check(error, "ioctl %08lx takes %lu bytes", calls[i].code, size);
        }
        memset(data, 0, sizeof(data));
        data[0] = calls[i].in + 1;
        data[1] = 1;
        error = request(bus, calls[i].code, data, calls[i].in, calls[i].out);
        check(error, "ioctl %08lx ignores a wrong size field", calls[i].code);
        if (!calls[i].out) continue;
        data[0] = calls[i].in;
        error = request(bus, calls[i].code, data, calls[i].in, calls[i].out - 1);
        check(error, "ioctl %08lx takes a small output buffer", calls[i].code);
    }

    /* The client library gives up its helper thread only for this error. */
    error = request(bus, CTL_CODE(0x2A, 0x900, METHOD_BUFFERED, FILE_WRITE_DATA), data, 8, 0);
    check(error == ERROR_INVALID_PARAMETER, "unknown ioctl: error %lu", error);

    error = plug(bus, 0, VIGEM_TARGET_XBOX360, 0, 0);
    check(error == ERROR_INVALID_PARAMETER, "serial number 0: error %lu", error);
    error = plug(bus, 1, 1, 0, 0);
    check(error == ERROR_NOT_SUPPORTED, "unknown pad type: error %lu", error);

    /* Requests about a pad that isn't there. */
    error = wait_ready(bus, 77);
    check(error == ERROR_DEV_NOT_EXIST || error == ERROR_NO_SUCH_DEVICE || error, "waiting for no pad: no error");
    error = submit(bus, 77, &(struct xusb_report){0});
    check(error, "submitting to no pad: no error");
    error = user_index(bus, 77, &index);
    check(error, "index of no pad: no error");
    error = unplug(bus, 77);
    check(!error, "unplugging no pad: error %lu", error);
    CloseHandle(bus);
}

static void test_input(void)
{
    HANDLE bus = open_bus();
    struct xusb_report report = { .lx = 11111 };
    XINPUT_CAPABILITIES caps;
    ULONG index = 0;
    DWORD error;
    int player, i;
    double t;

    error = plug(bus, 1, VIGEM_TARGET_XBOX360, 0, 0);
    check(!error, "plugging in: error %lu", error);
    error = plug(bus, 1, VIGEM_TARGET_XBOX360, 0, 0);
    check(error == ERROR_INVALID_PARAMETER, "plugging in the same twice: error %lu", error);
    t = now();
    error = wait_ready(bus, 1);
    check(!error, "waiting: error %lu", error);
    printf("  ready after %.0f ms\n", now() - t);

    error = submit(bus, 1, &report);
    check(!error, "submitting: error %lu", error);
    player = find_player(report.lx, 5000);
    check(player >= 0, "XInput doesn't see the pad");
    if (player < 0) goto done;

    error = user_index(bus, 1, &index);
    check(!error && index == (ULONG)player, "XInput says player %d, the driver %lu, error %lu", player, index, error);

    error = xinput_caps(player, 0, &caps);
    check(!error && caps.SubType == XINPUT_DEVSUBTYPE_GAMEPAD, "capabilities: error %lu, subtype %u", error, caps.SubType);
    check(caps.Vibration.wLeftMotorSpeed && caps.Vibration.wRightMotorSpeed, "XInput sees no motors");

    for (i = 0; i < 16; i++)
    {
        struct xusb_report button = { .buttons = 1 << i };

        if (!(button.buttons & buttons_mask)) continue;
        check(arrives(bus, 1, player, &button), "button %04x", button.buttons);
    }
    for (i = 0; i < 16; i++) /* the directions, together with everything else */
    {
        struct xusb_report button = { .buttons = (0xF7F0 | i) & buttons_mask };

        if ((i & 3) == 3 || (i & 12) == 12) continue; /* up and down at once */
        check(arrives(bus, 1, player, &button), "buttons %04x", button.buttons);
    }
    for (i = 0; i < 8; i++)
    {
        static const SHORT values[] = { -32768, -32767, -1, 0, 1, 20000, 32766, 32767 };
        struct xusb_report axes = { 0, i * 36, 255 - i * 36, values[i], values[(i + 1) % 8], values[(i + 3) % 8], values[(i + 6) % 8] };

        check(arrives(bus, 1, player, &axes), "axes, round %d", i);
    }

    t = 0;
    for (i = 0; i < 200; i++)
    {
        struct xusb_report axes = { .lx = i * 100, .ly = -i * 50 };
        double begin = now();

        if (!arrives(bus, 1, player, &axes)) break;
        t += now() - begin;
    }
    check(i == 200, "stopped after %d movements", i);
    printf("  a movement takes %.2f ms to arrive\n", t / 200);

done:
    error = unplug(bus, 1);
    check(!error, "unplugging: error %lu", error);
    if (player >= 0) check(player_gone(player, 19900, 5000), "XInput still sees the pad");
    CloseHandle(bus);
}

static void expect_output(struct pending *p, UCHAR large, UCHAR small, int led)
{
    struct xusb_notification *out = (struct xusb_notification *)p->data;
    DWORD returned = 0, error = finish(p, 3000, &returned);

    if (error == WAIT_TIMEOUT)
    {
        check(FALSE, "nothing arrived, expected motors %u %u", large, small);
        cancel(p);
        return;
    }
    check(!error && returned == sizeof(*out) && out->header.size == sizeof(*out), "error %lu, %lu bytes", error, returned);
    check(out->large_motor == large && out->small_motor == small, "motors %u %u, expected %u %u", out->large_motor,
          out->small_motor, large, small);
    if (led >= 0) check(out->led_number == led, "LED %u, expected %d", out->led_number, led);
}

static void test_rumble(void)
{
    HANDLE bus = open_bus();
    struct pending p[3];
    DWORD error;
    int player, i;

    plug(bus, 1, VIGEM_TARGET_XBOX360, 0, 0);
    start_notification(&p[0], bus, 1);
    error = wait_ready(bus, 1);
    check(!error, "waiting: error %lu", error);
    submit(bus, 1, &(struct xusb_report){ .lx = 12222 });
    player = find_player(12222, 5000);
    check(player >= 0, "XInput doesn't see the pad");

    expect_output(&p[0], 0, 0, player); /* first of all, the player number */
    start_notification(&p[0], bus, 1);
    error = finish(&p[0], 200, NULL);
    check(error == WAIT_TIMEOUT, "a request without news doesn't wait, error %lu", error);

    error = xinput_set(player, &(XINPUT_VIBRATION){ 0xFFFF, 0x8000 });
    check(!error, "XInputSetState: error %lu", error);
    expect_output(&p[0], 0xFF, 0x80, player);

    /* Changes while nobody is asking are kept. */
    xinput_set(player, &(XINPUT_VIBRATION){ 0x1200, 0x3400 });
    xinput_set(player, &(XINPUT_VIBRATION){ 0, 0 });
    Sleep(50);
    start_notification(&p[0], bus, 1);
    expect_output(&p[0], 0x12, 0x34, player);
    start_notification(&p[0], bus, 1);
    expect_output(&p[0], 0, 0, player);

    /* Several requests at once are answered in order: the library sends 20. */
    for (i = 0; i < 3; i++) start_notification(&p[i], bus, 1);
    for (i = 0; i < 3; i++) xinput_set(player, &(XINPUT_VIBRATION){ (i + 1) << 8, 0 });
    for (i = 0; i < 3; i++) expect_output(&p[i], i + 1, 0, player);

    /* The ways for a request to end without an answer. */
    start_notification(&p[0], bus, 1);
    CancelIoEx(bus, &p[0].overlapped);
    error = finish(&p[0], 3000, NULL);
    check(error == ERROR_OPERATION_ABORTED, "cancelled request: error %lu", error);

    start_notification(&p[0], bus, 1);
    unplug(bus, 1);
    error = finish(&p[0], 3000, NULL);
    check(error == ERROR_OPERATION_ABORTED, "unplugged while waiting: error %lu", error);
    start_notification(&p[0], bus, 1);
    error = finish(&p[0], 3000, NULL);
    check(error == ERROR_OPERATION_ABORTED, "asked after unplugging: error %lu", error);
    CloseHandle(bus);
}

static void test_many(void)
{
    HANDLE a = open_bus(), b = open_bus();
    struct pending p[4];
    int player[4], i;
    ULONG index;
    DWORD error;

    /* The first two one after the other, like the library does it. The others at
     * the same time, so either one may get to be player 3. */
    for (i = 0; i < 4; i++)
    {
        check(!plug(i < 2 ? a : b, i + 1, VIGEM_TARGET_XBOX360, 0, 0), "plugging in %d", i + 1);
        if (i < 2) check(!wait_ready(a, i + 1), "waiting for %d", i + 1);
    }
    for (i = 2; i < 4; i++) check(!wait_ready(b, i + 1), "waiting for %d", i + 1);
    for (i = 0; i < 4; i++) submit(i < 2 ? a : b, i + 1, &(struct xusb_report){ .lx = 20000 + i * 100 });
    for (i = 0; i < 4; i++)
    {
        player[i] = find_player(20000 + i * 100, 5000);
        check(player[i] >= 0, "XInput doesn't see pad %d", i + 1);
        start_notification(&p[i], i < 2 ? a : b, i + 1);
        finish(&p[i], 3000, NULL); /* the player number */
        start_notification(&p[i], i < 2 ? a : b, i + 1);
    }
    for (i = 0; i < 4; i++) if (player[i] >= 0) xinput_set(player[i], &(XINPUT_VIBRATION){ (i + 10) << 8, (i + 20) << 8 });
    for (i = 0; i < 4; i++) expect_output(&p[i], i + 10, i + 20, -1);

    /* Each handle is in charge of its own pads only. */
    unplug(b, 1);
    check(find_player(20000, 200) >= 0, "a handle unplugged the pad of another one");
    unplug(b, 0);
    for (i = 2; i < 4; i++) check(player_gone(player[i], 20000 + i * 100, 5000), "pad %d is still there", i + 1);
    for (i = 0; i < 2; i++) check(find_player(20000 + i * 100, 200) == player[i], "pad %d is gone or has moved", i + 1);

    /* Pads 1 and 2 are players 1 and 2, so this one is the next. */
    error = plug(b, 3, VIGEM_TARGET_XBOX360, 0, 0);
    check(!error && !wait_ready(b, 3), "plugging in again: error %lu", error);
    submit(b, 3, &(struct xusb_report){ .lx = 25000 });
    i = find_player(25000, 5000);
    error = user_index(b, 3, &index);
    check(i >= 0 && !error && index == (ULONG)i, "XInput says player %d, the driver %lu", i, index);

    CloseHandle(a);
    for (i = 0; i < 2; i++) check(player_gone(player[i], 20000 + i * 100, 5000), "pad %d survived its handle", i + 1);
    CloseHandle(b);
}

/* Plug, unplug and plug again as fast as possible, in every phase of the setup. */
static void test_replug(void)
{
    HANDLE bus = open_bus();
    int player, i, bad = 0;
    DWORD error;

    for (i = 0; i < 40; i++)
    {
        if ((error = plug(bus, 1, VIGEM_TARGET_XBOX360, 0, 0))) bad++;
        Sleep(i * 2 % 50);
        if ((error = unplug(bus, 1))) bad++;
    }
    check(!bad, "%d of 80 requests failed", bad);

    for (i = 0; i < 15; i++)
    {
        SHORT lx = 13000 + i * 10;

        error = plug(bus, 1, VIGEM_TARGET_XBOX360, 0, 0);
        check(!error, "round %d: plugging in: error %lu", i, error);
        error = wait_ready(bus, 1);
        check(!error, "round %d: waiting: error %lu", i, error);
        submit(bus, 1, &(struct xusb_report){ .lx = lx });
        player = find_player(lx, 5000);
        check(player >= 0, "round %d: XInput doesn't see the pad", i);
        unplug(bus, 1);
    }

    /* A different kind of pad under the same serial number. */
    check(!plug(bus, 1, VIGEM_TARGET_DS4, 0, 0) && !wait_ready(bus, 1), "changing the type");
    error = submit(bus, 1, &(struct xusb_report){0});
    check(error, "a DualShock takes Xbox reports");
    unplug(bus, 1);

    /* Someone waits, and the pad goes away. */
    {
        struct vigem_header header = { sizeof(header), 1 };
        struct pending p;

        plug(bus, 1, VIGEM_TARGET_XBOX360, 0, 0);
        start(&p, bus, IOCTL_VIGEM_WAIT_DEVICE_READY, &header, sizeof(header), 0);
        unplug(bus, 1);
        error = finish(&p, 5000, NULL);
        check(!error || error == ERROR_OPERATION_ABORTED, "unplugged while waiting for it: error %lu", error);
    }
    CloseHandle(bus);
}

/* A game that starts looks for controllers again and again, and Wine's way of
 * answering can disturb a pad that is being set up at that moment. */
static DWORD WINAPI look_for_controllers(void *stop)
{
    static const GUID xinput_interface = {0x6c53d5fd,0x6480,0x440f,{0xb6,0x18,0x47,0x67,0x50,0xc5,0xe1,0xa6}};
    int i;

    for (i = 0; WaitForSingleObject(stop, 0); i++)
        SetupDiDestroyDeviceInfoList(SetupDiGetClassDevsW(i % 2 ? &hid_interface : &xinput_interface, NULL, NULL,
                                                          DIGCF_PRESENT | DIGCF_DEVICEINTERFACE));
    return 0;
}

static void test_busy(void)
{
    HANDLE bus = open_bus(), stop = CreateEventW(NULL, TRUE, FALSE, NULL), threads[2], hid;
    BOOL ok = TRUE;
    DWORD error;
    int i;

    for (i = 0; i < 2; i++) threads[i] = CreateThread(NULL, 0, look_for_controllers, stop, 0, NULL);
    for (i = 0; i < BUSY_ROUNDS && ok; i++)
    {
        SHORT lx = 21000 + i * 10;

        error = plug(bus, 1, VIGEM_TARGET_XBOX360, 0x1234, 0x5679);
        if (!error) error = wait_ready(bus, 1);
        check(ok = !error, "round %d: error %lu", i, error);
        if (!ok) break;
        submit(bus, 1, &(struct xusb_report){ .lx = lx });
        check(ok = find_player(lx, 3000) >= 0, "round %d: XInput doesn't see the pad", i);
        hid = open_hid(L"VID_1234&PID_5679&IG_");
        check(hid != INVALID_HANDLE_VALUE, "round %d: no HID device", i);
        if (hid == INVALID_HANDLE_VALUE) ok = FALSE;
        else CloseHandle(hid);
        unplug(bus, 1);
    }
    SetEvent(stop);
    WaitForMultipleObjects(2, threads, TRUE, 5000);
    CloseHandle(bus);
}

static PROCESS_INFORMATION run_child(const char *what)
{
    STARTUPINFOA startup = { sizeof(startup) };
    PROCESS_INFORMATION process = {0};
    char path[MAX_PATH], command[MAX_PATH + 64];

    GetModuleFileNameA(NULL, path, sizeof(path));
    snprintf(command, sizeof(command), "\"%s\" child-%s", path, what);
    fflush(stdout);
    if (!CreateProcessA(NULL, command, NULL, NULL, FALSE, 0, NULL, NULL, &startup, &process))
        check(FALSE, "starting a second process: error %lu", GetLastError());
    return process;
}

static void test_processes(void)
{
    PROCESS_INFORMATION child = run_child("feeder");
    HANDLE bus = open_bus();
    struct pending p;
    int player;
    ULONG index;
    DWORD error;

    player = find_player(14444, 15000);
    check(player >= 0, "XInput doesn't see the other process's pad");
    error = submit(bus, 5, &(struct xusb_report){0});
    check(error == ERROR_ACCESS_DENIED, "moving another process's pad: error %lu", error);
    error = user_index(bus, 5, &index);
    check(error == ERROR_ACCESS_DENIED, "index of another process's pad: error %lu", error);
    start_notification(&p, bus, 5);
    error = finish(&p, 1000, NULL);
    check(error == ERROR_ACCESS_DENIED, "rumble of another process's pad: error %lu", error);
    if (error == WAIT_TIMEOUT) cancel(&p);
    unplug(bus, 5);
    unplug(bus, 0);
    check(find_player(14444, 300) == player, "unplugged another process's pad");
    error = plug(bus, 5, VIGEM_TARGET_XBOX360, 0, 0);
    check(error == ERROR_INVALID_PARAMETER, "taking a serial number in use: error %lu", error);

    /* It crashes: no unplugging, no closing, and with a request pending. */
    TerminateProcess(child.hProcess, 1);
    WaitForSingleObject(child.hProcess, 5000);
    check(player_gone(player, 14444, 5000), "the pad survived its process");
    error = plug(bus, 5, VIGEM_TARGET_XBOX360, 0, 0);
    check(!error && !wait_ready(bus, 5), "taking over its serial number: error %lu", error);
    CloseHandle(bus);
}

static int child_feeder(void)
{
    HANDLE bus = open_bus();
    struct pending p;

    if (plug(bus, 5, VIGEM_TARGET_XBOX360, 0, 0) || wait_ready(bus, 5)) return 1;
    submit(bus, 5, &(struct xusb_report){ .lx = 14444 });
    start_notification(&p, bus, 5);
    finish(&p, 1000, NULL);
    start_notification(&p, bus, 5);
    Sleep(INFINITE);
    return 0;
}

/* A game that starts while the stick is already held. */
static void test_late_game(void)
{
    HANDLE bus = open_bus();
    PROCESS_INFORMATION child;
    DWORD code = 99;

    plug(bus, 1, VIGEM_TARGET_XBOX360, 0, 0);
    wait_ready(bus, 1);
    submit(bus, 1, &(struct xusb_report){ .lx = 15555, .buttons = XUSB_A });
    check(find_player(15555, 5000) >= 0, "XInput doesn't see the pad");
    child = run_child("game");
    WaitForSingleObject(child.hProcess, 15000);
    GetExitCodeProcess(child.hProcess, &code);
    check(!code, "a game that starts later doesn't see the stick");
    CloseHandle(bus);
}

static int child_game(void)
{
    return find_player(15555, 5000) < 0;
}

/* Steam Input's pads have a fixed player number, and push others aside. */
static void test_next_to_steam(void)
{
    HANDLE steam = open_bus(), bus = open_bus();
    int steam_player, player;
    ULONG index = 99;
    DWORD error;

    if (find_player(0, 100) == 0) printf("  note: there is another pad already\n");
    check(!plug(bus, 1, VIGEM_TARGET_XBOX360, 0, 0) && !wait_ready(bus, 1), "plugging in");
    submit(bus, 1, &(struct xusb_report){ .lx = 16666 });
    player = find_player(16666, 5000);
    printf("  alone: player %d\n", player + 1);

    check(!plug(steam, 2, VIGEM_TARGET_XBOX360, 0x28DE, 0x11FF) && !wait_ready(steam, 2), "plugging in Steam's");
    submit(steam, 2, &(struct xusb_report){ .lx = 17777 });
    steam_player = find_player(17777, 5000);
    submit(bus, 1, &(struct xusb_report){ .lx = 16667, .buttons = XUSB_A });
    submit(bus, 1, &(struct xusb_report){ .lx = 16666 });
    player = find_player(16666, 5000);
    error = user_index(bus, 1, &index);
    printf("  with a pad like Steam's: Steam's is player %d, ours player %d\n", steam_player + 1, player + 1);
    check(player >= 0 && !error && index == (ULONG)player, "XInput says player %d, the driver %lu, error %lu", player,
          index, error);
    CloseHandle(steam);
    CloseHandle(bus);
}

/* ---- Windows.Gaming.Input, which newer game engines prefer to XInput ---- */

static IGamepadStatics *load_wgi(void)
{
    HMODULE combase = LoadLibraryA("combase.dll");
    HRESULT (WINAPI *init)(RO_INIT_TYPE) = (void *)GetProcAddress(combase, "RoInitialize");
    HRESULT (WINAPI *create)(const WCHAR *, UINT32, HSTRING *) = (void *)GetProcAddress(combase, "WindowsCreateString");
    HRESULT (WINAPI *get_factory)(HSTRING, REFIID, void **) = (void *)GetProcAddress(combase, "RoGetActivationFactory");
    const WCHAR *name = RuntimeClass_Windows_Gaming_Input_Gamepad;
    IGamepadStatics *statics = NULL;
    HSTRING string;

    if (!init || !create || !get_factory) return NULL;
    init(RO_INIT_MULTITHREADED);
    if (FAILED(create(name, wcslen(name), &string))) return NULL;
    if (FAILED(get_factory(string, &IID_IGamepadStatics, (void **)&statics))) return NULL;
    return statics;
}

/* The pad whose left stick is at this position. */
static IGamepad *find_wgi(IGamepadStatics *statics, SHORT lx, DWORD timeout)
{
    double end = now() + timeout;
    IVectorView_Gamepad *view;
    struct GamepadReading reading;
    IGamepad *gamepad;
    UINT32 i, count;

    do
    {
        if (FAILED(IGamepadStatics_get_Gamepads(statics, &view))) return NULL;
        if (FAILED(IVectorView_Gamepad_get_Size(view, &count))) count = 0;
        for (i = 0; i < count; i++)
        {
            if (FAILED(IVectorView_Gamepad_GetAt(view, i, &gamepad))) continue;
            if (SUCCEEDED(IGamepad_GetCurrentReading(gamepad, &reading)) &&
                abs((int)(reading.LeftThumbstickX * 32768) - lx) <= 2)
            {
                IVectorView_Gamepad_Release(view);
                return gamepad;
            }
            IGamepad_Release(gamepad);
        }
        IVectorView_Gamepad_Release(view);
        Sleep(5);
    }
    while (now() < end);
    return NULL;
}

static BOOL near_to(double got, double expected)
{
    return got - expected < 0.001 && expected - got < 0.001;
}

static BOOL arrives_wgi(HANDLE bus, IGamepad *gamepad, const struct xusb_report *report, UINT32 buttons)
{
    double end = now() + 1000;
    struct GamepadReading got = {0};

    if (submit(bus, 1, report)) return FALSE;
    do
    {
        if (SUCCEEDED(IGamepad_GetCurrentReading(gamepad, &got)) && (UINT32)got.Buttons == buttons &&
            near_to(got.LeftTrigger, report->left_trigger / 255.) &&
            near_to(got.RightTrigger, report->right_trigger / 255.) &&
            near_to(got.LeftThumbstickX, report->lx / 32768.) && near_to(got.LeftThumbstickY, report->ly / 32768.) &&
            near_to(got.RightThumbstickX, report->rx / 32768.) && near_to(got.RightThumbstickY, report->ry / 32768.))
            return TRUE;
        Sleep(1);
    }
    while (now() < end);
    printf("  got buttons %04x, triggers %.2f %.2f, sticks %.2f %.2f, %.2f %.2f\n", got.Buttons, got.LeftTrigger,
           got.RightTrigger, got.LeftThumbstickX, got.LeftThumbstickY, got.RightThumbstickX, got.RightThumbstickY);
    return FALSE;
}

static void test_wgi(void)
{
    static const struct { USHORT sent; UINT32 expected; const char *name; } buttons[] =
    {
        { XUSB_A, GamepadButtons_A, "A" }, { XUSB_B, GamepadButtons_B, "B" },
        { XUSB_X, GamepadButtons_X, "X" }, { XUSB_Y, GamepadButtons_Y, "Y" },
        { XUSB_LEFT_SHOULDER, GamepadButtons_LeftShoulder, "left shoulder" },
        { XUSB_RIGHT_SHOULDER, GamepadButtons_RightShoulder, "right shoulder" },
        { XUSB_LEFT_THUMB, GamepadButtons_LeftThumbstick, "left thumbstick" },
        { XUSB_RIGHT_THUMB, GamepadButtons_RightThumbstick, "right thumbstick" },
        { XUSB_DPAD_UP, GamepadButtons_DPadUp, "up" }, { XUSB_DPAD_DOWN, GamepadButtons_DPadDown, "down" },
        { XUSB_DPAD_LEFT, GamepadButtons_DPadLeft, "left" }, { XUSB_DPAD_RIGHT, GamepadButtons_DPadRight, "right" },
        { XUSB_DPAD_UP | XUSB_DPAD_LEFT, GamepadButtons_DPadUp | GamepadButtons_DPadLeft, "up and left" },
        { XUSB_DPAD_DOWN | XUSB_DPAD_RIGHT, GamepadButtons_DPadDown | GamepadButtons_DPadRight, "down and right" },
    };
    static const struct { struct xusb_report report; const char *name; } axes[] =
    {
        { { .left_trigger = 255 }, "left trigger" }, { { .right_trigger = 255 }, "right trigger" },
        { { .left_trigger = 60, .right_trigger = 200 }, "both triggers" },
        { { .lx = 32767 }, "left stick to the right" }, { { .ly = 32767 }, "left stick up" },
        { { .rx = 32767 }, "right stick to the right" }, { { .ry = 32767 }, "right stick up" },
        { { 0, 10, 20, -30000, 20000, -10000, 5000 }, "everything" },
    };
    struct GamepadVibration vibration = { .LeftMotor = 1, .RightMotor = 0.5, .LeftTrigger = 0.2 };
    IGamepadStatics *statics = load_wgi();
    HANDLE bus = open_bus();
    struct pending p;
    IGamepad *gamepad;
    UINT32 back = GamepadButtons_View, start_button = GamepadButtons_Menu;
    unsigned int i;

    if (!statics)
    {
        printf("  this Wine doesn't have it\n");
        CloseHandle(bus);
        return;
    }
    check(!plug(bus, 1, VIGEM_TARGET_XBOX360, 0, 0) && !wait_ready(bus, 1), "plugging in");
    /* Wine reports nothing until something changes. */
    for (i = 0, gamepad = NULL; i < 50 && !gamepad; i++)
    {
        submit(bus, 1, &(struct xusb_report){ .lx = -18888 });
        Sleep(20);
        submit(bus, 1, &(struct xusb_report){ .lx = 18888 });
        gamepad = find_wgi(statics, 18888, 100);
    }
    check(gamepad != NULL, "it doesn't see the pad");
    if (!gamepad) goto done;

    for (i = 0; i < ARRAY_SIZE(buttons); i++)
        check(arrives_wgi(bus, gamepad, &(struct xusb_report){ .buttons = buttons[i].sent }, buttons[i].expected),
              "%s", buttons[i].name);
    for (i = 0; i < ARRAY_SIZE(axes); i++)
        check(arrives_wgi(bus, gamepad, &axes[i].report, 0), "%s", axes[i].name);

    /* Wine 8 mixes these two up, for every pad. */
    if (arrives_wgi(bus, gamepad, &(struct xusb_report){ .buttons = XUSB_BACK }, start_button))
    {
        printf("  this Wine swaps back and start\n");
        back = GamepadButtons_Menu;
        start_button = GamepadButtons_View;
    }
    check(arrives_wgi(bus, gamepad, &(struct xusb_report){ .buttons = XUSB_BACK }, back), "back");
    check(arrives_wgi(bus, gamepad, &(struct xusb_report){ .buttons = XUSB_START }, start_button), "start");

    start_notification(&p, bus, 1);
    finish(&p, 3000, NULL); /* the player number */
    start_notification(&p, bus, 1);
    check(SUCCEEDED(IGamepad_put_Vibration(gamepad, vibration)), "setting the rumble");
    expect_output(&p, 0xFF, 0x7F, -1);
    IGamepad_Release(gamepad);

done:
    CloseHandle(bus);
    IGamepadStatics_Release(statics);
}

/* ---- DualShock 4 ---- */

static void test_ds4(void)
{
    HANDLE bus = open_bus(), hid;
    struct ds4_submit submit = { { sizeof(submit), 1 }, { 10, 20, 30, 40, 0x0028, 1, 50, 60 } };
    struct ds4_submit_ex submit_ex = { .header = { sizeof(submit_ex), 1 } };
    struct ds4_notification ask = { .header = { sizeof(ask), 1 } }, *notification;
    struct ds4_await_output ask_raw = { .header = { sizeof(ask_raw), 0 } }, *raw;
    static const UCHAR expected[] = { 1, 10, 20, 30, 40, 0x28, 0x00, 1, 50, 60 };
    struct pending p, r;
    HIDD_ATTRIBUTES attributes = { sizeof(attributes) };
    UCHAR report[64], output[32] = { 5, 0xFF, 0, 0, 11, 22, 33, 44, 55 }, feature[64] = { 0x12 };
    WCHAR name[128] = L"";
    DWORD error, i;

    error = plug(bus, 1, VIGEM_TARGET_DS4, 0, 0);
    check(!error, "plugging in: error %lu", error);
    /* The library keeps this one open all the time, from before there is a pad. */
    start(&r, bus, IOCTL_DS4_AWAIT_OUTPUT_AVAILABLE, &ask_raw, sizeof(ask_raw), sizeof(ask_raw));
    error = wait_ready(bus, 1);
    check(!error, "waiting: error %lu", error);
    check(finish(&r, 200, NULL) == WAIT_TIMEOUT, "a request without news doesn't wait");

    hid = open_hid(L"VID_054C&PID_05C4");
    check(hid != INVALID_HANDLE_VALUE, "no HID device for it");
    if (hid == INVALID_HANDLE_VALUE) goto done;
    check(HidD_GetAttributes(hid, &attributes) && attributes.VendorID == 0x054C && attributes.ProductID == 0x05C4,
          "attributes %04x:%04x", attributes.VendorID, attributes.ProductID);
    check(HidD_GetProductString(hid, name, sizeof(name)) && !wcscmp(name, L"Wireless Controller"), "name %ls", name);
    check(HidD_GetManufacturerString(hid, name, sizeof(name)) && !wcscmp(name, L"Sony Computer Entertainment"),
          "manufacturer %ls", name);
    check(HidD_GetFeature(hid, feature, sizeof(feature)) && feature[6] == 0xC0 && feature[1] == 1, "address %02x..%02x",
          feature[6], feature[1]);

    for (i = 0; i < 100 && !(error = !read_hid(hid, report, sizeof(report), 1000)); i++) {}
    check(!error, "it doesn't repeat its state");

    error = request(bus, IOCTL_DS4_SUBMIT_REPORT, &submit, sizeof(submit), 0);
    check(!error, "submitting: error %lu", error);
    for (i = 0; i < 100; i++)
        if (read_hid(hid, report, sizeof(report), 1000) == 64 && !memcmp(report, expected, sizeof(expected))) break;
    check(i < 100, "the state doesn't arrive");

    for (i = 0; i < sizeof(submit_ex.report); i++) submit_ex.report[i] = i * 3;
    error = request(bus, IOCTL_DS4_SUBMIT_REPORT, &submit_ex, sizeof(submit_ex), 0);
    check(!error, "submitting everything: error %lu", error);
    for (i = 0; i < 100; i++)
        if (read_hid(hid, report, sizeof(report), 1000) == 64 && report[0] == 1 &&
            !memcmp(report + 1, submit_ex.report, sizeof(submit_ex.report))) break;
    check(i < 100, "the complete state doesn't arrive");

    start(&p, bus, IOCTL_DS4_REQUEST_NOTIFICATION, &ask, sizeof(ask), sizeof(ask));
    check(HidD_SetOutputReport(hid, output, sizeof(output)), "setting rumble and light: error %lu", GetLastError());
    error = finish(&p, 3000, NULL);
    notification = (struct ds4_notification *)p.data;
    check(!error && notification->small_motor == 11 && notification->large_motor == 22 && notification->red == 33 &&
          notification->green == 44 && notification->blue == 55, "error %lu, motors %u %u, colour %u %u %u", error,
          notification->small_motor, notification->large_motor, notification->red, notification->green, notification->blue);
    error = finish(&r, 3000, NULL);
    raw = (struct ds4_await_output *)r.data;
    check(!error && raw->header.serial == 1 && !memcmp(raw->report, output, 9), "raw report: error %lu, serial %lu", error,
          raw->header.serial);

    CloseHandle(hid);
done:
    start(&r, bus, IOCTL_DS4_AWAIT_OUTPUT_AVAILABLE, &ask_raw, sizeof(ask_raw), sizeof(ask_raw));
    CancelIoEx(bus, &r.overlapped);
    error = finish(&r, 3000, NULL);
    check(error == ERROR_OPERATION_ABORTED, "cancelled request: error %lu", error);
    CloseHandle(bus);
}

/* ---- Raw Input, which only reaches a window in the foreground ---- */

static struct { int messages, reports, presses; BOOL down; UCHAR last[64]; UINT size; HANDLE device; } raw;

static LRESULT CALLBACK window_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
    UCHAR buffer[512];
    RAWINPUT *input = (RAWINPUT *)buffer;
    UINT size = sizeof(buffer), name_size;
    char name[256] = "";
    BOOL down;

    if (message == WM_INPUT) raw.messages++;
    if (message == WM_INPUT && GetRawInputData((HRAWINPUT)lparam, RID_INPUT, buffer, &size, sizeof(RAWINPUTHEADER)) != (UINT)-1 &&
        input->header.dwType == RIM_TYPEHID)
    {
        name_size = sizeof(name);
        GetRawInputDeviceInfoA(input->header.hDevice, RIDI_DEVICENAME, name, &name_size);
        CharUpperA(name);
        if (strstr(name, "VID_1234&PID_5678&IG_"))
        {
            raw.reports++;
            raw.device = input->header.hDevice;
            raw.size = input->data.hid.dwSizeHid;
            memcpy(raw.last, input->data.hid.bRawData, min(raw.size, sizeof(raw.last)));
            down = raw.last[11] & 1; /* five 16-bit axes come before the buttons */
            if (down && !raw.down) raw.presses++;
            raw.down = down;
        }
    }
    return DefWindowProcA(window, message, wparam, lparam);
}

static void pump(DWORD ms)
{
    double end = now() + ms;
    MSG message;

    do
    {
        while (PeekMessageA(&message, NULL, 0, 0, PM_REMOVE)) DispatchMessageA(&message);
        Sleep(1);
    }
    while (now() < end);
}

static void test_raw_input(void)
{
    WNDCLASSA class = { .lpfnWndProc = window_proc, .lpszClassName = "vigemtux-test" };
    RAWINPUTDEVICE device = { 1, 5, 0, NULL };
    HANDLE bus = open_bus();
    RID_DEVICE_INFO info = { sizeof(info) };
    UINT size = sizeof(info);
    USHORT x, y;
    HWND window;
    int i;

    RegisterClassA(&class);
    window = CreateWindowA(class.lpszClassName, "game", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 0, 0, 300, 200, 0, 0, 0, 0);
    SetForegroundWindow(window);
    SetFocus(window);
    device.hwndTarget = window;
    check(RegisterRawInputDevices(&device, 1, sizeof(device)), "registering: error %lu", GetLastError());

    plug(bus, 1, VIGEM_TARGET_XBOX360, 0x1234, 0x5678);
    check(!wait_ready(bus, 1), "waiting");
    pump(300);
    submit(bus, 1, &(struct xusb_report){ .lx = 16000, .ly = 32767 });
    pump(300);
    check(raw.reports, "no Raw Input, but %d messages from other devices, window %s", raw.messages,
          GetForegroundWindow() == window ? "in front" : "not in front");
    if (!raw.reports) goto done;
    x = raw.last[1] | raw.last[2] << 8;
    y = raw.last[3] | raw.last[4] << 8;
    check(abs(x - (32768 + 16000)) <= 2 && y <= 2, "stick at %u %u", x, y); /* up is 0 here, as on Windows */
    check(GetRawInputDeviceInfoA(raw.device, RIDI_DEVICEINFO, &info, &size) != (UINT)-1 &&
          info.hid.dwVendorId == 0x1234 && info.hid.dwProductId == 0x5678, "device info");

    /* Quick presses, faster than anyone reads, must all come through. */
    raw.presses = 0;
    for (i = 0; i < 10; i++)
    {
        submit(bus, 1, &(struct xusb_report){ .buttons = XUSB_A });
        submit(bus, 1, &(struct xusb_report){ .lx = 1000 * i });
    }
    pump(500);
    check(raw.presses == 10, "%d of 10 quick presses", raw.presses);

done:
    CloseHandle(bus);
    device.dwFlags = RIDEV_REMOVE;
    device.hwndTarget = NULL;
    RegisterRawInputDevices(&device, 1, sizeof(device));
    DestroyWindow(window);
}

int main(int argc, char **argv)
{
    static const struct { const char *name; void (*run)(void); } tests[] =
    {
        { "interface", test_interface },
        { "input", test_input },
        { "rumble", test_rumble },
        { "many", test_many },
        { "replug", test_replug },
        { "busy", test_busy },
        { "processes", test_processes },
        { "late-game", test_late_game },
        { "steam", test_next_to_steam },
        { "wgi", test_wgi },
        { "ds4", test_ds4 },
        { "raw-input", test_raw_input },
    };
    const char *only = argc > 1 ? argv[1] : NULL, *xinput = argc > 2 ? argv[2] : "xinput1_4.dll";
    int count, i, before;
    double begin;

    setvbuf(stdout, NULL, _IONBF, 0);
    load_xinput(xinput);
    for (i = 0; !(count = find_bus()) && i < 100; i++) Sleep(100);
    if (only && !strcmp(only, "child-feeder")) return child_feeder();
    if (only && !strcmp(only, "child-game")) return child_game();
    if (only && !strcmp(only, "all")) only = NULL;

    section = "bus";
    check(count == 1, "%d buses", count);
    if (!count) return 1;

    for (i = 0; i < (int)ARRAY_SIZE(tests); i++)
    {
        if (only && strcmp(only, tests[i].name)) continue;
        section = tests[i].name;
        before = failures;
        begin = now();
        printf("%s\n", section);
        tests[i].run();
        printf("  %s, %.1f s\n", failures == before ? "ok" : "FAILED", (now() - begin) / 1000);
    }
    printf("%d-bit, %s: %d checks, %d failed\n", (int)sizeof(void *) * 8, xinput, checks, failures);
    return failures != 0;
}
