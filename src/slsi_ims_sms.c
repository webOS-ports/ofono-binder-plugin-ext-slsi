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

#include "slsi_ims_sms.h"
#include "slsi_ids.h"
#include "slsi_prop.h"
#include "slsi_sms_msg.h"

#include <binder_ext_sms_impl.h>

#include <gutil_log.h>

#include <string.h>

/* An SMS on its way, or one waiting for its ack */
typedef struct slsi_ims_sms_send {
    struct slsi_ims_sms* self;
    guint id;           /* radio_ext's request id */
    BinderExtSmsSendFunc complete;
    GDestroyNotify destroy;
    void* user_data;
} SlsiImsSmsSend;

typedef struct slsi_ims_sms_report {
    guint tpid;
    int mr;
} SlsiImsSmsReport;

enum slsi_ims_sms_ext_events {
    EXT_EVENT_NEW_SMS,
    EXT_EVENT_STATUS_REPORT,
    EXT_EVENT_CONNECTED,
    EXT_EVENT_RADIO_STATE,
    EXT_EVENT_COUNT
};

typedef GObjectClass SlsiImsSmsClass;
typedef struct slsi_ims_sms {
    GObject parent;
    SlsiRadioExt* ext;
    int slot;
    char* log_prefix;
    gulong ext_id[EXT_EVENT_COUNT];
    GHashTable* sends;      /* id => SlsiImsSmsSend */
    GQueue incoming;        /* tpids, waiting for ack_incoming */
    GSList* reports;        /* SlsiImsSmsReport, for ack_report */
} SlsiImsSms;

static void slsi_ims_sms_iface_init(BinderExtSmsInterface* iface);
GType slsi_ims_sms_get_type(void) G_GNUC_INTERNAL;
G_DEFINE_TYPE_WITH_CODE(SlsiImsSms, slsi_ims_sms, G_TYPE_OBJECT,
G_IMPLEMENT_INTERFACE(BINDER_EXT_TYPE_SMS, slsi_ims_sms_iface_init))

#define THIS_TYPE slsi_ims_sms_get_type()
#define THIS(obj) G_TYPE_CHECK_INSTANCE_CAST(obj, THIS_TYPE, SlsiImsSms)
#define PARENT_CLASS slsi_ims_sms_parent_class

enum slsi_ims_sms_signal {
    SIGNAL_INCOMING,
    SIGNAL_REPORT,
    SIGNAL_COUNT
};

#define SIGNAL_INCOMING_NAME "slsi-ims-sms-incoming"
#define SIGNAL_REPORT_NAME "slsi-ims-sms-report"

static guint slsi_ims_sms_signals[SIGNAL_COUNT] = { 0 };

#define DBG_(self,fmt,args...) GDEBUG("%s" fmt, (self)->log_prefix, ##args)
#define INFO_(self,fmt,args...) GINFO("%s" fmt, (self)->log_prefix, ##args)
#define WARN_(self,fmt,args...) GWARN("%s" fmt, (self)->log_prefix, ##args)

/* TP-FCS: unspecified error */
#define ACK_CAUSE_UNSPECIFIED 0xff
/* Set by rild from the SIM; Shannon's IMS service reads it (ImsSms) */
#define SLSI_SMS_SMSC_PROP "vendor.ril.sms.sim%d.smsc"

static
void
slsi_ims_sms_ack(
    SlsiImsSms* self,
    gboolean ok,
    guint tpid,
    guint cause)
{
    GBytes* bytes = slsi_sms_msg_ack(ok, tpid, cause);
    gsize len;
    const void* data = g_bytes_get_data(bytes, &len);

    /* Shannon's service ignores the answer */
    DBG_(self, "AIMS_SEND_SMS_ACK %s, tpid %u", ok ? "ok" : "error", tpid);
    slsi_radio_ext_request(self->ext, self->slot, SLSI_REQ_AIMS_SEND_SMS_ACK,
        data, len, NULL, NULL, NULL);
    g_bytes_unref(bytes);
}

/*==========================================================================*
 * Sending
 *==========================================================================*/

static
void
slsi_ims_sms_send_free(
    gpointer data)
{
    SlsiImsSmsSend* send = data;

    if (send->destroy) {
        send->destroy(send->user_data);
    }
    g_free(send);
}

