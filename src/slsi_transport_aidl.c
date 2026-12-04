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

/*
 * rild's AIDL vendor.samsung_slsi.telephony.hardware.radioExternal service,
 * instance "default", on /dev/binder, as Pixel 10 (frankel and its
 * siblings) serve it in place of the HIDL one. Version 1, interface hash
 * 62c86cf5f8f15456f451d2241b4f21b10627e514, as in ShannonIms's stubs and
 * the vendor's radioExternal-V1-ndk.so of frankel CP4A.261205.008.B3.
 *
 * IOemSlsiRadioExternal
 *   1 oneway clearResponseFunctions(int clientId)
 *   2 oneway sendRequestRaw(int serial, int clientId, int rilcMsgId,
 *            int slotId, byte[] data)
 *   3 oneway sendRequestRawSegment(... same ..., int segIndex,
 *            int totalLen)
 *   5 int setResponseFunctions(IOemSlsiRadioExternalRes,
 *            IOemSlsiRadioExternalInd, String clientName)
 *     (returns the client id; ShannonIms names itself "IMSSVC<slot>")
 *
 * IOemSlsiRadioExternalRes (ours)
 *   1 sendRequestRawResponse(RadioExternalResponseInfo info, byte[] data)
 *   2 sendRequestRawResponseSeg(info, byte[] data, int segIndex,
 *            int totalLen)
 *   RadioExternalResponseInfo: int slotId, serial, rilcMsgId, length, error
 *
 * IOemSlsiRadioExternalInd (ours)
 *   1 rilExternalRawIndication(int rilcMsgId, int slotId, byte[] data)
 *   2 rilExternalRawIndicationSeg(int rilcMsgId, int slotId, byte[] data,
 *            int segIndex, int totalLen)
 *
 * Unlike HIDL, byte[] carries its own length, and a reply starts with the
 * status (an exception code, 0 for none).
 */

#include "slsi_transport_aidl.h"

#include <gbinder.h>
#include <gutil_log.h>

#define RADIO_EXT_PKG "vendor.samsung_slsi.telephony.hardware.radioExternal"
#define RADIO_EXT_IFACE RADIO_EXT_PKG ".IOemSlsiRadioExternal"
#define RADIO_EXT_RES_IFACE RADIO_EXT_PKG ".IOemSlsiRadioExternalRes"
#define RADIO_EXT_IND_IFACE RADIO_EXT_PKG ".IOemSlsiRadioExternalInd"
#define RADIO_EXT_NAME RADIO_EXT_IFACE "/default"
#define RADIO_EXT_CLIENT_NAME "LUNEOS"

#define AIDL_VERSION 1
#define AIDL_HASH "62c86cf5f8f15456f451d2241b4f21b10627e514"

/* Every AIDL interface answers these two */
#define AIDL_GET_INTERFACE_HASH 16777214
#define AIDL_GET_INTERFACE_VERSION 16777215

enum radio_ext_req {
    RADIO_EXT_REQ_CLEAR_RESPONSE_FUNCTIONS = 1,
    RADIO_EXT_REQ_SEND_RAW = 2,
    RADIO_EXT_REQ_SEND_RAW_SEGMENT = 3,
    RADIO_EXT_REQ_SET_RESPONSE_FUNCTIONS = 5
};

enum radio_ext_cb {
    RADIO_EXT_CB_RAW = 1,
    RADIO_EXT_CB_RAW_SEG = 2
};

typedef struct radio_external_response_info {
    gint32 slot_id;
    gint32 serial;
    gint32 rilc_msg_id;
    gint32 length;
    gint32 error;
} RadioExternalResponseInfo;

G_STATIC_ASSERT(sizeof(RadioExternalResponseInfo) == 20);

typedef struct slsi_transport_aidl {
    SlsiTransport t;
    const SlsiTransportEvents* events;
    void* events_data;
    GBinderServiceManager* sm;
    GBinderRemoteObject* remote;
    GBinderClient* client;
    GBinderLocalObject* res;
    GBinderLocalObject* ind;
    gulong reg_id;
    gulong death_id;
    gint32 client_id;
    gboolean connected;
} SlsiTransportAidl;

static
SlsiTransportAidl*
slsi_transport_aidl_cast(
    SlsiTransport* t)
{
    return (SlsiTransportAidl*)t;
}

