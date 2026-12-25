/*
 * vigemtux: ViGEmBus's interface for Wine and Proton.
 *
 * Copyright (c) 2026, the vigemtux authors
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * How the pieces fit:
 *
 *   program with ViGEmClient  --ioctl-->  bus device   (bus.c)
 *                                             |
 *                                         one pad device per target  (pad.c)
 *                                             |        translated by xbox.c / ds4.c
 *   game  <-- XInput, Raw Input, HID <--  Wine's winexinput.sys / winehid.sys
 *
 * The driver only uses documented kernel calls that Wine's ntoskrnl.exe
 * provides. It has no Unix side, so it needs nothing outside the prefix.
 */
#ifndef DRIVER_H
#define DRIVER_H

#include <ntddk.h>
#include <hidusage.h>

#include "vigem_api.h"
#include "hid_minidriver.h"

#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
#define POOL_TAG      0x78746756 /* "Vgtx" */

#define LOG(...) DbgPrint("vigemtux: " __VA_ARGS__)

/* Missing from mingw-w64's headers. */
#ifndef STATUS_DEVICE_HARDWARE_ERROR
#define STATUS_DEVICE_HARDWARE_ERROR ((NTSTATUS)0xC0000483)
#endif
int __cdecl _snwprintf(wchar_t *buffer, size_t count, const wchar_t *format, ...);
NTSYSAPI NTSTATUS NTAPI ZwWaitForSingleObject(HANDLE handle, BOOLEAN alertable, LARGE_INTEGER *timeout);

/* Reports waiting for a reader. Both queues drop the oldest entry when full:
 * the newest one is the state that has to get through in the end. */
#define MAX_INPUT_REPORT 64
#define INPUT_QUEUE      32
#define OUTPUT_QUEUE     32

/* How long Wine may take to set a pad up. The first pad ever plugged into a
 * prefix takes a few seconds, because Wine installs its drivers for it. */
#define SETUP_TIMEOUT_MS 30000
#define SETUP_POLL_MS    5

/* A real DualShock 4 repeats its state all the time; so did ViGEmBus. */
#define DS4_REPEAT_MS    5

struct output
{
    UCHAR large_motor;
    UCHAR small_motor;
    UCHAR led_number;       /* Xbox 360 only */
    UCHAR red, green, blue; /* DualShock 4 only */
    UCHAR report[64];       /* DualShock 4 only: the report as the game sent it */
};

struct output_queue
{
    ULONG first, count;
    struct output items[OUTPUT_QUEUE];
};

struct pad;

struct pad_interface
{
    const WCHAR *device;    /* a format for vendor and product */
    const WCHAR *class;     /* the GUID, as text */
};

struct pad_type
{
    ULONG target_type;
    const WCHAR *name;
    const WCHAR *manufacturer;
    USHORT default_vid, default_pid, version;
    const WCHAR *compatible_ids;        /* MULTI_SZ */
    const struct pad_interface *interfaces; /* the pad is ready once all exist */
    ULONG interface_count;
    const UCHAR *report_descriptor;
    USHORT report_descriptor_size;
    ULONG input_size;
    BOOLEAN (*same_buttons)(const UCHAR *a, const UCHAR *b); /* of two input reports */
    void (*reset)(struct pad *pad);
    NTSTATUS (*get_feature)(struct pad *pad, HID_XFER_PACKET *packet, ULONG_PTR *size);
    /* Returns TRUE if the report was an output the client has to hear about. */
    BOOLEAN (*set_output)(struct pad *pad, const HID_XFER_PACKET *packet, struct output *output);
};

extern const struct pad_type xbox_pad_type;
extern const struct pad_type ds4_pad_type;

/* Every device extension starts with this. */
struct device
{
    BOOLEAN is_bus;
};

struct bus
{
    struct device base;
    DEVICE_OBJECT *self;
    DEVICE_OBJECT *pdo;
    DEVICE_OBJECT *lower;
    UNICODE_STRING link;
    HANDLE thread;
    KEVENT wake;

    /* Protects everything below, and everything in struct pad that changes.
     * Never call out with it held: not to complete a request, not to PnP. */
    KSPIN_LOCK lock;
    BOOLEAN stopping;
    BOOLEAN changed;        /* Wine has to be told about new or unplugged pads */
    LIST_ENTRY pads;
    LIST_ENTRY awaits;      /* IOCTL_DS4_AWAIT_OUTPUT_AVAILABLE: for any pad of the same client */
};