static
BINDER_EXT_SMS_SEND_RESULT
slsi_ims_sms_result(
    SlsiImsSms* self,
    int status,
    const guint8* data,
    gsize len,
    guint* msg_ref)
{
    SlsiSmsSendResult result;
    int error_code;

    *msg_ref = 0;
    switch (status) {
    case SLSI_STATUS_SUCCESS:
        if (!slsi_sms_msg_parse_send_result(data, len, &result)) {
            WARN_(self, "AIMS_SEND_SMS: %u bytes, can't tell", (guint)len);
            /* It may well have gone; don't send it again */
            return BINDER_EXT_SMS_SEND_RESULT_ERROR_NO_RETRY;
        }
        *msg_ref = result.msg_ref;
        error_code = result.error_code;
        break;
    case SLSI_STATUS_TIMEOUT:
        /* No answer: it may have gone, a resend is up to oFono */
        WARN_(self, "AIMS_SEND_SMS: no answer");
        return BINDER_EXT_SMS_SEND_RESULT_ERROR_NETWORK_TIMEOUT;
    case SLSI_STATUS_DISCONNECTED:
    case SLSI_STATUS_SEND_FAILED:
        /* It didn't go */
        return BINDER_EXT_SMS_SEND_RESULT_RETRY;
    default:
        /* Shannon's service takes rild's status as the error code */
        error_code = status;
        break;
    }

    switch (slsi_sms_status(error_code)) {
    case SLSI_SMS_SENT:
        DBG_(self, "sent, reference %u", *msg_ref);
        return BINDER_EXT_SMS_SEND_RESULT_OK;
    case SLSI_SMS_ERROR:
        INFO_(self, "AIMS_SEND_SMS failed: %d", error_code);
        return BINDER_EXT_SMS_SEND_RESULT_ERROR;
    case SLSI_SMS_ERROR_RETRY:
    case SLSI_SMS_ERROR_FALLBACK:
        break;
    }
    /*
     * Shannon's service leaves both kinds of retry to the framework,
     * which tries IMS again or CS. The plugin tries IRadio, which is
     * the second.
     */
    INFO_(self, "AIMS_SEND_SMS failed: %d, trying another way", error_code);
    return BINDER_EXT_SMS_SEND_RESULT_RETRY;
}

static
void
slsi_ims_sms_send_resp(
    SlsiRadioExt* ext,
    int status,
    const guint8* data,
    gsize len,
    void* user_data)
{
    SlsiImsSmsSend* send = user_data;
    SlsiImsSms* self = send->self; /* Detached ones aren't answered */
    guint msg_ref;
    const BINDER_EXT_SMS_SEND_RESULT result = slsi_ims_sms_result(self,
        status, data, len, &msg_ref);

    /* The request's destroy, slsi_ims_sms_send_done, frees it */
    if (send->complete) {
        BinderExtSmsSendFunc complete = send->complete;

        send->complete = NULL;
        complete(BINDER_EXT_SMS(self), result, msg_ref, send->user_data);
    }
}

static
void
slsi_ims_sms_send_done(
    gpointer user_data)
{
    SlsiImsSmsSend* send = user_data;

    if (send->self && send->id) {
        /* The table owns it */
        g_hash_table_remove(send->self->sends, GUINT_TO_POINTER(send->id));
    } else if (send->self) {
        /* Failed at once: slsi_ims_sms_send frees it */
    } else {
        /* Detached by slsi_ims_sms_finalize */
        slsi_ims_sms_send_free(send);
    }
}

/*==========================================================================*
 * Receiving
 *==========================================================================*/

static
void
slsi_ims_sms_new_sms_ind(
    SlsiRadioExt* ext,
    int slot,
    guint msg_id,
    const guint8* data,
    gsize len,
    void* user_data)
{
    SlsiImsSms* self = THIS(user_data);
    SlsiSmsNew sms;

    if (!slsi_sms_msg_parse_new(data, len, &sms)) {
        WARN_(self, "bad AIMS_NEW_SMS, %u bytes", (guint)len);
    } else if (!g_signal_has_handler_pending(self,
        slsi_ims_sms_signals[SIGNAL_INCOMING], 0, FALSE)) {
        /* The network will send it again */
        WARN_(self, "nobody to take an SMS");
        slsi_ims_sms_ack(self, FALSE, sms.tpid, ACK_CAUSE_UNSPECIFIED);
    } else {
        INFO_(self, "incoming SMS, %u bytes", sms.pdu_len);
        g_queue_push_tail(&self->incoming, GUINT_TO_POINTER(sms.tpid + 1));
        g_signal_emit(self, slsi_ims_sms_signals[SIGNAL_INCOMING], 0,
            sms.pdu, sms.pdu_len);
    }
}

