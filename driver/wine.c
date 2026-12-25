/*
 * Finding out what this Wine expects of a gamepad. It all depends on its xinput,
 * the DLL through which games read an Xbox pad.
 *
 * The version alone doesn't tell. GE-Proton10, for one, calls itself Wine 10.0
 * but has newer parts. So look into the DLL for texts that only come with the
 * feature in question.
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include "driver.h"

struct wine wine;

/* Not in the headers. In Wine, class 1000 starts with the version, "11.0". */
#define SystemWineVersionInformation 1000
NTSYSAPI NTSTATUS NTAPI ZwQuerySystemInformation(ULONG class, void *buffer, ULONG size, ULONG *needed);

static char *read_xinput(ULONG *size)
{
    UNICODE_STRING path = RTL_CONSTANT_STRING(L"\\??\\C:\\windows\\system32\\xinput1_4.dll");
    FILE_STANDARD_INFORMATION info;
    OBJECT_ATTRIBUTES attributes;
    IO_STATUS_BLOCK io;
    char *data = NULL;
    HANDLE file;

    *size = 0;
    InitializeObjectAttributes(&attributes, &path, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    if (!NT_SUCCESS(ZwOpenFile(&file, GENERIC_READ | SYNCHRONIZE, &attributes, &io, FILE_SHARE_READ,
                               FILE_SYNCHRONOUS_IO_NONALERT | FILE_NON_DIRECTORY_FILE))) return NULL;

    if (NT_SUCCESS(ZwQueryInformationFile(file, &io, &info, sizeof(info), FileStandardInformation)) &&
        info.EndOfFile.QuadPart > 0 && info.EndOfFile.QuadPart < 0x1000000 &&
        (data = ExAllocatePoolWithTag(PagedPool, info.EndOfFile.LowPart, POOL_TAG)) &&
        NT_SUCCESS(ZwReadFile(file, NULL, NULL, NULL, &io, data, info.EndOfFile.LowPart, NULL, NULL)))
        *size = io.Information;
    ZwClose(file);
    return data;
}

static BOOLEAN contains(const char *data, ULONG size, const void *text, ULONG length)
{
    ULONG i;

    for (i = 0; i + length <= size; i++)
        if (data[i] == *(const char *)text && !memcmp(data + i, text, length)) return TRUE;
    return FALSE;
}

void wine_init(void)
{
    static const WCHAR steam_pad[] = L"VID_28DE&PID_11FF&XI_";
    static const char new_guide_button[] = "HID_USAGE_PAGE_VENDOR_DEFINED_BEGIN";
    char version[256] = "", *xinput;
    int major = 0, minor = 0;
    const char *p;
    ULONG size;

    /* Asking ntdll.dll directly isn't possible: Wine doesn't take a file that
     * imports it for a driver. */
    ZwQuerySystemInformation(SystemWineVersionInformation, version, sizeof(version) - 1, NULL);
    for (p = version; *p >= '0' && *p <= '9'; p++) major = major * 10 + *p - '0';
    if (*p == '.') for (p++; *p >= '0' && *p <= '9'; p++) minor = minor * 10 + *p - '0';
    /* It still helps if somebody built Wine without messages. */
    wine.old_gamepad_layout = p != version && (major < 10 || (major == 10 && minor < 13));
    wine.makes_up_names = major > 11 || (major == 11 && minor > 0);

    if ((xinput = read_xinput(&size)))
    {
        if (contains(xinput, size, new_guide_button, sizeof(new_guide_button) - 1)) wine.old_gamepad_layout = FALSE;
        wine.numbers_steam_pads = contains(xinput, size, steam_pad, sizeof(steam_pad) - sizeof(WCHAR));
        ExFreePoolWithTag(xinput, POOL_TAG);
    }
    LOG("Wine %s, %s gamepad layout%s\n", version, wine.old_gamepad_layout ? "old" : "new",
        wine.numbers_steam_pads ? ", Proton" : "");
}
