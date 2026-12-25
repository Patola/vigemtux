/*
 * One virtual pad: the device Wine's drivers see, and the reports going
 * through it in both directions.
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include "driver.h"

/* ---- reports ---- */

/* The game's side gets a new state. */
void pad_input(struct pad *pad, const UCHAR *report)
{
    ULONG last;

    memcpy(pad->report, report, pad->type->input_size);

    /* Nobody has read the last one yet and only sticks and triggers moved
     * since: replace it, so that they don't lag behind. A button that went
     * down and up again has to be seen, so those are kept apart. */
    if (pad->input_count)
    {
        last = (pad->input_first + pad->input_count - 1) % INPUT_QUEUE;
        if (pad->type->same_buttons(pad->input[last], report))
        {
            memcpy(pad->input[last], report, pad->type->input_size);
            return;
        }
    }

    if (pad->input_count == INPUT_QUEUE)
    {
        pad->input_first = (pad->input_first + 1) % INPUT_QUEUE;
        pad->input_count--;
    }
    last = (pad->input_first + pad->input_count++) % INPUT_QUEUE;
    memcpy(pad->input[last], report, pad->type->input_size);
}

static void push(struct output_queue *queue, const struct output *output)
{
    if (queue->count == OUTPUT_QUEUE)
    {
        queue->first = (queue->first + 1) % OUTPUT_QUEUE;
        queue->count--;
    }
    queue->items[(queue->first + queue->count++) % OUTPUT_QUEUE] = *output;
}

static const struct output *pop(struct output_queue *queue)
{
    const struct output *output = &queue->items[queue->first];

    queue->first = (queue->first + 1) % OUTPUT_QUEUE;
    queue->count--;
    return output;
}

/* The client's side gets a new rumble strength, light colour or player number. */
void pad_output(struct pad *pad, const struct output *output)
{
    pad->last_output = *output;
    push(&pad->outputs, output);
    if (pad->type->target_type == VIGEM_TARGET_DS4) push(&pad->raw_outputs, output);
}

static ULONG fill_notification(struct pad *pad, const struct output *output, void *buffer)
{
    if (pad->type->target_type == VIGEM_TARGET_XBOX360)
    {
        struct xusb_notification *out = buffer;

        memset(out, 0, sizeof(*out));
        out->header.size = sizeof(*out);
        out->header.serial = pad->serial;
        out->large_motor = output->large_motor;
        out->small_motor = output->small_motor;
        out->led_number = output->led_number;
        return sizeof(*out);
    }
    else
    {
        struct ds4_notification *out = buffer;

        memset(out, 0, sizeof(*out));
        out->header.size = sizeof(*out);
        out->header.serial = pad->serial;
        out->large_motor = output->large_motor;
        out->small_motor = output->small_motor;
        out->red = output->red;
        out->green = output->green;
        out->blue = output->blue;
        return sizeof(*out);
    }
}

/* Match waiting requests with queued reports, in both directions. */
void pad_deliver(struct pad *pad, LIST_ENTRY *done)
{
    IRP *irp;

    while (pad->input_count && (irp = irp_take(&pad->reads, NULL)))
    {
        memcpy(irp->UserBuffer, pad->input[pad->input_first], pad->type->input_size);
        pad->input_first = (pad->input_first + 1) % INPUT_QUEUE;
        pad->input_count--;
        irp_done(done, irp, STATUS_SUCCESS, pad->type->input_size);
    }

    while (pad->outputs.count && (irp = irp_take(&pad->notifications, NULL)))
        irp_done(done, irp, STATUS_SUCCESS,
                 fill_notification(pad, pop(&pad->outputs), irp->AssociatedIrp.SystemBuffer));

    while (pad->owner && pad->raw_outputs.count && (irp = irp_take(&pad->bus->awaits, pad->owner)))
    {
        struct ds4_await_output *out = irp->AssociatedIrp.SystemBuffer;

        out->header.size = sizeof(*out);
        out->header.serial = pad->serial;
        memcpy(out->report, pop(&pad->raw_outputs)->report, sizeof(out->report));
        irp_done(done, irp, STATUS_SUCCESS, sizeof(*out));
    }
}

/* Send the current state once more. */
void pad_repeat_input(struct pad *pad, LIST_ENTRY *done)
{
    if (!pad->input_count) pad_input(pad, pad->report);
    pad_deliver(pad, done);
}