/*
 * Life of a pad:
 *
 *   plugged    in bus->pads, Wine doesn't know about it yet
 *   reported   handed to Wine in a list of child devices
 *   settled    Wine has finished building the devices on top of it (or gave up)
 *   unplugged  its client let go of it; it goes away once it is settled
 *
 * Waiting for "settled" before taking a pad away is not a nicety. Wine keeps
 * plain pointers to devices it still has to look at, so removing a pad in the
 * middle of its setup would leave Wine using freed memory.
 */
struct pad
{
    struct device base;
    struct bus *bus;
    DEVICE_OBJECT *device;
    const struct pad_type *type;
    ULONG serial;
    USHORT vid, pid;

    LIST_ENTRY entry;
    FILE_OBJECT *owner;     /* the client handle that plugged it, NULL once unplugged */
    HANDLE owner_process;
    BOOLEAN prepared, reported, settled, ready, unplugged, removed;
    ULONG setup_ms;
    ULONG checked;          /* the round in which the bus thread last looked at it */

    LIST_ENTRY waits;       /* IOCTL_VIGEM_WAIT_DEVICE_READY */
    LIST_ENTRY notifications;
    LIST_ENTRY reads;       /* IOCTL_HID_READ_REPORT */

    UCHAR report[MAX_INPUT_REPORT]; /* the latest one */
    ULONG input_first, input_count;
    UCHAR input[INPUT_QUEUE][MAX_INPUT_REPORT];

    struct output last_output;
    struct output_queue outputs;    /* for the notification requests */
    struct output_queue raw_outputs; /* for the await requests */
};

/*
 * Requests that stay pending sit in one of the lists above. Taking one out
 * under the lock and completing it after releasing the lock are separate steps:
 * finished requests are collected in a local "done" list in between.
 */

/* irp.c */
NTSTATUS complete(IRP *irp, NTSTATUS status, ULONG_PTR information);
BOOLEAN irp_queue(LIST_ENTRY *list, IRP *irp);
IRP *irp_take(LIST_ENTRY *list, FILE_OBJECT *file);
void irp_done(LIST_ENTRY *done, IRP *irp, NTSTATUS status, ULONG_PTR information);
void irp_take_all(LIST_ENTRY *list, FILE_OBJECT *file, LIST_ENTRY *done, NTSTATUS status);
void irp_complete_all(LIST_ENTRY *done);

/* bus.c */
NTSTATUS bus_create(DRIVER_OBJECT *driver, DEVICE_OBJECT *pdo);
NTSTATUS bus_pnp(struct bus *bus, IRP *irp);
void bus_ioctl(struct bus *bus, IRP *irp);
void bus_close(struct bus *bus, FILE_OBJECT *file);
void bus_changed(struct bus *bus);

/* pad.c. The lock must be held for those with a "done" list. */
NTSTATUS pad_create(struct bus *bus, const struct vigem_plugin *plugin, FILE_OBJECT *owner, struct pad **ret);
void pad_input(struct pad *pad, const UCHAR *report);
void pad_output(struct pad *pad, const struct output *output);
void pad_deliver(struct pad *pad, LIST_ENTRY *done);
void pad_repeat_input(struct pad *pad, LIST_ENTRY *done);
NTSTATUS pad_pnp(struct pad *pad, IRP *irp);
NTSTATUS pad_internal_ioctl(struct pad *pad, IRP *irp);

/* xbox.c, ds4.c */
void xbox_translate(const struct xusb_report *report, UCHAR *out);

/* wine.c */
extern struct wine
{
    BOOLEAN old_gamepad_layout; /* from before Wine 10.13 */
    BOOLEAN numbers_steam_pads; /* Proton's special treatment of Steam's own virtual pads */
    BOOLEAN makes_up_names; /* for HID devices, instead of using that of the device below; after 11.0 */
} wine;
void wine_init(void);

/* slot.c */
#define HID_CLASS L"{4d1e55b2-f16f-11cf-88cb-001111000030}"
#define XINPUT_CLASS L"{6c53d5fd-6480-440f-b618-476750c5e1a6}" /* Wine's own */
#define VIGEM_CLASS L"{96e42b22-f5e9-42f8-b043-ed0f932f014f}" /* VIGEM_INTERFACE_GUID */
#define BUS_DEVICE L"ROOT#VIGEMBUS#0000#" /* the only one setup makes */
#define INSTANCE_ID_FORMAT L"VIGEM&%02u"
BOOLEAN pad_interfaces_exist(const struct pad *pad);
void announce_interface(const WCHAR *class, const WCHAR *device);
void hide_interface(const WCHAR *class, const WCHAR *device);
void announce_pad(const struct pad *pad);
void check_announcement(const struct pad *pad);
LONG xinput_slot(const struct pad *pad); /* -1 if it has none */

#endif
