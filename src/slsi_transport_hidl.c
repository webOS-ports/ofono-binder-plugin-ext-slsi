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
 * rild's vendor.samsung_slsi.telephony.hardware.radioExternal@1.0 service,
 * instance "rilExternal", on hwbinder. The interface, from the HIDL proxy
 * classes in ShannonIms and the .hal files LineageOS publishes
 * (android_hardware_samsung_slsi-linaro_interfaces, Apache-2.0):
 *
 * IOemSlsiRadioExternal
 *   1 oneway sendRequestRaw(int32 serial, int32 clientId, int32 rilcMsgId,
 *            int32 slotId, int32 length, vec<int8> data)
 *   2 oneway sendRequestRawSegment(... same ..., int32 segIndex,
 *            int32 totalLen)
 *   3 setResponseFunctions(IOemSlsiRadioExternalRes, IOemSlsiRadioExternalInd)
 *            generates (int32 clientId)
 *   4 clearResponseFunctions(int32 clientId)
 *
 * IOemSlsiRadioExternalRes (ours)
 *   1 sendRequestRawResponse(RadioExternalResponseInfo info, vec<int8> data)
 *   2 sendRequestRawResponseSeg(info, vec<int8> data, int32 segIndex,
 *            int32 totalLen)
 *   RadioExternalResponseInfo: int32 slotId, serial, rilcMsgId, length, error
 *
 * IOemSlsiRadioExternalInd (ours)
 *   1 rilExternalRawIndication(int32 rilcMsgId, int32 slotId,
 *            vec<int8> data, int32 length)
 *   2 rilExternalRawIndicationSeg(int32 rilcMsgId, int32 slotId,
 *            vec<int8> data, int32 dataLen, int32 segIndex, int32 totalLen)
 */

#include "slsi_transport_hidl.h"

#include <gbinder.h>
#include <gutil_log.h>

#define RADIO_EXT_PKG "vendor.samsung_slsi.telephony.hardware.radioExternal@1.0"
#define RADIO_EXT_IFACE RADIO_EXT_PKG "::IOemSlsiRadioExternal"
#define RADIO_EXT_RES_IFACE RADIO_EXT_PKG "::IOemSlsiRadioExternalRes"
#define RADIO_EXT_IND_IFACE RADIO_EXT_PKG "::IOemSlsiRadioExternalInd"
#define RADIO_EXT_INSTANCE "rilExternal"
#define RADIO_EXT_FQNAME RADIO_EXT_IFACE "/" RADIO_EXT_INSTANCE

enum radio_ext_req {
    RADIO_EXT_REQ_SEND_RAW = 1,
    RADIO_EXT_REQ_SEND_RAW_SEGMENT = 2,
    RADIO_EXT_REQ_SET_RESPONSE_FUNCTIONS = 3,
    RADIO_EXT_REQ_CLEAR_RESPONSE_FUNCTIONS = 4
};

enum radio_ext_res {
    RADIO_EXT_RES_RAW = 1,
    RADIO_EXT_RES_RAW_SEG = 2
};

enum radio_ext_ind {
    RADIO_EXT_IND_RAW = 1,
    RADIO_EXT_IND_RAW_SEG = 2
};

typedef struct radio_external_response_info {
    gint32 slot_id;
    gint32 serial;
    gint32 rilc_msg_id;
    gint32 length;
    gint32 error;
} RadioExternalResponseInfo;

G_STATIC_ASSERT(sizeof(RadioExternalResponseInfo) == 20);

typedef struct slsi_transport_hidl {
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
} SlsiTransportHidl;

static
SlsiTransportHidl*
slsi_transport_hidl_cast(
    SlsiTransport* t)
{
    return (SlsiTransportHidl*)t;
}

static
const guint8*
slsi_transport_hidl_read_bytes(
    GBinderReader* reader,
    gsize* len)
{
    gsize count = 0, elemsize = 0;
    const void* data = gbinder_reader_read_hidl_vec(reader, &count,
        &elemsize);

    if (!data && count) {
        return NULL;
    }
    if (count && elemsize != 1) {
        GWARN("radioExternal: vec of %" G_GSIZE_FORMAT "-byte elements",
            elemsize);
        return NULL;
    }
    *len = count;
    return data ? data : (const guint8*)"";
}

