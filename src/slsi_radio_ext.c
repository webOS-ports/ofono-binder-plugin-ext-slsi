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

#include "slsi_radio_ext.h"
#include <gutil_log.h>

#include <string.h>

#define DEFAULT_TIMEOUT_MS (20000)

/* No legitimate message comes anywhere near this */
#define SEGMENTED_MAX (1024 * 1024)

typedef void (*SlsiFunc)(void);

typedef struct slsi_segments {
    gsize total;
    gsize received;
    GTree* parts; /* index -> GBytes */
} SlsiSegments;

typedef struct slsi_request {
    SlsiRadioExt* ext;
    guint id; /* the serial */
    int slot;
    guint msg_id;
    guint timeout_id;
    SlsiSegments* segments;
    SlsiRadioExtResponseFunc func;
    GDestroyNotify destroy;
    void* user_data;
} SlsiRequest;

typedef enum slsi_handler_type {
    SLSI_HANDLER_INDICATION,
    SLSI_HANDLER_CONNECTED
} SLSI_HANDLER_TYPE;

typedef struct slsi_handler {
    gulong id;
    SLSI_HANDLER_TYPE type;
    int slot;
    guint msg_id;
    SlsiFunc func; /* NULL once removed */
    void* user_data;
} SlsiHandler;

struct slsi_radio_ext {
    gint refcount;
    SlsiTransport* transport;
    guint timeout_ms;
    SLSI_PROTOCOL protocol;
    int last_serial;
    gulong last_handler_id;
    GHashTable* requests;       /* serial -> SlsiRequest */
    GHashTable* ind_segments;   /* (slot, msg) -> SlsiSegments */
    GPtrArray* handlers;        /* SlsiHandler */
    guint dispatching;
    gboolean handlers_removed;
};

static
gint
slsi_segments_compare(
    gconstpointer a,
    gconstpointer b,
    gpointer data)
{
    const gint ia = GPOINTER_TO_INT(a), ib = GPOINTER_TO_INT(b);

    (void)data;
    return (ia > ib) - (ia < ib);
}

static
SlsiSegments*
slsi_segments_new(
    gsize total)
{
    SlsiSegments* s = g_new0(SlsiSegments, 1);

    s->total = total;
    s->parts = g_tree_new_full(slsi_segments_compare, NULL, NULL,
        (GDestroyNotify) g_bytes_unref);
    return s;
}

static
void
slsi_segments_free(
    gpointer data)
{
    SlsiSegments* s = data;

    if (s) {
        g_tree_destroy(s->parts);
        g_free(s);
    }
}

static
gboolean
slsi_segments_append(
    gpointer index,
    gpointer part,
    gpointer data)
{
    gsize len;
    const void* bytes = g_bytes_get_data(part, &len);

    (void)index;
    g_byte_array_append((GByteArray*)data, bytes, (guint)len);
    return FALSE;
}

/*
 * Adds a segment. Returns the whole message once everything arrived,
 * NULL until then. *bad is set when the segments do not add up; then the
 * caller drops the lot.
 */
static
GByteArray*
slsi_segments_add(
    SlsiSegments* s,
    int index,
    const guint8* data,
    gsize len,
    gsize total,
    gboolean* bad)
{
    *bad = FALSE;
    if (index < 0 || total != s->total || len > s->total ||
        g_tree_lookup(s->parts, GINT_TO_POINTER(index))) {
        *bad = TRUE;
        return NULL;
    }
    g_tree_insert(s->parts, GINT_TO_POINTER(index), g_bytes_new(data, len));
    s->received += len;
    if (s->received > s->total) {
        *bad = TRUE;
        return NULL;
    } else if (s->received == s->total) {
        GByteArray* all = g_byte_array_sized_new((guint)s->total);

        g_tree_foreach(s->parts, slsi_segments_append, all);
        return all;
    }
    return NULL;
}

