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

#include "slsi_ims_call.h"
#include "slsi_call_msg.h"
#include "slsi_ids.h"

#include <binder_ext_call_impl.h>

#include <gutil_log.h>
#include <gutil_misc.h>

#include <string.h>

/*
 * What Shannon's IMS service (call/ImsCall, call/ImsCallManager) does,
 * for voice:
 *
 * MO: AIMS_DIAL. The modem picks the call id and says which in
 *     AIMS_CALL_STATUS DIALING; then ALERTING, ACTIVE, RELEASED. A dial
 *     here completes once the call is there, so that oFono doesn't hold a
 *     call that never came to be.
 * MT: AIMS_CALL_RING with the call id; AIMS_ANSWER (no id: the modem
 *     answers the one ringing) or AIMS_HANGUP to reject.
 * Hold and resume: AIMS_CALL_MANAGE, answered, then AIMS_CALL_MANAGE as
 *     an indication when it's done. Whether AIMS_CALL_STATUS comes first
 *     is not known (no trace yet), so either completes the step.
 * Merge: the active call goes on hold, then AIMS_CALL_MANAGE merge.
 * Conference: the modem makes a call of its own for it and names the
 *     calls in it in that call's AIMS_CALL_STATUS. Those stay the calls
 *     oFono knows; the conference's own is kept from it. Held, it's the
 *     conference's state that says so, its members are still listed as
 *     active. A merge with a conference there is refused (result 1, and
 *     the 9a's modem restarted soon after): one more call is held, added
 *     with AIMS_CONF_CALL_ADD_REMOVE_USER, and the conference resumed
 *     when the indication says it's in. AIMS_HANGUP for
 *     one of them fails (status 1, a Pixel 9a and a 6a, 29 Dec 2026):
 *     one party goes with AIMS_CONF_CALL_ADD_REMOVE_USER, done when its
 *     indication says so, one at a time; the conference ends with
 *     AIMS_HANGUP for its own call. oFono asks for each call apart, so
 *     the hang-ups of one turn of the main loop are taken together: all
 *     the parties means the conference.
 */

#define DEFAULT_TIMEOUT_MS  (30 * 1000)
#define CSFB_WINDOW_US      ((gint64)60 * G_USEC_PER_SEC)
#define CALL_ID_MAX         31  /* oFono keeps call ids in a 32-bit mask */

/* Q.850 causes after which it's the other end that went (or never came) */
#define CAUSE_NORMAL_CLEARING   16
#define CAUSE_USER_BUSY         17
#define CAUSE_NO_USER_RESPONDING 18
#define CAUSE_NO_ANSWER         19
#define CAUSE_CALL_REJECTED     21
/* CallReleaseReason: the network wants the call on CS */
#define CAUSE_TRY_CS_EMC_CALL   125
#define CAUSE_CSFB_REQ          128

typedef struct slsi_call {
    BinderExtCallInfo info;     /* info.call_id is oFono's */
    guint cp_id;                /* the modem's */
    char* number;
    char* name;
    gboolean local_hangup;
    gboolean was_active;
    gboolean party;             /* in the modem's conference */
} SlsiCall;

typedef enum slsi_call_step_type {
    STEP_REQUEST,   /* done when answered */
    STEP_MANAGE,    /* done when the modem says so */
    STEP_DIAL,      /* done when the call is there */
    STEP_TRANSFER,  /* done when the modem says so */
    STEP_CONF_ADD,  /* done when the modem says so */
    STEP_CONF_REMOVE /* done when the modem says so, or the call is gone */
} SLSI_CALL_STEP_TYPE;

typedef struct slsi_call_step {
    SLSI_CALL_STEP_TYPE type;
    SLSI_REQ req;
    GBytes* bytes;
    guint ss_type;      /* STEP_MANAGE */
    guint cp_id;        /* STEP_MANAGE, SLSI_CALL_ID_NONE for any */
} SlsiCallStep;

typedef struct slsi_call_op {
    struct slsi_ims_call* self;
    guint id;
    const char* name;
    GQueue steps;
    SlsiCallStep* step;     /* under way */
    guint req_id;
    gboolean waiting;       /* answered, waiting for the modem */
    guint party_id;         /* the conference's party to hang up, or 0 */
    guint timeout_id;
    BinderExtCallResultFunc complete;
    GDestroyNotify destroy;
    void* user_data;
} SlsiCallOp;

enum slsi_ims_call_ext_events {
    EXT_EVENT_CONNECTED,
    EXT_EVENT_RADIO_STATE,
    EXT_EVENT_RING,
    EXT_EVENT_STATUS,
    EXT_EVENT_MANAGE,
    EXT_EVENT_CONF_USER,
    EXT_EVENT_SSN,
    EXT_EVENT_RINGBACK,
    EXT_EVENT_SRVCC,
    EXT_EVENT_TRANSFER_RSP,
    EXT_EVENT_TRANSFER,
    EXT_EVENT_COUNT
};

typedef GObjectClass SlsiImsCallClass;
typedef struct slsi_ims_call {
    GObject parent;
    SlsiRadioExt* ext;
    int slot;
    char* log_prefix;
    gulong ext_id[EXT_EVENT_COUNT];
    GPtrArray* calls;           /* SlsiCall */
    GPtrArray* list;            /* BinderExtCallInfo*, NULL-terminated */
    GSList* ops;                /* SlsiCallOp */
    guint last_op_id;
    guint timeout_ms;
    SlsiCallOp* dial;           /* waiting for its call id */
    char* dial_number;
    gboolean dial_international;
    gint64 csfb_until;          /* dial on CS until then (monotonic) */
    GSList* party_ops;          /* hang-ups of parties, not begun */
    guint party_idle_id;
    SlsiCallOp* removing;       /* the party being removed */
} SlsiImsCall;

static void slsi_ims_call_iface_init(BinderExtCallInterface* iface);
GType slsi_ims_call_get_type(void) G_GNUC_INTERNAL;
G_DEFINE_TYPE_WITH_CODE(SlsiImsCall, slsi_ims_call, G_TYPE_OBJECT,
G_IMPLEMENT_INTERFACE(BINDER_EXT_TYPE_CALL, slsi_ims_call_iface_init))

#define THIS_TYPE slsi_ims_call_get_type()
#define THIS(obj) G_TYPE_CHECK_INSTANCE_CAST(obj, THIS_TYPE, SlsiImsCall)
#define PARENT_CLASS slsi_ims_call_parent_class

enum slsi_ims_call_signal {
    SIGNAL_CALLS_CHANGED,
    SIGNAL_DISCONNECT,
    SIGNAL_RING,
    SIGNAL_SSN,
    SIGNAL_RINGBACK,
    SIGNAL_COUNT
};

#define SIGNAL_CALLS_CHANGED_NAME "slsi-ims-call-calls-changed"
#define SIGNAL_DISCONNECT_NAME "slsi-ims-call-disconnect"
#define SIGNAL_RING_NAME "slsi-ims-call-ring"
#define SIGNAL_SSN_NAME "slsi-ims-call-ssn"
#define SIGNAL_RINGBACK_NAME "slsi-ims-call-ringback"

static guint slsi_ims_call_signals[SIGNAL_COUNT] = { 0 };

#define DBG_(self,fmt,args...) GDEBUG("%s" fmt, (self)->log_prefix, ##args)
#define INFO_(self,fmt,args...) GINFO("%s" fmt, (self)->log_prefix, ##args)
#define WARN_(self,fmt,args...) GWARN("%s" fmt, (self)->log_prefix, ##args)

static gboolean slsi_ims_call_op_next(SlsiCallOp* op);
static void slsi_ims_call_party_schedule(SlsiImsCall* self);

/*==========================================================================*
 * Calls
 *==========================================================================*/

static
void
slsi_call_free(
    gpointer data)
{
    SlsiCall* call = data;

    g_free(call->number);
    g_free(call->name);
    g_free(call);
}

static
SlsiCall*
slsi_ims_call_find_cp(
    SlsiImsCall* self,
    guint cp_id)
{
    guint i;

    for (i = 0; i < self->calls->len; i++) {
        SlsiCall* call = g_ptr_array_index(self->calls, i);

        if (call->cp_id == cp_id) {
            return call;
        }
    }
    return NULL;
}

static
SlsiCall*
slsi_ims_call_find_id(
    SlsiImsCall* self,
    guint call_id)
{
    guint i;

    for (i = 0; i < self->calls->len; i++) {
        SlsiCall* call = g_ptr_array_index(self->calls, i);

        if (call->info.call_id == call_id) {
            return call;
        }
    }
    return NULL;
}

/* The first shown call in this state */
static
SlsiCall*
slsi_ims_call_find_state(
    SlsiImsCall* self,
    BINDER_EXT_CALL_STATE state)
{
    guint i;

    for (i = 0; i < self->calls->len; i++) {
        SlsiCall* call = g_ptr_array_index(self->calls, i);

        if (call->info.state == state &&
            !(call->info.flags & BINDER_EXT_CALL_FLAG_MPTY)) {
            return call;
        }
    }
    return NULL;
}