static
const guint8*
slsi_transport_aidl_read_bytes(
    GBinderReader* reader,
    gsize* len)
{
    gsize n = 0;
    const void* data = gbinder_reader_read_byte_array(reader, &n);

    /* An empty array reads as NULL with n == 0; a null one fails too */
    if (!data && n) {
        return NULL;
    }
    *len = n;
    return data ? data : (const guint8*)"";
}

/*
 * The reply to a call that isn't oneway: no exception, then what the
 * transaction returns, if anything. NULL for oneway calls.
 */
static
GBinderLocalReply*
slsi_transport_aidl_reply(
    GBinderLocalObject* obj,
    guint code,
    guint flags)
{
    GBinderLocalReply* reply;

    if (flags & GBINDER_TX_FLAG_ONEWAY) {
        return NULL;
    }
    reply = gbinder_local_object_new_reply(obj);
    gbinder_local_reply_append_int32(reply, 0);
    if (code == AIDL_GET_INTERFACE_VERSION) {
        gbinder_local_reply_append_int32(reply, AIDL_VERSION);
    } else if (code == AIDL_GET_INTERFACE_HASH) {
        gbinder_local_reply_append_string16(reply, AIDL_HASH);
    }
    return reply;
}

/* FALSE for a request that isn't for iface: status is then set */
static
gboolean
slsi_transport_aidl_check_iface(
    GBinderRemoteRequest* req,
    const char* iface,
    int* status)
{
    const char* got = gbinder_remote_request_interface(req);

    if (g_strcmp0(got, iface)) {
        GWARN("radioExternal: %s on unexpected interface %s", iface, got);
        *status = GBINDER_STATUS_FAILED;
        return FALSE;
    }
    *status = GBINDER_STATUS_OK;
    return TRUE;
}

/* Reads the segment index and total, for a segmented frame */
static
gboolean
slsi_transport_aidl_read_seg(
    GBinderReader* reader,
    gint32* seg,
    gint32* total)
{
    return gbinder_reader_read_int32(reader, seg) &&
        gbinder_reader_read_int32(reader, total) &&
        *seg >= 0 && *total >= 0;
}

static
GBinderLocalReply*
slsi_transport_aidl_res_handler(
    GBinderLocalObject* obj,
    GBinderRemoteRequest* req,
    guint code,
    guint flags,
    int* status,
    void* user_data)
{
    SlsiTransportAidl* self = user_data;

    if (!slsi_transport_aidl_check_iface(req, RADIO_EXT_RES_IFACE, status)) {
        return NULL;
    }

    if (code == RADIO_EXT_CB_RAW || code == RADIO_EXT_CB_RAW_SEG) {
        GBinderReader reader;
        const RadioExternalResponseInfo* info;
        const guint8* data = NULL;
        gsize size = 0, len = 0;
        gint32 seg = SLSI_NO_SEGMENT, total = 0;

        gbinder_remote_request_init_reader(req, &reader);
        info = gbinder_reader_read_parcelable(&reader, &size);
        if (info && size >= sizeof(*info)) {
            data = slsi_transport_aidl_read_bytes(&reader, &len);
        }
        if (data && code == RADIO_EXT_CB_RAW_SEG &&
            !slsi_transport_aidl_read_seg(&reader, &seg, &total)) {
            data = NULL;
        }
        if (!data) {
            GWARN("radioExternal: unreadable response (%u)", code);
        } else if (self->events) {
            self->events->response(info->slot_id, info->serial,
                info->rilc_msg_id, info->error, data, len, seg,
                code == RADIO_EXT_CB_RAW_SEG ? (gsize)total : len,
                self->events_data);
        }
    } else if (code != AIDL_GET_INTERFACE_VERSION &&
        code != AIDL_GET_INTERFACE_HASH) {
        GDEBUG("radioExternal response code %u ignored", code);
    }
    return slsi_transport_aidl_reply(obj, code, flags);
}