static
void
slsi_request_finish(
    SlsiRequest* req)
{
    if (req->timeout_id) {
        g_source_remove(req->timeout_id);
        req->timeout_id = 0;
    }
    slsi_segments_free(req->segments);
    if (req->destroy) {
        req->destroy(req->user_data);
    }
    g_free(req);
}

static
void
slsi_request_complete(
    SlsiRequest* req,
    int status,
    const guint8* data,
    gsize len)
{
    SlsiRadioExt* ext = req->ext;

    /* Out of the table first: func may send or cancel */
    g_hash_table_steal(ext->requests, GUINT_TO_POINTER(req->id));
    if (req->timeout_id) {
        g_source_remove(req->timeout_id);
        req->timeout_id = 0;
    }
    if (req->func) {
        req->func(ext, status, data, len, req->user_data);
    }
    slsi_request_finish(req);
}

static
gboolean
slsi_request_timeout(
    gpointer data)
{
    SlsiRequest* req = data;
    SlsiRadioExt* ext = slsi_radio_ext_ref(req->ext);

    req->timeout_id = 0;
    GWARN("radioExternal request %u (msg %u, slot %d) timed out",
        req->id, req->msg_id, req->slot);
    slsi_request_complete(req, SLSI_STATUS_TIMEOUT, NULL, 0);
    slsi_radio_ext_unref(ext);
    return G_SOURCE_REMOVE;
}

static
void
slsi_handlers_compact(
    SlsiRadioExt* ext)
{
    if (!ext->dispatching && ext->handlers_removed) {
        guint i = 0;

        ext->handlers_removed = FALSE;
        while (i < ext->handlers->len) {
            SlsiHandler* h = g_ptr_array_index(ext->handlers, i);

            if (h->func) {
                i++;
            } else {
                g_ptr_array_remove_index(ext->handlers, i);
            }
        }
    }
}

static
void
slsi_radio_ext_dispatch_indication(
    SlsiRadioExt* ext,
    int slot,
    guint msg_id,
    const guint8* data,
    gsize len)
{
    const guint n = ext->handlers->len; /* not the ones added meanwhile */
    guint i;

    slsi_radio_ext_ref(ext);
    ext->dispatching++;
    for (i = 0; i < n; i++) {
        SlsiHandler* h = g_ptr_array_index(ext->handlers, i);

        if (h->func && h->type == SLSI_HANDLER_INDICATION &&
            (h->slot == SLSI_ANY_SLOT || h->slot == slot) &&
            (h->msg_id == SLSI_ANY_MSG || h->msg_id == msg_id)) {
            ((SlsiRadioExtIndicationFunc)h->func)(ext, slot, msg_id,
                data, len, h->user_data);
        }
    }
    ext->dispatching--;
    slsi_handlers_compact(ext);
    slsi_radio_ext_unref(ext);
}

static
void
slsi_radio_ext_fail_all(
    SlsiRadioExt* ext,
    int status)
{
    GList* reqs = g_hash_table_get_values(ext->requests);
    GList* l;

    /* Each completion takes its request out of the table */
    for (l = reqs; l; l = l->next) {
        SlsiRequest* req = l->data;

        if (g_hash_table_lookup(ext->requests, GUINT_TO_POINTER(req->id))
            == req) {
            slsi_request_complete(req, status, NULL, 0);
        }
    }
    g_list_free(reqs);
}

static
void
slsi_radio_ext_on_connected(
    gboolean connected,
    void* user_data)
{
    SlsiRadioExt* ext = slsi_radio_ext_ref(user_data);
    guint n, i;

    GINFO("radioExternal %s", connected ? "connected" : "gone");
    if (!connected) {
        g_hash_table_remove_all(ext->ind_segments);
        slsi_radio_ext_fail_all(ext, SLSI_STATUS_DISCONNECTED);
    }
    n = ext->handlers->len;
    ext->dispatching++;
    for (i = 0; i < n; i++) {
        SlsiHandler* h = g_ptr_array_index(ext->handlers, i);

        if (h->func && h->type == SLSI_HANDLER_CONNECTED) {
            ((SlsiRadioExtConnectedFunc)h->func)(ext, connected,
                h->user_data);
        }
    }
    ext->dispatching--;
    slsi_handlers_compact(ext);
    slsi_radio_ext_unref(ext);
}