static
void
slsi_ims_sms_report_ind(
    SlsiRadioExt* ext,
    int slot,
    guint msg_id,
    const guint8* data,
    gsize len,
    void* user_data)
{
    SlsiImsSms* self = THIS(user_data);
    SlsiSmsNew sms;
    int mr = -1;

    if (slsi_sms_msg_parse_new(data, len, &sms)) {
        mr = slsi_sms_report_mr(sms.pdu, sms.pdu_len);
    }
    if (mr < 0) {
        WARN_(self, "bad AIMS_NEW_SMS_STATUS_REPORT, %u bytes", (guint)len);
    } else if (!g_signal_has_handler_pending(self,
        slsi_ims_sms_signals[SIGNAL_REPORT], 0, FALSE)) {
        WARN_(self, "nobody to take an SMS status report");
        slsi_ims_sms_ack(self, FALSE, sms.tpid, 0);
    } else {
        SlsiImsSmsReport* report = g_new(SlsiImsSmsReport, 1);

        INFO_(self, "SMS status report, reference %d", mr);
        report->tpid = sms.tpid;
        report->mr = mr;
        self->reports = g_slist_append(self->reports, report);
        g_signal_emit(self, slsi_ims_sms_signals[SIGNAL_REPORT], 0,
            sms.pdu, sms.pdu_len, (guint)mr);
    }
}

/*==========================================================================*
 * BinderExtSmsInterface
 *==========================================================================*/

/* What slsi_sms_msg_send() takes as an SC address, rather than none */
static
gboolean
slsi_ims_sms_sca_ok(
    const guint8* sca,
    gsize sca_len)
{
    return sca && sca_len >= 2 && sca[0] >= 1 && sca[0] < sca_len;
}

static
guint
slsi_ims_sms_send(
    BinderExtSms* sms,
    const char* smsc,
    const void* pdu,
    gsize pdu_len,
    guint msg_ref,
    BINDER_EXT_SMS_SEND_FLAGS flags,
    BinderExtSmsSendFunc complete,
    GDestroyNotify destroy,
    void* user_data)
{
    SlsiImsSms* self = THIS(sms);
    /*
     * The plugin passes the SC address octets of the PDU, length octet
     * first, as a string, or NULL for none.
     */
    const guint8* sca = (const guint8*)smsc;
    gsize sca_len = smsc ? strlen(smsc) : 0;
    guint8 sim_sca[SLSI_SMS_SCA_MAX + 1];
    const SLSI_REQ req = (flags & BINDER_EXT_SMS_SEND_EXPECT_MORE) ?
        SLSI_REQ_AIMS_SEND_EXPECT_MORE : SLSI_REQ_AIMS_SEND_SMS;
    GBytes* bytes;
    gsize len;
    const void* data;
    SlsiImsSmsSend* send;

    if (!pdu_len || pdu_len > SLSI_SMS_TPDU_MAX) {
        WARN_(self, "can't send a %u byte SMS", (guint)pdu_len);
        return 0;
    }
    if (!slsi_ims_sms_sca_ok(sca, sca_len)) {
        /*
         * oFono leaves the SC address to the SIM (or strlen() stopped at
         * a 0x00 octet of it). Over IMS the modem addresses the message
         * to the SC itself and refuses it with none (GENERIC_FAILURE,
         * T-Mobile US, Dec 2026), so do as Shannon's IMS service: use the
         * SIM's, which rild keeps in vendor.ril.sms.sim<slot>.smsc.
         */
        char* key = g_strdup_printf(SLSI_SMS_SMSC_PROP, self->slot);
        char* number = slsi_prop_get(key);

        DBG_(self, "SC address from %s%s", key, number ? "" : ": not set");
        sca_len = slsi_sms_sca_from_number(number, sim_sca);
        sca = sim_sca;
        g_free(number);
        g_free(key);
    }
    bytes = slsi_sms_msg_send(slsi_radio_ext_protocol(self->ext),
        sca, sca_len, pdu, pdu_len);
    data = g_bytes_get_data(bytes, &len);
    send = g_new0(SlsiImsSmsSend, 1);
    send->self = self;
    send->id = slsi_radio_ext_request(self->ext, self->slot, req, data, len,
        slsi_ims_sms_send_resp, slsi_ims_sms_send_done, send);
    g_bytes_unref(bytes);
    if (send->id) {
        DBG_(self, "%s, %u bytes", (req == SLSI_REQ_AIMS_SEND_SMS) ?
            "AIMS_SEND_SMS" : "AIMS_SEND_EXPECT_MORE", (guint)pdu_len);
        send->complete = complete;
        send->destroy = destroy;
        send->user_data = user_data;
        g_hash_table_insert(self->sends, GUINT_TO_POINTER(send->id), send);
        return send->id;
    } else {
        /* Not sent; slsi_ims_sms_send_done has been and left it */
        WARN_(self, "AIMS_SEND_SMS not sent");
        g_free(send);
        return 0;
    }
}

