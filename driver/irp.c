/* SPDX-License-Identifier: BSD-3-Clause */
#include "driver.h"

NTSTATUS complete(IRP *irp, NTSTATUS status, ULONG_PTR information)
{
    irp->IoStatus.Status = status;
    irp->IoStatus.Information = information;
    IoCompleteRequest(irp, IO_NO_INCREMENT);
    return status;
}

static void NTAPI cancel_queued_irp(DEVICE_OBJECT *device, IRP *irp)
{
    struct device *base = device->DeviceExtension;
    struct bus *bus = base->is_bus ? (struct bus *)base : ((struct pad *)base)->bus;
    KIRQL irql;

    IoReleaseCancelSpinLock(irp->CancelIrql);

    KeAcquireSpinLock(&bus->lock, &irql);
    RemoveEntryList(&irp->Tail.Overlay.ListEntry);
    KeReleaseSpinLock(&bus->lock, irql);

    complete(irp, STATUS_CANCELLED, 0);
}

/* Keep a request pending. The lock must be held. Either way the request is
 * marked pending, so the caller has to return STATUS_PENDING; if this returns
 * FALSE it was already cancelled and the caller has to complete it as well. */
BOOLEAN irp_queue(LIST_ENTRY *list, IRP *irp)
{
    IoMarkIrpPending(irp);
    InsertTailList(list, &irp->Tail.Overlay.ListEntry);
    IoSetCancelRoutine(irp, cancel_queued_irp);

    if (irp->Cancel && IoSetCancelRoutine(irp, NULL))
    {
        RemoveEntryList(&irp->Tail.Overlay.ListEntry);
        return FALSE;
    }
    return TRUE;
}

/* Take the oldest request out, or the oldest one made through a given handle.
 * The lock must be held. */
IRP *irp_take(LIST_ENTRY *list, FILE_OBJECT *file)
{
    LIST_ENTRY *entry = list->Flink, *next;
    IRP *irp;

    for (; entry != list; entry = next)
    {
        next = entry->Flink;
        irp = CONTAINING_RECORD(entry, IRP, Tail.Overlay.ListEntry);
        if (file && IoGetCurrentIrpStackLocation(irp)->FileObject != file) continue;

        RemoveEntryList(entry);
        if (IoSetCancelRoutine(irp, NULL)) return irp;

        /* The cancel routine is waiting for the lock and will complete this
         * one. It unlinks the entry again, so leave it pointing to itself. */
        InitializeListHead(entry);
    }
    return NULL;
}

void irp_done(LIST_ENTRY *done, IRP *irp, NTSTATUS status, ULONG_PTR information)
{
    irp->IoStatus.Status = status;
    irp->IoStatus.Information = information;
    InsertTailList(done, &irp->Tail.Overlay.ListEntry);
}

void irp_take_all(LIST_ENTRY *list, FILE_OBJECT *file, LIST_ENTRY *done, NTSTATUS status)
{
    IRP *irp;

    while ((irp = irp_take(list, file))) irp_done(done, irp, status, 0);
}

/* The lock must not be held. */
void irp_complete_all(LIST_ENTRY *done)
{
    while (!IsListEmpty(done))
    {
        LIST_ENTRY *entry = RemoveHeadList(done);
        IoCompleteRequest(CONTAINING_RECORD(entry, IRP, Tail.Overlay.ListEntry), IO_NO_INCREMENT);
    }
}