/* A conference counts as one call: its own id */
static
SlsiCall*
slsi_ims_call_find_target(
    SlsiImsCall* self,
    BINDER_EXT_CALL_STATE state)
{
    guint i;

    for (i = 0; i < self->calls->len; i++) {
        SlsiCall* call = g_ptr_array_index(self->calls, i);

        if (call->info.state == state &&
            (call->info.flags & BINDER_EXT_CALL_FLAG_MPTY)) {
            return call;
        }
    }
    return slsi_ims_call_find_state(self, state);
}

static
guint
slsi_ims_call_new_id(
    SlsiImsCall* self)
{
    guint id;

    for (id = 1; id <= CALL_ID_MAX; id++) {
        if (!slsi_ims_call_find_id(self, id)) {
            return id;
        }
    }
    return 0;
}

static
void
slsi_ims_call_update_list(
    SlsiImsCall* self)
{
    guint i;

    g_ptr_array_set_size(self->list, 0);
    for (i = 0; i < self->calls->len; i++) {
        SlsiCall* call = g_ptr_array_index(self->calls, i);

        g_ptr_array_add(self->list, &call->info);
    }
    g_ptr_array_add(self->list, NULL);
}

static
void
slsi_ims_call_changed(
    SlsiImsCall* self)
{
    slsi_ims_call_update_list(self);
    g_signal_emit(self, slsi_ims_call_signals[SIGNAL_CALLS_CHANGED], 0);
}

static
void
slsi_ims_call_set_number(
    SlsiCall* call,
    const char* uri)
{
    gboolean international;

    g_free(call->number);
    call->number = slsi_call_number(uri, &international);
    call->info.number = call->number;
    call->info.toa = international ? BINDER_EXT_TOA_INTERNATIONAL :
        BINDER_EXT_TOA_LOCAL;
}

static
SlsiCall*
slsi_ims_call_add(
    SlsiImsCall* self,
    guint cp_id,
    BINDER_EXT_CALL_STATE state,
    gboolean incoming,
    const char* uri)
{
    const guint id = slsi_ims_call_new_id(self);

    if (id) {
        SlsiCall* call = g_new0(SlsiCall, 1);

        call->cp_id = cp_id;
        call->info.call_id = id;
        call->info.type = BINDER_EXT_CALL_TYPE_VOICE;
        call->info.state = state;
        call->info.flags = BINDER_EXT_CALL_FLAG_IMS |
            (incoming ? BINDER_EXT_CALL_FLAG_INCOMING : 0);
        slsi_ims_call_set_number(call, uri);
        g_ptr_array_add(self->calls, call);
        INFO_(self, "call %u (modem's %u) %s", id, cp_id,
            incoming ? "incoming" : "outgoing");
        return call;
    }
    WARN_(self, "no call id left for the modem's %u", cp_id);
    return NULL;
}

/* Says it's gone, then lets it go */
static
void
slsi_ims_call_remove(
    SlsiImsCall* self,
    SlsiCall* call,
    BINDER_EXT_CALL_DISCONNECT_REASON reason)
{
    const guint id = call->info.call_id;

    g_ptr_array_remove_fast(self->calls, call);
    /* get_calls mustn't give the handlers what's just been freed */
    slsi_ims_call_update_list(self);
    g_signal_emit(self, slsi_ims_call_signals[SIGNAL_DISCONNECT], 0, id,
        reason);
}

static
void
slsi_ims_call_send(
    SlsiImsCall* self,
    SLSI_REQ req,
    GBytes* bytes)
{
    gsize len;
    const void* data = g_bytes_get_data(bytes, &len);

    slsi_radio_ext_request(self->ext, self->slot, req, data, len, NULL,
        NULL, NULL);
    g_bytes_unref(bytes);
}

static
void
slsi_ims_call_frame_time(
    SlsiImsCall* self)
{
    /* Shannon's service sends it on DIALING and on a ring */
    slsi_ims_call_send(self, SLSI_REQ_AIMS_SET_FRAME_TIME,
        slsi_call_msg_frame_time((guint64)(g_get_real_time() / 1000)));
}

static
void
slsi_ims_call_media_state(
    SlsiImsCall* self,
    guint cp_id)
{
    /* Shannon's service sends it for audio calls too */
    slsi_ims_call_send(self, SLSI_REQ_AIMS_MEDIA_STATE_IND,
        slsi_call_msg_media_state(slsi_radio_ext_protocol(self->ext), cp_id));
}

/*==========================================================================*
 * Operations
 *==========================================================================*/

static
SlsiCallStep*
slsi_call_step_new(
    SLSI_CALL_STEP_TYPE type,
    SLSI_REQ req,
    GBytes* bytes)
{
    SlsiCallStep* step = g_new0(SlsiCallStep, 1);

    step->type = type;
    step->req = req;
    step->bytes = bytes;
    return step;
}

static
void
slsi_call_step_free(
    gpointer data)
{
    SlsiCallStep* step = data;

    if (step) {
        g_bytes_unref(step->bytes);
        g_free(step);
    }
}

static
SlsiCallOp*
slsi_ims_call_op_new(
    SlsiImsCall* self,
    const char* name)
{
    SlsiCallOp* op = g_new0(SlsiCallOp, 1);

    op->self = self;
    op->name = name;
    g_queue_init(&op->steps);
    return op;
}

static
void
slsi_ims_call_op_add(
    SlsiCallOp* op,
    SLSI_REQ req,
    GBytes* bytes)
{
    g_queue_push_tail(&op->steps, slsi_call_step_new(STEP_REQUEST, req,
        bytes));
}

static
void
slsi_ims_call_op_add_manage(
    SlsiCallOp* op,
    guint ss_type,
    guint cp_id)
{
    SlsiCallStep* step = slsi_call_step_new(STEP_MANAGE,
        SLSI_REQ_AIMS_CALL_MANAGE, slsi_call_msg_manage(ss_type, cp_id));

    step->ss_type = ss_type;
    step->cp_id = cp_id;
    g_queue_push_tail(&op->steps, step);
}

/* Stops whatever it's doing; calls nothing */
static
void
slsi_ims_call_op_stop(
    SlsiCallOp* op)
{
    SlsiImsCall* self = op->self;

    if (op->req_id) {
        const guint id = op->req_id;

        op->req_id = 0;
        slsi_radio_ext_cancel(self->ext, id);
    }
    gutil_source_clear(&op->timeout_id);
    if (self->dial == op) {
        self->dial = NULL;
    }
    self->party_ops = g_slist_remove(self->party_ops, op);
    if (self->removing == op) {
        /* The next party's turn */
        self->removing = NULL;
        slsi_ims_call_party_schedule(self);
    }
}

static
void
slsi_ims_call_op_free(
    SlsiCallOp* op)
{
    slsi_ims_call_op_stop(op);
    slsi_call_step_free(op->step);
    g_queue_clear_full(&op->steps, slsi_call_step_free);
    if (op->destroy) {
        op->destroy(op->user_data);
    }
    g_free(op);
}

static
void
slsi_ims_call_op_done(
    SlsiCallOp* op,
    BINDER_EXT_CALL_RESULT result)
{
    SlsiImsCall* self = op->self;
    BinderExtCallResultFunc complete = op->complete;

    if (result == BINDER_EXT_CALL_RESULT_OK) {
        DBG_(self, "%s done", op->name);
    } else {
        WARN_(self, "%s failed", op->name);
    }
    slsi_ims_call_op_stop(op);
    self->ops = g_slist_remove(self->ops, op);
    op->complete = NULL;
    g_object_ref(self);
    if (complete) {
        complete(BINDER_EXT_CALL(self), result, op->user_data);
    }
    slsi_ims_call_op_free(op);
    g_object_unref(self);
}

static
gboolean
slsi_ims_call_op_timeout(
    gpointer user_data)
{
    SlsiCallOp* op = user_data;

    op->timeout_id = 0;
    WARN_(op->self, "%s: the modem didn't say", op->name);
    slsi_ims_call_op_done(op, BINDER_EXT_CALL_RESULT_ERROR);
    return G_SOURCE_REMOVE;
}

/* The step under way is done */
static
void
slsi_ims_call_op_step_done(
    SlsiCallOp* op)
{
    op->waiting = FALSE;
    gutil_source_clear(&op->timeout_id);
    slsi_call_step_free(op->step);
    op->step = NULL;
    slsi_ims_call_op_next(op);
}