static
void
slsi_ims_sms_cancel(
    BinderExtSms* sms,
    guint id)
{
    SlsiImsSms* self = THIS(sms);
    const SlsiImsSmsSend* send = g_hash_table_lookup(self->sends,
        GUINT_TO_POINTER(id));

    if (send) {
        /* The modem may send it anyway; nobody hears about it */
        slsi_radio_ext_cancel(self->ext, id);
    }
}

static
void
slsi_ims_sms_ack_report(
    BinderExtSms* sms,
    guint msg_ref,
    gboolean ok)
{
    SlsiImsSms* self = THIS(sms);
    GSList* l;

    for (l = self->reports; l; l = l->next) {
        SlsiImsSmsReport* report = l->data;

        if (report->mr == (int)msg_ref) {
            self->reports = g_slist_delete_link(self->reports, l);
            /* Shannon's service: no cause for a report's failure */
            slsi_ims_sms_ack(self, ok, report->tpid, 0);
            g_free(report);
            return;
        }
    }
    WARN_(self, "no status report with reference %u to ack", msg_ref);
}

static
void
slsi_ims_sms_ack_incoming(
    BinderExtSms* sms,
    gboolean ok)
{
    SlsiImsSms* self = THIS(sms);
    const guint tpid = GPOINTER_TO_UINT(g_queue_pop_head(&self->incoming));

    if (tpid) {
        slsi_ims_sms_ack(self, ok, tpid - 1, ACK_CAUSE_UNSPECIFIED);
    } else {
        WARN_(self, "no SMS to ack");
    }
}

static
gulong
slsi_ims_sms_add_report_handler(
    BinderExtSms* sms,
    BinderExtSmsReportFunc handler,
    void* user_data)
{
    return G_LIKELY(handler) ? g_signal_connect(THIS(sms),
        SIGNAL_REPORT_NAME, G_CALLBACK(handler), user_data) : 0;
}

static
gulong
slsi_ims_sms_add_incoming_handler(
    BinderExtSms* sms,
    BinderExtSmsIncomingFunc handler,
    void* user_data)
{
    return G_LIKELY(handler) ? g_signal_connect(THIS(sms),
        SIGNAL_INCOMING_NAME, G_CALLBACK(handler), user_data) : 0;
}

static
void
slsi_ims_sms_remove_handler(
    BinderExtSms* sms,
    gulong id)
{
    if (G_LIKELY(id)) {
        g_signal_handler_disconnect(THIS(sms), id);
    }
}

static
void
slsi_ims_sms_iface_init(
    BinderExtSmsInterface* iface)
{
    iface->flags |= BINDER_EXT_SMS_INTERFACE_FLAG_IMS_SUPPORT |
        BINDER_EXT_SMS_INTERFACE_FLAG_IMS_REQUIRED;
    iface->version = BINDER_EXT_SMS_INTERFACE_VERSION;
    iface->send = slsi_ims_sms_send;
    iface->cancel = slsi_ims_sms_cancel;
    iface->ack_report = slsi_ims_sms_ack_report;
    iface->ack_incoming = slsi_ims_sms_ack_incoming;
    iface->add_report_handler = slsi_ims_sms_add_report_handler;
    iface->add_incoming_handler = slsi_ims_sms_add_incoming_handler;
    iface->remove_handler = slsi_ims_sms_remove_handler;
}

/*
 * The modem's ids for what came in belong to the modem, and to rild's
 * client, as they were: after either is gone an ack with one of them is
 * for nothing, and an id left in the queue would have every later SMS
 * acked with the one before it.
 */
static
void
slsi_ims_sms_forget(
    SlsiImsSms* self)
{
    if (!g_queue_is_empty(&self->incoming) || self->reports) {
        WARN_(self, "%u SMS and %u status reports left unacked",
            g_queue_get_length(&self->incoming),
            g_slist_length(self->reports));
        g_queue_clear(&self->incoming);
        g_slist_free_full(self->reports, g_free);
        self->reports = NULL;
    }
}