static
void
slsi_radio_ext_on_response(
    int slot,
    int serial,
    int msg_id,
    int error,
    const guint8* data,
    gsize len,
    int seg_index,
    gsize total_len,
    void* user_data)
{
    SlsiRadioExt* ext = user_data;
    SlsiRequest* req = g_hash_table_lookup(ext->requests,
        GUINT_TO_POINTER((guint)serial));

    if (!req) {
        GDEBUG("response to unknown serial %d (msg %d, slot %d)", serial,
            msg_id, slot);
        return;
    }

    if ((guint)msg_id != req->msg_id) {
        GWARN("response to serial %d is for msg %d, sent %u", serial,
            msg_id, req->msg_id);
    }

    slsi_radio_ext_ref(ext);
    if (seg_index == SLSI_NO_SEGMENT) {
        slsi_request_complete(req, error, data, len);
    } else if (total_len > SEGMENTED_MAX) {
        GWARN("segmented response %d: %" G_GSIZE_FORMAT " bytes, too many",
            serial, total_len);
        slsi_request_complete(req, SLSI_STATUS_SEND_FAILED, NULL, 0);
    } else {
        GByteArray* all;
        gboolean bad;

        if (!req->segments) {
            req->segments = slsi_segments_new(total_len);
        }
        all = slsi_segments_add(req->segments, seg_index, data, len,
            total_len, &bad);
        if (bad) {
            GWARN("segments of response %d do not add up", serial);
            slsi_request_complete(req, SLSI_STATUS_SEND_FAILED, NULL, 0);
        } else if (all) {
            slsi_request_complete(req, error, all->data, all->len);
            g_byte_array_unref(all);
        }
    }
    slsi_radio_ext_unref(ext);
}

static
void
slsi_radio_ext_on_indication(
    int slot,
    int msg_id,
    const guint8* data,
    gsize len,
    int seg_index,
    gsize total_len,
    void* user_data)
{
    SlsiRadioExt* ext = user_data;
    gpointer key;
    SlsiSegments* s;
    GByteArray* all;
    gboolean bad;

    if (msg_id <= 0 || slot < 0) {
        GWARN("indication %d for slot %d ignored", msg_id, slot);
        return;
    }

    if (seg_index == SLSI_NO_SEGMENT) {
        slsi_radio_ext_dispatch_indication(ext, slot, (guint)msg_id,
            data, len);
        return;
    }

    if (total_len > SEGMENTED_MAX) {
        GWARN("segmented indication %d: %" G_GSIZE_FORMAT
            " bytes, too many", msg_id, total_len);
        return;
    }

    key = GUINT_TO_POINTER(((guint)slot << 16) | ((guint)msg_id & 0xffff));
    s = g_hash_table_lookup(ext->ind_segments, key);
    if (!s || s->total != total_len) {
        /* A new message, or a new one before the last finished */
        s = slsi_segments_new(total_len);
        g_hash_table_replace(ext->ind_segments, key, s);
    }
    all = slsi_segments_add(s, seg_index, data, len, total_len, &bad);
    if (bad) {
        GWARN("segments of indication %d do not add up", msg_id);
        g_hash_table_remove(ext->ind_segments, key);
    } else if (all) {
        g_hash_table_remove(ext->ind_segments, key);
        slsi_radio_ext_dispatch_indication(ext, slot, (guint)msg_id,
            all->data, all->len);
        g_byte_array_unref(all);
    }
}

static const SlsiTransportEvents slsi_radio_ext_events = {
    slsi_radio_ext_on_connected,
    slsi_radio_ext_on_response,
    slsi_radio_ext_on_indication
};