static
GBinderLocalReply*
slsi_transport_aidl_ind_handler(
    GBinderLocalObject* obj,
    GBinderRemoteRequest* req,
    guint code,
    guint flags,
    int* status,
    void* user_data)
{
    SlsiTransportAidl* self = user_data;

    if (!slsi_transport_aidl_check_iface(req, RADIO_EXT_IND_IFACE, status)) {
        return NULL;
    }

    if (code == RADIO_EXT_CB_RAW || code == RADIO_EXT_CB_RAW_SEG) {
        GBinderReader reader;
        gint32 msg_id, slot, seg = SLSI_NO_SEGMENT, total = 0;
        const guint8* data = NULL;
        gsize len = 0;

        gbinder_remote_request_init_reader(req, &reader);
        if (gbinder_reader_read_int32(&reader, &msg_id) &&
            gbinder_reader_read_int32(&reader, &slot)) {
            data = slsi_transport_aidl_read_bytes(&reader, &len);
        }
        if (data && code == RADIO_EXT_CB_RAW_SEG &&
            !slsi_transport_aidl_read_seg(&reader, &seg, &total)) {
            data = NULL;
        }
        if (!data) {
            GWARN("radioExternal: unreadable indication (%u)", code);
        } else if (self->events) {
            self->events->indication(slot, msg_id, data, len, seg,
                code == RADIO_EXT_CB_RAW_SEG ? (gsize)total : len,
                self->events_data);
        }
    } else if (code != AIDL_GET_INTERFACE_VERSION &&
        code != AIDL_GET_INTERFACE_HASH) {
        GDEBUG("radioExternal indication code %u ignored", code);
    }
    return slsi_transport_aidl_reply(obj, code, flags);
}

static
void
slsi_transport_aidl_set_connected(
    SlsiTransportAidl* self,
    gboolean connected)
{
    if (self->connected != connected) {
        self->connected = connected;
        if (self->events) {
            self->events->connected(connected, self->events_data);
        }
    }
}

static
void
slsi_transport_aidl_drop(
    SlsiTransportAidl* self)
{
    if (self->remote) {
        gbinder_remote_object_remove_handler(self->remote, self->death_id);
        self->death_id = 0;
        gbinder_remote_object_unref(self->remote);
        self->remote = NULL;
    }
    gbinder_client_unref(self->client);
    self->client = NULL;
    self->client_id = -1;
}

static
void
slsi_transport_aidl_died(
    GBinderRemoteObject* obj,
    void* user_data)
{
    SlsiTransportAidl* self = user_data;

    (void)obj;
    GWARN("radioExternal died");
    slsi_transport_aidl_drop(self);
    slsi_transport_aidl_set_connected(self, FALSE);
}

static
void
slsi_transport_aidl_connect(
    SlsiTransportAidl* self)
{
    GBinderLocalRequest* req;
    GBinderRemoteReply* reply;
    GBinderWriter writer;
    GBinderReader reader;
    int status = 0;
    gint32 exception = -1, client_id = -1;

    if (self->client) {
        return;
    }

    self->remote = gbinder_servicemanager_get_service_sync(self->sm,
        RADIO_EXT_NAME, &status);
    if (!self->remote) {
        GDEBUG("%s not there (%d)", RADIO_EXT_NAME, status);
        return;
    }

    /* get_service_sync's object is the service manager's: keep our own */
    gbinder_remote_object_ref(self->remote);
    self->death_id = gbinder_remote_object_add_death_handler(self->remote,
        slsi_transport_aidl_died, self);
    self->client = gbinder_client_new(self->remote, RADIO_EXT_IFACE);

    req = gbinder_client_new_request(self->client);
    gbinder_local_request_init_writer(req, &writer);
    gbinder_writer_append_local_object(&writer, self->res);
    gbinder_writer_append_local_object(&writer, self->ind);
    gbinder_writer_append_string16(&writer, RADIO_EXT_CLIENT_NAME);
    reply = gbinder_client_transact_sync_reply(self->client,
        RADIO_EXT_REQ_SET_RESPONSE_FUNCTIONS, req, &status);
    gbinder_local_request_unref(req);

    if (reply) {
        gbinder_remote_reply_init_reader(reply, &reader);
        if (!gbinder_reader_read_int32(&reader, &exception) ||
            (!exception && !gbinder_reader_read_int32(&reader, &client_id))) {
            exception = -1;
        }
        gbinder_remote_reply_unref(reply);
    }

    if (status != GBINDER_STATUS_OK || exception != 0 || client_id < 0) {
        GERR("radioExternal setResponseFunctions failed (%d, %d, %d)",
            status, exception, client_id);
        slsi_transport_aidl_drop(self);
        return;
    }

    self->client_id = client_id;
    GINFO("radioExternal (AIDL) client %d", client_id);
    slsi_transport_aidl_set_connected(self, TRUE);
}

static
void
slsi_transport_aidl_registered(
    GBinderServiceManager* sm,
    const char* name,
    void* user_data)
{
    (void)sm;
    GDEBUG("%s registered", name);
    slsi_transport_aidl_connect(user_data);
}

