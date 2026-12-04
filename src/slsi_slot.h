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

#ifndef SLSI_SLOT_H
#define SLSI_SLOT_H

#include "slsi_radio_ext.h"

#include <binder_ext_slot.h>
#include <radio_instance.h>

/*
 * Parameters (extPlugin = slsi:key=value;key=value):
 *
 *   hiddenMenu    minimal (default) or stock, see SlsiImsConfig
 *   radioExternalDevice
 *                 binder device with rild's radioExternal, /dev/hwbinder
 *   manufacturer, model, build, product, os, userAgent
 *                 what the modem tells the network about the device
 */
BinderExtSlot* slsi_slot_new(SlsiRadioExt* ext, RadioInstance* radio,
    GHashTable* params);

#endif /* SLSI_SLOT_H */
