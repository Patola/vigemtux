/*
 * The bus device: what programs open to plug pads in and to move their sticks.
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include "driver.h"

static const GUID vigem_interface_guid = VIGEM_INTERFACE_GUID;

static struct pad *next_pad(struct bus *bus, struct pad *pad)
{
    LIST_ENTRY *entry = pad ? pad->entry.Flink : bus->pads.Flink;

    return entry == &bus->pads ? NULL : CONTAINING_RECORD(entry, struct pad, entry);
}

/* A pad that somebody still holds on to, by its serial number. */
static struct pad *find_pad(struct bus *bus, ULONG serial)
{
    struct pad *pad = NULL;

    while ((pad = next_pad(bus, pad)))
        if (pad->serial == serial && !pad->unplugged) return pad;
    return NULL;
}

/* A pad can only be shown to Wine once the last one of that name is gone. */
static BOOLEAN name_is_taken(struct bus *bus, const struct pad *pad)
{
    struct pad *other = NULL;

    while ((other = next_pad(bus, other)))
        if (other != pad && other->serial == pad->serial && other->reported) return TRUE;
    return FALSE;
}

/* ---- the thread that watches over pads ---- */

/* Get the new pads ready to be shown to Wine. */
static void prepare_pads(struct bus *bus)
{
    struct pad *pad;
    KIRQL irql;

    KeAcquireSpinLock(&bus->lock, &irql);
    for (;;)
    {
        for (pad = next_pad(bus, NULL); pad; pad = next_pad(bus, pad))
            if (!pad->prepared && !name_is_taken(bus, pad)) break;
        if (!pad) break;

        ObReferenceObject(pad->device);
        KeReleaseSpinLock(&bus->lock, irql);
        announce_pad(pad);
        KeAcquireSpinLock(&bus->lock, &irql);
        pad->prepared = TRUE;
        ObDereferenceObject(pad->device);
    }
    KeReleaseSpinLock(&bus->lock, irql);
}

/*
 * Have the thread tell Wine to look at the list of pads again. The lock must be
 * held.
 *
 * Nothing else may tell Wine directly. Depending on the version, Wine leaves
 * the work to a thread of its own, or does all of it, down to loading drivers,
 * before IoInvalidateDeviceRelations() returns. In the second case two calls at
 * the same time, or one from inside pad_pnp(), corrupt Wine's list of devices.
 */
void bus_changed(struct bus *bus)
{
    bus->changed = TRUE;
    KeSetEvent(&bus->wake, IO_NO_INCREMENT, FALSE);
}

static void setup_finished(struct pad *pad, NTSTATUS status, LONG slot, LIST_ENTRY *done)
{
    irp_take_all(&pad->waits, NULL, done, status);
    if (!NT_SUCCESS(status) || pad->unplugged) return;

    pad->ready = TRUE;
    if (slot >= 0)
    {
        /* On Windows the player number arrives this way: the driver on top
         * lights the matching quarter of the ring around the guide button. */
        struct output output = pad->last_output;

        output.led_number = slot;
        pad_output(pad, &output);
        pad_deliver(pad, done);
    }
}

/* One look at a pad that Wine is still busy with. The lock is held on entry and
 * exit, but not in between, because asking Wine takes a while. */
static void check_setup(struct bus *bus, struct pad *pad, ULONG elapsed, KIRQL *irql, LIST_ENTRY *done)
{
    BOOLEAN exist = FALSE;
    LONG slot = -1;

    ObReferenceObject(pad->device);
    pad->setup_ms += elapsed;
    if (pad->reported)
    {
        KeReleaseSpinLock(&bus->lock, *irql);
        if ((exist = pad_interfaces_exist(pad)))
        {
            check_announcement(pad);
            slot = xinput_slot(pad);
        }
        KeAcquireSpinLock(&bus->lock, irql);
    }

    if (exist)
    {
        if (slot >= 0) LOG("pad %u is ready, player %d\n", pad->serial, (int)slot + 1);
        else LOG("pad %u is ready\n", pad->serial);
        pad->settled = TRUE;
        setup_finished(pad, STATUS_SUCCESS, slot, done);
    }
    else if (pad->setup_ms >= SETUP_TIMEOUT_MS)
    {
        LOG("pad %u: Wine set up no game controller for it\n", pad->serial);
        pad->settled = pad->reported;
        pad->setup_ms = 0;
        setup_finished(pad, STATUS_DEVICE_HARDWARE_ERROR, -1, done);
    }
    if (pad->settled && pad->unplugged) bus_changed(bus);
    ObDereferenceObject(pad->device); /* may have been the last thing to keep it */
}

