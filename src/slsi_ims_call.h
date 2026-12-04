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

#ifndef SLSI_IMS_CALL_H
#define SLSI_IMS_CALL_H

#include "slsi_radio_ext.h"

#include <binder_ext_call.h>

/*
 * VoLTE calls on the modem's IMS stack. The plugin only dials through
 * this while IMS is registered for voice
 * (BINDER_EXT_CALL_INTERFACE_FLAG_IMS_REQUIRED). Speech goes from the
 * modem to the audio DSP as for a CS call; nothing passes through here.
 */
BinderExtCall* slsi_ims_call_new(SlsiRadioExt* ext, int slot,
    const char* log_prefix);

/* How long to wait for the modem to take a step. For tests. */
void slsi_ims_call_set_timeout(BinderExtCall* call, guint ms);

#endif /* SLSI_IMS_CALL_H */
