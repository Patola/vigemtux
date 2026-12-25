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

static BOOLEAN open_key(HANDLE *key, const WCHAR *path)
{
    OBJECT_ATTRIBUTES attributes;
    UNICODE_STRING name;

    RtlInitUnicodeString(&name, path);
    InitializeObjectAttributes(&attributes, &name, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    return NT_SUCCESS(ZwOpenKey(key, KEY_READ, &attributes));
}

#define CONTROL_SET L"\\Registry\\Machine\\System\\CurrentControlSet"
#define MAX_PATH_LENGTH 256

/* The devices of one class that are there now. A class key also remembers all
 * those that once were. */
struct interface_list
{
    HANDLE key;
    ULONG index;
    WCHAR path[4 + MAX_PATH_LENGTH]; /* \??\HID#device#instance#{class} */
};

static BOOLEAN open_interfaces(struct interface_list *list, const WCHAR *class)
{
    WCHAR path[128];

    list->index = 0;
    _snwprintf(path, ARRAY_SIZE(path), CONTROL_SET L"\\Control\\DeviceClasses\\%ls", class);
    return open_key(&list->key, path);
}

static BOOLEAN next_interface(struct interface_list *list)
{
    union
    {
        KEY_BASIC_INFORMATION info;
        UCHAR space[sizeof(KEY_BASIC_INFORMATION) + MAX_PATH_LENGTH * sizeof(WCHAR)];
    } buffer;
    ULONG size, length;

    for (;;)
    {
        NTSTATUS status = ZwEnumerateKey(list->key, list->index++, KeyBasicInformation, &buffer, sizeof(buffer), &size);

        if (status == STATUS_BUFFER_OVERFLOW) continue; /* not one of ours, nor a pad */
        if (!NT_SUCCESS(status)) return FALSE;

        length = buffer.info.NameLength / sizeof(WCHAR);
        if (length < 4 || length > MAX_PATH_LENGTH) continue;
        memcpy(list->path, buffer.info.Name, length * sizeof(WCHAR));
        list->path[length] = 0;
        memcpy(list->path, L"\\??\\", 4 * sizeof(WCHAR)); /* in the registry it is ##?# */
        if (link_exists(list->path)) return TRUE;
    }
}

/* Does the name of a device end with the name of the pad? */
static BOOLEAN ends_with_pad(const struct pad *pad, const WCHAR *name, SIZE_T length)
{
    WCHAR instance[16];
    SIZE_T size = _snwprintf(instance, ARRAY_SIZE(instance), INSTANCE_ID_FORMAT, pad->serial);

    if (length < size || _wcsnicmp(name + length - size, instance, size)) return FALSE;
    return length == size || name[length - size - 1] == '&' || name[length - size - 1] == '\\';
}

/*
 * Did Wine make this device, "\??\HID#device#instance#{class}", out of the pad?
 *
 * Wine up to 11.0 gives a HID device the instance name of the device below it,
 * and so that of the pad. Later ones make up a name, but also keep a record of
 * what each device sits on: that is the pad, or in the case of an Xbox pad a
 * device of Wine's driver, whose name still ends with that of the pad.
 */
static BOOLEAN is_made_of(const struct pad *pad, const struct pad_interface *kind, const WCHAR *path)
{
    static const WCHAR parent_property[] = L"\\Properties\\{4340a6c5-93fa-4706-972c-7b648008a5a7}\\0008";
    union
    {
        KEY_VALUE_PARTIAL_INFORMATION info;
        UCHAR space[sizeof(KEY_VALUE_PARTIAL_INFORMATION) + MAX_PATH_LENGTH * sizeof(WCHAR)];
    } buffer;
    WCHAR device[64], name[ARRAY_SIZE(CONTROL_SET) + MAX_PATH_LENGTH + ARRAY_SIZE(parent_property) + 8];
    const WCHAR *instance, *end, *parent;
    UNICODE_STRING no_name = { 0 };
    BOOLEAN found = FALSE;
    ULONG size, length;
    WCHAR *p;
    HANDLE key;

    path += 4;
    length = _snwprintf(device, ARRAY_SIZE(device), kind->device, pad->vid, pad->pid);
    if (_wcsnicmp(path, device, length)) return FALSE;
    instance = path + length;
    if (!(end = wcschr(instance, '#'))) return FALSE;
    if (ends_with_pad(pad, instance, end - instance)) return TRUE;

    _snwprintf(name, ARRAY_SIZE(name), CONTROL_SET L"\\Enum\\%.*ls%ls", (int)(end - path), path, parent_property);
    for (p = name; *p; p++) if (*p == '#') *p = '\\';
    if (!open_key(&key, name)) return FALSE;
    if (NT_SUCCESS(ZwQueryValueKey(key, &no_name, KeyValuePartialInformation, &buffer, sizeof(buffer), &size)))
    {
        parent = (const WCHAR *)buffer.info.Data;
        length = buffer.info.DataLength / sizeof(WCHAR);
        while (length && !parent[length - 1]) length--;
        found = ends_with_pad(pad, parent, length);
    }
    ZwClose(key);
    return found;
}

BOOLEAN pad_interfaces_exist(const struct pad *pad)
{
    struct interface_list list;
    BOOLEAN found = TRUE;
    ULONG i;

    for (i = 0; i < pad->type->interface_count && found; i++)
    {
        if (!open_interfaces(&list, pad->type->interfaces[i].class)) return FALSE;
        do found = next_interface(&list);
        while (found && !is_made_of(pad, &pad->type->interfaces[i], list.path));
        ZwClose(list.key);
    }
    return found;
}

/* In Proton, Steam's own virtual pads have their player number in their name. */
static ULONG steam_slot(const WCHAR *path)
{
    static const WCHAR prefix[] = L"\\??\\HID#VID_28DE&PID_11FF&XI_";
    const ULONG length = ARRAY_SIZE(prefix) - 1;

    if (!wine.numbers_steam_pads || _wcsnicmp(path, prefix, length)) return XINPUT_SLOTS;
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
    enum { FREE, TAKEN, OURS } slots[XINPUT_SLOTS] = { FREE };
    struct interface_list list;
    ULONG i, slot, wanted;

    if (pad->type->target_type != VIGEM_TARGET_XBOX360) return -1;
    if (!open_interfaces(&list, XINPUT_CLASS)) return -1;

    while (next_interface(&list))
    {
        for (slot = 0; slot < XINPUT_SLOTS && slots[slot] != FREE; slot++) {}
        wanted = steam_slot(list.path);
        if (wanted < XINPUT_SLOTS && wanted != slot)
        {
            if (slot < XINPUT_SLOTS) slots[slot] = slots[wanted];
            slot = wanted;
        }
        if (slot == XINPUT_SLOTS) break;
        slots[slot] = is_made_of(pad, &pad->type->interfaces[0], list.path) ? OURS : TAKEN;
    }
    ZwClose(list.key);

    for (i = 0; i < XINPUT_SLOTS; i++) if (slots[i] == OURS) return i;
    return -1;
}