static
void
slsi_ims_call_op_resp(
    SlsiRadioExt* ext,
    int status,
    const guint8* data,
    gsize len,
    void* user_data)
{
    SlsiCallOp* op = user_data;
    SlsiImsCall* self = op->self;
    SlsiCallStep* step = op->step;

    op->req_id = 0;
    if (status != SLSI_STATUS_SUCCESS) {
        WARN_(self, "%s: request %u failed: %d", op->name, step->req,
            status);
        slsi_ims_call_op_done(op, BINDER_EXT_CALL_RESULT_ERROR);
        return;
    }
    switch (step->type) {
    case STEP_REQUEST:
        slsi_ims_call_op_step_done(op);
        return;
    case STEP_MANAGE:
        {
            SlsiCallManage resp;

            if (slsi_call_msg_parse_manage_resp(data, len, &resp) &&
                resp.result != 0) {
                WARN_(self, "%s: AIMS_CALL_MANAGE result %u, error %u",
                    op->name, resp.result, resp.error);
                slsi_ims_call_op_done(op, BINDER_EXT_CALL_RESULT_ERROR);
                return;
            }
        }
        break;
    case STEP_DIAL:
    case STEP_TRANSFER:
    case STEP_CONF_ADD:
    case STEP_CONF_REMOVE:
        break;
    }
    /* Now the modem has to do it */
    op->waiting = TRUE;
    op->timeout_id = g_timeout_add(self->timeout_ms,
        slsi_ims_call_op_timeout, op);
}

/* FALSE if that was the end of it, and op is gone */
static
gboolean
slsi_ims_call_op_next(
    SlsiCallOp* op)
{
    SlsiImsCall* self = op->self;
    SlsiCallStep* step = g_queue_pop_head(&op->steps);

    if (step) {
        gsize len;
        const void* data = g_bytes_get_data(step->bytes, &len);

        op->step = step;
        op->req_id = slsi_radio_ext_request(self->ext, self->slot,
            step->req, data, len, slsi_ims_call_op_resp, NULL, op);
        if (op->req_id) {
            return TRUE;
        }
        WARN_(self, "%s: can't send request %u", op->name, step->req);
        slsi_ims_call_op_done(op, BINDER_EXT_CALL_RESULT_ERROR);
    } else {
        slsi_ims_call_op_done(op, BINDER_EXT_CALL_RESULT_OK);
    }
    return FALSE;
}

static
void
slsi_ims_call_op_register(
    SlsiCallOp* op)
{
    SlsiImsCall* self = op->self;

    op->id = ++self->last_op_id;
    if (!op->id) {
        op->id = ++self->last_op_id;
    }
    self->ops = g_slist_append(self->ops, op);
}

/* Starts it, unless there's nothing to do */
static
guint
slsi_ims_call_op_start(
    SlsiCallOp* op,
    BinderExtCallResultFunc complete,
    GDestroyNotify destroy,
    void* user_data)
{
    SlsiImsCall* self = op->self;

    if (g_queue_is_empty(&op->steps) ||
        !slsi_radio_ext_is_connected(self->ext)) {
        DBG_(self, "can't %s", op->name);
        slsi_ims_call_op_free(op);
        return 0;
    }
    slsi_ims_call_op_register(op);
    /* Sent from an idle callback: complete is never called from here */
    op->complete = NULL;
    op->destroy = NULL;
    op->user_data = NULL;
    if (slsi_ims_call_op_next(op)) {
        op->complete = complete;
        op->destroy = destroy;
        op->user_data = user_data;
        return op->id;
    }
    /* Failed at once */
    return 0;
}

/* A step that waits for the modem, completed by an indication */
static
void
slsi_ims_call_manage_done(
    SlsiImsCall* self,
    guint ss_type,
    guint cp_id,
    gboolean ok)
{
    GSList* l;

    for (l = self->ops; l; l = l->next) {
        SlsiCallOp* op = l->data;
        const SlsiCallStep* step = op->step;

        if (op->waiting && step && step->type == STEP_MANAGE &&
            step->ss_type == ss_type && (step->cp_id == cp_id ||
            step->cp_id == SLSI_CALL_ID_NONE)) {
            if (ok) {
                slsi_ims_call_op_step_done(op);
            } else {
                slsi_ims_call_op_done(op, BINDER_EXT_CALL_RESULT_ERROR);
            }
            return;
        }
    }
}

static
void
slsi_ims_call_transfer_done(
    SlsiImsCall* self,
    gboolean ok)
{
    GSList* l;

    for (l = self->ops; l; l = l->next) {
        SlsiCallOp* op = l->data;

        if (op->waiting && op->step && op->step->type == STEP_TRANSFER) {
            if (ok) {
                slsi_ims_call_op_step_done(op);
            } else {
                slsi_ims_call_op_done(op, BINDER_EXT_CALL_RESULT_ERROR);
            }
            return;
        }
    }
}

/* The call is in the conference now, or the modem won't */
static
void
slsi_ims_call_conf_add_done(
    SlsiImsCall* self,
    gboolean ok)
{
    GSList* l;

    for (l = self->ops; l; l = l->next) {
        SlsiCallOp* op = l->data;

        if (op->waiting && op->step && op->step->type == STEP_CONF_ADD) {
            if (ok) {
                slsi_ims_call_op_step_done(op);
            } else {
                slsi_ims_call_op_done(op, BINDER_EXT_CALL_RESULT_ERROR);
            }
            return;
        }
    }
}

/* The party being removed is out, or the modem won't */
static
void
slsi_ims_call_conf_remove_done(
    SlsiImsCall* self,
    gboolean ok)
{
    SlsiCallOp* op = self->removing;

    if (op && op->step && op->step->type == STEP_CONF_REMOVE) {
        if (!ok) {
            slsi_ims_call_op_done(op, BINDER_EXT_CALL_RESULT_ERROR);
        } else {
            if (op->req_id) {
                /* Gone before the request was answered */
                const guint id = op->req_id;

                op->req_id = 0;
                slsi_radio_ext_cancel(self->ext, id);
            }
            slsi_ims_call_op_step_done(op);
        }
    }
}

/*==========================================================================*
 * Conference parties
 *==========================================================================*/

static
SlsiCall*
slsi_ims_call_find_conference(
    SlsiImsCall* self)
{
    guint i;

    for (i = 0; i < self->calls->len; i++) {
        SlsiCall* call = g_ptr_array_index(self->calls, i);

        if (call->info.flags & BINDER_EXT_CALL_FLAG_MPTY) {
            return call;
        }
    }
    return NULL;
}

/* A call that's up and in no conference */
static
SlsiCall*
slsi_ims_call_find_single(
    SlsiImsCall* self)
{
    guint i;

    for (i = 0; i < self->calls->len; i++) {
        SlsiCall* call = g_ptr_array_index(self->calls, i);

        if (!call->party && !(call->info.flags & BINDER_EXT_CALL_FLAG_MPTY) &&
            (call->info.state == BINDER_EXT_CALL_STATE_ACTIVE ||
            call->info.state == BINDER_EXT_CALL_STATE_HOLDING)) {
            return call;
        }
    }
    return NULL;
}

static
gboolean
slsi_ims_call_party_op_for(
    SlsiImsCall* self,
    guint call_id)
{
    GSList* l;

    for (l = self->party_ops; l; l = l->next) {
        const SlsiCallOp* op = l->data;

        if (op->party_id == call_id) {
            return TRUE;
        }
    }
    return FALSE;
}

/* Every party of the conference is to be hung up */
static
gboolean
slsi_ims_call_party_all(
    SlsiImsCall* self)
{
    guint i, parties = 0;

    for (i = 0; i < self->calls->len; i++) {
        const SlsiCall* call = g_ptr_array_index(self->calls, i);

        if (call->party) {
            if (!slsi_ims_call_party_op_for(self, call->info.call_id)) {
                return FALSE;
            }
            parties++;
        }
    }
    return parties > 0;
}

/* The hang-ups of parties that were asked for since the last time */
static
void
slsi_ims_call_party_run(
    SlsiImsCall* self)
{
    g_object_ref(self);
    while (self->party_ops && !self->removing) {
        SlsiCallOp* op = self->party_ops->data;
        SlsiCall* conf = slsi_ims_call_find_conference(self);
        SlsiCall* call = slsi_ims_call_find_id(self, op->party_id);

        self->party_ops = g_slist_delete_link(self->party_ops,
            self->party_ops);
        if (!call) {
            /* Went by itself meanwhile */
            slsi_ims_call_op_done(op, BINDER_EXT_CALL_RESULT_OK);
        } else if (conf && call->party) {
            /* With this one back in the list for the count */
            self->party_ops = g_slist_prepend(self->party_ops, op);
            if (slsi_ims_call_party_all(self)) {
                GSList* rest = g_slist_delete_link(self->party_ops,
                    self->party_ops);

                /* The others end with the conference: no more to ask */
                self->party_ops = NULL;
                INFO_(self, "ending the conference");
                conf->local_hangup = TRUE;
                slsi_ims_call_op_add(op, SLSI_REQ_AIMS_HANGUP,
                    slsi_call_msg_hangup(conf->cp_id, SLSI_HANGUP_NORMAL));
                slsi_ims_call_op_next(op);
                while (rest) {
                    SlsiCallOp* other = rest->data;

                    rest = g_slist_delete_link(rest, rest);
                    if (g_slist_find(self->ops, other)) {
                        slsi_ims_call_op_done(other,
                            BINDER_EXT_CALL_RESULT_OK);
                    }
                }
            } else {
                char* number = g_strconcat(
                    (call->info.toa == BINDER_EXT_TOA_INTERNATIONAL) ?
                    "+" : "", call->number, NULL);

                self->party_ops = g_slist_delete_link(self->party_ops,
                    self->party_ops);
                INFO_(self, "call %u leaves the conference",
                    call->info.call_id);
                g_queue_push_tail(&op->steps,
                    slsi_call_step_new(STEP_CONF_REMOVE,
                    SLSI_REQ_AIMS_CONF_CALL_ADD_REMOVE_USER,
                    slsi_call_msg_conf_remove(conf->cp_id, call->cp_id,
                    number)));
                g_free(number);
                self->removing = op;
                slsi_ims_call_op_next(op);
            }
        } else {
            /* The conference is over: a call like any other */
            slsi_ims_call_op_add(op, SLSI_REQ_AIMS_HANGUP,
                slsi_call_msg_hangup(call->cp_id, SLSI_HANGUP_NORMAL));
            slsi_ims_call_op_next(op);
        }
    }
    g_object_unref(self);
}