/* ---- requests from Wine's HID drivers ---- */

static NTSTATUS copy_out(void *buffer, ULONG length, const void *data, ULONG size, ULONG_PTR *information)
{
    *information = size;
    if (length < size) return STATUS_BUFFER_TOO_SMALL;
    memcpy(buffer, data, size);
    return STATUS_SUCCESS;
}

static NTSTATUS get_string(struct pad *pad, ULONG id, void *buffer, ULONG length, ULONG_PTR *information)
{
    const WCHAR *string;
    WCHAR serial[8];

    switch (id & 0xffff)
    {
    case HID_STRING_MANUFACTURER:
    case OLD_WINE_STRING_MANUFACTURER:
        string = pad->type->manufacturer;
        break;
    case HID_STRING_PRODUCT:
    case OLD_WINE_STRING_PRODUCT:
        string = pad->type->name;
        break;
    case HID_STRING_SERIAL:
    case OLD_WINE_STRING_SERIAL:
        _snwprintf(serial, ARRAY_SIZE(serial), L"%04u", pad->serial);
        serial[ARRAY_SIZE(serial) - 1] = 0;
        string = serial;
        break;
    default: return STATUS_INVALID_PARAMETER;
    }
    return copy_out(buffer, length, string, (wcslen(string) + 1) * sizeof(WCHAR), information);
}

static NTSTATUS read_report(struct pad *pad, IRP *irp, ULONG length)
{
    struct bus *bus = pad->bus;
    LIST_ENTRY done;
    KIRQL irql;

    if (length < pad->type->input_size) return complete(irp, STATUS_BUFFER_TOO_SMALL, 0);

    InitializeListHead(&done);
    KeAcquireSpinLock(&bus->lock, &irql);
    if (pad->removed)
    {
        KeReleaseSpinLock(&bus->lock, irql);
        return complete(irp, STATUS_DELETE_PENDING, 0);
    }
    if (!irp_queue(&pad->reads, irp)) irp_done(&done, irp, STATUS_CANCELLED, 0);
    pad_deliver(pad, &done);
    KeReleaseSpinLock(&bus->lock, irql);
    irp_complete_all(&done);
    return STATUS_PENDING;
}

static NTSTATUS write_report(struct pad *pad, const HID_XFER_PACKET *packet, ULONG_PTR *information)
{
    struct bus *bus = pad->bus;
    struct output output;
    LIST_ENTRY done;
    KIRQL irql;

    InitializeListHead(&done);
    KeAcquireSpinLock(&bus->lock, &irql);
    output = pad->last_output;
    memset(output.report, 0, sizeof(output.report));
    if (!pad->type->set_output(pad, packet, &output))
    {
        KeReleaseSpinLock(&bus->lock, irql);
        return STATUS_INVALID_PARAMETER;
    }
    if (!pad->unplugged) pad_output(pad, &output);
    pad_deliver(pad, &done);
    KeReleaseSpinLock(&bus->lock, irql);
    irp_complete_all(&done);

    *information = packet->reportBufferLen;
    return STATUS_SUCCESS;
}

static NTSTATUS get_feature(struct pad *pad, HID_XFER_PACKET *packet, ULONG_PTR *information)
{
    struct bus *bus = pad->bus;
    NTSTATUS status;
    LIST_ENTRY done;
    KIRQL irql;

    status = pad->type->get_feature(pad, packet, information);
    if (!NT_SUCCESS(status) || pad->type != &xbox_pad_type) return status;

    /* Whoever opens a HID device only gets the reports that come after that,
     * and this pad reports nothing but changes. So a game that starts while
     * the stick is held would see it centred. Wine's xinput asks for this
     * feature right after opening the pad: tell it where the stick is. */
    InitializeListHead(&done);
    KeAcquireSpinLock(&bus->lock, &irql);
    pad_repeat_input(pad, &done);
    KeReleaseSpinLock(&bus->lock, irql);
    irp_complete_all(&done);
    return status;
}

