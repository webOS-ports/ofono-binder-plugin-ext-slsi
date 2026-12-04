/*
 * oFono binder plugin extension for Samsung SLSI (Shannon) modems
 *
 * Copyright (C) 2026 Herman van Hazendonk <github.com@herrie.org>
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
 * GNU General Public License for more details.
 */

#ifndef SLSI_IMS_SMS_H
#define SLSI_IMS_SMS_H

#include "slsi_radio_ext.h"

#include <binder_ext_sms.h>

/*
 * SMS over IMS. The modem sends and receives them on its own IMS
 * registration; the plugin only uses this while IMS is registered with
 * SMS (BINDER_EXT_SMS_INTERFACE_FLAG_IMS_REQUIRED) and falls back to
 * IRadio when this says RETRY.
 */
BinderExtSms* slsi_ims_sms_new(SlsiRadioExt* ext, int slot,
    const char* log_prefix);

#endif /* SLSI_IMS_SMS_H */