static
gboolean
slsi_ims_call_party_idle(
    gpointer user_data)
{
    SlsiImsCall* self = THIS(user_data);

    self->party_idle_id = 0;
    slsi_ims_call_party_run(self);
    return G_SOURCE_REMOVE;
}

static
void
slsi_ims_call_party_schedule(
    SlsiImsCall* self)
{
    if (self->party_ops && !self->party_idle_id) {
        self->party_idle_id = g_idle_add(slsi_ims_call_party_idle, self);
    }
}

static
void
slsi_ims_call_fail_all(
    SlsiImsCall* self)
{
    /* What the callbacks start isn't failed with these */
    GSList* ops = self->ops;

    self->ops = NULL;
    while (ops) {
        SlsiCallOp* op = ops->data;

        ops = g_slist_delete_link(ops, ops);
        slsi_ims_call_op_done(op, BINDER_EXT_CALL_RESULT_ERROR);
    }
}

/*==========================================================================*
 * Indications
 *==========================================================================*/

static
BINDER_EXT_CALL_STATE
slsi_ims_call_state(
    guint state)
{
    switch ((SLSI_CALL_STATE)state) {
    case SLSI_CALL_ACTIVE:
    case SLSI_CALL_HELD_BY_MT:      /* the other end has put us on hold */
        return BINDER_EXT_CALL_STATE_ACTIVE;
    case SLSI_CALL_HOLDING:
    case SLSI_CALL_HELD_BY_MO:
        return BINDER_EXT_CALL_STATE_HOLDING;
    case SLSI_CALL_DIALING:
        return BINDER_EXT_CALL_STATE_DIALING;
    case SLSI_CALL_ALERTING:
        return BINDER_EXT_CALL_STATE_ALERTING;
    case SLSI_CALL_INCOMING:
        return BINDER_EXT_CALL_STATE_INCOMING;
    case SLSI_CALL_WAITING:
        return BINDER_EXT_CALL_STATE_WAITING;
    case SLSI_CALL_RELEASED:
        break;
    }
    return BINDER_EXT_CALL_STATE_INVALID;
}

static
BINDER_EXT_CALL_DISCONNECT_REASON
slsi_ims_call_disconnect_reason(
    const SlsiCall* call,
    guint end_cause)
{
    if (call->local_hangup) {
        return BINDER_EXT_CALL_DISCONNECT_LOCAL;
    }
    switch (end_cause) {
    case CAUSE_CSFB_REQ:
    case CAUSE_TRY_CS_EMC_CALL:
        return BINDER_EXT_CALL_DISCONNECT_ERROR;
    case CAUSE_NORMAL_CLEARING:
    case CAUSE_USER_BUSY:
    case CAUSE_NO_USER_RESPONDING:
    case CAUSE_NO_ANSWER:
    case CAUSE_CALL_REJECTED:
        return BINDER_EXT_CALL_DISCONNECT_REMOTE;
    default:
        return call->was_active ? BINDER_EXT_CALL_DISCONNECT_REMOTE :
            BINDER_EXT_CALL_DISCONNECT_ERROR;
    }
}

/* One call's new state; TRUE if the list has changed */
static
gboolean
slsi_ims_call_update(
    SlsiImsCall* self,
    guint cp_id,
    guint state,
    const SlsiCallStatus* status,
    gboolean conference)
{
    SlsiCall* call = slsi_ims_call_find_cp(self, cp_id);
    const BINDER_EXT_CALL_STATE new_state = slsi_ims_call_state(state);

    if (state == SLSI_CALL_RELEASED) {
        if (status->end_cause == CAUSE_CSFB_REQ ||
            status->end_cause == CAUSE_TRY_CS_EMC_CALL) {
            /* Shannon's service has the framework dial again on CS */
            INFO_(self, "the network wants CS calls for now");
            self->csfb_until = g_get_monotonic_time() + CSFB_WINDOW_US;
        }
        if (call) {
            INFO_(self, "call %u released: cause %u, SIP %u%s%s",
                call->info.call_id, status->end_cause, status->sip_code,
                status->reason ? ", " : "",
                status->reason ? status->reason : "");
            slsi_ims_call_remove(self, call,
                slsi_ims_call_disconnect_reason(call, status->end_cause));
            return TRUE;
        } else if (self->dial && self->dial->waiting && !conference) {
            /* Never got as far as DIALING */
            INFO_(self, "dial failed: cause %u, SIP %u%s%s",
                status->end_cause, status->sip_code,
                status->reason ? ", " : "",
                status->reason ? status->reason : "");
            slsi_ims_call_op_done(self->dial, BINDER_EXT_CALL_RESULT_ERROR);
        }
        return FALSE;
    }
    if (new_state == BINDER_EXT_CALL_STATE_INVALID) {
        WARN_(self, "modem's call %u in state %u", cp_id, state);
        return FALSE;
    }

    if (!call) {
        if (state == SLSI_CALL_DIALING && self->dial && !conference) {
            /* That's ours */
            call = slsi_ims_call_add(self, cp_id, new_state, FALSE, NULL);
            if (call) {
                g_free(call->number);
                call->number = g_strdup(self->dial_number);
                call->info.number = call->number;
                call->info.toa = self->dial_international ?
                    BINDER_EXT_TOA_INTERNATIONAL : BINDER_EXT_TOA_LOCAL;
            }
        } else {
            /* Started elsewhere, or a conference */
            call = slsi_ims_call_add(self, cp_id, new_state,
                state == SLSI_CALL_INCOMING || state == SLSI_CALL_WAITING,
                status->called_party);
        }
        if (!call) {
            return FALSE;
        }
        if (state == SLSI_CALL_DIALING) {
            slsi_ims_call_frame_time(self);
        }
    } else if (call->info.state == new_state) {
        return FALSE;
    } else {
        DBG_(self, "call %u: state %d", call->info.call_id, new_state);
        call->info.state = new_state;
    }

    switch ((SLSI_CALL_STATE)state) {
    case SLSI_CALL_ACTIVE:
        call->was_active = TRUE;
        slsi_ims_call_media_state(self, cp_id);
        break;
    case SLSI_CALL_HELD_BY_MO:
    case SLSI_CALL_HELD_BY_MT:
        slsi_ims_call_media_state(self, cp_id);
        break;
    default:
        break;
    }
    return TRUE;
}

