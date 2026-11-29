// SPDX-License-Identifier: GPL-2.0-only
#include <linux/module.h>

#include "phasedesk_usb_input.h"

MODULE_DESCRIPTION("Phase Desk virtual USB input composite (HID + 4-channel audio)");
MODULE_AUTHOR("Chase Payne");
MODULE_LICENSE("GPL");
MODULE_SOFTDEP("pre: udc-core libcomposite");

static int __init phasedesk_usb_input_init(void)
{
	int ret;

	ret = phasedesk_usb_input_udc_init();
	if (ret)
		return ret;
	ret = phasedesk_usb_input_gadget_init();
	if (ret) {
		phasedesk_usb_input_udc_exit();
		return ret;
	}
	return 0;
}

static void __exit phasedesk_usb_input_exit(void)
{
	phasedesk_usb_input_gadget_exit();
	phasedesk_usb_input_udc_exit();
}

module_init(phasedesk_usb_input_init);
module_exit(phasedesk_usb_input_exit);