static void NTAPI bus_thread(void *context)
{
    struct bus *bus = context;
    LARGE_INTEGER interval = { .QuadPart = -SETUP_POLL_MS * 10000 };
    BOOLEAN busy = FALSE, changed;
    ULONG round = 0, elapsed;
    struct pad *pad;
    LIST_ENTRY done;
    KIRQL irql;

    C_ASSERT(SETUP_POLL_MS == DS4_REPEAT_MS);

    for (;;)
    {
        elapsed = 0;
        if (KeWaitForSingleObject(&bus->wake, Executive, KernelMode, FALSE,
                                  busy ? &interval : NULL) == STATUS_TIMEOUT)
            elapsed = SETUP_POLL_MS;

        KeAcquireSpinLock(&bus->lock, &irql);
        if (bus->stopping) break;
        changed = bus->changed;
        bus->changed = FALSE;
        KeReleaseSpinLock(&bus->lock, irql);

        if (changed)
        {
            prepare_pads(bus);
            IoInvalidateDeviceRelations(bus->pdo, BusRelations);
        }

        InitializeListHead(&done);
        busy = FALSE;
        round++;

        KeAcquireSpinLock(&bus->lock, &irql);

        /* check_setup() lets go of the lock, and then the list may change, so
         * start over after each pad and skip those already seen. */
        while (!bus->stopping)
        {
            for (pad = next_pad(bus, NULL); pad && pad->checked == round; pad = next_pad(bus, pad)) {}
            if (!pad) break;
            pad->checked = round;

            if (!pad->settled) check_setup(bus, pad, elapsed, &irql, &done);
            else if (pad->type == &ds4_pad_type && pad->ready && elapsed) pad_repeat_input(pad, &done);
        }

        for (pad = next_pad(bus, NULL); pad; pad = next_pad(bus, pad))
            if (!pad->settled || (pad->type == &ds4_pad_type && pad->ready)) busy = TRUE;
        KeReleaseSpinLock(&bus->lock, irql);

        irp_complete_all(&done);
    }

    KeReleaseSpinLock(&bus->lock, irql);
    PsTerminateSystemThread(STATUS_SUCCESS);
}

/* ---- plugging and unplugging ---- */

/* A pad Wine never heard of just gets deleted, by the caller, without the lock.
 * Otherwise Wine is told, and pad_pnp() deletes it when Wine lets go. */
static void unplug(struct pad *pad, LIST_ENTRY *done, LIST_ENTRY *deleted)
{
    LOG("pad %u unplugged\n", pad->serial);
    pad->unplugged = TRUE;
    pad->ready = FALSE;
    pad->owner = NULL;
    irp_take_all(&pad->waits, NULL, done, STATUS_CANCELLED);
    irp_take_all(&pad->notifications, NULL, done, STATUS_CANCELLED);

    if (!pad->reported)
    {
        RemoveEntryList(&pad->entry);
        InsertTailList(deleted, &pad->entry);
    }
    else if (pad->settled) bus_changed(pad->bus);
}

static void delete_pads(LIST_ENTRY *deleted)
{
    while (!IsListEmpty(deleted))
    {
        struct pad *pad = CONTAINING_RECORD(RemoveHeadList(deleted), struct pad, entry);

        InitializeListHead(&pad->entry);
        IoDeleteDevice(pad->device);
    }
}

