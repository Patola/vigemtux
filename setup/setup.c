/*
 * vigemtux-setup.exe: puts the driver into the prefix it runs in, and takes it
 * out again. The vigemtux script starts it with the right Proton and does the
 * checks that need a look from the outside.
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winioctl.h>
#include <setupapi.h>
#include <newdev.h>
#include <cfgmgr32.h>
#include <xinput.h>
#include <stdio.h>
#include <wchar.h>

#include "../driver/vigem_api.h"

#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))

static const WCHAR hardware_id[] = L"Nefarius\\ViGEmBus\\Gen1\0"; /* MULTI_SZ */
static const WCHAR device_id[] = L"ROOT\\VIGEMBUS\\0000";
static const WCHAR service_name[] = L"ViGEmBus";
static const char marker[] = "vigemtux";
static const GUID system_class = {0x4d36e97d,0xe325,0x11ce,{0xbf,0xc1,0x08,0x00,0x2b,0xe1,0x03,0x18}};
static const GUID vigem_interface = VIGEM_INTERFACE_GUID;

/* The serial number of the pad the self-test plugs in. */
#define TEST_SERIAL 65000

static int failed(const char *what)
{
    printf("error: %s failed (Windows error %lu)\n", what, GetLastError());
    return 1;
}

/* ---- whose driver is it? ---- */

static BOOL file_has_marker(const WCHAR *path, BOOL *exists)
{
    BOOL found = FALSE;
    DWORD size, read, i;
    HANDLE file;
    char *data;

    file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
    *exists = file != INVALID_HANDLE_VALUE;
    if (!*exists) return FALSE;

    size = GetFileSize(file, NULL);
    if (size != INVALID_FILE_SIZE && (data = malloc(size)))
    {
        if (ReadFile(file, data, size, &read, NULL))
            for (i = 0; !found && i + sizeof(marker) - 1 <= read; i++)
                found = !memcmp(data + i, marker, sizeof(marker) - 1);
        free(data);
    }
    CloseHandle(file);
    return found;
}

static void driver_path(WCHAR *path)
{
    GetSystemDirectoryW(path, MAX_PATH);
    wcscat(path, L"\\drivers\\ViGEmBus.sys");
}

static BOOL service_exists(BOOL *ours)
{
    WCHAR name[256] = L"";
    DWORD size = sizeof(name);

    *ours = FALSE;
    if (RegGetValueW(HKEY_LOCAL_MACHINE, L"System\\CurrentControlSet\\Services\\ViGEmBus", L"ImagePath",
                     RRF_RT_ANY, NULL, NULL, NULL)) return FALSE;
    if (!RegGetValueW(HKEY_LOCAL_MACHINE, L"System\\CurrentControlSet\\Services\\ViGEmBus", L"DisplayName",
                      RRF_RT_REG_SZ, NULL, name, &size)) *ours = wcsstr(name, L"vigemtux") != NULL;
    return TRUE;
}

/* Calls back for each bus device, plugged in or not. Returns their number, or
 * something negative if the callback said no to one of them. */
static int for_each_bus(BOOL (*callback)(HDEVINFO set, SP_DEVINFO_DATA *device))
{
    SP_DEVINFO_DATA device = { sizeof(device) };
    int count = 0;
    WCHAR ids[512];
    HDEVINFO set;
    DWORD i;

    set = SetupDiGetClassDevsW(NULL, L"ROOT", NULL, DIGCF_ALLCLASSES);
    if (set == INVALID_HANDLE_VALUE) return 0;
    for (i = 0; SetupDiEnumDeviceInfo(set, i, &device); i++)
    {
        memset(ids, 0, sizeof(ids));
        if (!SetupDiGetDeviceRegistryPropertyW(set, &device, SPDRP_HARDWAREID, NULL, (BYTE *)ids,
                                               sizeof(ids) - 2 * sizeof(WCHAR), NULL)) continue;
        if (wcsicmp(ids, hardware_id)) continue;
        count++;
        if (callback && !callback(set, &device)) count = -1000;
    }
    SetupDiDestroyDeviceInfoList(set);
    return count;
}