static
void
slsi_ims_call_status_ind(
    SlsiRadioExt* ext,
    int slot,
    guint msg_id,
    const guint8* data,
    gsize len,
    void* user_data)
{
    SlsiImsCall* self = THIS(user_data);
    SlsiCallStatus status;
    SlsiCall* conf;
    gboolean changed, was_conf, conf_local;

    if (!slsi_call_msg_parse_status(data, len, &status)) {
        WARN_(self, "bad AIMS_CALL_STATUS, %u bytes", (guint)len);
        return;
    }
    DBG_(self, "AIMS_CALL_STATUS %u: state %u%s", status.call_id,
        status.state, status.mpty ? ", conference" : "");
    if (status.call_type == SLSI_CALL_TYPE_USSD) {
        /* Not a call to show, and nothing here could talk to it */
        DBG_(self, "a USSD session, not a call");
        slsi_call_status_clear(&status);
        return;
    }
    g_object_ref(self);

    conf = slsi_ims_call_find_cp(self, status.call_id);
    was_conf = conf && (conf->info.flags & BINDER_EXT_CALL_FLAG_MPTY);
    conf_local = was_conf && conf->local_hangup;
    changed = slsi_ims_call_update(self, status.call_id, status.state,
        &status, status.mpty);
    if (status.mpty) {
        guint i;

        conf = slsi_ims_call_find_cp(self, status.call_id);

        /* The plugin doesn't show it; its members are the calls */
        if (conf && !(conf->info.flags & BINDER_EXT_CALL_FLAG_MPTY)) {
            conf->info.flags |= BINDER_EXT_CALL_FLAG_MPTY;
            changed = TRUE;
        }
        for (i = 0; i < status.n_members; i++) {
            const SlsiCallMember* m = status.members + i;
            guint state = m->state;

            /*
             * Held and resumed, it's the conference's state that says so:
             * its members stay listed as active.
             */
            if (state != SLSI_CALL_RELEASED) {
                switch (slsi_ims_call_state(status.state)) {
                case BINDER_EXT_CALL_STATE_ACTIVE:
                case BINDER_EXT_CALL_STATE_HOLDING:
                    state = status.state;
                    break;
                default:
                    break;
                }
            }
            if (slsi_ims_call_update(self, m->call_id, state, &status,
                TRUE)) {
                changed = TRUE;
            }
            if (conf && m->state != SLSI_CALL_RELEASED) {
                SlsiCall* party = slsi_ims_call_find_cp(self, m->call_id);

                if (party && party != conf && !party->party) {
                    party->party = TRUE;
                    party->info.flags |= BINDER_EXT_CALL_FLAG_MPTY_PARTY;
                    changed = TRUE;
                }
            }
        }
    }
    if (was_conf && status.state == SLSI_CALL_RELEASED) {
        guint i = 0;

        /* Its parties went with it, if the modem hasn't said so already */
        while (i < self->calls->len) {
            SlsiCall* party = g_ptr_array_index(self->calls, i);

            if (party->party) {
                INFO_(self, "call %u ended with the conference",
                    party->info.call_id);
                party->local_hangup |= conf_local;
                slsi_ims_call_remove(self, party,
                    slsi_ims_call_disconnect_reason(party,
                    status.end_cause));
                changed = TRUE;
                i = 0;
            } else {
                i++;
            }
        }
    }
    /* The party to remove is out, whatever its indication says or not */
    if (self->removing &&
        !slsi_ims_call_find_id(self, self->removing->party_id)) {
        slsi_ims_call_conf_remove_done(self, TRUE);
    }

    /* Hold and resume as AIMS_CALL_STATUS says them */
    if (status.state == SLSI_CALL_HELD_BY_MO ||
        status.state == SLSI_CALL_HOLDING) {
        slsi_ims_call_manage_done(self, SLSI_SS_HOLD, status.call_id, TRUE);
    } else if (status.state == SLSI_CALL_ACTIVE) {
        slsi_ims_call_manage_done(self, SLSI_SS_RESUME, status.call_id, TRUE);
    }

    if (changed) {
        slsi_ims_call_changed(self);
    }

    /* After the list has the call */
    if (status.state == SLSI_CALL_DIALING && self->dial &&
        slsi_ims_call_find_cp(self, status.call_id)) {
        slsi_ims_call_op_done(self->dial, BINDER_EXT_CALL_RESULT_OK);
    }
    slsi_call_status_clear(&status);
    g_object_unref(self);
}

static
void
slsi_ims_call_ring_ind(
    SlsiRadioExt* ext,
    int slot,
    guint msg_id,
    const guint8* data,
    gsize len,
    void* user_data)
{
    SlsiImsCall* self = THIS(user_data);
    SlsiCallRing ring;

    if (!slsi_call_msg_parse_ring(data, len, &ring)) {
        WARN_(self, "bad AIMS_CALL_RING, %u bytes", (guint)len);
    } else if (ring.release_cause == 1 || ring.release_cause > 8) {
        /* QoS failure and the rest: Shannon's service ignores these */
        INFO_(self, "call from %s dropped, cause %u", ring.number,
            ring.release_cause);
    } else if (ring.release_cause) {
        /* Dropped by the network on the way (2..8): a missed call */
        SlsiCall* call = (ring.call_type == SLSI_CALL_TYPE_VOICE &&
            !slsi_ims_call_find_cp(self, ring.call_id)) ?
            slsi_ims_call_add(self, ring.call_id, self->calls->len ?
                BINDER_EXT_CALL_STATE_WAITING : BINDER_EXT_CALL_STATE_INCOMING,
                TRUE, ring.number) : NULL;

        INFO_(self, "call from %s dropped, cause %u", ring.number,
            ring.release_cause);
        if (call) {
            call->name = ring.name;
            call->info.name = call->name;
            ring.name = NULL;
            g_object_ref(self);
            slsi_ims_call_changed(self);
            slsi_ims_call_remove(self, call,
                BINDER_EXT_CALL_DISCONNECT_REMOTE);
            slsi_ims_call_changed(self);
            g_object_unref(self);
        }
    } else if (ring.call_type != SLSI_CALL_TYPE_VOICE) {
        /* Video and text calls: the modem keeps ringing; we don't */
        WARN_(self, "call type %u not supported", ring.call_type);
    } else if (slsi_ims_call_find_cp(self, ring.call_id)) {
        DBG_(self, "call %u rings again", ring.call_id);
    } else {
        const gboolean busy = self->calls->len > 0;
        SlsiCall* call = slsi_ims_call_add(self, ring.call_id, busy ?
            BINDER_EXT_CALL_STATE_WAITING : BINDER_EXT_CALL_STATE_INCOMING,
            TRUE, ring.number);

        if (call) {
            call->name = ring.name;
            call->info.name = call->name;
            ring.name = NULL;
            slsi_ims_call_frame_time(self);
            g_object_ref(self);
            slsi_ims_call_changed(self);
            g_signal_emit(self, slsi_ims_call_signals[SIGNAL_RING], 0);
            g_object_unref(self);
        }
    }
    slsi_call_ring_clear(&ring);
}

static
void
slsi_ims_call_manage_ind(
    SlsiRadioExt* ext,
    int slot,
    guint msg_id,
    const guint8* data,
    gsize len,
    void* user_data)
{
    SlsiImsCall* self = THIS(user_data);
    SlsiCallManage ind;

    if (slsi_call_msg_parse_manage_ind(data, len, &ind)) {
        DBG_(self, "AIMS_CALL_MANAGE %u for %u: result %u, error %u",
            ind.ss_type, ind.call_id, ind.result, ind.error);
        slsi_ims_call_manage_done(self, ind.ss_type, ind.call_id,
            ind.result == 0);
    } else {
        WARN_(self, "bad AIMS_CALL_MANAGE, %u bytes", (guint)len);
    }
}

static
void
slsi_ims_call_conf_user_ind(
    SlsiRadioExt* ext,
    int slot,
    guint msg_id,
    const guint8* data,
    gsize len,
    void* user_data)
{
    SlsiImsCall* self = THIS(user_data);
    SlsiCallManage ind;

    /* The same four bytes, with the operation where the type is */
    if (slsi_call_msg_parse_manage_ind(data, len, &ind)) {
        DBG_(self, "AIMS_CONF_CALL_ADD_REMOVE_USER %u for %u: result %u, "
            "error %u", ind.ss_type, ind.call_id, ind.result, ind.error);
        if (ind.ss_type == SLSI_CONF_USER_ADD) {
            if (ind.result != 0) {
                WARN_(self, "the modem won't add the call: result %u, "
                    "error %u", ind.result, ind.error);
            }
            slsi_ims_call_conf_add_done(self, ind.result == 0);
        } else if (ind.ss_type == SLSI_CONF_USER_REMOVE && self->removing &&
            self->removing->waiting) {
            if (ind.result != 0) {
                WARN_(self, "the modem keeps the party: result %u, error %u",
                    ind.result, ind.error);
            }
            slsi_ims_call_conf_remove_done(self, ind.result == 0);
        }
    } else {
        WARN_(self, "bad AIMS_CONF_CALL_ADD_REMOVE_USER, %u bytes",
            (guint)len);
    }
}

static
void
slsi_ims_call_ssn_ind(
    SlsiRadioExt* ext,
    int slot,
    guint msg_id,
    const guint8* data,
    gsize len,
    void* user_data)
{
    SlsiImsCall* self = THIS(user_data);
    guint cp_id, indication;
    SlsiCall* call;

    if (!slsi_call_msg_parse_ssn(data, len, &cp_id, &indication) ||
        (indication != SLSI_SSN_HOLD && indication != SLSI_SSN_RETRIEVE)) {
        return;
    }
    call = slsi_ims_call_find_cp(self, cp_id);
    if (call) {
        BinderExtCallSuppSvcNotify ssn;

        /* 27.007 +CSSU: 2 put on hold, 3 retrieved */
        memset(&ssn, 0, sizeof(ssn));
        ssn.mt = TRUE;
        ssn.code = (indication == SLSI_SSN_HOLD) ? 2 : 3;
        ssn.call_id = call->info.call_id;
        INFO_(self, "call %u %s by the other end", ssn.call_id,
            (indication == SLSI_SSN_HOLD) ? "held" : "retrieved");
        slsi_ims_call_media_state(self, cp_id);
        g_signal_emit(self, slsi_ims_call_signals[SIGNAL_SSN], 0, &ssn);
    }
}

