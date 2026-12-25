/*
 * The interface ViGEmBus offers to user mode programs: device interface GUID,
 * control codes and the structures that go with them.
 *
 * Written from the documentation in ViGEmClient's headers (MIT licence,
 * Copyright (c) 2016-2019 Nefarius Software Solutions e.U. and Contributors),
 * so that programs built against that library work without being rebuilt.
 * Nothing in here can change: it is compiled into other people's programs.
 */
#ifndef VIGEM_API_H
#define VIGEM_API_H

/* {96E42B22-F5E9-42F8-B043-ED0F932F014F} */
#define VIGEM_INTERFACE_GUID \
    { 0x96E42B22, 0xF5E9, 0x42F8, { 0xB0, 0x43, 0xED, 0x0F, 0x93, 0x2F, 0x01, 0x4F } }

#define VIGEM_COMMON_VERSION 0x0001

/* FILE_DEVICE_BUS_EXTENDER, METHOD_BUFFERED */
#define VIGEM_IOCTL_W(i)  CTL_CODE(0x2A, 0x801 + (i), METHOD_BUFFERED, FILE_WRITE_DATA)
#define VIGEM_IOCTL_RW(i) CTL_CODE(0x2A, 0x801 + (i), METHOD_BUFFERED, FILE_READ_DATA | FILE_WRITE_DATA)

#define IOCTL_VIGEM_PLUGIN_TARGET        VIGEM_IOCTL_W(0x000)
#define IOCTL_VIGEM_UNPLUG_TARGET        VIGEM_IOCTL_W(0x001)
#define IOCTL_VIGEM_CHECK_VERSION        VIGEM_IOCTL_W(0x002)
#define IOCTL_VIGEM_WAIT_DEVICE_READY    VIGEM_IOCTL_W(0x003)
#define IOCTL_XUSB_REQUEST_NOTIFICATION  VIGEM_IOCTL_RW(0x200)
#define IOCTL_XUSB_SUBMIT_REPORT         VIGEM_IOCTL_W(0x201)
#define IOCTL_DS4_SUBMIT_REPORT          VIGEM_IOCTL_W(0x202)
#define IOCTL_DS4_REQUEST_NOTIFICATION   VIGEM_IOCTL_W(0x203)
#define IOCTL_XUSB_GET_USER_INDEX        VIGEM_IOCTL_RW(0x206)
#define IOCTL_DS4_AWAIT_OUTPUT_AVAILABLE VIGEM_IOCTL_RW(0x207)

/* TargetType */
#define VIGEM_TARGET_XBOX360 0
#define VIGEM_TARGET_DS4     2

/* wButtons in struct xusb_report, the same bits as XINPUT_GAMEPAD */
#define XUSB_DPAD_UP        0x0001
#define XUSB_DPAD_DOWN      0x0002
#define XUSB_DPAD_LEFT      0x0004
#define XUSB_DPAD_RIGHT     0x0008
#define XUSB_START          0x0010
#define XUSB_BACK           0x0020
#define XUSB_LEFT_THUMB     0x0040
#define XUSB_RIGHT_THUMB    0x0080
#define XUSB_LEFT_SHOULDER  0x0100
#define XUSB_RIGHT_SHOULDER 0x0200
#define XUSB_GUIDE          0x0400
#define XUSB_A              0x1000
#define XUSB_B              0x2000
#define XUSB_X              0x4000
#define XUSB_Y              0x8000

/* Every structure starts with its own size and the serial number of the pad. */
struct vigem_header
{
    ULONG size;
    ULONG serial;
};

struct vigem_plugin
{
    struct vigem_header header;
    ULONG type;
    USHORT vid;
    USHORT pid;
};

struct vigem_check_version
{
    ULONG size;
    ULONG version;
};

struct xusb_report
{
    USHORT buttons;
    UCHAR left_trigger;
    UCHAR right_trigger;
    SHORT lx;
    SHORT ly;
    SHORT rx;
    SHORT ry;
};

struct xusb_submit
{
    struct vigem_header header;
    struct xusb_report report;
};

struct xusb_notification
{
    struct vigem_header header;
    UCHAR large_motor;
    UCHAR small_motor;
    UCHAR led_number;
};

struct xusb_user_index
{
    struct vigem_header header;
    ULONG user_index;
};

/* The original call, which only carries the sticks, buttons and triggers. */
struct ds4_report
{
    UCHAR lx;
    UCHAR ly;
    UCHAR rx;
    UCHAR ry;
    USHORT buttons;
    UCHAR special;
    UCHAR left_trigger;
    UCHAR right_trigger;
};

struct ds4_submit
{
    struct vigem_header header;
    struct ds4_report report;
};

struct ds4_notification
{
    struct vigem_header header;
    UCHAR small_motor;
    UCHAR large_motor;
    UCHAR red;
    UCHAR green;
    UCHAR blue;
};

#include <pshpack1.h>

/* The extended call: a whole input report, without the leading report ID. */
struct ds4_submit_ex
{
    struct vigem_header header;
    UCHAR report[63];
};

struct ds4_await_output
{
    struct vigem_header header;
    UCHAR report[64];
};

#include <poppack.h>

C_ASSERT(sizeof(struct vigem_plugin) == 16);
C_ASSERT(sizeof(struct xusb_submit) == 20);
C_ASSERT(sizeof(struct xusb_notification) == 12);
C_ASSERT(sizeof(struct xusb_user_index) == 12);
C_ASSERT(sizeof(struct ds4_submit) == 20);
C_ASSERT(sizeof(struct ds4_notification) == 16);
C_ASSERT(sizeof(struct ds4_submit_ex) == 71);
C_ASSERT(sizeof(struct ds4_await_output) == 72);

#endif