static BOOL is_our_device(HDEVINFO set, SP_DEVINFO_DATA *device)
{
    WCHAR id[MAX_PATH];

    return SetupDiGetDeviceInstanceIdW(set, device, id, ARRAY_SIZE(id), NULL) && !wcsicmp(id, device_id);
}

enum state { NOTHING, OURS, FOREIGN, LEFTOVERS };

static enum state get_state(void)
{
    BOOL file, file_ours, service, service_ours;
    WCHAR path[MAX_PATH];
    int devices = for_each_bus(is_our_device);

    driver_path(path);
    file_ours = file_has_marker(path, &file);
    service = service_exists(&service_ours);

    if ((file && !file_ours) || (service && !service_ours) || devices < 0) return FOREIGN;
    if (file && service && devices) return OURS;
    return file || service || devices ? LEFTOVERS : NOTHING;
}

static int refuse_foreign(void)
{
    printf("error: this prefix has another ViGEmBus driver, not vigemtux. Nothing was changed.\n");
    return 2;
}

/* ---- self-test ---- */

static HANDLE open_bus(void)
{
    char buffer[1024];
    SP_DEVICE_INTERFACE_DETAIL_DATA_W *detail = (SP_DEVICE_INTERFACE_DETAIL_DATA_W *)buffer;
    SP_DEVICE_INTERFACE_DATA iface = { sizeof(iface) };
    HANDLE bus = INVALID_HANDLE_VALUE;
    HDEVINFO set;

    set = SetupDiGetClassDevsW(&vigem_interface, NULL, NULL, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (set == INVALID_HANDLE_VALUE) return set;
    detail->cbSize = sizeof(*detail);
    if (SetupDiEnumDeviceInterfaces(set, NULL, &vigem_interface, 0, &iface) &&
        SetupDiGetDeviceInterfaceDetailW(set, &iface, detail, sizeof(buffer), NULL, NULL))
        bus = CreateFileW(detail->DevicePath, GENERIC_READ | GENERIC_WRITE,
                          FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    SetupDiDestroyDeviceInfoList(set);
    return bus;
}

static BOOL request(HANDLE bus, DWORD code, void *data, DWORD size)
{
    DWORD returned;

    return DeviceIoControl(bus, code, data, size, data, size, &returned, NULL);
}

static BOOL xinput_sees(const struct xusb_report *report)
{
    DWORD (WINAPI *get_state)(DWORD, XINPUT_STATE *);
    HMODULE xinput = LoadLibraryW(L"xinput1_4.dll");
    XINPUT_STATE state;
    int tries;
    DWORD i;

    if (!xinput || !(get_state = (void *)GetProcAddress(xinput, "XInputGetState"))) return FALSE;
    for (tries = 0; tries < 100; tries++)
    {
        for (i = 0; i < XUSER_MAX_COUNT; i++)
            if (!get_state(i, &state) && state.Gamepad.wButtons == report->buttons &&
                abs(state.Gamepad.sThumbLX - report->lx) <= 1 && abs(state.Gamepad.sThumbLY - report->ly) <= 1) return TRUE;
        Sleep(50);
    }
    return FALSE;
}

static int self_test(void)
{
    struct vigem_check_version version = { sizeof(version), VIGEM_COMMON_VERSION };
    struct vigem_plugin plugin = { { sizeof(plugin), TEST_SERIAL }, VIGEM_TARGET_XBOX360, 0, 0 };
    struct vigem_header header = { sizeof(header), TEST_SERIAL };
    struct xusb_submit submit = { { sizeof(submit), TEST_SERIAL }, { .buttons = XUSB_Y, .lx = 12345, .ly = 23456 } };
    BOOL ready = FALSE, seen = FALSE;
    HANDLE bus;
    int tries;

    for (tries = 0; (bus = open_bus()) == INVALID_HANDLE_VALUE && tries < 50; tries++) Sleep(100);
    if (bus == INVALID_HANDLE_VALUE)
    {
        printf("self-test: FAILED, programs can't find the driver\n");
        return 1;
    }
    if (!request(bus, IOCTL_VIGEM_CHECK_VERSION, &version, sizeof(version))) return failed("self-test: version check");

    /* The first pad in a prefix makes Wine install its own controller drivers. */
    for (tries = 0; tries < 2 && !ready; tries++)
    {
        if (!request(bus, IOCTL_VIGEM_PLUGIN_TARGET, &plugin, sizeof(plugin))) return failed("self-test: plugging in a pad");
        if (!(ready = request(bus, IOCTL_VIGEM_WAIT_DEVICE_READY, &header, sizeof(header))))
            request(bus, IOCTL_VIGEM_UNPLUG_TARGET, &header, sizeof(header));
    }
    if (ready && request(bus, IOCTL_XUSB_SUBMIT_REPORT, &submit, sizeof(submit))) seen = xinput_sees(&submit.report);
    request(bus, IOCTL_VIGEM_UNPLUG_TARGET, &header, sizeof(header));
    CloseHandle(bus);

    if (!ready) printf("self-test: FAILED, Wine doesn't set up a pad\n");
    else if (!seen) printf("self-test: FAILED, XInput doesn't see the pad, or not its right state\n");
    else printf("self-test: passed, XInput sees a virtual pad and its stick\n");
    return !seen;
}

/* ---- uninstall ---- */

static BOOL remove_device(HDEVINFO set, SP_DEVINFO_DATA *device)
{
    return SetupDiCallClassInstaller(DIF_REMOVE, set, device);
}

/* Windows and Wine remember every device they ever saw, and in a second place
 * every interface of it that programs could open. This removes the interfaces
 * that have a certain text, in capitals, in their name. */
static int forget_interfaces(const WCHAR *text)
{
    static const WCHAR classes_path[] = L"System\\CurrentControlSet\\Control\\DeviceClasses";
    WCHAR class_name[64], name[300];
    HKEY classes, class;
    DWORD i, j, size;
    LSTATUS status;
    int errors = 0;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, classes_path, 0, KEY_ALL_ACCESS, &classes)) return failed("opening DeviceClasses");
    for (i = 0; size = ARRAY_SIZE(class_name), !RegEnumKeyExW(classes, i, class_name, &size, NULL, NULL, NULL, NULL); i++)
    {
        if (RegOpenKeyExW(classes, class_name, 0, KEY_ALL_ACCESS, &class)) continue;
        for (j = 0; size = ARRAY_SIZE(name), !RegEnumKeyExW(class, j, name, &size, NULL, NULL, NULL, NULL);)
        {
            wcsupr(name);
            if (!wcsstr(name, text)) j++;
            else if ((status = RegDeleteTreeW(class, name)))
            {
                SetLastError(status);
                errors += failed("removing the interface of a pad");
                j++;
            }
        }
        RegCloseKey(class);
    }
    RegCloseKey(classes);
    return errors;
}