static
void
slsi_ims_call_ringback_ind(
    SlsiRadioExt* ext,
    int slot,
    guint msg_id,
    const guint8* data,
    gsize len,
    void* user_data)
{
    SlsiImsCall* self = THIS(user_data);
    gboolean local;

    if (slsi_call_msg_parse_ringback(data, len, &local)) {
        /* 1: we play it; otherwise the network's early media is heard */
        DBG_(self, "ringback %s", local ? "local" : "from the network");
        g_signal_emit(self, slsi_ims_call_signals[SIGNAL_RINGBACK], 0,
            local);
    }
}

static
void
slsi_ims_call_srvcc_ind(
    SlsiRadioExt* ext,
    int slot,
    guint msg_id,
    const guint8* data,
    gsize len,
    void* user_data)
{
    SlsiImsCall* self = THIS(user_data);

    if (slsi_call_msg_srvcc_done(data, len) && self->calls->len) {
        /*
         * The calls go on, on CS. The plugin moves them to IRadio; they
         * are only gone from here, not disconnected.
         */
        INFO_(self, "SRVCC done, the calls are on CS now");
        g_object_ref(self);
        slsi_ims_call_fail_all(self);
        g_ptr_array_set_size(self->calls, 0);
        slsi_ims_call_changed(self);
        g_object_unref(self);
    }
}

static
void
slsi_ims_call_transfer_rsp_ind(
    SlsiRadioExt* ext,
    int slot,
    guint msg_id,
    const guint8* data,
    gsize len,
    void* user_data)
{
    gboolean ok;

    if (slsi_call_msg_parse_transfer_rsp(data, len, &ok)) {
        slsi_ims_call_transfer_done(THIS(user_data), ok);
    }
}

static
void
slsi_ims_call_transfer_ind(
    SlsiRadioExt* ext,
    int slot,
    guint msg_id,
    const guint8* data,
    gsize len,
    void* user_data)
{
    gboolean ok;

    if (slsi_call_msg_parse_transfer_ind(data, len, &ok)) {
        slsi_ims_call_transfer_done(THIS(user_data), ok);
    }
}

/* The modem has lost them all */
static
void
slsi_ims_call_drop_all(
    SlsiImsCall* self)
{
    g_object_ref(self);
    slsi_ims_call_fail_all(self);
    if (self->calls->len) {
        while (self->calls->len) {
            SlsiCall* call = g_ptr_array_index(self->calls,
                self->calls->len - 1);

            slsi_ims_call_remove(self, call, BINDER_EXT_CALL_DISCONNECT_ERROR);
        }
        slsi_ims_call_changed(self);
    }
    g_object_unref(self);
}

static
void
slsi_ims_call_radio_state_ind(
    SlsiRadioExt* ext,
    int slot,
    guint msg_id,
    const guint8* data,
    gsize len,
    void* user_data)
{
    /* RADIO_STATE_UNAVAILABLE: a modem reset */
    if (len >= 4 && data[0] == 1 && !data[1] && !data[2] && !data[3]) {
        SlsiImsCall* self = THIS(user_data);

        if (self->calls->len || self->ops) {
            WARN_(self, "radio unavailable, the calls are gone");
            slsi_ims_call_drop_all(self);
        }
    }
}

static
void
slsi_ims_call_connected(
    SlsiRadioExt* ext,
    gboolean connected,
    void* user_data)
{
    if (!connected) {
        SlsiImsCall* self = THIS(user_data);

        if (self->calls->len) {
            WARN_(self, "radioExternal gone, the calls with it");
            slsi_ims_call_drop_all(self);
        }
    }
}

/*==========================================================================*
 * BinderExtCallInterface
 *==========================================================================*/

static
const BinderExtCallInfo* const*
slsi_ims_call_get_calls(
    BinderExtCall* ext)
{
    return (const BinderExtCallInfo* const*) THIS(ext)->list->pdata;
}

/*
 * oFono's emergency numbers without a SIM list (TS 22.101). Those the SIM
 * adds go through here too; the modem knows them and dials them as it
 * should, so it's only these that must not be dialled as normal calls.
 */
static
gboolean
slsi_ims_call_is_emergency(
    const char* number)
{
    static const char* const ecc[] = {
        "112", "911", "08", "000", "110", "118", "119", "999"
    };
    guint i;

    for (i = 0; i < G_N_ELEMENTS(ecc); i++) {
        if (!strcmp(number, ecc[i])) {
            return TRUE;
        }
    }
    return FALSE;
}

static
guint
slsi_ims_call_dial(
    BinderExtCall* ext,
    const char* number,
    BINDER_EXT_TOA toa,
    BINDER_EXT_CALL_CLIR clir,
    BINDER_EXT_CALL_DIAL_FLAGS flags,
    BinderExtCallResultFunc complete,
    GDestroyNotify destroy,
    void* user_data)
{
    SlsiImsCall* self = THIS(ext);
    const SLSI_PROTOCOL protocol = slsi_radio_ext_protocol(self->ext);
    const char* digits = number ? number : "";
    gboolean international = (toa == BINDER_EXT_TOA_INTERNATIONAL);
    char* dial;
    guint wire_clir;
    SlsiCallOp* op;
    guint id;

    if (digits[0] == '+') {
        international = TRUE;
        digits++;
    }
    if (!digits[0] || self->dial) {
        DBG_(self, "can't dial now");
        return 0;
    }
    if (slsi_ims_call_is_emergency(digits)) {
        /* No emergency PDN here: the plugin's IRadio path does it */
        INFO_(self, "emergency number, not dialling it over IMS");
        return 0;
    }
    if (self->csfb_until && g_get_monotonic_time() < self->csfb_until) {
        /* 0 makes the plugin dial it on IRadio */
        INFO_(self, "dialling on CS, as the network asked");
        return 0;
    }
    self->csfb_until = 0;
    switch (clir) {
    case BINDER_EXT_CALL_CLIR_INVOCATION:
        wire_clir = SLSI_CLIR_INVOCATION;
        break;
    case BINDER_EXT_CALL_CLIR_SUPPRESSION:
        wire_clir = SLSI_CLIR_SUPPRESSION;
        break;
    default:
        wire_clir = SLSI_CLIR_DEFAULT;
        break;
    }
    dial = g_strconcat(international ? "+" : "", digits, NULL);

    /* Shannon's service asks for the support state first */
    slsi_ims_call_send(self, SLSI_REQ_GET_IMS_SUPPORT_SERVICE,
        g_bytes_new(NULL, 0));
    op = slsi_ims_call_op_new(self, "dial");
    g_queue_push_tail(&op->steps, slsi_call_step_new(STEP_DIAL,
        SLSI_REQ_AIMS_DIAL, slsi_call_msg_dial(protocol, dial, wire_clir)));
    g_free(self->dial_number);
    self->dial_number = g_strdup(digits);
    self->dial_international = international;
    self->dial = op;
    INFO_(self, "dialling %s", dial);
    g_free(dial);
    id = slsi_ims_call_op_start(op, complete, destroy, user_data);
    if (!id) {
        self->dial = NULL;
    }
    return id;
}

static
guint
slsi_ims_call_deflect(
    BinderExtCall* ext,
    const char* number,
    BINDER_EXT_TOA toa,
    BINDER_EXT_CALL_DEFLECT_FLAGS flags,
    BinderExtCallResultFunc complete,
    GDestroyNotify destroy,
    void* user_data)
{
    SlsiImsCall* self = THIS(ext);
    SlsiCall* call = slsi_ims_call_find_state(self,
        BINDER_EXT_CALL_STATE_INCOMING);
    SlsiCallOp* op = slsi_ims_call_op_new(self, "deflect");

    if (!call) {
        call = slsi_ims_call_find_state(self, BINDER_EXT_CALL_STATE_WAITING);
    }
    if (call && number && number[0]) {
        char* to = g_strconcat((toa == BINDER_EXT_TOA_INTERNATIONAL &&
            number[0] != '+') ? "+" : "", number, NULL);

        slsi_ims_call_op_add(op, SLSI_REQ_CALL_DEFLECTION,
            slsi_call_msg_deflect(call->cp_id, to));
        call->local_hangup = TRUE;
        g_free(to);
    }
    return slsi_ims_call_op_start(op, complete, destroy, user_data);
}

static
guint
slsi_ims_call_answer(
    BinderExtCall* ext,
    BINDER_EXT_CALL_ANSWER_FLAGS flags,
    BinderExtCallResultFunc complete,
    GDestroyNotify destroy,
    void* user_data)
{
    SlsiImsCall* self = THIS(ext);
    SlsiCallOp* op = slsi_ims_call_op_new(self, "answer");

    if (slsi_ims_call_find_state(self, BINDER_EXT_CALL_STATE_INCOMING) ||
        slsi_ims_call_find_state(self, BINDER_EXT_CALL_STATE_WAITING)) {
        slsi_ims_call_op_add(op, SLSI_REQ_AIMS_ANSWER,
            slsi_call_msg_answer());
    }
    return slsi_ims_call_op_start(op, complete, destroy, user_data);
}