static
void
slsi_transport_aidl_set_events(
    SlsiTransport* t,
    const SlsiTransportEvents* events,
    void* user_data)
{
    SlsiTransportAidl* self = slsi_transport_aidl_cast(t);

    self->events = events;
    self->events_data = user_data;
}

static
gboolean
slsi_transport_aidl_is_connected(
    SlsiTransport* t)
{
    return slsi_transport_aidl_cast(t)->connected;
}

static
gboolean
slsi_transport_aidl_send(
    SlsiTransport* t,
    int serial,
    int msg_id,
    int slot,
    const guint8* data,
    gsize len,
    int seg_index,
    gsize total_len)
{
    SlsiTransportAidl* self = slsi_transport_aidl_cast(t);
    GBinderLocalRequest* req;
    GBinderWriter writer;
    int status;

    if (!self->client || len > G_MAXINT32 || total_len > G_MAXINT32) {
        return FALSE;
    }

    req = gbinder_client_new_request(self->client);
    gbinder_local_request_init_writer(req, &writer);
    gbinder_writer_append_int32(&writer, serial);
    gbinder_writer_append_int32(&writer, self->client_id);
    gbinder_writer_append_int32(&writer, msg_id);
    gbinder_writer_append_int32(&writer, slot);
    gbinder_writer_append_byte_array(&writer, data, (gint32)len);
    if (seg_index != SLSI_NO_SEGMENT) {
        gbinder_writer_append_int32(&writer, seg_index);
        gbinder_writer_append_int32(&writer, (gint32)total_len);
    }
    status = gbinder_client_transact_sync_oneway(self->client,
        seg_index == SLSI_NO_SEGMENT ? RADIO_EXT_REQ_SEND_RAW :
        RADIO_EXT_REQ_SEND_RAW_SEGMENT, req);
    gbinder_local_request_unref(req);
    if (status != GBINDER_STATUS_OK) {
        GWARN("radioExternal send failed (%d)", status);
        return FALSE;
    }
    return TRUE;
}

static
void
slsi_transport_aidl_free(
    SlsiTransport* t)
{
    SlsiTransportAidl* self = slsi_transport_aidl_cast(t);

    if (self->client && self->client_id >= 0) {
        GBinderLocalRequest* req = gbinder_client_new_request(self->client);
        GBinderWriter writer;

        gbinder_local_request_init_writer(req, &writer);
        gbinder_writer_append_int32(&writer, self->client_id);
        gbinder_client_transact_sync_oneway(self->client,
            RADIO_EXT_REQ_CLEAR_RESPONSE_FUNCTIONS, req);
        gbinder_local_request_unref(req);
    }
    slsi_transport_aidl_drop(self);
    gbinder_servicemanager_remove_handler(self->sm, self->reg_id);
    gbinder_local_object_drop(self->res);
    gbinder_local_object_drop(self->ind);
    gbinder_servicemanager_unref(self->sm);
    g_free(self);
}

static const SlsiTransportFuncs slsi_transport_aidl_funcs = {
    slsi_transport_aidl_set_events,
    slsi_transport_aidl_is_connected,
    slsi_transport_aidl_send,
    slsi_transport_aidl_free
};

SlsiTransport*
slsi_transport_aidl_new(
    const char* dev)
{
    GBinderServiceManager* sm = gbinder_servicemanager_new(dev ? dev :
        "/dev/binder");
    SlsiTransportAidl* self;

    if (!sm) {
        GERR("no binder service manager on %s", dev ? dev : "/dev/binder");
        return NULL;
    }

    self = g_new0(SlsiTransportAidl, 1);
    self->t.funcs = &slsi_transport_aidl_funcs;
    self->sm = sm;
    self->client_id = -1;
    self->res = gbinder_servicemanager_new_local_object(sm,
        RADIO_EXT_RES_IFACE, slsi_transport_aidl_res_handler, self);
    self->ind = gbinder_servicemanager_new_local_object(sm,
        RADIO_EXT_IND_IFACE, slsi_transport_aidl_ind_handler, self);

    /* A vendor (VINTF) service only takes VINTF-stable callbacks */
    gbinder_local_object_set_stability(self->res, GBINDER_STABILITY_VINTF);
    gbinder_local_object_set_stability(self->ind, GBINDER_STABILITY_VINTF);

    /* Now, if rild is up; and every time it registers again */
    self->reg_id = gbinder_servicemanager_add_registration_handler(sm,
        RADIO_EXT_NAME, slsi_transport_aidl_registered, self);
    slsi_transport_aidl_connect(self);
    return &self->t;
}