SlsiRadioExt*
slsi_radio_ext_new(
    SlsiTransport* transport)
{
    SlsiRadioExt* ext = g_new0(SlsiRadioExt, 1);

    g_atomic_int_set(&ext->refcount, 1);
    ext->transport = transport;
    ext->timeout_ms = DEFAULT_TIMEOUT_MS;
    ext->protocol = SLSI_PROTOCOL_1;
    ext->requests = g_hash_table_new(g_direct_hash, g_direct_equal);
    ext->ind_segments = g_hash_table_new_full(g_direct_hash,
        g_direct_equal, NULL, slsi_segments_free);
    ext->handlers = g_ptr_array_new_with_free_func(g_free);
    transport->funcs->set_events(transport, &slsi_radio_ext_events, ext);
    return ext;
}

SlsiRadioExt*
slsi_radio_ext_ref(
    SlsiRadioExt* ext)
{
    if (ext) {
        g_atomic_int_inc(&ext->refcount);
    }
    return ext;
}

void
slsi_radio_ext_unref(
    SlsiRadioExt* ext)
{
    if (ext && g_atomic_int_dec_and_test(&ext->refcount)) {
        GList* reqs = g_hash_table_get_values(ext->requests);
        GList* l;

        /* Nobody is left to tell */
        ext->transport->funcs->set_events(ext->transport, NULL, NULL);
        g_hash_table_steal_all(ext->requests);
        for (l = reqs; l; l = l->next) {
            slsi_request_finish(l->data);
        }
        g_list_free(reqs);
        g_hash_table_destroy(ext->requests);
        g_hash_table_destroy(ext->ind_segments);
        g_ptr_array_free(ext->handlers, TRUE);
        ext->transport->funcs->free(ext->transport);
        g_free(ext);
    }
}

gboolean
slsi_radio_ext_is_connected(
    SlsiRadioExt* ext)
{
    return ext && ext->transport->funcs->is_connected(ext->transport);
}

void
slsi_radio_ext_set_timeout(
    SlsiRadioExt* ext,
    guint ms)
{
    if (ext) {
        ext->timeout_ms = ms ? ms : DEFAULT_TIMEOUT_MS;
    }
}

void
slsi_radio_ext_set_protocol(
    SlsiRadioExt* ext,
    SLSI_PROTOCOL protocol)
{
    if (ext) {
        ext->protocol = protocol;
    }
}

SLSI_PROTOCOL
slsi_radio_ext_protocol(
    SlsiRadioExt* ext)
{
    return ext ? ext->protocol : SLSI_PROTOCOL_1;
}

static
int
slsi_radio_ext_next_serial(
    SlsiRadioExt* ext)
{
    do {
        ext->last_serial++;
        if (ext->last_serial <= 0) {
            ext->last_serial = 1;
        }
    } while (g_hash_table_contains(ext->requests,
        GUINT_TO_POINTER((guint)ext->last_serial)));
    return ext->last_serial;
}

static
gboolean
slsi_radio_ext_send(
    SlsiRadioExt* ext,
    int serial,
    int slot,
    guint msg_id,
    const guint8* data,
    gsize len)
{
    SlsiTransport* t = ext->transport;

    if (len <= SLSI_SEGMENT_MAX) {
        return t->funcs->send(t, serial, (int)msg_id, slot, data, len,
            SLSI_NO_SEGMENT, len);
    } else {
        gsize off = 0;
        int index = 0;

        while (off < len) {
            const gsize n = MIN(len - off, (gsize)SLSI_SEGMENT_MAX);

            if (!t->funcs->send(t, serial, (int)msg_id, slot, data + off,
                n, index, len)) {
                return FALSE;
            }
            off += n;
            index++;
        }
        return TRUE;
    }
}