/* Unplug one pad of a client, or all of them if the serial number is 0. */
static void unplug_pads(struct bus *bus, FILE_OBJECT *owner, ULONG serial, BOOLEAN closing)
{
    LIST_ENTRY done, deleted;
    struct pad *pad, *next;
    KIRQL irql;

    InitializeListHead(&done);
    InitializeListHead(&deleted);

    KeAcquireSpinLock(&bus->lock, &irql);
    for (pad = next_pad(bus, NULL); pad; pad = next)
    {
        next = next_pad(bus, pad);
        if (closing)
        {
            irp_take_all(&pad->waits, owner, &done, STATUS_CANCELLED);
            irp_take_all(&pad->notifications, owner, &done, STATUS_CANCELLED);
        }
        if (pad->owner == owner && (!serial || pad->serial == serial))
            unplug(pad, &done, &deleted);
    }
    if (closing) irp_take_all(&bus->awaits, owner, &done, STATUS_CANCELLED);
    KeReleaseSpinLock(&bus->lock, irql);

    irp_complete_all(&done);
    delete_pads(&deleted);
}

/* A program closed its handle, or ended without doing so: Wine cleans up after
 * it. Its pads go with it, as with ViGEmBus. */
void bus_close(struct bus *bus, FILE_OBJECT *file)
{
    unplug_pads(bus, file, 0, TRUE);
}

static NTSTATUS plug_in(struct bus *bus, const struct vigem_plugin *plugin, FILE_OBJECT *owner)
{
    NTSTATUS status = STATUS_SUCCESS;
    struct pad *pad;
    KIRQL irql;

    if (!plugin->header.serial) return STATUS_INVALID_PARAMETER;
    if (!NT_SUCCESS(status = pad_create(bus, plugin, owner, &pad))) return status;

    KeAcquireSpinLock(&bus->lock, &irql);
    if (bus->stopping) status = STATUS_DELETE_PENDING;
    else if (find_pad(bus, plugin->header.serial)) status = STATUS_INVALID_PARAMETER;
    else
    {
        InsertTailList(&bus->pads, &pad->entry);
        bus_changed(bus);
    }
    KeReleaseSpinLock(&bus->lock, irql);

    if (!NT_SUCCESS(status))
    {
        IoDeleteDevice(pad->device);
        return status;
    }
    LOG("pad %u plugged in\n", plugin->header.serial);
    return STATUS_SUCCESS;
}

/* ---- requests from programs ---- */

/* Find the pad a request is about. It has to be of the right kind, and belong
 * to the same process. */
static NTSTATUS get_pad(struct bus *bus, const struct pad_type *type, ULONG serial, struct pad **pad)
{
    if (!(*pad = find_pad(bus, serial)) || (*pad)->type != type) return STATUS_DEVICE_DOES_NOT_EXIST;
    if ((*pad)->owner_process != PsGetCurrentProcessId()) return STATUS_ACCESS_DENIED;
    return STATUS_SUCCESS;
}

static NTSTATUS submit(struct bus *bus, const struct pad_type *type, const struct vigem_header *header)
{
    UCHAR report[MAX_INPUT_REPORT];
    struct pad *pad;
    LIST_ENTRY done;
    NTSTATUS status;
    KIRQL irql;

    InitializeListHead(&done);
    KeAcquireSpinLock(&bus->lock, &irql);
    if (NT_SUCCESS(status = get_pad(bus, type, header->serial, &pad)))
    {
        memcpy(report, pad->report, sizeof(report));
        if (type == &xbox_pad_type)
            xbox_translate(&((const struct xusb_submit *)header)->report, report);
        else if (header->size == sizeof(struct ds4_submit_ex))
            memcpy(report + 1, ((const struct ds4_submit_ex *)header)->report,
                   sizeof(((const struct ds4_submit_ex *)header)->report));
        else
            memcpy(report + 1, &((const struct ds4_submit *)header)->report,
                   RTL_SIZEOF_THROUGH_FIELD(struct ds4_report, right_trigger));

        /* An Xbox pad only reports changes. */
        if (type != &xbox_pad_type || memcmp(report, pad->report, type->input_size))
        {
            pad_input(pad, report);
            pad_deliver(pad, &done);
        }
    }
    KeReleaseSpinLock(&bus->lock, irql);
    irp_complete_all(&done);
    return status;
}

/* These three stay pending until there is something to tell. */