NTSTATUS pad_internal_ioctl(struct pad *pad, IRP *irp)
{
    IO_STACK_LOCATION *stack = IoGetCurrentIrpStackLocation(irp);
    ULONG length = stack->Parameters.DeviceIoControl.OutputBufferLength;
    const struct pad_type *type = pad->type;
    HID_XFER_PACKET *packet = irp->UserBuffer;
    ULONG_PTR information = 0;
    NTSTATUS status;
    KIRQL irql;

    switch (stack->Parameters.DeviceIoControl.IoControlCode)
    {
    case IOCTL_HID_GET_DEVICE_ATTRIBUTES:
    {
        const struct hid_attributes attributes =
        {
            .size = sizeof(attributes), .vid = pad->vid, .pid = pad->pid, .version = type->version,
        };
        status = copy_out(irp->UserBuffer, length, &attributes, sizeof(attributes), &information);
        break;
    }
    case IOCTL_HID_GET_DEVICE_DESCRIPTOR:
    {
        const struct hid_descriptor descriptor =
        {
            .length = sizeof(descriptor), .type = 0x21, .hid_version = 0x0111, .descriptor_count = 1,
            .report_type = 0x22, .report_length = type->report_descriptor_size,
        };
        status = copy_out(irp->UserBuffer, length, &descriptor, sizeof(descriptor), &information);
        break;
    }
    case IOCTL_HID_GET_REPORT_DESCRIPTOR:
        status = copy_out(irp->UserBuffer, length, type->report_descriptor,
                          type->report_descriptor_size, &information);
        break;
    case IOCTL_HID_GET_STRING:
        status = get_string(pad, PtrToUlong(stack->Parameters.DeviceIoControl.Type3InputBuffer),
                            irp->UserBuffer, length, &information);
        break;
    case IOCTL_HID_READ_REPORT:
        return read_report(pad, irp, length);
    case IOCTL_HID_GET_INPUT_REPORT:
        if (packet->reportId != pad->report[0]) status = STATUS_INVALID_PARAMETER;
        else
        {
            KeAcquireSpinLock(&pad->bus->lock, &irql);
            status = copy_out(packet->reportBuffer, packet->reportBufferLen, pad->report,
                              type->input_size, &information);
            KeReleaseSpinLock(&pad->bus->lock, irql);
        }
        break;
    case IOCTL_HID_WRITE_REPORT:
    case IOCTL_HID_SET_OUTPUT_REPORT:
        status = write_report(pad, packet, &information);
        break;
    case IOCTL_HID_GET_FEATURE:
        status = get_feature(pad, packet, &information);
        break;
    case IOCTL_HID_SET_FEATURE:
        /* Nothing here can be set; ViGEmBus accepts and forgets these too. */
        information = packet->reportBufferLen;
        status = STATUS_SUCCESS;
        break;
    case IOCTL_HID_ACTIVATE_DEVICE:
    case IOCTL_HID_DEACTIVATE_DEVICE:
        status = STATUS_SUCCESS;
        break;
    default:
        status = STATUS_NOT_SUPPORTED;
        break;
    }
    return complete(irp, status, information);
}

/* ---- plug and play ---- */

/* Both identifiers and lists of them end up as a MULTI_SZ, which does no harm
 * to the former. "size" counts characters. */
static NTSTATUS return_id(IRP *irp, const WCHAR *id, SIZE_T size)
{
    WCHAR *copy = ExAllocatePoolWithTag(PagedPool, (size + 2) * sizeof(WCHAR), POOL_TAG);

    if (!copy) return complete(irp, STATUS_NO_MEMORY, 0);
    memcpy(copy, id, size * sizeof(WCHAR));
    copy[size] = copy[size + 1] = 0;
    return complete(irp, STATUS_SUCCESS, (ULONG_PTR)copy);
}

static NTSTATUS query_id(struct pad *pad, IRP *irp)
{
    WCHAR id[32];
    int size;

    switch (IoGetCurrentIrpStackLocation(irp)->Parameters.QueryId.IdType)
    {
    case BusQueryDeviceID:
    case BusQueryHardwareIDs:
        size = _snwprintf(id, ARRAY_SIZE(id), L"USB\\VID_%04X&PID_%04X", pad->vid, pad->pid);
        return return_id(irp, id, size);
    case BusQueryInstanceID:
        size = _snwprintf(id, ARRAY_SIZE(id), INSTANCE_ID_FORMAT, pad->serial);
        return return_id(irp, id, size);
    case BusQueryCompatibleIDs:
    {
        const WCHAR *ids = pad->type->compatible_ids, *end = ids;

        while (*end) end += wcslen(end) + 1;
        return return_id(irp, ids, end - ids);
    }
    default:
        return complete(irp, irp->IoStatus.Status, irp->IoStatus.Information);
    }
}

