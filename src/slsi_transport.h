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

#ifndef SLSI_TRANSPORT_H
#define SLSI_TRANSPORT_H

/*
 * What carries raw frames to and from rild: the HIDL
 * vendor.samsung_slsi.telephony.hardware.radioExternal service on the
 * phone (slsi_transport_hidl.c), a fake one in the unit tests. Frames are
 * passed as they are, segments included; SlsiRadioExt does the rest.
 */

#include <glib.h>

#define SLSI_SEGMENT_MAX 2048   /* larger payloads travel in segments */
#define SLSI_NO_SEGMENT (-1)

typedef struct slsi_transport SlsiTransport;

typedef struct slsi_transport_events {
    void (*connected)(gboolean connected, void* user_data);

    /* error is the rild status, 0 for success */
    void (*response)(int slot, int serial, int msg_id, int error,
        const guint8* data, gsize len, int seg_index, gsize total_len,
        void* user_data);
    void (*indication)(int slot, int msg_id, const guint8* data,
        gsize len, int seg_index, gsize total_len, void* user_data);
} SlsiTransportEvents;

typedef struct slsi_transport_funcs {
    void (*set_events)(SlsiTransport* t, const SlsiTransportEvents* events,
        void* user_data);
    gboolean (*is_connected)(SlsiTransport* t);

    /* seg_index is SLSI_NO_SEGMENT for an unsegmented frame */
    gboolean (*send)(SlsiTransport* t, int serial, int msg_id, int slot,
        const guint8* data, gsize len, int seg_index, gsize total_len);
    void (*free)(SlsiTransport* t);
} SlsiTransportFuncs;

struct slsi_transport {
    const SlsiTransportFuncs* funcs;
};

#endif /* SLSI_TRANSPORT_H */