static void wait_ready(struct bus *bus, IRP *irp, ULONG serial)
{
    LIST_ENTRY done;
    struct pad *pad;
    KIRQL irql;

    InitializeListHead(&done);
    KeAcquireSpinLock(&bus->lock, &irql);
    if (!(pad = find_pad(bus, serial))) irp_done(&done, irp, STATUS_DEVICE_DOES_NOT_EXIST, 0);
    else if (pad->ready) irp_done(&done, irp, STATUS_SUCCESS, 0);
    else if (pad->settled) irp_done(&done, irp, STATUS_DEVICE_HARDWARE_ERROR, 0);
    else if (!irp_queue(&pad->waits, irp)) irp_done(&done, irp, STATUS_CANCELLED, 0);
    KeReleaseSpinLock(&bus->lock, irql);
    irp_complete_all(&done);
}

static void wait_notification(struct bus *bus, const struct pad_type *type, IRP *irp, ULONG serial)
{
    LIST_ENTRY done;
    struct pad *pad;
    NTSTATUS status;
    KIRQL irql;

    InitializeListHead(&done);
    KeAcquireSpinLock(&bus->lock, &irql);
    status = get_pad(bus, type, serial, &pad);
    /* ViGEmClient asks again and again on any error except two, without a
     * pause. When it loses the race against unplugging, that burns a whole
     * processor core, so say "cancelled": that one makes it stop. */
    if (status == STATUS_DEVICE_DOES_NOT_EXIST) status = STATUS_CANCELLED;
    if (!NT_SUCCESS(status)) irp_done(&done, irp, status, 0);
    else if (!irp_queue(&pad->notifications, irp)) irp_done(&done, irp, STATUS_CANCELLED, 0);
    else pad_deliver(pad, &done);
    KeReleaseSpinLock(&bus->lock, irql);
    irp_complete_all(&done);
}

static void wait_ds4_output(struct bus *bus, IRP *irp, FILE_OBJECT *file)
{
    struct pad *pad = NULL;
    LIST_ENTRY done;
    KIRQL irql;

    InitializeListHead(&done);
    KeAcquireSpinLock(&bus->lock, &irql);
    if (bus->stopping || !irp_queue(&bus->awaits, irp)) irp_done(&done, irp, STATUS_CANCELLED, 0);
    while ((pad = next_pad(bus, pad)))
        if (pad->owner == file) pad_deliver(pad, &done);
    KeReleaseSpinLock(&bus->lock, irql);
    irp_complete_all(&done);
}

static NTSTATUS get_user_index(struct bus *bus, struct xusb_user_index *index)
{
    struct pad *pad;
    NTSTATUS status;
    LONG slot = -1;
    KIRQL irql;

    KeAcquireSpinLock(&bus->lock, &irql);
    if (NT_SUCCESS(status = get_pad(bus, &xbox_pad_type, index->header.serial, &pad)))
    {
        if (pad->ready) ObReferenceObject(pad->device);
        else status = STATUS_INVALID_DEVICE_OBJECT_PARAMETER;
    }
    KeReleaseSpinLock(&bus->lock, irql);
    if (!NT_SUCCESS(status)) return status;

    slot = xinput_slot(pad);
    ObDereferenceObject(pad->device);
    if (slot < 0) return STATUS_INVALID_DEVICE_OBJECT_PARAMETER;
    index->user_index = slot;
    return STATUS_SUCCESS;
}

/* Every request has one exact size, which it also states in its first field. */
static BOOLEAN size_is(IRP *irp, ULONG size)
{
    return IoGetCurrentIrpStackLocation(irp)->Parameters.DeviceIoControl.InputBufferLength == size &&
           *(ULONG *)irp->AssociatedIrp.SystemBuffer == size;
}