/* Wine took its hands off the pad: fail whatever is still waiting. */
static void remove(struct pad *pad, BOOLEAN forever)
{
    struct bus *bus = pad->bus;
    BOOLEAN successor = FALSE;
    LIST_ENTRY done, *entry;
    KIRQL irql;

    InitializeListHead(&done);
    KeAcquireSpinLock(&bus->lock, &irql);
    pad->removed = TRUE;
    irp_take_all(&pad->reads, NULL, &done, STATUS_DELETE_PENDING);
    if (forever)
    {
        irp_take_all(&pad->waits, NULL, &done, STATUS_CANCELLED);
        irp_take_all(&pad->notifications, NULL, &done, STATUS_CANCELLED);
        RemoveEntryList(&pad->entry);
        InitializeListHead(&pad->entry);
        for (entry = bus->pads.Flink; entry != &bus->pads; entry = entry->Flink)
            if (CONTAINING_RECORD(entry, struct pad, entry)->serial == pad->serial) successor = TRUE;
        /* A new pad with the same serial number was held back until now. */
        if (successor) bus_changed(bus);
    }
    KeReleaseSpinLock(&bus->lock, irql);
    irp_complete_all(&done);

    if (!forever) return;
    LOG("pad %u is gone\n", pad->serial);
    IoDeleteDevice(pad->device);
}

NTSTATUS pad_pnp(struct pad *pad, IRP *irp)
{
    IO_STACK_LOCATION *stack = IoGetCurrentIrpStackLocation(irp);

    switch (stack->MinorFunction)
    {
    case IRP_MN_QUERY_ID:
        return query_id(pad, irp);
    case IRP_MN_START_DEVICE:
        return complete(irp, STATUS_SUCCESS, 0);
    case IRP_MN_QUERY_CAPABILITIES:
        stack->Parameters.DeviceCapabilities.Capabilities->UniqueID = TRUE;
        stack->Parameters.DeviceCapabilities.Capabilities->Removable = TRUE;
        stack->Parameters.DeviceCapabilities.Capabilities->SurpriseRemovalOK = TRUE;
        return complete(irp, STATUS_SUCCESS, 0);
    case IRP_MN_SURPRISE_REMOVAL:
        remove(pad, FALSE);
        return complete(irp, STATUS_SUCCESS, 0);
    case IRP_MN_REMOVE_DEVICE:
        complete(irp, STATUS_SUCCESS, 0);
        remove(pad, TRUE);
        return STATUS_SUCCESS;
    default:
        return complete(irp, irp->IoStatus.Status, irp->IoStatus.Information);
    }
}

/* Makes the device, but doesn't put it into the bus's list yet. */
NTSTATUS pad_create(struct bus *bus, const struct vigem_plugin *plugin, FILE_OBJECT *owner, struct pad **ret)
{
    const struct pad_type *type;
    DEVICE_OBJECT *device;
    struct pad *pad;
    NTSTATUS status;

    switch (plugin->type)
    {
    case VIGEM_TARGET_XBOX360: type = &xbox_pad_type; break;
    case VIGEM_TARGET_DS4: type = &ds4_pad_type; break;
    default: return STATUS_NOT_SUPPORTED;
    }

    status = IoCreateDevice(bus->self->DriverObject, sizeof(*pad), NULL, FILE_DEVICE_UNKNOWN,
                            FILE_AUTOGENERATED_DEVICE_NAME, FALSE, &device);
    if (!NT_SUCCESS(status)) return status;

    pad = device->DeviceExtension;
    memset(pad, 0, sizeof(*pad));
    pad->bus = bus;
    pad->device = device;
    pad->type = type;
    pad->serial = plugin->header.serial;
    pad->vid = plugin->vid ? plugin->vid : type->default_vid;
    pad->pid = plugin->pid ? plugin->pid : type->default_pid;
    pad->owner = owner;
    pad->owner_process = PsGetCurrentProcessId();
    InitializeListHead(&pad->entry);
    InitializeListHead(&pad->waits);
    InitializeListHead(&pad->notifications);
    InitializeListHead(&pad->reads);

    /* Readers want a first report, or they wait for the first movement. */
    type->reset(pad);
    memcpy(pad->input[0], pad->report, type->input_size);
    pad->input_count = 1;

    device->Flags &= ~DO_DEVICE_INITIALIZING;
    *ret = pad;
    return STATUS_SUCCESS;
}