static
GBinderLocalReply*
slsi_transport_hidl_res_handler(
    GBinderLocalObject* obj,
    GBinderRemoteRequest* req,
    guint code,
    guint flags,
    int* status,
    void* user_data)
{
    SlsiTransportHidl* self = user_data;
    const char* iface = gbinder_remote_request_interface(req);

    *status = GBINDER_STATUS_OK;
    if (g_strcmp0(iface, RADIO_EXT_RES_IFACE)) {
        GWARN("radioExternal response on unexpected interface %s", iface);
        *status = GBINDER_STATUS_FAILED;
        return NULL;
    }

    if (code == RADIO_EXT_RES_RAW || code == RADIO_EXT_RES_RAW_SEG) {
        GBinderReader reader;
        const RadioExternalResponseInfo* info;
        const guint8* data;
        gsize len = 0;
        gint32 seg = SLSI_NO_SEGMENT, total = 0;

        gbinder_remote_request_init_reader(req, &reader);
        info = gbinder_reader_read_hidl_struct(&reader,
            RadioExternalResponseInfo);
        data = info ? slsi_transport_hidl_read_bytes(&reader, &len) : NULL;
        if (data && code == RADIO_EXT_RES_RAW_SEG &&
            !(gbinder_reader_read_int32(&reader, &seg) &&
              gbinder_reader_read_int32(&reader, &total) &&
              seg >= 0 && total >= 0)) {
            data = NULL;
        }
        if (!data) {
            GWARN("radioExternal: unreadable response (%u)", code);
        } else if (self->events) {
            self->events->response(info->slot_id, info->serial,
                info->rilc_msg_id, info->error, data, len, seg,
                code == RADIO_EXT_RES_RAW_SEG ? (gsize)total : len,
                self->events_data);
        }
    } else {
        GDEBUG("radioExternal response code %u ignored", code);
    }
    return (flags & GBINDER_TX_FLAG_ONEWAY) ? NULL :
        gbinder_local_object_new_reply(obj);
}

static
GBinderLocalReply*
slsi_transport_hidl_ind_handler(
    GBinderLocalObject* obj,
    GBinderRemoteRequest* req,
    guint code,
    guint flags,
    int* status,
    void* user_data)
{
    SlsiTransportHidl* self = user_data;
    const char* iface = gbinder_remote_request_interface(req);

    *status = GBINDER_STATUS_OK;
    if (g_strcmp0(iface, RADIO_EXT_IND_IFACE)) {
        GWARN("radioExternal indication on unexpected interface %s", iface);
        *status = GBINDER_STATUS_FAILED;
        return NULL;
    }

    if (code == RADIO_EXT_IND_RAW || code == RADIO_EXT_IND_RAW_SEG) {
        GBinderReader reader;
        gint32 msg_id, slot, length, seg = SLSI_NO_SEGMENT, total = 0;
        const guint8* data = NULL;
        gsize len = 0;

        gbinder_remote_request_init_reader(req, &reader);
        if (gbinder_reader_read_int32(&reader, &msg_id) &&
            gbinder_reader_read_int32(&reader, &slot)) {
            data = slsi_transport_hidl_read_bytes(&reader, &len);
        }
        if (data && !gbinder_reader_read_int32(&reader, &length)) {
            data = NULL;
        }
        if (data && code == RADIO_EXT_IND_RAW_SEG &&
            !(gbinder_reader_read_int32(&reader, &seg) &&
              gbinder_reader_read_int32(&reader, &total) &&
              seg >= 0 && total >= 0)) {
            data = NULL;
        }
        if (!data) {
            GWARN("radioExternal: unreadable indication (%u)", code);
        } else if (self->events) {
            self->events->indication(slot, msg_id, data, len, seg,
                code == RADIO_EXT_IND_RAW_SEG ? (gsize)total : len,
                self->events_data);
        }
    } else {
        GDEBUG("radioExternal indication code %u ignored", code);
    }
    return (flags & GBINDER_TX_FLAG_ONEWAY) ? NULL :
        gbinder_local_object_new_reply(obj);
}