/* The caller has marked the request as pending, and returns STATUS_PENDING. */
void bus_ioctl(struct bus *bus, IRP *irp)
{
    IO_STACK_LOCATION *stack = IoGetCurrentIrpStackLocation(irp);
    ULONG out_size = stack->Parameters.DeviceIoControl.OutputBufferLength;
    struct vigem_header *header = irp->AssociatedIrp.SystemBuffer;
    NTSTATUS status;

    /* All known requests start with the size and the serial number. */
    if (!header || stack->Parameters.DeviceIoControl.InputBufferLength < sizeof(*header))
    {
        complete(irp, STATUS_INVALID_PARAMETER, 0);
        return;
    }

    switch (stack->Parameters.DeviceIoControl.IoControlCode)
    {
    case IOCTL_VIGEM_CHECK_VERSION:
        if (!size_is(irp, sizeof(struct vigem_check_version))) break;
        status = ((struct vigem_check_version *)header)->version == VIGEM_COMMON_VERSION
                     ? STATUS_SUCCESS : STATUS_NOT_SUPPORTED;
        complete(irp, status, 0);
        return;

    case IOCTL_VIGEM_PLUGIN_TARGET:
        if (!size_is(irp, sizeof(struct vigem_plugin))) break;
        complete(irp, plug_in(bus, (struct vigem_plugin *)header, stack->FileObject), 0);
        return;

    case IOCTL_VIGEM_UNPLUG_TARGET:
        if (!size_is(irp, sizeof(*header))) break;
        unplug_pads(bus, stack->FileObject, header->serial, FALSE);
        complete(irp, STATUS_SUCCESS, 0);
        return;

    case IOCTL_VIGEM_WAIT_DEVICE_READY:
        if (!size_is(irp, sizeof(*header))) break;
        wait_ready(bus, irp, header->serial);
        return;

    case IOCTL_XUSB_SUBMIT_REPORT:
        if (!size_is(irp, sizeof(struct xusb_submit))) break;
        complete(irp, submit(bus, &xbox_pad_type, header), 0);
        return;

    case IOCTL_XUSB_REQUEST_NOTIFICATION:
        if (!size_is(irp, sizeof(struct xusb_notification)) ||
            out_size < sizeof(struct xusb_notification)) break;
        wait_notification(bus, &xbox_pad_type, irp, header->serial);
        return;

    case IOCTL_XUSB_GET_USER_INDEX:
        if (!size_is(irp, sizeof(struct xusb_user_index)) ||
            out_size < sizeof(struct xusb_user_index)) break;
        status = get_user_index(bus, (struct xusb_user_index *)header);
        complete(irp, status, NT_SUCCESS(status) ? sizeof(struct xusb_user_index) : 0);
        return;

    case IOCTL_DS4_SUBMIT_REPORT:
        if (!size_is(irp, sizeof(struct ds4_submit)) && !size_is(irp, sizeof(struct ds4_submit_ex)))
        {
            complete(irp, STATUS_INVALID_BUFFER_SIZE, 0);
            return;
        }
        complete(irp, submit(bus, &ds4_pad_type, header), 0);
        return;

    case IOCTL_DS4_REQUEST_NOTIFICATION:
        if (!size_is(irp, sizeof(struct ds4_notification)) ||
            out_size < sizeof(struct ds4_notification)) break;
        wait_notification(bus, &ds4_pad_type, irp, header->serial);
        return;

    case IOCTL_DS4_AWAIT_OUTPUT_AVAILABLE:
        if (!size_is(irp, sizeof(struct ds4_await_output)) ||
            out_size < sizeof(struct ds4_await_output)) break;
        wait_ds4_output(bus, irp, stack->FileObject);
        return;
    }
    complete(irp, STATUS_INVALID_PARAMETER, 0);
}

/* ---- plug and play ---- */

static NTSTATUS query_relations(struct bus *bus, IRP *irp)
{
    DEVICE_RELATIONS *relations;
    struct pad *pad = NULL;
    ULONG count = 0;
    KIRQL irql;

    KeAcquireSpinLock(&bus->lock, &irql);
    while ((pad = next_pad(bus, pad))) count++;

    relations = ExAllocatePoolWithTag(NonPagedPool, FIELD_OFFSET(DEVICE_RELATIONS, Objects[count + 1]), POOL_TAG);
    if (!relations)
    {
        KeReleaseSpinLock(&bus->lock, irql);
        return STATUS_NO_MEMORY;
    }

    relations->Count = 0;
    while ((pad = next_pad(bus, pad)))
    {
        if (pad->unplugged && pad->settled) continue;
        if (!pad->reported && (!pad->prepared || name_is_taken(bus, pad))) continue;
        if (!pad->reported) pad->setup_ms = 0;
        pad->reported = TRUE;
        ObReferenceObject(pad->device);
        relations->Objects[relations->Count++] = pad->device;
    }
    KeReleaseSpinLock(&bus->lock, irql);

    irp->IoStatus.Information = (ULONG_PTR)relations;
    return STATUS_SUCCESS;
}