guint
slsi_radio_ext_request(
    SlsiRadioExt* ext,
    int slot,
    guint msg_id,
    const void* data,
    gsize len,
    SlsiRadioExtResponseFunc func,
    GDestroyNotify destroy,
    void* user_data)
{
    SlsiRequest* req;
    int serial;

    if (!ext || !slsi_radio_ext_is_connected(ext) || len > SEGMENTED_MAX) {
        if (destroy) {
            destroy(user_data);
        }
        return 0;
    }

    serial = slsi_radio_ext_next_serial(ext);
    req = g_new0(SlsiRequest, 1);
    req->ext = ext;
    req->id = (guint)serial;
    req->slot = slot;
    req->msg_id = msg_id;
    req->func = func;
    req->destroy = destroy;
    req->user_data = user_data;
    g_hash_table_insert(ext->requests, GUINT_TO_POINTER(req->id), req);

    GDEBUG("> slot %d msg %u serial %d, %" G_GSIZE_FORMAT " bytes", slot,
        msg_id, serial, len);
    if (!slsi_radio_ext_send(ext, serial, slot, msg_id, data, len)) {
        GWARN("could not send msg %u to slot %d", msg_id, slot);
        req = g_hash_table_lookup(ext->requests,
            GUINT_TO_POINTER((guint)serial));
        if (req) {
            g_hash_table_steal(ext->requests, GUINT_TO_POINTER(req->id));
            req->func = NULL;
            slsi_request_finish(req);
        }
        return 0;
    }

    /*
     * The response may have come already (a fake transport answers at
     * once), and then req is gone: look it up by its serial, not through
     * the pointer.
     */
    req = g_hash_table_lookup(ext->requests, GUINT_TO_POINTER((guint)serial));
    if (req && !req->timeout_id) {
        req->timeout_id = g_timeout_add(ext->timeout_ms,
            slsi_request_timeout, req);
    }
    return (guint)serial;
}

void
slsi_radio_ext_cancel(
    SlsiRadioExt* ext,
    guint id)
{
    SlsiRequest* req;

    if (ext && id && (req = g_hash_table_lookup(ext->requests,
        GUINT_TO_POINTER(id))) != NULL) {
        g_hash_table_steal(ext->requests, GUINT_TO_POINTER(id));
        slsi_request_finish(req);
    }
}

static
gulong
slsi_radio_ext_add_handler(
    SlsiRadioExt* ext,
    SLSI_HANDLER_TYPE type,
    int slot,
    guint msg_id,
    SlsiFunc func,
    void* user_data)
{
    if (ext && func) {
        SlsiHandler* h = g_new0(SlsiHandler, 1);

        h->id = ++ext->last_handler_id;
        h->type = type;
        h->slot = slot;
        h->msg_id = msg_id;
        h->func = func;
        h->user_data = user_data;
        g_ptr_array_add(ext->handlers, h);
        return h->id;
    }
    return 0;
}

gulong
slsi_radio_ext_add_indication_handler(
    SlsiRadioExt* ext,
    int slot,
    guint msg_id,
    SlsiRadioExtIndicationFunc func,
    void* user_data)
{
    return slsi_radio_ext_add_handler(ext, SLSI_HANDLER_INDICATION, slot,
        msg_id, (SlsiFunc)func, user_data);
}

gulong
slsi_radio_ext_add_connected_handler(
    SlsiRadioExt* ext,
    SlsiRadioExtConnectedFunc func,
    void* user_data)
{
    return slsi_radio_ext_add_handler(ext, SLSI_HANDLER_CONNECTED,
        SLSI_ANY_SLOT, SLSI_ANY_MSG, (SlsiFunc)func, user_data);
}

void
slsi_radio_ext_remove_handler(
    SlsiRadioExt* ext,
    gulong id)
{
    if (ext && id) {
        guint i;

        for (i = 0; i < ext->handlers->len; i++) {
            SlsiHandler* h = g_ptr_array_index(ext->handlers, i);

            if (h->id == id) {
                h->func = NULL;
                ext->handlers_removed = TRUE;
                break;
            }
        }
        slsi_handlers_compact(ext);
    }
}

void
slsi_radio_ext_remove_handlers(
    SlsiRadioExt* ext,
    gulong* ids,
    guint count)
{
    guint i;

    for (i = 0; i < count; i++) {
        slsi_radio_ext_remove_handler(ext, ids[i]);
        ids[i] = 0;
    }
}
