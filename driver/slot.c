/*
 * Looking from the driver at what Wine knows about devices: whether those a
 * game opens for a pad are there, and which XInput player number the pad gets.
 * And making sure that Wine doesn't throw out devices while it sets them up.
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

/* The devices of one class: either those that are there now, or those that
 * aren't, which the class key remembers too. */
struct interface_list
{
    HANDLE key;
    ULONG index;
    BOOLEAN present;
    WCHAR path[4 + MAX_PATH_LENGTH]; /* \??\HID#device#instance#{class} */
};

static BOOLEAN open_interfaces(struct interface_list *list, const WCHAR *class, BOOLEAN present)
{
    WCHAR path[128];

    list->index = 0;
    list->present = present;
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
        if (link_exists(list->path) == list->present) return TRUE;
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
        if (!open_interfaces(&list, pad->type->interfaces[i].class, TRUE)) return FALSE;
        do found = next_interface(&list);
        while (found && !is_made_of(pad, &pad->type->interfaces[i], list.path));
        ZwClose(list.key);
    }
    return found;
}

/* Delete a key with everything in it. */
static BOOLEAN delete_key(HANDLE parent, const WCHAR *path)
{
    union
    {
        KEY_BASIC_INFORMATION info;
        UCHAR space[sizeof(KEY_BASIC_INFORMATION) + MAX_PATH_LENGTH * sizeof(WCHAR)];
    } buffer;
    OBJECT_ATTRIBUTES attributes;
    UNICODE_STRING name;
    BOOLEAN deleted;
    ULONG size;
    HANDLE key;

    RtlInitUnicodeString(&name, path);
    InitializeObjectAttributes(&attributes, &name, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, parent, NULL);
    if (!NT_SUCCESS(ZwOpenKey(&key, KEY_ENUMERATE_SUB_KEYS | DELETE, &attributes))) return FALSE;

    /* Leave room for a final zero. */
    while (NT_SUCCESS(ZwEnumerateKey(key, 0, KeyBasicInformation, &buffer, sizeof(buffer) - sizeof(WCHAR), &size)))
    {
        buffer.info.Name[buffer.info.NameLength / sizeof(WCHAR)] = 0;
        if (!delete_key(key, buffer.info.Name)) break;
    }
    deleted = NT_SUCCESS(ZwDeleteKey(key));
    ZwClose(key);
    return deleted;
}

static BOOLEAN create_key(HANDLE parent, const WCHAR *path, ULONG options, HANDLE *key)
{
    OBJECT_ATTRIBUTES attributes;
    UNICODE_STRING name;

    RtlInitUnicodeString(&name, path);
    InitializeObjectAttributes(&attributes, &name, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, parent, NULL);
    return NT_SUCCESS(ZwCreateKey(key, KEY_ALL_ACCESS, &attributes, 0, NULL, options, NULL));
}

/*
 * When a program asks which devices of a class are present, Wine 10 and 11 also
 * delete the records of all those they remember but that are not. If a device
 * is just being set up again, this hits the records that are in use: a pad
 * never gets finished, and the driver itself is gone from the prefix for good.
 * Games ask a lot when they start.
 *
 * So Wine must never see a device that is remembered but not present. What it
 * goes by is a key for each interface, with a value that says "Linked" once the
 * device is there. Wine makes the key first and that value a bit later. This
 * replaces what is left from the last time by a new key that has the value from
 * the start. Programs don't see it before Wine adds the name of the device. And
 * the key is volatile, so nothing is left the next time the prefix starts.
 *
 * Wine only looks whether that value is 0, and writes 1. It is 2 here, so that it
 * still changes when the device is ready: Raw Input waits for a change.
 *
 * The device is given like in "ROOT#VIGEMBUS#0000#".
 */