static
void
slsi_transport_hidl_set_connected(
    SlsiTransportHidl* self,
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
slsi_transport_hidl_drop(
    SlsiTransportHidl* self)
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
slsi_transport_hidl_died(
    GBinderRemoteObject* obj,
    void* user_data)
{
    SlsiTransportHidl* self = user_data;

    (void)obj;
    GWARN("radioExternal died");
    slsi_transport_hidl_drop(self);
    slsi_transport_hidl_set_connected(self, FALSE);
}

static
void
slsi_transport_hidl_connect(
    SlsiTransportHidl* self)
{
    GBinderLocalRequest* req;
    GBinderRemoteReply* reply;
    GBinderWriter writer;
    GBinderReader reader;
    int status = 0;
    gint32 hidl_status = -1, client_id = -1;

    if (self->client) {
        return;
    }

    self->remote = gbinder_servicemanager_get_service_sync(self->sm,
        RADIO_EXT_FQNAME, &status);
    if (!self->remote) {
        GDEBUG("%s not there (%d)", RADIO_EXT_FQNAME, status);
        return;
    }

    /* get_service_sync's object is the service manager's: keep our own */
    gbinder_remote_object_ref(self->remote);
    self->death_id = gbinder_remote_object_add_death_handler(self->remote,
        slsi_transport_hidl_died, self);
    self->client = gbinder_client_new(self->remote, RADIO_EXT_IFACE);

    req = gbinder_client_new_request(self->client);
    gbinder_local_request_init_writer(req, &writer);
    gbinder_writer_append_local_object(&writer, self->res);
    gbinder_writer_append_local_object(&writer, self->ind);
    reply = gbinder_client_transact_sync_reply(self->client,
        RADIO_EXT_REQ_SET_RESPONSE_FUNCTIONS, req, &status);
    gbinder_local_request_unref(req);

    if (reply) {
        gbinder_remote_reply_init_reader(reply, &reader);
        if (!gbinder_reader_read_int32(&reader, &hidl_status) ||
            !gbinder_reader_read_int32(&reader, &client_id)) {
            hidl_status = -1;
        }
        gbinder_remote_reply_unref(reply);
    }

    if (status != GBINDER_STATUS_OK || hidl_status != 0 || client_id < 0) {
        GERR("radioExternal setResponseFunctions failed (%d, %d, %d)",
            status, hidl_status, client_id);
        slsi_transport_hidl_drop(self);
        return;
    }

    self->client_id = client_id;
    GINFO("radioExternal client %d", client_id);
    slsi_transport_hidl_set_connected(self, TRUE);
}

static
void
slsi_transport_hidl_registered(
    GBinderServiceManager* sm,
    const char* name,
    void* user_data)
{
    (void)sm;
    GDEBUG("%s registered", name);
    slsi_transport_hidl_connect(user_data);
}

static
void
slsi_transport_hidl_set_events(
    SlsiTransport* t,
    const SlsiTransportEvents* events,
    void* user_data)
{
    SlsiTransportHidl* self = slsi_transport_hidl_cast(t);

    self->events = events;
    self->events_data = user_data;
}

static
gboolean
slsi_transport_hidl_is_connected(
    SlsiTransport* t)
{
    return slsi_transport_hidl_cast(t)->connected;
}

static
gboolean
slsi_transport_hidl_send(
    SlsiTransport* t,
    int serial,
    int msg_id,
    int slot,
    const guint8* data,
    gsize len,
    int seg_index,
    gsize total_len)
{
    SlsiTransportHidl* self = slsi_transport_hidl_cast(t);
    GBinderLocalRequest* req;
    GBinderWriter writer;
    int status;

    if (!self->client) {
        return FALSE;
    }

    req = gbinder_client_new_request(self->client);
    gbinder_local_request_init_writer(req, &writer);
    gbinder_writer_append_int32(&writer, serial);
    gbinder_writer_append_int32(&writer, self->client_id);
    gbinder_writer_append_int32(&writer, msg_id);
    gbinder_writer_append_int32(&writer, slot);
    gbinder_writer_append_int32(&writer, (gint32)len);
    gbinder_writer_append_hidl_vec(&writer, data, (guint)len, 1);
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
slsi_transport_hidl_free(
    SlsiTransport* t)
{
    SlsiTransportHidl* self = slsi_transport_hidl_cast(t);

    if (self->client && self->client_id >= 0) {
        GBinderLocalRequest* req = gbinder_client_new_request(self->client);
        GBinderWriter writer;

        gbinder_local_request_init_writer(req, &writer);
        gbinder_writer_append_int32(&writer, self->client_id);
        gbinder_remote_reply_unref(gbinder_client_transact_sync_reply(
            self->client, RADIO_EXT_REQ_CLEAR_RESPONSE_FUNCTIONS, req,
            NULL));
        gbinder_local_request_unref(req);
    }
    slsi_transport_hidl_drop(self);
    gbinder_servicemanager_remove_handler(self->sm, self->reg_id);
    gbinder_local_object_drop(self->res);
    gbinder_local_object_drop(self->ind);
    gbinder_servicemanager_unref(self->sm);
    g_free(self);
}

static const SlsiTransportFuncs slsi_transport_hidl_funcs = {
    slsi_transport_hidl_set_events,
    slsi_transport_hidl_is_connected,
    slsi_transport_hidl_send,
    slsi_transport_hidl_free
};

SlsiTransport*
slsi_transport_hidl_new(
    const char* dev)
{
    GBinderServiceManager* sm = gbinder_servicemanager_new(dev ? dev :
        "/dev/hwbinder");
    SlsiTransportHidl* self;

    if (!sm) {
        GERR("no binder service manager on %s", dev ? dev : "hwbinder");
        return NULL;
    }

    self = g_new0(SlsiTransportHidl, 1);
    self->t.funcs = &slsi_transport_hidl_funcs;
    self->sm = sm;
    self->client_id = -1;
    self->res = gbinder_servicemanager_new_local_object(sm,
        RADIO_EXT_RES_IFACE, slsi_transport_hidl_res_handler, self);
    self->ind = gbinder_servicemanager_new_local_object(sm,
        RADIO_EXT_IND_IFACE, slsi_transport_hidl_ind_handler, self);

    /* Now, if rild is up; and every time it registers again */
    self->reg_id = gbinder_servicemanager_add_registration_handler(sm,
        RADIO_EXT_FQNAME, slsi_transport_hidl_registered, self);
    slsi_transport_hidl_connect(self);
    return &self->t;
}
