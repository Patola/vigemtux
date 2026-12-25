/*
 * Looking from the driver at what Wine made of a pad: whether the devices a
 * game opens are there, and which XInput player number the pad gets.
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include "driver.h"

#define XINPUT_SLOTS 4

static BOOLEAN link_exists(const WCHAR *path)
{
    OBJECT_ATTRIBUTES attributes;
    UNICODE_STRING name;
    HANDLE link;

    RtlInitUnicodeString(&name, path);
    InitializeObjectAttributes(&attributes, &name, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    if (!NT_SUCCESS(ZwOpenSymbolicLinkObject(&link, SYMBOLIC_LINK_QUERY, &attributes))) return FALSE;
    ZwClose(link);
    return TRUE;
}

static void interface_path(const struct pad *pad, ULONG index, WCHAR *path, ULONG size)
{
    _snwprintf(path, size, pad->type->interfaces[index], pad->vid, pad->pid, pad->serial);
    path[size - 1] = 0;
}

BOOLEAN pad_interfaces_exist(const struct pad *pad)
{
    WCHAR path[128];
    ULONG i;

    for (i = 0; i < pad->type->interface_count; i++)
    {
        interface_path(pad, i, path, ARRAY_SIZE(path));
        if (!link_exists(path)) return FALSE;
    }
    return TRUE;
}

/* Steam's own virtual pads have their player number in their name. */
static ULONG steam_slot(const WCHAR *path)
{
    static const WCHAR prefix[] = L"\\??\\HID#VID_28DE&PID_11FF&XI_";
    const ULONG length = ARRAY_SIZE(prefix) - 1;

    if (_wcsnicmp(path, prefix, length)) return XINPUT_SLOTS;
    if (path[length] != '0' || path[length + 1] < '0' || path[length + 1] >= '0' + XINPUT_SLOTS)
        return XINPUT_SLOTS;
    if (path[length + 2] != '#') return XINPUT_SLOTS;
    return path[length + 1] - '0';
}

/*
 * There is no player number to ask for: every process that loads xinput hands
 * out its own. All of them go through the list of pads in the registry and give
 * each one the lowest free number, except that Proton gives Steam's virtual
 * pads the number Steam chose, and moves whoever has it to the lowest free one.
 * This does the same, and so tells what a game that starts now would see.
 *
 * It may be off for a game that already runs, if it saw pads come and go. ViGEm
 * programs mostly use the number to avoid reading back their own pad.
 */
LONG xinput_slot(const struct pad *pad)
{
    static const WCHAR key_name[] = L"\\Registry\\Machine\\System\\CurrentControlSet\\Control"
                                    L"\\DeviceClasses\\{6c53d5fd-6480-440f-b618-476750c5e1a6}";
    enum { FREE, TAKEN, OURS } slots[XINPUT_SLOTS] = { FREE };
    union
    {
        KEY_BASIC_INFORMATION info;
        UCHAR space[sizeof(KEY_BASIC_INFORMATION) + 256 * sizeof(WCHAR)];
    } buffer;
    OBJECT_ATTRIBUTES attributes;
    WCHAR ours[128], *path;
    UNICODE_STRING name;
    ULONG i, slot, wanted, size;
    HANDLE key;

    if (pad->type->target_type != VIGEM_TARGET_XBOX360) return -1;
    interface_path(pad, 0, ours, ARRAY_SIZE(ours));

    RtlInitUnicodeString(&name, key_name);
    InitializeObjectAttributes(&attributes, &name, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    if (!NT_SUCCESS(ZwOpenKey(&key, KEY_READ, &attributes))) return -1;

    for (i = 0;; i++)
    {
        NTSTATUS status = ZwEnumerateKey(key, i, KeyBasicInformation, &buffer,
                                         sizeof(buffer) - sizeof(WCHAR), &size);
        if (status == STATUS_BUFFER_OVERFLOW) continue; /* not one of ours, nor a pad */
        if (!NT_SUCCESS(status)) break;

        path = buffer.info.Name;
        if (buffer.info.NameLength < 4 * sizeof(WCHAR)) continue;
        path[buffer.info.NameLength / sizeof(WCHAR)] = 0;
        memcpy(path, L"\\??\\", 4 * sizeof(WCHAR)); /* in the registry it is ##?# */
        if (!link_exists(path)) continue;

        for (slot = 0; slot < XINPUT_SLOTS && slots[slot] != FREE; slot++) {}
        wanted = steam_slot(path);
        if (wanted < XINPUT_SLOTS && wanted != slot)
        {
            if (slot < XINPUT_SLOTS) slots[slot] = slots[wanted];
            slot = wanted;
        }
        if (slot == XINPUT_SLOTS) break;
        slots[slot] = _wcsnicmp(path, ours, ARRAY_SIZE(ours)) ? TAKEN : OURS;
    }
    ZwClose(key);

    for (i = 0; i < XINPUT_SLOTS; i++) if (slots[i] == OURS) return i;
    return -1;
}
