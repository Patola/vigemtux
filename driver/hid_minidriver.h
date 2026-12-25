/*
 * The requests a HID class driver sends down to the device below it.
 *
 * mingw-w64 has no hidport.h, and gives some of these names to other values in
 * hidclass.h. The right ones are fixed by the Windows driver interface.
 */
#ifndef HID_MINIDRIVER_H
#define HID_MINIDRIVER_H

#include <hidclass.h>

#undef IOCTL_HID_GET_DEVICE_DESCRIPTOR
#undef IOCTL_HID_GET_REPORT_DESCRIPTOR
#undef IOCTL_HID_READ_REPORT
#undef IOCTL_HID_WRITE_REPORT
#undef IOCTL_HID_GET_STRING
#undef IOCTL_HID_ACTIVATE_DEVICE
#undef IOCTL_HID_DEACTIVATE_DEVICE
#undef IOCTL_HID_GET_DEVICE_ATTRIBUTES

#define HID_MINIDRIVER_IOCTL(id) CTL_CODE(FILE_DEVICE_KEYBOARD, (id), METHOD_NEITHER, FILE_ANY_ACCESS)

#define IOCTL_HID_GET_DEVICE_DESCRIPTOR HID_MINIDRIVER_IOCTL(0)
#define IOCTL_HID_GET_REPORT_DESCRIPTOR HID_MINIDRIVER_IOCTL(1)
#define IOCTL_HID_READ_REPORT           HID_MINIDRIVER_IOCTL(2)
#define IOCTL_HID_WRITE_REPORT          HID_MINIDRIVER_IOCTL(3)
#define IOCTL_HID_GET_STRING            HID_MINIDRIVER_IOCTL(4)
#define IOCTL_HID_ACTIVATE_DEVICE       HID_MINIDRIVER_IOCTL(7)
#define IOCTL_HID_DEACTIVATE_DEVICE     HID_MINIDRIVER_IOCTL(8)
#define IOCTL_HID_GET_DEVICE_ATTRIBUTES HID_MINIDRIVER_IOCTL(9)

/* Low word of the argument of IOCTL_HID_GET_STRING. Wine used numbers of its
 * own until February 2026. */
#define HID_STRING_MANUFACTURER 14
#define HID_STRING_PRODUCT      15
#define HID_STRING_SERIAL       16
#define OLD_WINE_STRING_MANUFACTURER 1
#define OLD_WINE_STRING_PRODUCT      2
#define OLD_WINE_STRING_SERIAL       3

struct hid_attributes
{
    ULONG size;
    USHORT vid;
    USHORT pid;
    USHORT version;
    USHORT reserved[11];
};

#include <pshpack1.h>
struct hid_descriptor
{
    UCHAR length;
    UCHAR type;             /* 0x21 */
    USHORT hid_version;
    UCHAR country;
    UCHAR descriptor_count;
    UCHAR report_type;      /* 0x22 */
    USHORT report_length;
};
#include <poppack.h>

C_ASSERT(sizeof(struct hid_attributes) == 32);
C_ASSERT(sizeof(struct hid_descriptor) == 9);

#endif