static
void
slsi_ims_sms_radio_state_ind(
    SlsiRadioExt* ext,
    int slot,
    guint msg_id,
    const guint8* data,
    gsize len,
    void* user_data)
{
    /* RADIO_STATE_UNAVAILABLE: a modem reset */
    if (len >= 4 && data[0] == 1 && !data[1] && !data[2] && !data[3]) {
        slsi_ims_sms_forget(THIS(user_data));
    }
}

static
void
slsi_ims_sms_connected(
    SlsiRadioExt* ext,
    gboolean connected,
    void* user_data)
{
    if (!connected) {
        slsi_ims_sms_forget(THIS(user_data));
    }
}

/*==========================================================================*
 * API
 *==========================================================================*/

BinderExtSms*
slsi_ims_sms_new(
    SlsiRadioExt* ext,
    int slot,
    const char* log_prefix)
{
    SlsiImsSms* self = g_object_new(THIS_TYPE, NULL);

    self->ext = slsi_radio_ext_ref(ext);
    self->slot = slot;
    self->log_prefix = (log_prefix && log_prefix[0]) ?
        g_strconcat(log_prefix, " ", NULL) : g_strdup("");
    self->ext_id[EXT_EVENT_NEW_SMS] =
        slsi_radio_ext_add_indication_handler(ext, slot,
            SLSI_IND_AIMS_NEW_SMS, slsi_ims_sms_new_sms_ind, self);
    self->ext_id[EXT_EVENT_STATUS_REPORT] =
        slsi_radio_ext_add_indication_handler(ext, slot,
            SLSI_IND_AIMS_NEW_SMS_STATUS_REPORT, slsi_ims_sms_report_ind,
            self);
    self->ext_id[EXT_EVENT_CONNECTED] =
        slsi_radio_ext_add_connected_handler(ext, slsi_ims_sms_connected,
            self);
    self->ext_id[EXT_EVENT_RADIO_STATE] =
        slsi_radio_ext_add_indication_handler(ext, slot,
            SLSI_IND_RADIO_STATE_CHANGED, slsi_ims_sms_radio_state_ind,
            self);
    return BINDER_EXT_SMS(self);
}

/*==========================================================================*
 * Internals
 *==========================================================================*/

static
void
slsi_ims_sms_init(
    SlsiImsSms* self)
{
    self->sends = g_hash_table_new_full(g_direct_hash, g_direct_equal, NULL,
        slsi_ims_sms_send_free);
    g_queue_init(&self->incoming);
}

static
void
slsi_ims_sms_finalize(
    GObject* object)
{
    SlsiImsSms* self = THIS(object);
    GList* sends = g_hash_table_get_values(self->sends);
    GList* l;

    slsi_radio_ext_remove_all_handlers(self->ext, self->ext_id);
    /*
     * Detach what's under way, then cancel it: its destroy frees it, now
     * or (if it's being answered right now) later.
     */
    g_hash_table_steal_all(self->sends);
    for (l = sends; l; l = l->next) {
        SlsiImsSmsSend* send = l->data;

        send->self = NULL;
        send->complete = NULL;
    }
    for (l = sends; l; l = l->next) {
        slsi_radio_ext_cancel(self->ext, ((SlsiImsSmsSend*)l->data)->id);
    }
    g_list_free(sends);
    g_hash_table_destroy(self->sends);
    g_queue_clear(&self->incoming);
    g_slist_free_full(self->reports, g_free);
    slsi_radio_ext_unref(self->ext);
    g_free(self->log_prefix);
    G_OBJECT_CLASS(PARENT_CLASS)->finalize(object);
}

static
void
slsi_ims_sms_class_init(
    SlsiImsSmsClass* klass)
{
    GType type = G_OBJECT_CLASS_TYPE(klass);

    G_OBJECT_CLASS(klass)->finalize = slsi_ims_sms_finalize;
    slsi_ims_sms_signals[SIGNAL_INCOMING] =
        g_signal_new(SIGNAL_INCOMING_NAME, type, G_SIGNAL_RUN_FIRST, 0,
            NULL, NULL, NULL, G_TYPE_NONE, 2, G_TYPE_POINTER, G_TYPE_UINT);
    slsi_ims_sms_signals[SIGNAL_REPORT] =
        g_signal_new(SIGNAL_REPORT_NAME, type, G_SIGNAL_RUN_FIRST, 0,
            NULL, NULL, NULL, G_TYPE_NONE, 3, G_TYPE_POINTER, G_TYPE_UINT,
            G_TYPE_UINT);
}
