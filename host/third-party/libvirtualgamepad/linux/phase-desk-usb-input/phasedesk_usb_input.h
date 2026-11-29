/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef PHASEDESK_USB_INPUT_H
#define PHASEDESK_USB_INPUT_H

#include "phasedesk_usb_input_uapi.h"

int phasedesk_usb_input_udc_init(void);
void phasedesk_usb_input_udc_exit(void);

int phasedesk_usb_input_gadget_init(void);
void phasedesk_usb_input_gadget_exit(void);

#endif
