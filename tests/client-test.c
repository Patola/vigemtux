/*
 * The way mods do it: through the real ViGEmClient.dll. It isn't part of this
 * repository, so tests/run.sh only runs this if told where to find one.
 *
 * client-test.exe C:\path\ViGEmClient.dll
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <xinput.h>
#include <stdio.h>
#include <stdlib.h>

#include "../driver/vigem_api.h"

#define VIGEM_OK 0x20000000

typedef void CALLBACK x360_callback(void *client, void *target, UCHAR large, UCHAR small, UCHAR led, void *data);
typedef void CALLBACK ds4_callback(void *client, void *target, UCHAR large, UCHAR small, UCHAR rgb[3], void *data);

#define FUNCTIONS \
    F(void *, vigem_alloc, (void)) \
    F(void, vigem_free, (void *)) \
    F(DWORD, vigem_connect, (void *)) \
    F(void, vigem_disconnect, (void *)) \
    F(void *, vigem_target_x360_alloc, (void)) \
    F(void *, vigem_target_ds4_alloc, (void)) \
    F(void, vigem_target_free, (void *)) \
    F(DWORD, vigem_target_add, (void *, void *)) \
    F(DWORD, vigem_target_remove, (void *, void *)) \
    F(DWORD, vigem_target_x360_update, (void *, void *, struct xusb_report)) \
    F(DWORD, vigem_target_ds4_update, (void *, void *, struct ds4_report)) \
    F(DWORD, vigem_target_x360_register_notification, (void *, void *, x360_callback *, void *)) \
    F(void, vigem_target_x360_unregister_notification, (void *)) \
    F(DWORD, vigem_target_x360_get_user_index, (void *, void *, ULONG *))

#define F(type, name, arguments) static type (*p_##name) arguments;
FUNCTIONS
#undef F

static int failures;

static void check(BOOL ok, const char *what, DWORD value)
{
    printf("  %s %s", ok ? "ok  " : "FAIL", what);
    if (!ok) printf(" (%#lx)", value);
    printf("\n");
    if (!ok) failures++;
}

static volatile LONG large_motor = -1, small_motor = -1, led_number = -1, calls;

static void CALLBACK on_rumble(void *client, void *target, UCHAR large, UCHAR small, UCHAR led, void *data)
{
    large_motor = large;
    small_motor = small;
    led_number = led;
    InterlockedIncrement(&calls);
}

static int find_player(SHORT lx)
{
    XINPUT_STATE state;
    int i, tries;

    for (tries = 0; tries < 300; tries++, Sleep(10))
        for (i = 0; i < XUSER_MAX_COUNT; i++)
            if (!XInputGetState(i, &state) && abs(state.Gamepad.sThumbLX - lx) <= 1) return i;
    return -1;
}

static DWORD cpu_ms(void)
{
    ULARGE_INTEGER kernel, user;
    FILETIME created, ended;

    GetProcessTimes(GetCurrentProcess(), &created, &ended, (FILETIME *)&kernel, (FILETIME *)&user);
    return (kernel.QuadPart + user.QuadPart) / 10000;
}

int main(int argc, char **argv)
{
    void *client, *pad, *second, *ds4;
    HMODULE module;
    DWORD error, busy;
    ULONG index = 99;
    int player, i;

    setvbuf(stdout, NULL, _IONBF, 0);
    if (argc != 2 || !(module = LoadLibraryA(argv[1])))
    {
        printf("can't load ViGEmClient.dll, error %lu\n", GetLastError());
        return 1;
    }
#define F(type, name, arguments) p_##name = (void *)GetProcAddress(module, #name);
    FUNCTIONS
#undef F
    printf("real ViGEmClient.dll, %d-bit\n", (int)sizeof(void *) * 8);

    client = p_vigem_alloc();
    for (i = 0; (error = p_vigem_connect(client)) != VIGEM_OK && i < 50; i++) Sleep(100);
    check(error == VIGEM_OK, "connect", error);
    if (error != VIGEM_OK) return 1;

    pad = p_vigem_target_x360_alloc();
    error = p_vigem_target_add(client, pad);
    check(error == VIGEM_OK, "add a pad", error);
    error = p_vigem_target_x360_register_notification(client, pad, on_rumble, NULL);
    check(error == VIGEM_OK, "register for rumble", error);
    error = p_vigem_target_x360_update(client, pad, (struct xusb_report){ .lx = 21000, .buttons = XUSB_A });
    check(error == VIGEM_OK, "update", error);
    player = find_player(21000);
    check(player >= 0, "XInput sees it", player);
    error = p_vigem_target_x360_get_user_index(client, pad, &index);
    check(error == VIGEM_OK && index == (ULONG)player, "player number", index);
    for (i = 0; i < 100 && led_number < 0; i++) Sleep(10);
    check(led_number == player, "player number by LED", led_number);

    XInputSetState(player, &(XINPUT_VIBRATION){ 0xC000, 0x3000 });
    for (i = 0; i < 100 && large_motor != 0xC0; i++) Sleep(10);
    check(large_motor == 0xC0 && small_motor == 0x30, "rumble", large_motor << 8 | small_motor);

    /* All its threads wait now. If a request were refused, one would spin. */
    busy = cpu_ms();
    Sleep(1000);
    busy = cpu_ms() - busy;
    check(busy < 200, "waits without using the processor", busy);

    second = p_vigem_target_x360_alloc();
    error = p_vigem_target_add(client, second);
    check(error == VIGEM_OK, "add a second pad", error);
    p_vigem_target_x360_update(client, second, (struct xusb_report){ .lx = 22000 });
    check(find_player(22000) >= 0, "XInput sees it", 0);
    error = p_vigem_target_remove(client, second);
    check(error == VIGEM_OK, "remove it", error);

    if (p_vigem_target_ds4_alloc)
    {
        ds4 = p_vigem_target_ds4_alloc();
        error = p_vigem_target_add(client, ds4);
        check(error == VIGEM_OK, "add a DualShock 4", error);
        error = p_vigem_target_ds4_update(client, ds4, (struct ds4_report){ .lx = 200, .ly = 128, .rx = 128, .ry = 128, .buttons = 8 });
        check(error == VIGEM_OK, "update it", error);
        error = p_vigem_target_remove(client, ds4);
        check(error == VIGEM_OK, "remove it", error);
        p_vigem_target_free(ds4);
    }

    p_vigem_target_x360_unregister_notification(pad);
    error = p_vigem_target_remove(client, pad);
    check(error == VIGEM_OK, "remove the first pad", error);
    busy = cpu_ms();
    Sleep(1000);
    busy = cpu_ms() - busy;
    check(busy < 200, "still doesn't use the processor", busy);
    p_vigem_target_free(second);
    p_vigem_target_free(pad);
    p_vigem_disconnect(client);
    p_vigem_free(client);
    printf("%d failed\n", failures);
    return failures != 0;
}