void announce_interface(const WCHAR *class, const WCHAR *device)
{
    static const WCHAR linked[] = L"Linked";
    HANDLE class_key, key, reference, control;
    UNICODE_STRING name;
    WCHAR path[128];
    ULONG early = 2;

    _snwprintf(path, ARRAY_SIZE(path), CONTROL_SET L"\\Control\\DeviceClasses\\%ls", class);
    if (!create_key(NULL, path, REG_OPTION_NON_VOLATILE, &class_key)) return;

    _snwprintf(path, ARRAY_SIZE(path), L"##?#%ls%ls", device, class);
    delete_key(class_key, path);
    if (create_key(class_key, path, REG_OPTION_VOLATILE, &key))
    {
        if (create_key(key, L"#", REG_OPTION_VOLATILE, &reference))
        {
            if (create_key(reference, L"Control", REG_OPTION_VOLATILE, &control))
            {
                RtlInitUnicodeString(&name, linked);
                ZwSetValueKey(control, &name, 0, REG_DWORD, &early, sizeof(early));
                ZwClose(control);
            }
            ZwClose(reference);
        }
        ZwClose(key);
    }
    ZwClose(class_key);
}

/* The opposite, right before a device goes away: programs don't see it anymore,
 * but Wine can still find the key and finish its work. */
void hide_interface(const WCHAR *class, const WCHAR *device)
{
    UNICODE_STRING name;
    WCHAR path[192];
    HANDLE key;

    _snwprintf(path, ARRAY_SIZE(path), CONTROL_SET L"\\Control\\DeviceClasses\\%ls\\##?#%ls%ls", class, device, class);
    if (!create_key(NULL, path, REG_OPTION_VOLATILE, &key)) return;
    RtlInitUnicodeString(&name, L"DeviceInstance");
    ZwDeleteValueKey(key, &name);
    ZwClose(key);
}

static void name_interface(const struct pad *pad, const struct pad_interface *kind, WCHAR *device, ULONG size)
{
    ULONG length = _snwprintf(device, size, kind->device, pad->vid, pad->pid);

    _snwprintf(device + length, size - length, INSTANCE_ID_FORMAT L"#", pad->serial);
}

/* Do that for the game controllers Wine is going to make out of a pad. */
void announce_pad(const struct pad *pad)
{
    struct interface_list list;
    WCHAR device[80];
    ULONG i;

    for (i = 0; i < pad->type->interface_count; i++)
    {
        const struct pad_interface *kind = &pad->type->interfaces[i];

        /* What is left from the last time may have a name that Wine made up. */
        if (open_interfaces(&list, kind->class, FALSE))
        {
            while (next_interface(&list))
            {
                if (!is_made_of(pad, kind, list.path)) continue;
                memcpy(list.path, L"##?#", 4 * sizeof(WCHAR)); /* as it is in the registry */
                if (delete_key(list.key, list.path)) list.index--;
            }
            ZwClose(list.key);
        }

        if (wine.makes_up_names) continue; /* and there is no telling which */
        name_interface(pad, kind, device, ARRAY_SIZE(device));
        announce_interface(kind->class, device);
    }
}

/*
 * Called when the pad is ready. If Wine gave its devices other names than those
 * announced, take the announcement back: XInput stops looking for pads when it
 * comes to a device that isn't there. The version tells which Wine does that,
 * but Proton often has newer parts than its version says.
 */
void check_announcement(const struct pad *pad)
{
    WCHAR device[80], path[4 + 80 + 40];
    HANDLE key;
    ULONG i;

    for (i = 0; i < pad->type->interface_count; i++)
    {
        const struct pad_interface *kind = &pad->type->interfaces[i];

        name_interface(pad, kind, device, ARRAY_SIZE(device));
        _snwprintf(path, ARRAY_SIZE(path), L"\\??\\%ls%ls", device, kind->class);
        if (link_exists(path)) return;
    }

    wine.makes_up_names = TRUE;
    for (i = 0; i < pad->type->interface_count; i++)
    {
        const struct pad_interface *kind = &pad->type->interfaces[i];

        _snwprintf(path, ARRAY_SIZE(path), CONTROL_SET L"\\Control\\DeviceClasses\\%ls", kind->class);
        if (!create_key(NULL, path, REG_OPTION_NON_VOLATILE, &key)) continue;
        name_interface(pad, kind, device, ARRAY_SIZE(device));
        _snwprintf(path, ARRAY_SIZE(path), L"##?#%ls%ls", device, kind->class);
        delete_key(key, path);
        ZwClose(key);
    }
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
    if (!open_interfaces(&list, XINPUT_CLASS, TRUE)) return -1;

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
