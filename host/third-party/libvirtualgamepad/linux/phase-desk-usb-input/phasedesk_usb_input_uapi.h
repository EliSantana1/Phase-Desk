/* SPDX-License-Identifier: GPL-2.0 WITH Linux-syscall-note */
#ifndef PHASEDESK_USB_INPUT_UAPI_H
#define PHASEDESK_USB_INPUT_UAPI_H

#ifdef __KERNEL__
#include <linux/ioctl.h>
#include <linux/types.h>
#else
#include <stdint.h>
#include <sys/ioctl.h>
typedef uint8_t __u8;
typedef uint16_t __u16;
typedef uint32_t __u32;
#endif

#define PHASEDESK_USB_INPUT_SLOTS 4
#define PHASEDESK_USB_INPUT_INPUT_SIZE 64
#define PHASEDESK_USB_INPUT_OUTPUT_SIZE 64
#define PHASEDESK_USB_INPUT_PCM_CHANNELS 4
#define PHASEDESK_USB_INPUT_PCM_RATE 48000
#define PHASEDESK_USB_INPUT_PCM_FRAME_BYTES (PHASEDESK_USB_INPUT_PCM_CHANNELS * 2)

#define PHASEDESK_USB_INPUT_EVENT_OUTPUT 1
#define PHASEDESK_USB_INPUT_EVENT_PCM 2

struct phasedesk_usb_input_create {
	__u32 slot;
	__u8 mac[6];
	__u8 reserved[2];
};

struct phasedesk_usb_input_event {
	__u32 type;
	__u32 size;
	__u8 data[512];
};

#define PHASEDESK_USB_INPUT_IOCTL_MAGIC 0xB5
#define PHASEDESK_USB_INPUT_CREATE _IOW(PHASEDESK_USB_INPUT_IOCTL_MAGIC, 1, struct phasedesk_usb_input_create)
#define PHASEDESK_USB_INPUT_DESTROY _IO(PHASEDESK_USB_INPUT_IOCTL_MAGIC, 2)

#endif
