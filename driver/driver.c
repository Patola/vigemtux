/*
 * Entry points: sorts requests by which kind of device they are for.
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include "driver.h"

static BOOLEAN bus_exists;

static struct bus *get_bus(DEVICE_OBJECT *device)
{
    struct device *base = device->DeviceExtension;

    return base->is_bus ? (struct bus *)base : NULL;
}

static NTSTATUS NTAPI dispatch_pnp(DEVICE_OBJECT *device, IRP *irp)
{
    struct bus *bus = get_bus(device);

    if (!bus) return pad_pnp(device->DeviceExtension, irp);
    if (IoGetCurrentIrpStackLocation(irp)->MinorFunction == IRP_MN_REMOVE_DEVICE) bus_exists = FALSE;
    return bus_pnp(bus, irp);
}

static NTSTATUS NTAPI dispatch_ioctl(DEVICE_OBJECT *device, IRP *irp)
{
    struct bus *bus = get_bus(device);

    if (!bus) return complete(irp, STATUS_INVALID_DEVICE_REQUEST, 0);

    /* Always answer "pending", even if the request is finished by then, and
     * above all if it failed. ViGEmBus did, because the framework it was built
     * on does, and ViGEmClient relies on it: it doesn't look at the immediate
     * result, but waits for the event, which an immediate failure never sets.
     * A program would hang when it adds its second pad. */
    IoMarkIrpPending(irp);
    bus_ioctl(bus, irp);
    return STATUS_PENDING;
}

static NTSTATUS NTAPI dispatch_internal_ioctl(DEVICE_OBJECT *device, IRP *irp)
{
    struct bus *bus = get_bus(device);

    if (!bus) return pad_internal_ioctl(device->DeviceExtension, irp);
    IoSkipCurrentIrpStackLocation(irp);
    return IoCallDriver(bus->lower, irp);
}

static NTSTATUS NTAPI dispatch_create(DEVICE_OBJECT *device, IRP *irp)
{
    return complete(irp, get_bus(device) ? STATUS_SUCCESS : STATUS_INVALID_DEVICE_REQUEST, 0);
}

static NTSTATUS NTAPI dispatch_close(DEVICE_OBJECT *device, IRP *irp)
{
    struct bus *bus = get_bus(device);

    if (bus) bus_close(bus, IoGetCurrentIrpStackLocation(irp)->FileObject);
    return complete(irp, STATUS_SUCCESS, 0);
}

static NTSTATUS NTAPI add_device(DRIVER_OBJECT *driver, DEVICE_OBJECT *pdo)
{
    NTSTATUS status;

    /* Programs open the first bus they find; a second one would only confuse. */
    if (bus_exists) return STATUS_DEVICE_ALREADY_ATTACHED;
    status = bus_create(driver, pdo);
    bus_exists = NT_SUCCESS(status);
    return status;
}

static void NTAPI unload(DRIVER_OBJECT *driver)
{
}

NTSTATUS NTAPI DriverEntry(DRIVER_OBJECT *driver, UNICODE_STRING *path)
{
    wine_init();
    driver->DriverExtension->AddDevice = add_device;
    driver->DriverUnload = unload;
    driver->MajorFunction[IRP_MJ_PNP] = dispatch_pnp;
    driver->MajorFunction[IRP_MJ_DEVICE_CONTROL] = dispatch_ioctl;
    driver->MajorFunction[IRP_MJ_INTERNAL_DEVICE_CONTROL] = dispatch_internal_ioctl;
    driver->MajorFunction[IRP_MJ_CREATE] = dispatch_create;
    driver->MajorFunction[IRP_MJ_CLEANUP] = dispatch_close;
    driver->MajorFunction[IRP_MJ_CLOSE] = dispatch_close;
    return STATUS_SUCCESS;
}