/* The names of our pads, and of the devices Wine puts right on top of them. */
static BOOL is_pad_name(const WCHAR *id)
{
    const WCHAR *instance = wcsrchr(id, '\\');
    WCHAR upper[MAX_PATH];

    if (!instance || wcslen(instance) >= ARRAY_SIZE(upper)) return FALSE;
    wcsupr(wcscpy(upper, instance));
    return !wcsncmp(upper, L"\\VIGEM&", 7) || wcsstr(upper, L"&VIGEM&");
}

/* Newer versions of Wine give the topmost devices, those that games open, names
 * of their own. But they note down what each one sits on. */
static BOOL sits_on_pad(HDEVINFO set, SP_DEVINFO_DATA *device)
{
    static const DEVPROPKEY parent_key = {{0x4340a6c5,0x93fa,0x4706,{0x97,0x2c,0x7b,0x64,0x80,0x08,0xa5,0xa7}},8};
    WCHAR parent[MAX_PATH] = L"";
    DEVPROPTYPE type;

    return SetupDiGetDevicePropertyW(set, device, &parent_key, &type, (BYTE *)parent, sizeof(parent) - sizeof(WCHAR),
                                     NULL, 0) && type == DEVPROP_TYPE_STRING && is_pad_name(parent);
}

static int forget_pads(void)
{
    WCHAR id[MAX_PATH], text[MAX_PATH + 2], *p;
    SP_DEVINFO_DATA device = { sizeof(device) };
    int count = 0, errors = 0;
    HDEVINFO set;
    DWORD i;

    set = SetupDiGetClassDevsW(NULL, NULL, NULL, DIGCF_ALLCLASSES);
    if (set == INVALID_HANDLE_VALUE) return failed("listing devices");
    for (i = 0; SetupDiEnumDeviceInfo(set, i, &device); i++)
    {
        if (!SetupDiGetDeviceInstanceIdW(set, &device, id, ARRAY_SIZE(id), NULL)) continue;
        if (!is_pad_name(id) && !sits_on_pad(set, &device)) continue;

        swprintf(text, ARRAY_SIZE(text), L"#%ls#", id);
        for (p = wcsupr(text); *p; p++) if (*p == '\\') *p = '#';
        errors += forget_interfaces(text);

        if (remove_device(set, &device)) count++;
        else
        {
            printf("error: can't remove the record of %ls (Windows error %lu)\n", id, GetLastError());
            errors++;
        }
    }
    SetupDiDestroyDeviceInfoList(set);
    printf("%d records of virtual pads removed\n", count);
    return errors;
}

