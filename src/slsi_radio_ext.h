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

#ifndef SLSI_RADIO_EXT_H
#define SLSI_RADIO_EXT_H

/*
 * Requests to and indications from the modem's IMS stack, through rild's
 * radioExternal service. One per process: rild sends every indication to
 * every client, for both SIM slots, so the slots share it.
 */

#include "slsi_transport.h"
#include "slsi_ids.h"

typedef struct slsi_radio_ext SlsiRadioExt;

/* Outcomes that are not rild's: negative, rild's own status is >= 0 */
#define SLSI_STATUS_SUCCESS 0
#define SLSI_STATUS_TIMEOUT (-1)
#define SLSI_STATUS_DISCONNECTED (-2)
#define SLSI_STATUS_SEND_FAILED (-3)

#define SLSI_ANY_SLOT (-1)
#define SLSI_ANY_MSG 0

typedef void (*SlsiRadioExtResponseFunc)(SlsiRadioExt* ext, int status,
    const guint8* data, gsize len, void* user_data);
typedef void (*SlsiRadioExtIndicationFunc)(SlsiRadioExt* ext, int slot,
    guint msg_id, const guint8* data, gsize len, void* user_data);
typedef void (*SlsiRadioExtConnectedFunc)(SlsiRadioExt* ext,
    gboolean connected, void* user_data);

/* Takes the transport */
SlsiRadioExt* slsi_radio_ext_new(SlsiTransport* transport);
SlsiRadioExt* slsi_radio_ext_ref(SlsiRadioExt* ext);
void slsi_radio_ext_unref(SlsiRadioExt* ext);
gboolean slsi_radio_ext_is_connected(SlsiRadioExt* ext);
void slsi_radio_ext_set_timeout(SlsiRadioExt* ext, guint ms);
void slsi_radio_ext_set_protocol(SlsiRadioExt* ext, SLSI_PROTOCOL protocol);
SLSI_PROTOCOL slsi_radio_ext_protocol(SlsiRadioExt* ext);

/*
 * Returns the request id, 0 if it could not be sent; then func is not
 * called, but destroy is. func gets SLSI_STATUS_* or rild's status.
 */
guint slsi_radio_ext_request(SlsiRadioExt* ext, int slot, guint msg_id,
    const void* data, gsize len, SlsiRadioExtResponseFunc func,
    GDestroyNotify destroy, void* user_data);

/* func is not called for a cancelled request, destroy is */
void slsi_radio_ext_cancel(SlsiRadioExt* ext, guint id);

gulong slsi_radio_ext_add_indication_handler(SlsiRadioExt* ext, int slot,
    guint msg_id, SlsiRadioExtIndicationFunc func, void* user_data);
gulong slsi_radio_ext_add_connected_handler(SlsiRadioExt* ext,
    SlsiRadioExtConnectedFunc func, void* user_data);
void slsi_radio_ext_remove_handler(SlsiRadioExt* ext, gulong id);
void slsi_radio_ext_remove_handlers(SlsiRadioExt* ext, gulong* ids,
    guint count);

#define slsi_radio_ext_remove_all_handlers(ext, ids) \
    slsi_radio_ext_remove_handlers(ext, ids, G_N_ELEMENTS(ids))

#endif /* SLSI_RADIO_EXT_H */
