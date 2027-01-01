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

#ifndef SLSI_IMS_H
#define SLSI_IMS_H

#include "slsi_radio_ext.h"
#include "slsi_ims_msg.h"

#include <binder_ext_ims.h>

/*
 * VoLTE registration on the modem's IMS stack. The modem does SIP,
 * IMS-AKA and IPsec; this starts its IMS stack, asks the plugin for the
 * IMS data call once the network supports voice over PS, hands the
 * call's addresses and P-CSCF servers to the modem, and follows the
 * modem's registration state.
 */

/* Copies what it needs from config, which may be NULL */
BinderExtIms* slsi_ims_new(SlsiRadioExt* ext, int slot,
    const SlsiImsConfig* config, const char* log_prefix);

/* Whether the SIM is there and its applications are ready */
void slsi_ims_set_sim_ready(BinderExtIms* ims, gboolean ready);

/* Reads the VoWiFi tunnel's ims.env again (the file monitor does it) */
void slsi_ims_vowifi_reload(BinderExtIms* ims);

/*
 * Whether this slot has a call. While it has, and for a moment after, the
 * other slots of the same rild start no handover to Wi-Fi: with one radio
 * for all of them they have no voice over PS then, whatever LTE is like.
 */
void slsi_ims_set_in_call(BinderExtIms* ims, gboolean in_call);

/* How long after another slot's call no handover to Wi-Fi starts. For
 * tests. */
void slsi_ims_set_peer_call_timeout(BinderExtIms* ims, guint ms);
void slsi_ims_set_peer_wait(BinderExtIms* ims, guint ms);

/* How long a handover may take, and the wait after a failed one. For
 * tests. */
void slsi_ims_set_handover_timeouts(BinderExtIms* ims, guint ho_ms,
    guint ho_retry_ms);

/* Back-off limits (default 30 s doubling up to 30 min), and the time
 * allowed for a deregistration. retry_min_ms also caps the wait before
 * GET_IMS_SUPPORT_SERVICE is asked again (default 5 s). For tests. */
void slsi_ims_set_timeouts(BinderExtIms* ims, guint retry_min_ms,
    guint retry_max_ms, guint dereg_ms);

#endif /* SLSI_IMS_H */