static
guint
slsi_ims_call_swap(
    BinderExtCall* ext,
    BINDER_EXT_CALL_SWAP_FLAGS swap_flags,
    BINDER_EXT_CALL_ANSWER_FLAGS answer_flags,
    BinderExtCallResultFunc complete,
    GDestroyNotify destroy,
    void* user_data)
{
    SlsiImsCall* self = THIS(ext);
    SlsiCall* active = slsi_ims_call_find_target(self,
        BINDER_EXT_CALL_STATE_ACTIVE);
    const SlsiCall* held = slsi_ims_call_find_target(self,
        BINDER_EXT_CALL_STATE_HOLDING);
    const SlsiCall* waiting = slsi_ims_call_find_state(self,
        BINDER_EXT_CALL_STATE_WAITING);
    SlsiCallOp* op = slsi_ims_call_op_new(self, "swap");

    if (!waiting) {
        waiting = slsi_ims_call_find_state(self,
            BINDER_EXT_CALL_STATE_INCOMING);
    }
    if (active) {
        if (swap_flags & BINDER_EXT_CALL_SWAP_FLAG_HANGUP) {
            active->local_hangup = TRUE;
            slsi_ims_call_op_add(op, SLSI_REQ_AIMS_HANGUP,
                slsi_call_msg_hangup(active->cp_id, SLSI_HANGUP_NORMAL));
        } else {
            slsi_ims_call_op_add_manage(op, SLSI_SS_HOLD, active->cp_id);
        }
    }
    if (waiting) {
        /* Answer the waiting one, leave the held one alone */
        slsi_ims_call_op_add(op, SLSI_REQ_AIMS_ANSWER,
            slsi_call_msg_answer());
    } else if (held) {
        slsi_ims_call_op_add_manage(op, SLSI_SS_RESUME, held->cp_id);
    }
    return slsi_ims_call_op_start(op, complete, destroy, user_data);
}

static
guint
slsi_ims_call_conference(
    BinderExtCall* ext,
    BINDER_EXT_CALL_CONFERENCE_FLAGS flags,
    BinderExtCallResultFunc complete,
    GDestroyNotify destroy,
    void* user_data)
{
    SlsiImsCall* self = THIS(ext);
    const SlsiCall* active = slsi_ims_call_find_target(self,
        BINDER_EXT_CALL_STATE_ACTIVE);
    const SlsiCall* held = slsi_ims_call_find_target(self,
        BINDER_EXT_CALL_STATE_HOLDING);
    const SlsiCall* conf = slsi_ims_call_find_conference(self);
    const SlsiCall* single = conf ? slsi_ims_call_find_single(self) : NULL;
    SlsiCallOp* op = slsi_ims_call_op_new(self, "conference");

    if (single) {
        /*
         * There's a conference already, and the modem refuses a merge
         * then. As Shannon's service does it: hold what's active, add the
         * call, and resume the conference.
         */
        char* number = g_strconcat(
            (single->info.toa == BINDER_EXT_TOA_INTERNATIONAL) ? "+" : "",
            single->number, NULL);

        if (active) {
            slsi_ims_call_op_add_manage(op, SLSI_SS_HOLD, active->cp_id);
        }
        INFO_(self, "call %u joins the conference", single->info.call_id);
        g_queue_push_tail(&op->steps, slsi_call_step_new(STEP_CONF_ADD,
            SLSI_REQ_AIMS_CONF_CALL_ADD_REMOVE_USER,
            slsi_call_msg_conf_add(conf->cp_id, single->cp_id, number)));
        slsi_ims_call_op_add_manage(op, SLSI_SS_RESUME, conf->cp_id);
        g_free(number);
    } else if (held && (active || self->calls->len > 1)) {
        /* Shannon's service holds the active one first */
        if (active) {
            slsi_ims_call_op_add_manage(op, SLSI_SS_HOLD, active->cp_id);
        }
        slsi_ims_call_op_add_manage(op, SLSI_SS_MERGE, SLSI_CALL_ID_NONE);
    }
    return slsi_ims_call_op_start(op, complete, destroy, user_data);
}

static
guint
slsi_ims_call_transfer(
    BinderExtCall* ext,
    BINDER_EXT_CALL_TRANSFER_FLAGS flags,
    BinderExtCallResultFunc complete,
    GDestroyNotify destroy,
    void* user_data)
{
    SlsiImsCall* self = THIS(ext);
    const SlsiCall* active = slsi_ims_call_find_state(self,
        BINDER_EXT_CALL_STATE_ACTIVE);
    const SlsiCall* held = slsi_ims_call_find_state(self,
        BINDER_EXT_CALL_STATE_HOLDING);
    SlsiCallOp* op = slsi_ims_call_op_new(self, "transfer");

    if (active && held) {
        /* 22.091 ECT: the held call goes to the active one's other end */
        g_queue_push_tail(&op->steps, slsi_call_step_new(STEP_TRANSFER,
            SLSI_REQ_CALL_TRANSFER, slsi_call_msg_transfer(held->cp_id,
            active->cp_id)));
    }
    return slsi_ims_call_op_start(op, complete, destroy, user_data);
}

static
guint
slsi_ims_call_send_dtmf(
    BinderExtCall* ext,
    const char* tones,
    BinderExtCallResultFunc complete,
    GDestroyNotify destroy,
    void* user_data)
{
    SlsiImsCall* self = THIS(ext);
    const SlsiCall* active = slsi_ims_call_find_target(self,
        BINDER_EXT_CALL_STATE_ACTIVE);
    SlsiCallOp* op = slsi_ims_call_op_new(self, "DTMF");

    if (active && tones) {
        const char* s;

        /* One AIMS_SEND_DTMF per digit: the modem plays a fixed length */
        for (s = tones; *s; s++) {
            const char c = g_ascii_toupper(*s);

            if (g_ascii_isdigit(c) || c == '*' || c == '#' ||
                (c >= 'A' && c <= 'D')) {
                slsi_ims_call_op_add(op, SLSI_REQ_AIMS_SEND_DTMF,
                    slsi_call_msg_dtmf(active->cp_id, c));
            }
        }
    }
    return slsi_ims_call_op_start(op, complete, destroy, user_data);
}

static
guint
slsi_ims_call_hangup(
    BinderExtCall* ext,
    guint call_id,
    BINDER_EXT_CALL_HANGUP_REASON reason,
    BINDER_EXT_CALL_HANGUP_FLAGS flags,
    BinderExtCallResultFunc complete,
    GDestroyNotify destroy,
    void* user_data)
{
    SlsiImsCall* self = THIS(ext);
    SlsiCall* call = slsi_ims_call_find_id(self, call_id);
    SlsiCallOp* op = slsi_ims_call_op_new(self, "hangup");

    if (call && call->party && slsi_ims_call_find_conference(self) &&
        slsi_radio_ext_is_connected(self->ext)) {
        /* Which request it takes depends on what else is hung up now */
        call->local_hangup = TRUE;
        op->party_id = call_id;
        op->complete = complete;
        op->destroy = destroy;
        op->user_data = user_data;
        slsi_ims_call_op_register(op);
        self->party_ops = g_slist_append(self->party_ops, op);
        slsi_ims_call_party_schedule(self);
        return op->id;
    }
    if (call) {
        guint why;

        switch (reason) {
        case BINDER_EXT_CALL_HANGUP_REJECT:
            why = SLSI_HANGUP_REJECT;
            break;
        case BINDER_EXT_CALL_HANGUP_IGNORE:
            why = SLSI_HANGUP_BUSY;
            break;
        default:
            why = SLSI_HANGUP_NORMAL;
            break;
        }
        call->local_hangup = TRUE;
        slsi_ims_call_op_add(op, SLSI_REQ_AIMS_HANGUP,
            slsi_call_msg_hangup(call->cp_id, why));
    }
    return slsi_ims_call_op_start(op, complete, destroy, user_data);
}

static
void
slsi_ims_call_cancel(
    BinderExtCall* ext,
    guint id)
{
    SlsiImsCall* self = THIS(ext);
    GSList* l;

    for (l = self->ops; l && id; l = l->next) {
        SlsiCallOp* op = l->data;

        if (op->id == id) {
            self->ops = g_slist_delete_link(self->ops, l);
            slsi_ims_call_op_free(op);
            return;
        }
    }
}

static
gulong
slsi_ims_call_connect(
    BinderExtCall* ext,
    const char* name,
    GCallback handler,
    void* user_data)
{
    return G_LIKELY(handler) ? g_signal_connect(THIS(ext), name, handler,
        user_data) : 0;
}

static
gulong
slsi_ims_call_add_calls_changed_handler(
    BinderExtCall* ext,
    BinderExtCallFunc handler,
    void* user_data)
{
    return slsi_ims_call_connect(ext, SIGNAL_CALLS_CHANGED_NAME,
        G_CALLBACK(handler), user_data);
}