/* What programs find the bus by. */
static int forget_bus_interface(void)
{
    static const WCHAR path[] = L"System\\CurrentControlSet\\Control\\DeviceClasses\\{96E42B22-F5E9-42F8-B043-ED0F932F014F}";
    LSTATUS status = RegDeleteTreeW(HKEY_LOCAL_MACHINE, path);

    if (!status || status == ERROR_FILE_NOT_FOUND) return 0;
    SetLastError(status);
    return failed("removing the driver's interface");
}

static int delete_service(void)
{
    SC_HANDLE manager, service;
    SERVICE_STATUS status;
    int result = 0;

    if (!(manager = OpenSCManagerW(NULL, NULL, SC_MANAGER_ALL_ACCESS))) return failed("opening the service manager");
    if ((service = OpenServiceW(manager, service_name, SERVICE_ALL_ACCESS)))
    {
        ControlService(service, SERVICE_CONTROL_STOP, &status);
        if (!DeleteService(service)) result = failed("deleting the service");
        CloseServiceHandle(service);
    }
    else if (GetLastError() != ERROR_SERVICE_DOES_NOT_EXIST) result = failed("opening the service");
    CloseServiceHandle(manager);
    return result;
}

static int delete_file(const WCHAR *directory, const WCHAR *name)
{
    WCHAR path[MAX_PATH];

    swprintf(path, ARRAY_SIZE(path), L"%ls\\%ls", directory, name);
    if (DeleteFileW(path) || GetLastError() == ERROR_FILE_NOT_FOUND || GetLastError() == ERROR_PATH_NOT_FOUND) return 0;
    printf("error: can't delete %ls (Windows error %lu)\n", path, GetLastError());
    return 1;
}