static void stop(struct bus *bus)
{
    LIST_ENTRY done, deleted;
    struct pad *pad, *next;
    KIRQL irql;

    InitializeListHead(&done);
    InitializeListHead(&deleted);

    KeAcquireSpinLock(&bus->lock, &irql);
    bus->stopping = TRUE;
    for (pad = next_pad(bus, NULL); pad; pad = next)
    {
        next = next_pad(bus, pad);
        if (!pad->unplugged) unplug(pad, &done, &deleted);
    }
    irp_take_all(&bus->awaits, NULL, &done, STATUS_CANCELLED);
    KeReleaseSpinLock(&bus->lock, irql);

    irp_complete_all(&done);
    delete_pads(&deleted);
    KeSetEvent(&bus->wake, IO_NO_INCREMENT, FALSE);
    ZwWaitForSingleObject(bus->thread, FALSE, NULL);
    ZwClose(bus->thread);
}

NTSTATUS bus_pnp(struct bus *bus, IRP *irp)
{
    IO_STACK_LOCATION *stack = IoGetCurrentIrpStackLocation(irp);
    DEVICE_OBJECT *lower = bus->lower;
    NTSTATUS status;

    switch (stack->MinorFunction)
    {
    case IRP_MN_START_DEVICE:
        status = IoSetDeviceInterfaceState(&bus->link, TRUE);
        if (!NT_SUCCESS(status)) return complete(irp, status, 0);
        LOG("bus started\n");
        irp->IoStatus.Status = STATUS_SUCCESS;
        break;

    case IRP_MN_QUERY_DEVICE_RELATIONS:
        if (stack->Parameters.QueryDeviceRelations.Type != BusRelations) break;
        status = query_relations(bus, irp);
        if (!NT_SUCCESS(status)) return complete(irp, status, 0);
        irp->IoStatus.Status = STATUS_SUCCESS;
        break;

    case IRP_MN_SURPRISE_REMOVAL:
        irp->IoStatus.Status = STATUS_SUCCESS;
        break;

    case IRP_MN_REMOVE_DEVICE:
        hide_interface(VIGEM_CLASS, BUS_DEVICE);
        IoSetDeviceInterfaceState(&bus->link, FALSE);
        stop(bus);
        RtlFreeUnicodeString(&bus->link);
        LOG("bus removed\n");
        irp->IoStatus.Status = STATUS_SUCCESS;
        IoSkipCurrentIrpStackLocation(irp);
        status = IoCallDriver(lower, irp);
        IoDetachDevice(lower);
        IoDeleteDevice(bus->self);
        return status;
    }

    IoSkipCurrentIrpStackLocation(irp);
    return IoCallDriver(lower, irp);
}

NTSTATUS bus_create(DRIVER_OBJECT *driver, DEVICE_OBJECT *pdo)
{
    DEVICE_OBJECT *device;
    struct bus *bus;
    NTSTATUS status;

    status = IoCreateDevice(driver, sizeof(*bus), NULL, FILE_DEVICE_BUS_EXTENDER, 0, FALSE, &device);
    if (!NT_SUCCESS(status)) return status;

    bus = device->DeviceExtension;
    memset(bus, 0, sizeof(*bus));
    bus->base.is_bus = TRUE;
    bus->self = device;
    bus->pdo = pdo;
    KeInitializeSpinLock(&bus->lock);
    KeInitializeEvent(&bus->wake, SynchronizationEvent, FALSE);
    InitializeListHead(&bus->pads);
    InitializeListHead(&bus->awaits);

    announce_interface(VIGEM_CLASS, BUS_DEVICE);
    status = IoRegisterDeviceInterface(pdo, &vigem_interface_guid, NULL, &bus->link);
    if (!NT_SUCCESS(status)) goto failed;
    status = PsCreateSystemThread(&bus->thread, THREAD_ALL_ACCESS, NULL, NULL, NULL, bus_thread, bus);
    if (!NT_SUCCESS(status)) goto failed;

    bus->lower = IoAttachDeviceToDeviceStack(device, pdo);
    device->Flags &= ~DO_DEVICE_INITIALIZING;
    return STATUS_SUCCESS;

failed:
    LOG("can't create the bus, status %08x\n", (unsigned int)status);
    if (bus->link.Buffer) RtlFreeUnicodeString(&bus->link);
    IoDeleteDevice(device);
    return status;
}