static
gulong
slsi_ims_call_add_disconnect_handler(
    BinderExtCall* ext,
    BinderExtCallDisconnectFunc handler,
    void* user_data)
{
    return slsi_ims_call_connect(ext, SIGNAL_DISCONNECT_NAME,
        G_CALLBACK(handler), user_data);
}

static
gulong
slsi_ims_call_add_ring_handler(
    BinderExtCall* ext,
    BinderExtCallFunc handler,
    void* user_data)
{
    return slsi_ims_call_connect(ext, SIGNAL_RING_NAME, G_CALLBACK(handler),
        user_data);
}

static
gulong
slsi_ims_call_add_ssn_handler(
    BinderExtCall* ext,
    BinderExtCallSuppSvcNotifyFunc handler,
    void* user_data)
{
    return slsi_ims_call_connect(ext, SIGNAL_SSN_NAME, G_CALLBACK(handler),
        user_data);
}

static
gulong
slsi_ims_call_add_ringback_tone_handler(
    BinderExtCall* ext,
    BinderExtCallRingbackToneFunc handler,
    void* user_data)
{
    return slsi_ims_call_connect(ext, SIGNAL_RINGBACK_NAME,
        G_CALLBACK(handler), user_data);
}

static
void
slsi_ims_call_remove_handler(
    BinderExtCall* ext,
    gulong id)
{
    if (G_LIKELY(id)) {
        g_signal_handler_disconnect(THIS(ext), id);
    }
}

static
void
slsi_ims_call_iface_init(
    BinderExtCallInterface* iface)
{
    iface->flags |= BINDER_EXT_CALL_INTERFACE_FLAG_IMS_SUPPORT |
        BINDER_EXT_CALL_INTERFACE_FLAG_IMS_REQUIRED;
    iface->version = BINDER_EXT_CALL_INTERFACE_VERSION;
    iface->get_calls = slsi_ims_call_get_calls;
    iface->dial = slsi_ims_call_dial;
    iface->deflect = slsi_ims_call_deflect;
    iface->answer = slsi_ims_call_answer;
    iface->swap = slsi_ims_call_swap;
    iface->transfer = slsi_ims_call_transfer;
    iface->conference = slsi_ims_call_conference;
    iface->send_dtmf = slsi_ims_call_send_dtmf;
    iface->hangup = slsi_ims_call_hangup;
    iface->cancel = slsi_ims_call_cancel;
    iface->add_calls_changed_handler =
        slsi_ims_call_add_calls_changed_handler;
    iface->add_disconnect_handler = slsi_ims_call_add_disconnect_handler;
    iface->add_ring_handler = slsi_ims_call_add_ring_handler;
    iface->add_ssn_handler = slsi_ims_call_add_ssn_handler;
    iface->remove_handler = slsi_ims_call_remove_handler;
    iface->add_ringback_tone_handler =
        slsi_ims_call_add_ringback_tone_handler;
}

/*==========================================================================*
 * API
 *==========================================================================*/

BinderExtCall*
slsi_ims_call_new(
    SlsiRadioExt* ext,
    int slot,
    const char* log_prefix)
{
    SlsiImsCall* self = g_object_new(THIS_TYPE, NULL);
    SlsiRadioExt* e = slsi_radio_ext_ref(ext);

    self->ext = e;
    self->slot = slot;
    self->log_prefix = (log_prefix && log_prefix[0]) ?
        g_strconcat(log_prefix, " ", NULL) : g_strdup("");
    self->ext_id[EXT_EVENT_CONNECTED] =
        slsi_radio_ext_add_connected_handler(e, slsi_ims_call_connected,
            self);
    self->ext_id[EXT_EVENT_RADIO_STATE] =
        slsi_radio_ext_add_indication_handler(e, slot,
            SLSI_IND_RADIO_STATE_CHANGED, slsi_ims_call_radio_state_ind,
            self);
    self->ext_id[EXT_EVENT_RING] =
        slsi_radio_ext_add_indication_handler(e, slot,
            SLSI_IND_AIMS_CALL_RING, slsi_ims_call_ring_ind, self);
    self->ext_id[EXT_EVENT_STATUS] =
        slsi_radio_ext_add_indication_handler(e, slot,
            SLSI_IND_AIMS_CALL_STATUS, slsi_ims_call_status_ind, self);
    self->ext_id[EXT_EVENT_MANAGE] =
        slsi_radio_ext_add_indication_handler(e, slot,
            SLSI_IND_AIMS_CALL_MANAGE, slsi_ims_call_manage_ind, self);
    self->ext_id[EXT_EVENT_CONF_USER] =
        slsi_radio_ext_add_indication_handler(e, slot,
            SLSI_IND_AIMS_CONF_CALL_ADD_REMOVE_USER,
            slsi_ims_call_conf_user_ind, self);
    self->ext_id[EXT_EVENT_SSN] =
        slsi_radio_ext_add_indication_handler(e, slot,
            SLSI_IND_SUPP_SVC_NOTIFICATION, slsi_ims_call_ssn_ind, self);
    self->ext_id[EXT_EVENT_RINGBACK] =
        slsi_radio_ext_add_indication_handler(e, slot,
            SLSI_IND_AUDIO_RINGBACK, slsi_ims_call_ringback_ind, self);
    self->ext_id[EXT_EVENT_SRVCC] =
        slsi_radio_ext_add_indication_handler(e, slot,
            SLSI_IND_IMS_SRVCC_HO, slsi_ims_call_srvcc_ind, self);
    self->ext_id[EXT_EVENT_TRANSFER_RSP] =
        slsi_radio_ext_add_indication_handler(e, slot,
            SLSI_IND_CALL_TRANSFER_RSP, slsi_ims_call_transfer_rsp_ind, self);
    self->ext_id[EXT_EVENT_TRANSFER] =
        slsi_radio_ext_add_indication_handler(e, slot,
            SLSI_IND_CALL_TRANSFER, slsi_ims_call_transfer_ind, self);
    return BINDER_EXT_CALL(self);
}

void
slsi_ims_call_set_timeout(
    BinderExtCall* call,
    guint ms)
{
    THIS(call)->timeout_ms = ms ? ms : DEFAULT_TIMEOUT_MS;
}

/*==========================================================================*
 * Internals
 *==========================================================================*/

static
void
slsi_ims_call_init(
    SlsiImsCall* self)
{
    self->calls = g_ptr_array_new_with_free_func(slsi_call_free);
    self->list = g_ptr_array_new();
    g_ptr_array_add(self->list, NULL);
    self->timeout_ms = DEFAULT_TIMEOUT_MS;
}

static
void
slsi_ims_call_finalize(
    GObject* object)
{
    SlsiImsCall* self = THIS(object);

    slsi_radio_ext_remove_all_handlers(self->ext, self->ext_id);
    /* Nothing more is begun */
    g_slist_free(self->party_ops);
    self->party_ops = NULL;
    self->removing = NULL;
    while (self->ops) {
        SlsiCallOp* op = self->ops->data;

        self->ops = g_slist_delete_link(self->ops, self->ops);
        slsi_ims_call_op_free(op);
    }
    gutil_source_clear(&self->party_idle_id);
    g_ptr_array_free(self->calls, TRUE);
    g_ptr_array_free(self->list, TRUE);
    slsi_radio_ext_unref(self->ext);
    g_free(self->dial_number);
    g_free(self->log_prefix);
    G_OBJECT_CLASS(PARENT_CLASS)->finalize(object);
}

static
void
slsi_ims_call_class_init(
    SlsiImsCallClass* klass)
{
    GType type = G_OBJECT_CLASS_TYPE(klass);

    G_OBJECT_CLASS(klass)->finalize = slsi_ims_call_finalize;
    slsi_ims_call_signals[SIGNAL_CALLS_CHANGED] =
        g_signal_new(SIGNAL_CALLS_CHANGED_NAME, type, G_SIGNAL_RUN_FIRST, 0,
            NULL, NULL, NULL, G_TYPE_NONE, 0);
    slsi_ims_call_signals[SIGNAL_DISCONNECT] =
        g_signal_new(SIGNAL_DISCONNECT_NAME, type, G_SIGNAL_RUN_FIRST, 0,
            NULL, NULL, NULL, G_TYPE_NONE, 2, G_TYPE_UINT, G_TYPE_INT);
    slsi_ims_call_signals[SIGNAL_RING] =
        g_signal_new(SIGNAL_RING_NAME, type, G_SIGNAL_RUN_FIRST, 0,
            NULL, NULL, NULL, G_TYPE_NONE, 0);
    slsi_ims_call_signals[SIGNAL_SSN] =
        g_signal_new(SIGNAL_SSN_NAME, type, G_SIGNAL_RUN_FIRST, 0,
            NULL, NULL, NULL, G_TYPE_NONE, 1, G_TYPE_POINTER);
    slsi_ims_call_signals[SIGNAL_RINGBACK] =
        g_signal_new(SIGNAL_RINGBACK_NAME, type, G_SIGNAL_RUN_FIRST, 0,
            NULL, NULL, NULL, G_TYPE_NONE, 1, G_TYPE_BOOLEAN);
}