/* The driver itself, and the copies Wine makes of what it installs. */
static int delete_files(void)
{
    WCHAR directory[MAX_PATH], store[MAX_PATH], path[MAX_PATH];
    WIN32_FIND_DATAW found;
    int errors = 0;
    BOOL exists;
    HANDLE find;

    GetWindowsDirectoryW(directory, ARRAY_SIZE(directory));
    wcscat(directory, L"\\inf");
    swprintf(path, ARRAY_SIZE(path), L"%ls\\ViGEmBus.inf", directory);
    if (file_has_marker(path, &exists))
        errors += delete_file(directory, L"ViGEmBus.inf") + delete_file(directory, L"ViGEmBus.pnf");

    GetSystemDirectoryW(directory, ARRAY_SIZE(directory));
    wcscat(directory, L"\\drivers");
    errors += delete_file(directory, L"ViGEmBus.sys");

    GetSystemDirectoryW(store, ARRAY_SIZE(store));
    wcscat(store, L"\\driverstore\\filerepository");
    swprintf(path, ARRAY_SIZE(path), L"%ls\\ViGEmBus.inf_*", store);
    if ((find = FindFirstFileW(path, &found)) == INVALID_HANDLE_VALUE) return errors;
    do
    {
        swprintf(directory, ARRAY_SIZE(directory), L"%ls\\%ls", store, found.cFileName);
        swprintf(path, ARRAY_SIZE(path), L"%ls\\ViGEmBus.inf", directory);
        if (!file_has_marker(path, &exists) && exists) continue;
        errors += delete_file(directory, L"ViGEmBus.sys") + delete_file(directory, L"ViGEmBus.inf");
        if (!RemoveDirectoryW(directory)) errors += failed("removing the driver's folder");
    }
    while (FindNextFileW(find, &found));
    FindClose(find);
    return errors;
}

static int uninstall(void)
{
    enum state state = get_state();
    int errors = 0;

    if (state == FOREIGN) return refuse_foreign();
    if (state == NOTHING) printf("the driver was not installed\n");

    if (for_each_bus(remove_device) < 0) errors += failed("removing the bus device");
    errors += forget_pads();
    errors += forget_interfaces(L"#VIGEM&"); /* in case one outlived its device */
    errors += forget_bus_interface();
    errors += delete_service();
    errors += delete_files();

    if (!errors) printf("driver removed\n");
    return errors ? 1 : 0;
}

/* ---- install ---- */

static int install(void)
{
    WCHAR inf[MAX_PATH], *name;
    enum state state = get_state();
    BOOL reboot = FALSE;

    if (state == FOREIGN) return refuse_foreign();
    /* Wine doesn't replace the file of a driver that is there already. */
    if (state != NOTHING && uninstall()) return 1;

    if (!GetModuleFileNameW(NULL, inf, ARRAY_SIZE(inf)) || !(name = wcsrchr(inf, '\\')) ||
        name - inf + 14 > (int)ARRAY_SIZE(inf)) return failed("finding the driver files");
    wcscpy(name + 1, L"ViGEmBus.inf");
    if (GetFileAttributesW(inf) == INVALID_FILE_ATTRIBUTES) return failed("finding ViGEmBus.inf");

    if (!for_each_bus(NULL))
    {
        SP_DEVINFO_DATA device = { sizeof(device) };
        HDEVINFO set = SetupDiCreateDeviceInfoList(NULL, NULL);

        if (set == INVALID_HANDLE_VALUE) return failed("creating a device list");
        if (!SetupDiCreateDeviceInfoW(set, device_id, &system_class, NULL, NULL, 0, &device) ||
            !SetupDiSetDeviceRegistryPropertyW(set, &device, SPDRP_HARDWAREID, (const BYTE *)hardware_id,
                                               sizeof(hardware_id)) ||
            !SetupDiCallClassInstaller(DIF_REGISTERDEVICE, set, &device))
        {
            SetupDiDestroyDeviceInfoList(set);
            return failed("creating the bus device");
        }
        SetupDiDestroyDeviceInfoList(set);
    }

    if (!UpdateDriverForPlugAndPlayDevicesW(NULL, hardware_id, inf, INSTALLFLAG_FORCE, &reboot))
        return failed("installing the driver");
    if (get_state() != OURS)
    {
        printf("error: Wine said the driver was installed, but parts of it are missing\n");
        return 1;
    }
    printf("driver installed\n");
    return 0;
}

int main(int argc, char **argv)
{
    setvbuf(stdout, NULL, _IONBF, 0);
    if (argc == 2 && !strcmp(argv[1], "install")) return install();
    if (argc == 2 && !strcmp(argv[1], "uninstall")) return uninstall();
    if (argc == 2 && !strcmp(argv[1], "test")) return self_test();
    printf("usage: vigemtux-setup.exe install | uninstall | test\n");
    return 1;
}
