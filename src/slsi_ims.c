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

#include "slsi_ims.h"
#include "slsi_ids.h"
#include "slsi_wifi.h"

#include <binder_ext_ims_impl.h>

#include <gutil_log.h>
#include <gutil_misc.h>

#include <gio/gio.h>

#include <arpa/inet.h>
#include <errno.h>
#include <string.h>
#include <unistd.h>

/*
 * What Shannon's IMS service does on Android 12 (ShannonIms.apk, its
 * conn/ImsConnectivityMgr, conn/StackControl and RegistrationAdaptor),
 * cut down to VoLTE on one cellular PDN:
 *
 * 1. When rild's radioExternal is there: AIMS_STACK_STOP_REQ and
 *    AIMS_XCAPM_STOP_REQ, so that the modem's IMS stack starts clean.
 * 2. Once the SIM is ready: AIMS_STACK_START_REQ, then
 *    GET_IMS_SUPPORT_SERVICE. Its answer, and IMS_SUPPORT_SERVICE
 *    indications after it, say whether the network supports voice over
 *    PS (VoPS), on which RAT, and whether we're registered on it.
 * 3. With VoPS on LTE or NR, home or roaming, and registration wanted:
 *    ask the plugin for the IMS data call.
 * 4. When it's up with a P-CSCF: AIMS_HIDDEN_MENU (SIP settings and the
 *    user agent), the OMA-DM AIMS_HIDDEN_MENU, then AIMS_ADD_PDN_INFO with
 *    the call's addresses, DNS and P-CSCF servers. Without a P-CSCF the
 *    modem has nowhere to register, and gives up at once: Shannon's
 *    service doesn't even try, and drops the call.
 * 5. The modem registers (SIP, IMS-AKA, IPsec) and says how it went with
 *    AIMS_REGISTRATION; SET_IMS_REGISTRATION_STATE tells it we know.
 * 6. To deregister: AIMS_DEREGISTRATION, then once the modem says it's
 *    deregistered (or after 6 s) AIMS_DEL_PDN_INFO and the data call goes.
 *
 * A radio that becomes unavailable (a modem reset) and comes back starts
 * over from 1; so does rild.
 *
 * VoWiFi, cellular first and no handover: luneos-vowifi keeps an ePDG
 * tunnel up over Wi-Fi and describes it in ims.env, unless our hold file
 * says IMS is on LTE (wanted there, or its data call up). With the tunnel
 * there and no LTE IMS data call, steps 4-6 run on the tunnel instead:
 * AIMS_COMMON_IMS_SVC_INFO first, AIMS_ADD_PDN_INFO with imsNetType 2
 * (Shannon's service, section 1 of SPEC-wifi), and the modem's IMS
 * traffic goes through the vendor's wfc-pkt-router. It stays on Wi-Fi
 * until the tunnel goes.
 *
 * No handover to LTE during a call of our own: LTE's IMS data call comes
 * with an address of its own (the plugin can't ask for the tunnel's), the
 * modem registers again, and the call ends with cause 113 a few seconds
 * after LTE is back (Pixel 9a, 29 Dec 2026). The call stays on Wi-Fi and
 * the handover follows when it has ended.
 *
 * Two SIMs, one tunnel: luneos-vowifi makes it with one SIM's identity,
 * and names that SIM's modem in its modem file. Only that slot registers
 * over the tunnel, hands over to it, and writes the hold and handover
 * files; to the other the tunnel isn't there, and its IMS goes over LTE
 * or not at all. On a Pixel 6a both slots took the tunnel for theirs, and
 * the one with IMS on LTE held it down under the one registering over it
 * (29 Dec 2026). Without the file (an older luneos-vowifi) the tunnel is
 * every slot's, as it was.
 *
 * Two SIMs, one radio (DSDS): while one slot is in a call the other
 * can't listen, and the modem says so as voice over PS gone on that
 * slot. That is not LTE without voice, and no handover to Wi-Fi comes of
 * it: on a Pixel 6a the idle slot's handover took the IMS data call and
 * the registration from under the call, which ended with cause 113 a few
 * seconds in (29 Dec 2026). So no handover to Wi-Fi starts while another
 * slot of the same rild is in a call, nor in the first seconds after it.
 * The modem takes voice over PS away before oFono lists the other slot's
 * call (a circuit switched one came in on a Lyca SIM, and the LTE slot
 * beside it was on its way to Wi-Fi a moment earlier), so with another
 * slot there and no call of our own the handover waits a few seconds for
 * such a call to show.
 */

#define RETRY_MIN_MS    (30 * 1000)
#define RETRY_MAX_MS    (30 * 60 * 1000)
#define DEREG_MS        (6 * 1000)
#define STACK_RETRY_MS  (10 * 1000)
#define SUPPORT_RETRY_MS (5 * 1000)

#define VOWIFI_ENV      "ims.env"
#define VOWIFI_HOLD     "hold"
#define VOWIFI_PENDING  "pending"
#define VOWIFI_HANDOVER "handover"
#define VOWIFI_MODEM    "modem"
/* For the tunnel or LTE's data call to come up (luneos-vowifi waits up to
 * 60 s between tries and gives IKE 60 s), and between handovers */
#define HO_WIFI_MS      (150 * 1000)
#define HO_RETRY_MS     (5 * 60 * 1000)
/* For voice over PS to be back on a slot after another slot's call */
#define PEER_CALL_MS    (15 * 1000)
/* For another slot's call to show after voice over PS went on this one */
#define PEER_WAIT_MS    (3 * 1000)

/* IMS_SUPPORT_SERVICE: Shannon's conn/RadioAccessTech and reg states */
#define RAT_LTE         14
#define RAT_LTE_CA      19
#define RAT_NR          20
#define REG_HOME        1
#define REG_ROAMING     5
#define REG_CONNECTED   13

/* RADIO_STATE_CHANGED */
#define RADIO_STATE_UNAVAILABLE 1
#define RADIO_STATE_ON          10

/* VoLTE, SMS over IP, on mobile data */
#define OFFERING (SLSI_FEATURE_VOLTE | SLSI_FEATURE_SMSIP | \
    SLSI_FEATURE_MOBILE_DATA)
/* The same over Wi-Fi (Shannon's ImsCapability.getBitMask for Wi-Fi) */
#define OFFERING_WIFI (SLSI_FEATURE_VOLTE | SLSI_FEATURE_SMSIP | \
    SLSI_FEATURE_WIFI_DATA)

typedef enum slsi_stack_state {
    STACK_NONE,         /* radioExternal isn't there */
    STACK_RESET,        /* stop it before starting it */
    STACK_STOPPING,
    STACK_STOPPED,
    STACK_STARTING,
    STACK_STARTED
} SLSI_STACK_STATE;

typedef enum slsi_ho_state {
    HO_NONE,
    HO_TO_WIFI,         /* waiting for the tunnel, with LTE's address */
    HO_TO_LTE           /* waiting for LTE's IMS data call */
} SLSI_HO_STATE;

typedef enum slsi_pdn_state {
    PDN_NONE,           /* the modem doesn't know about a PDN */
    PDN_NO_PCSCF,       /* a call without P-CSCF, not passed on */
    PDN_SENDING,        /* hidden menus and AIMS_ADD_PDN_INFO under way */
    PDN_SENT            /* AIMS_ADD_PDN_INFO accepted */
} SLSI_PDN_STATE;

enum slsi_ims_ext_events {
    EXT_EVENT_CONNECTED,
    EXT_EVENT_RADIO_STATE,
    EXT_EVENT_SUPPORT_SERVICE,
    EXT_EVENT_REGISTRATION,
    EXT_EVENT_THROTTLED,
    EXT_EVENT_COUNT
};

typedef struct slsi_ims_result {
    guint id;
    BinderExtImsResultFunc complete;
    GDestroyNotify destroy;
    void* user_data;
} SlsiImsResult;

typedef GObjectClass SlsiImsClass;
typedef struct slsi_ims {
    GObject parent;
    SlsiRadioExt* ext;
    int slot;
    char* log_prefix;
    char* id_strings[6];
    SlsiImsConfig config;
    gulong ext_id[EXT_EVENT_COUNT];

    SLSI_STACK_STATE stack;
    guint stack_req[2];
    guint stack_retry_id;
    guint support_retry_id;
    guint support_retry_ms;
    gboolean radio_unavailable;
    gboolean sim_ready;
    gboolean registration_on;

    gboolean have_service;
    SlsiSupportService service;
    guint support_req;

    gboolean wanted;
    gboolean have_call;
    SlsiPdnInfo pdn;
    SLSI_PDN_STATE pdn_state;
    gboolean menu_sent;
    gboolean oma_dm_sent;
    guint pdn_req;

    BINDER_EXT_IMS_STATE state;
    guint features;

    gboolean blocked;
    guint retry_id;
    guint retry_ms;
    guint retry_min_ms;
    guint retry_max_ms;

    gboolean deregistering;
    guint dereg_id;
    guint dereg_ms;

    guint last_result_id;
    GSList* results;
    guint results_id;

    char* vowifi_env;
    char* vowifi_hold;
    char* vowifi_modem;         /* the file that names the tunnel's modem */
    char* modem;                /* ours */
    GFileMonitor* modem_monitor;
    gulong modem_monitor_id;
    gboolean tunnel_ours;
    gboolean hold_unknown;      /* the hold file may not be as we left it */
    GFileMonitor* vowifi_monitor;
    gulong vowifi_monitor_id;
    gboolean have_tunnel;
    SlsiWifiTunnel tunnel;
    gboolean on_wifi;           /* steps 4-6 run on the tunnel */
    gboolean holding;
    gboolean wifi_preferred;
    char* vowifi_pending;
    char* vowifi_handover;
    GFileMonitor* pending_monitor;
    gulong pending_monitor_id;
    gboolean tunnel_pending;    /* luneos-vowifi waits for our hold only */
    SLSI_HO_STATE ho;
    guint ho_id;                /* its timeout */
    guint ho_retry_id;          /* no handover until it fires */
    guint ho_ms;
    guint ho_retry_ms;
    guint reg_net;              /* SET_IMS_REGISTRATION_STATE's last rat */
    gboolean in_call;           /* this slot has a call */
    guint peer_call_id;         /* another slot's call ended just now */
    guint peer_call_ms;
    guint peer_wait_id;         /* another slot's call may yet show */
    guint peer_wait_ms;
    gboolean peer_waited;
} SlsiIms;

/* Every slot's, for what one has to know of the others */
static GSList* slsi_ims_all = NULL;
/* The one whose hold file is there: the slots share it */
static const struct slsi_ims* slsi_ims_holder = NULL;

static void slsi_ims_iface_init(BinderExtImsInterface* iface);
GType slsi_ims_get_type(void) G_GNUC_INTERNAL;
G_DEFINE_TYPE_WITH_CODE(SlsiIms, slsi_ims, G_TYPE_OBJECT,
G_IMPLEMENT_INTERFACE(BINDER_EXT_TYPE_IMS, slsi_ims_iface_init))

#define THIS_TYPE slsi_ims_get_type()
#define THIS(obj) G_TYPE_CHECK_INSTANCE_CAST(obj, THIS_TYPE, SlsiIms)
#define PARENT_CLASS slsi_ims_parent_class

enum slsi_ims_signal {
    SIGNAL_STATE_CHANGED,
    SIGNAL_COUNT
};

#define SIGNAL_STATE_CHANGED_NAME "slsi-ims-state-changed"

static guint slsi_ims_signals[SIGNAL_COUNT] = { 0 };

#define DBG_(self,fmt,args...) GDEBUG("%s" fmt, (self)->log_prefix, ##args)
#define INFO_(self,fmt,args...) GINFO("%s" fmt, (self)->log_prefix, ##args)
#define WARN_(self,fmt,args...) GWARN("%s" fmt, (self)->log_prefix, ##args)

static void slsi_ims_update(SlsiIms* self);
static gboolean slsi_ims_stack_retry(gpointer user_data);
static void slsi_ims_get_support(SlsiIms* self);
static void slsi_ims_send_pdn(SlsiIms* self);
static void slsi_ims_start_pdn(SlsiIms* self);
static void slsi_ims_update_wifi(SlsiIms* self);
static void slsi_ims_update_hold(SlsiIms* self);
static gboolean slsi_ims_tunnel_ours(SlsiIms* self);
static void slsi_ims_ho_end(SlsiIms* self, gboolean retry_later);
static void slsi_ims_ho_done(SlsiIms* self, const SlsiPdnInfo* pdn);

static
guint
slsi_ims_net_type(
    SlsiIms* self)
{
    return self->on_wifi ? SLSI_IMS_NET_WIFI : SLSI_IMS_NET_CELLULAR;
}

static
void
slsi_ims_emit(
    SlsiIms* self)
{
    g_signal_emit(self, slsi_ims_signals[SIGNAL_STATE_CHANGED], 0);
}

/* Requests whose answer only gets logged */
static
void
slsi_ims_logged_resp(
    SlsiRadioExt* ext,
    int status,
    const guint8* data,
    gsize len,
    void* user_data)
{
    if (status != SLSI_STATUS_SUCCESS) {
        GWARN("radioExternal request %s failed: %d",
            (const char*)user_data, status);
    }
}

static
void
slsi_ims_send(
    SlsiIms* self,
    SLSI_REQ req,
    const char* name,
    GBytes* bytes)
{
    gsize len;
    const void* data = g_bytes_get_data(bytes, &len);

    DBG_(self, "%s", name);
    slsi_radio_ext_request(self->ext, self->slot, req, data, len,
        slsi_ims_logged_resp, NULL, (void*)name);
    g_bytes_unref(bytes);
}

static
guint
slsi_ims_request(
    SlsiIms* self,
    SLSI_REQ req,
    GBytes* bytes,
    SlsiRadioExtResponseFunc func)
{
    gsize len;
    const void* data = g_bytes_get_data(bytes, &len);
    const guint id = slsi_radio_ext_request(self->ext, self->slot, req,
        data, len, func, NULL, self);

    g_bytes_unref(bytes);
    return id;
}

static
void
slsi_ims_cancel(
    SlsiIms* self,
    guint* id)
{
    if (*id) {
        slsi_radio_ext_cancel(self->ext, *id);
        *id = 0;
    }
}

/*==========================================================================*
 * State
 *==========================================================================*/

static
void
slsi_ims_set_state(
    SlsiIms* self,
    BINDER_EXT_IMS_STATE state,
    guint features,
    gboolean tell_modem)
{
    const gboolean was = (self->state == BINDER_EXT_IMS_STATE_REGISTERED);
    const gboolean is = (state == BINDER_EXT_IMS_STATE_REGISTERED);
    const guint net = is ? slsi_ims_net_type(self) : 0;

    /* After a handover the modem hears about the new RAT, too */
    if (tell_modem && (was != is || net != self->reg_net)) {
        self->reg_net = net;
        slsi_ims_send(self, SLSI_REQ_SET_IMS_REGISTRATION_STATE,
            "SET_IMS_REGISTRATION_STATE",
            slsi_ims_msg_registration_state_net(is, net));
    } else if (!tell_modem) {
        self->reg_net = net;
    }
    if (self->state != state || self->features != features) {
        self->state = state;
        self->features = features;
        INFO_(self, "IMS %s%s, features 0x%02x",
            is ? "registered" :
            state == BINDER_EXT_IMS_STATE_REGISTERING ? "registering" :
            "not registered", (is && self->on_wifi) ? " over Wi-Fi" : "",
            features);
        slsi_ims_emit(self);
    }
}

static
gboolean
slsi_ims_service_ok(
    SlsiIms* self)
{
    const SlsiSupportService* s = &self->service;

    return self->have_service && s->vops == 1 &&
        (s->rat == RAT_LTE || s->rat == RAT_LTE_CA || s->rat == RAT_NR) &&
        (s->reg_state == REG_HOME || s->reg_state == REG_ROAMING ||
         s->reg_state == REG_CONNECTED);
}

static
void
slsi_ims_update_wanted(
    SlsiIms* self)
{
    gboolean wanted;

    slsi_ims_update_wifi(self);
    /*
     * Once the call is up, it stays as long as we want to be registered:
     * the network takes it down if it has to. Not while IMS is on Wi-Fi.
     */
    wanted = self->stack == STACK_STARTED &&
        (!self->on_wifi || self->ho == HO_TO_LTE) &&
        !self->radio_unavailable && self->sim_ready && !self->blocked &&
        (self->registration_on || self->deregistering) &&
        (self->have_call || slsi_ims_service_ok(self));

    if (self->wanted != wanted) {
        self->wanted = wanted;
        DBG_(self, "IMS data call %swanted", wanted ? "" : "not ");
        slsi_ims_emit(self);
    }
    slsi_ims_update_hold(self);
}

static
gboolean
slsi_ims_unblock(
    gpointer user_data)
{
    SlsiIms* self = THIS(user_data);

    self->retry_id = 0;
    self->blocked = FALSE;
    DBG_(self, "trying again");
    slsi_ims_update_wanted(self);
    return G_SOURCE_REMOVE;
}

/* Drops the data call (wanted goes FALSE) and tries again later */
static
void
slsi_ims_block(
    SlsiIms* self)
{
    if (!self->blocked) {
        INFO_(self, "trying again in %u ms", self->retry_ms);
        self->blocked = TRUE;
        gutil_source_clear(&self->retry_id);
        self->retry_id = g_timeout_add(self->retry_ms, slsi_ims_unblock,
            self);
        self->retry_ms = MIN(self->retry_ms * 2, self->retry_max_ms);
    }
    slsi_ims_update_wanted(self);
}

static
void
slsi_ims_unblock_now(
    SlsiIms* self)
{
    gutil_source_clear(&self->retry_id);
    self->blocked = FALSE;
    self->retry_ms = self->retry_min_ms;
}

/* The modem forgets the PDN: AIMS_DEL_PDN_INFO if it knew about it */
static
void
slsi_ims_del_pdn(
    SlsiIms* self,
    gboolean by_network)
{
    slsi_ims_cancel(self, &self->pdn_req);
    if (self->pdn_state == PDN_SENT || self->pdn_state == PDN_SENDING) {
        slsi_ims_send(self, SLSI_REQ_AIMS_DEL_PDN_INFO, "AIMS_DEL_PDN_INFO",
            slsi_ims_msg_del_pdn_info_net(slsi_ims_net_type(self),
                by_network));
    }
    self->pdn_state = PDN_NONE;
}

static
void
slsi_ims_dereg_done(
    SlsiIms* self)
{
    if (self->deregistering) {
        DBG_(self, "deregistered");
        self->deregistering = FALSE;
        gutil_source_clear(&self->dereg_id);
        slsi_ims_del_pdn(self, FALSE);
        slsi_ims_set_state(self, BINDER_EXT_IMS_STATE_NOT_REGISTERED, 0,
            TRUE);
        if (self->registration_on && self->have_call) {
            /* Switched back on meanwhile: register again on this call */
            slsi_ims_start_pdn(self);
        }
        slsi_ims_update_wanted(self);
    }
}

static
gboolean
slsi_ims_dereg_timeout(
    gpointer user_data)
{
    SlsiIms* self = THIS(user_data);

    WARN_(self, "no deregistration from the modem");
    self->dereg_id = 0;
    slsi_ims_dereg_done(self);
    return G_SOURCE_REMOVE;
}

static
void
slsi_ims_cancel_all(
    SlsiIms* self)
{
    guint i;

    for (i = 0; i < G_N_ELEMENTS(self->stack_req); i++) {
        slsi_ims_cancel(self, self->stack_req + i);
    }
    slsi_ims_cancel(self, &self->support_req);
    slsi_ims_cancel(self, &self->pdn_req);
    gutil_source_clear(&self->stack_retry_id);
    gutil_source_clear(&self->support_retry_id);
    gutil_source_clear(&self->dereg_id);
}

/* Everything the modem knew is gone with it (or with rild) */
static
void
slsi_ims_forget(
    SlsiIms* self)
{
    slsi_ims_cancel_all(self);
    slsi_ims_ho_end(self, FALSE);
    self->deregistering = FALSE;
    self->pdn_state = PDN_NONE;
    self->menu_sent = FALSE;
    self->oma_dm_sent = FALSE;
    self->have_service = FALSE;
    slsi_ims_set_state(self, BINDER_EXT_IMS_STATE_NOT_REGISTERED, 0, FALSE);
}

/*==========================================================================*
 * The modem's IMS stack
 *==========================================================================*/

static
gboolean
slsi_ims_support_retry(
    gpointer user_data)
{
    SlsiIms* self = THIS(user_data);

    self->support_retry_id = 0;
    /* Not if IMS_SUPPORT_SERVICE came meanwhile, or the stack went */
    if (self->stack == STACK_STARTED && !self->have_service) {
        slsi_ims_get_support(self);
    }
    return G_SOURCE_REMOVE;
}

static
void
slsi_ims_support_service_resp(
    SlsiRadioExt* ext,
    int status,
    const guint8* data,
    gsize len,
    void* user_data)
{
    SlsiIms* self = THIS(user_data);

    self->support_req = 0;
    if (status == SLSI_STATUS_DISCONNECTED) {
        /* rild went, and the connected handler starts over */
        return;
    } else if (status != SLSI_STATUS_SUCCESS ||
        !slsi_ims_msg_parse_support_service_resp(
        slsi_radio_ext_protocol(ext), data, len, &self->service)) {
        /*
         * Until IMS_SUPPORT_SERVICE comes by itself (on a change, which
         * may be minutes away) there's no VoPS to register on: ask again.
         * A Pixel 9a's radioExternal didn't answer the first one in one
         * boot of ten, which cost two minutes of VoLTE.
         */
        if (status != SLSI_STATUS_SUCCESS) {
            WARN_(self, "GET_IMS_SUPPORT_SERVICE failed: %d", status);
        } else {
            WARN_(self, "GET_IMS_SUPPORT_SERVICE: bad answer");
        }
        if (!self->support_retry_id) {
            self->support_retry_id = g_timeout_add(self->support_retry_ms,
                slsi_ims_support_retry, self);
        }
    } else {
        self->have_service = TRUE;
        DBG_(self, "VoPS %u, RAT %u, registration %u", self->service.vops,
            self->service.rat, self->service.reg_state);
        slsi_ims_update_wanted(self);
    }
}

static
void
slsi_ims_stack_started(
    SlsiRadioExt* ext,
    int status,
    const guint8* data,
    gsize len,
    void* user_data)
{
    SlsiIms* self = THIS(user_data);

    self->stack_req[0] = 0;
    if (status == SLSI_STATUS_DISCONNECTED) {
        return;
    } else if (status == SLSI_STATUS_SUCCESS) {
        INFO_(self, "IMS stack started");
        self->stack = STACK_STARTED;
        self->menu_sent = FALSE;
        self->oma_dm_sent = FALSE;
        slsi_ims_get_support(self);
        if (self->have_call && self->registration_on &&
            self->pdn_state == PDN_NONE) {
            /* The call outlived the modem's IMS stack (a modem reset) */
            INFO_(self, "IMS data call still up, registering on it");
            slsi_ims_start_pdn(self);
        }
        slsi_ims_update_wanted(self);
    } else {
        WARN_(self, "AIMS_STACK_START_REQ failed: %d", status);
        self->stack = STACK_STOPPED;
        gutil_source_clear(&self->stack_retry_id);
        self->stack_retry_id = g_timeout_add(STACK_RETRY_MS,
            slsi_ims_stack_retry, self);
    }
}

static
void
slsi_ims_stop_done(
    SlsiIms* self,
    int status,
    guint i)
{
    self->stack_req[i] = 0;
    if (status == SLSI_STATUS_DISCONNECTED) {
        /* slsi_ims_connected() will see to it */
        return;
    }
    /* Whatever it says, the stack isn't running now */
    if (status != SLSI_STATUS_SUCCESS) {
        DBG_(self, "stop %u: %d", i, status);
    }
    if (!self->stack_req[0] && !self->stack_req[1]) {
        self->stack = STACK_STOPPED;
        slsi_ims_update(self);
    }
}

static
void
slsi_ims_stack_stopped(
    SlsiRadioExt* ext,
    int status,
    const guint8* data,
    gsize len,
    void* user_data)
{
    slsi_ims_stop_done(THIS(user_data), status, 0);
}

static
void
slsi_ims_xcap_stopped(
    SlsiRadioExt* ext,
    int status,
    const guint8* data,
    gsize len,
    void* user_data)
{
    slsi_ims_stop_done(THIS(user_data), status, 1);
}

static
void
slsi_ims_stop_stack(
    SlsiIms* self,
    gboolean xcap)
{
    self->stack = STACK_STOPPING;
    self->stack_req[0] = slsi_ims_request(self, SLSI_REQ_AIMS_STACK_STOP_REQ,
        slsi_ims_msg_stack(FALSE, self->slot), slsi_ims_stack_stopped);
    if (xcap) {
        self->stack_req[1] = slsi_ims_request(self,
            SLSI_REQ_AIMS_XCAPM_STOP_REQ,
            slsi_ims_msg_stack(FALSE, self->slot), slsi_ims_xcap_stopped);
    }
    if (!self->stack_req[0] && !self->stack_req[1]) {
        /* Couldn't even send them */
        self->stack = STACK_STOPPED;
    }
}

static
void
slsi_ims_update_stack(
    SlsiIms* self)
{
    if (self->radio_unavailable) {
        return;
    }
    switch (self->stack) {
    case STACK_RESET:
        DBG_(self, "stopping the IMS stack");
        slsi_ims_stop_stack(self, TRUE);
        if (self->stack != STACK_STOPPED) {
            break;
        }
        /* fallthrough */
    case STACK_STOPPED:
        /* After a failed start, wait for the retry */
        if (self->sim_ready && !self->stack_retry_id) {
            DBG_(self, "starting the IMS stack");
            self->stack = STACK_STARTING;
            self->stack_req[0] = slsi_ims_request(self,
                SLSI_REQ_AIMS_STACK_START_REQ,
                slsi_ims_msg_stack(TRUE, self->slot),
                slsi_ims_stack_started);
            if (!self->stack_req[0]) {
                self->stack = STACK_STOPPED;
            }
        }
        break;
    case STACK_STARTED:
        if (!self->sim_ready) {
            DBG_(self, "no SIM, stopping the IMS stack");
            slsi_ims_cancel(self, &self->pdn_req);
            self->pdn_state = PDN_NONE;
            slsi_ims_set_state(self, BINDER_EXT_IMS_STATE_NOT_REGISTERED, 0,
                TRUE);
            slsi_ims_stop_stack(self, FALSE);
        }
        break;
    case STACK_NONE:
    case STACK_STOPPING:
    case STACK_STARTING:
        break;
    }
}

static
void
slsi_ims_update(
    SlsiIms* self)
{
    slsi_ims_update_stack(self);
    slsi_ims_update_wanted(self);
}

static
void
slsi_ims_get_support(
    SlsiIms* self)
{
    gutil_source_clear(&self->support_retry_id);
    slsi_ims_cancel(self, &self->support_req);
    self->support_req = slsi_radio_ext_request(self->ext, self->slot,
        SLSI_REQ_GET_IMS_SUPPORT_SERVICE, NULL, 0,
        slsi_ims_support_service_resp, NULL, self);
}

static
gboolean
slsi_ims_stack_retry(
    gpointer user_data)
{
    SlsiIms* self = THIS(user_data);

    self->stack_retry_id = 0;
    slsi_ims_update(self);
    return G_SOURCE_REMOVE;
}

/*==========================================================================*
 * The PDN
 *==========================================================================*/

static
void
slsi_ims_add_pdn_resp(
    SlsiRadioExt* ext,
    int status,
    const guint8* data,
    gsize len,
    void* user_data)
{
    SlsiIms* self = THIS(user_data);

    self->pdn_req = 0;
    if (status == SLSI_STATUS_DISCONNECTED) {
        return;
    } else if (status == SLSI_STATUS_SUCCESS) {
        DBG_(self, "AIMS_ADD_PDN_INFO accepted");
        self->pdn_state = PDN_SENT;
    } else {
        /* Shannon's service releases the PDN */
        WARN_(self, "AIMS_ADD_PDN_INFO failed: %d", status);
        self->pdn_state = PDN_NONE;
        slsi_ims_set_state(self, BINDER_EXT_IMS_STATE_NOT_REGISTERED, 0,
            TRUE);
        slsi_ims_block(self);
    }
}

static
void
slsi_ims_menu_resp(
    SlsiRadioExt* ext,
    int status,
    const guint8* data,
    gsize len,
    void* user_data)
{
    SlsiIms* self = THIS(user_data);

    /* Shannon's service only logs a failure, and goes on */
    self->pdn_req = 0;
    if (status == SLSI_STATUS_DISCONNECTED) {
        return;
    } else if (status != SLSI_STATUS_SUCCESS) {
        WARN_(self, "AIMS_HIDDEN_MENU failed: %d", status);
    }
    if (!self->menu_sent) {
        self->menu_sent = TRUE;
    } else {
        self->oma_dm_sent = TRUE;
    }
    slsi_ims_send_pdn(self);
}

/*
 * AIMS_ADD_PDN_INFO for this PDN. Over Wi-Fi, Shannon's service first says
 * that the registration isn't over another SIM's data (and, in protocol 2,
 * that Wi-Fi calling is on), before every one of them.
 */
static
GBytes*
slsi_ims_add_pdn_bytes(
    SlsiIms* self,
    SLSI_ADD_PDN_KIND kind)
{
    if (self->on_wifi) {
        const SLSI_PROTOCOL protocol = slsi_radio_ext_protocol(self->ext);

        if (protocol >= SLSI_PROTOCOL_2) {
            slsi_ims_send(self, SLSI_REQ_AIMS_COMMON_IMS_SVC_INFO,
                "AIMS_COMMON_IMS_SVC_INFO (Wi-Fi calling)",
                slsi_ims_msg_common_svc_info(SLSI_COMMON_SVC_WFC_ENABLE, 1));
        }
        slsi_ims_send(self, SLSI_REQ_AIMS_COMMON_IMS_SVC_INFO,
            "AIMS_COMMON_IMS_SVC_INFO",
            slsi_ims_msg_common_svc_info(SLSI_COMMON_SVC_VOMOBILE, 0));
        return slsi_ims_msg_add_pdn_info_wifi(&self->pdn, kind,
            OFFERING_WIFI, &self->tunnel.access, protocol);
    } else {
        return slsi_ims_msg_add_pdn_info(&self->pdn, kind, OFFERING);
    }
}

/* The next of: the hidden menu, the OMA-DM menu, AIMS_ADD_PDN_INFO */
static
void
slsi_ims_send_pdn(
    SlsiIms* self)
{
    GBytes* bytes;
    SLSI_REQ req;
    SlsiRadioExtResponseFunc resp;

    if (!self->menu_sent) {
        DBG_(self, "AIMS_HIDDEN_MENU");
        req = SLSI_REQ_AIMS_HIDDEN_MENU;
        bytes = slsi_ims_msg_hidden_menu(&self->config);
        resp = slsi_ims_menu_resp;
    } else if (!self->oma_dm_sent) {
        DBG_(self, "AIMS_HIDDEN_MENU (OMA-DM)");
        req = SLSI_REQ_AIMS_HIDDEN_MENU;
        bytes = slsi_ims_msg_oma_dm();
        resp = slsi_ims_menu_resp;
    } else {
        INFO_(self, "AIMS_ADD_PDN_INFO%s, %u + %u P-CSCF",
            self->on_wifi ? " over Wi-Fi" : "", self->pdn.n_pcscf4,
            self->pdn.n_pcscf6);
        req = SLSI_REQ_AIMS_ADD_PDN_INFO;
        bytes = slsi_ims_add_pdn_bytes(self, SLSI_ADD_PDN_INITIAL);
        resp = slsi_ims_add_pdn_resp;
    }
    self->pdn_req = slsi_ims_request(self, req, bytes, resp);
    if (!self->pdn_req) {
        /* rild is going away, and the connected handler will clean up */
        WARN_(self, "couldn't send request %u", req);
    }
}

static
void
slsi_ims_start_pdn(
    SlsiIms* self)
{
    if (!self->pdn.n_pcscf4 && !self->pdn.n_pcscf6) {
        /* Shannon's service: "stop registration for invalid pcscf" */
        WARN_(self, "the IMS data call has no P-CSCF");
        self->pdn_state = PDN_NO_PCSCF;
        slsi_ims_set_state(self, BINDER_EXT_IMS_STATE_NOT_REGISTERED, 0,
            TRUE);
        slsi_ims_block(self);
    } else {
        self->pdn_state = PDN_SENDING;
        slsi_ims_set_state(self, BINDER_EXT_IMS_STATE_REGISTERING, 0, TRUE);
        slsi_ims_send_pdn(self);
    }
}

static
void
slsi_ims_data_call_gone(
    SlsiIms* self)
{
    INFO_(self, "IMS data call gone");
    self->have_call = FALSE;
    if (self->ho == HO_TO_WIFI) {
        /*
         * The network moves the PDN to the ePDG, and may end it on LTE
         * before the tunnel is up here: the modem keeps it meanwhile, and
         * the handover's timeout gives up on it.
         */
        DBG_(self, "waiting for the tunnel to take it over");
        slsi_ims_update_wanted(self);
        return;
    }
    if (self->on_wifi) {
        /* One left over from before: the modem's PDN is the tunnel */
        slsi_ims_update_wanted(self);
        return;
    }
    /* If we still wanted it, the network took it */
    slsi_ims_del_pdn(self, self->wanted);
    if (self->deregistering) {
        slsi_ims_dereg_done(self);
    } else {
        slsi_ims_set_state(self, BINDER_EXT_IMS_STATE_NOT_REGISTERED, 0,
            TRUE);
    }
    slsi_ims_update_wanted(self);
}

static
void
slsi_ims_data_call_changed(
    SlsiIms* self,
    const BinderExtImsDataCall* call)
{
    SlsiPdnInfo pdn;

    if (!slsi_ims_pdn_info_parse(&pdn, call->addresses, call->dnses,
        call->pcscf)) {
        WARN_(self, "IMS data call %d has no address", call->cid);
    }
    if (self->on_wifi) {
        self->have_call = TRUE;
        if (self->ho == HO_TO_LTE) {
            INFO_(self, "IMS data call %d on %s for the handover", call->cid,
                call->ifname);
            self->on_wifi = FALSE;
            slsi_ims_ho_done(self, &pdn);
        } else {
            /* Not wanted, and not for the modem: it registers over Wi-Fi */
            DBG_(self, "IMS data call %d while on Wi-Fi", call->cid);
        }
        slsi_ims_update_wanted(self);
        return;
    }
    if (!self->have_call) {
        INFO_(self, "IMS data call %d on %s", call->cid, call->ifname);
        self->have_call = TRUE;
        self->pdn = pdn;
        if (!self->deregistering) {
            slsi_ims_start_pdn(self);
        }
    } else if (!slsi_ims_pdn_info_equal_addr(&self->pdn, &pdn)) {
        /* A new address is a new registration */
        INFO_(self, "IMS data call %d has a new address", call->cid);
        slsi_ims_del_pdn(self, FALSE);
        self->pdn = pdn;
        slsi_ims_start_pdn(self);
    } else if (!slsi_ims_pdn_info_equal_pcscf(&self->pdn, &pdn)) {
        INFO_(self, "IMS data call %d has new P-CSCF servers", call->cid);
        self->pdn = pdn;
        switch (self->pdn_state) {
        case PDN_SENT:
            /* Shannon's service: initType 2, re-registration */
            slsi_ims_send(self, SLSI_REQ_AIMS_ADD_PDN_INFO,
                "AIMS_ADD_PDN_INFO", slsi_ims_msg_add_pdn_info(&self->pdn,
                SLSI_ADD_PDN_PCSCF_CHANGED, OFFERING));
            break;
        case PDN_SENDING:
            /* Send the new ones */
            slsi_ims_cancel(self, &self->pdn_req);
            slsi_ims_send_pdn(self);
            break;
        case PDN_NONE:
        case PDN_NO_PCSCF:
            if (!self->deregistering) {
                slsi_ims_unblock_now(self);
                slsi_ims_start_pdn(self);
            }
            break;
        }
    } else {
        /* DNS servers or the MTU don't make the modem register again */
        self->pdn = pdn;
    }
    slsi_ims_update_wanted(self);
}

/*==========================================================================*
 * VoWiFi
 *==========================================================================*/

/*
 * Handovers, Shannon's service's way (SPEC-wifi section 3). To Wi-Fi:
 * AIMS_HO_TO_WIFI_READY, then the tunnel comes up asking the ePDG for
 * LTE's addresses (luneos-vowifi reads them from our handover file).
 * With them, AIMS_ADD_PDN_INFO says it's the same PDN on Wi-Fi and the
 * registration carries on; with others, the modem registers again. To
 * LTE: the LTE IMS data call comes up while the tunnel is still there,
 * then the same. The plugin has no way to ask LTE for the tunnel's
 * address, so that is usually a new registration.
 */

static
void
slsi_ims_ho_file(
    SlsiIms* self,
    const SlsiPdnInfo* pdn)
{
    if (pdn) {
        GString* buf = g_string_new(NULL);
        GError* error = NULL;
        char addr[INET6_ADDRSTRLEN];

        if ((pdn->ip_type & SLSI_IP_V4) &&
            inet_ntop(AF_INET, pdn->addr4, addr, sizeof(addr))) {
            g_string_append_printf(buf, "VOWIFI_HO_VIP4=%s\n", addr);
        }
        if ((pdn->ip_type & SLSI_IP_V6) &&
            inet_ntop(AF_INET6, pdn->addr6, addr, sizeof(addr))) {
            g_string_append_printf(buf, "VOWIFI_HO_VIP6=%s\n", addr);
        }
        if (!g_file_set_contents_full(self->vowifi_handover, buf->str, -1,
            G_FILE_SET_CONTENTS_CONSISTENT, 0600, &error)) {
            WARN_(self, "%s", error->message);
            g_error_free(error);
        }
        g_string_free(buf, TRUE);
    } else if (self->vowifi_handover && self->tunnel_ours &&
        unlink(self->vowifi_handover) && errno != ENOENT) {
        WARN_(self, "%s: %s", self->vowifi_handover, strerror(errno));
    }
}

static
gboolean
slsi_ims_ho_retry(
    gpointer user_data)
{
    SlsiIms* self = THIS(user_data);

    self->ho_retry_id = 0;
    slsi_ims_update_wanted(self);
    return G_SOURCE_REMOVE;
}

static
void
slsi_ims_ho_end(
    SlsiIms* self,
    gboolean retry_later)
{
    gutil_source_clear(&self->ho_id);
    if (self->ho == HO_TO_WIFI) {
        slsi_ims_ho_file(self, NULL);
    }
    self->ho = HO_NONE;
    if (retry_later) {
        gutil_source_clear(&self->ho_retry_id);
        self->ho_retry_id = g_timeout_add(self->ho_retry_ms,
            slsi_ims_ho_retry, self);
    }
}

static
gboolean
slsi_ims_ho_timeout(
    gpointer user_data)
{
    SlsiIms* self = THIS(user_data);

    self->ho_id = 0;
    if (self->ho == HO_TO_WIFI) {
        WARN_(self, "no Wi-Fi tunnel for the handover");
        slsi_ims_send(self, SLSI_REQ_AIMS_HO_TO_WIFI_READY,
            "AIMS_HO_TO_WIFI_READY (failed)",
            slsi_ims_msg_ho_to_wifi_ready(SLSI_HO_TO_WIFI_FAILED));
        if (!self->have_call) {
            /* LTE's PDN went meanwhile: gone for good */
            slsi_ims_del_pdn(self, TRUE);
            slsi_ims_set_state(self, BINDER_EXT_IMS_STATE_NOT_REGISTERED,
                0, TRUE);
        }
    } else {
        WARN_(self, "no LTE IMS data call for the handover");
    }
    slsi_ims_ho_end(self, TRUE);
    slsi_ims_update_wanted(self);
    return G_SOURCE_REMOVE;
}

/* AIMS_ADD_PDN_INFO for the same PDN, on the RAT on_wifi says */
static
void
slsi_ims_ho_add_pdn(
    SlsiIms* self,
    const SlsiPdnInfo* pdn)
{
    self->pdn = *pdn;
    slsi_ims_cancel(self, &self->pdn_req);
    self->pdn_state = PDN_SENDING;
    INFO_(self, "AIMS_ADD_PDN_INFO, handover to %s",
        self->on_wifi ? "Wi-Fi" : "LTE");
    self->pdn_req = slsi_ims_request(self, SLSI_REQ_AIMS_ADD_PDN_INFO,
        slsi_ims_add_pdn_bytes(self, SLSI_ADD_PDN_HANDOVER),
        slsi_ims_add_pdn_resp);
}

/* The handover's new PDN is there: on_wifi is already its RAT's */
static
void
slsi_ims_ho_done(
    SlsiIms* self,
    const SlsiPdnInfo* pdn)
{
    slsi_ims_ho_end(self, FALSE);
    if (slsi_ims_pdn_info_equal_addr(&self->pdn, pdn)) {
        slsi_ims_ho_add_pdn(self, pdn);
    } else {
        /* As Shannon's service: imsNetType is already the new RAT's */
        INFO_(self, "a new address on %s: registering again",
            self->on_wifi ? "Wi-Fi" : "LTE");
        slsi_ims_del_pdn(self, FALSE);
        slsi_ims_set_state(self, BINDER_EXT_IMS_STATE_NOT_REGISTERED, 0,
            TRUE);
        self->pdn = *pdn;
        slsi_ims_start_pdn(self);
    }
}

/* Another slot of the same rild is in a call, or was a moment ago */
static
gboolean
slsi_ims_peer_busy(
    SlsiIms* self)
{
    GSList* l;

    if (self->peer_call_id) {
        return TRUE;
    }
    for (l = slsi_ims_all; l; l = l->next) {
        const SlsiIms* other = l->data;

        if (other != self && other->ext == self->ext && other->in_call) {
            return TRUE;
        }
    }
    return FALSE;
}

static
gboolean
slsi_ims_peer_call_over(
    gpointer user_data)
{
    SlsiIms* self = THIS(user_data);

    self->peer_call_id = 0;
    /* Its call has come and gone: nothing more to wait for */
    self->peer_waited = TRUE;
    slsi_ims_update_wanted(self);
    self->peer_waited = FALSE;
    return G_SOURCE_REMOVE;
}

/* Another slot of our rild, whose call would take the radio */
static
gboolean
slsi_ims_has_peer(
    const SlsiIms* self)
{
    GSList* l;

    for (l = slsi_ims_all; l; l = l->next) {
        const SlsiIms* other = l->data;

        if (other != self && other->ext == self->ext) {
            return TRUE;
        }
    }
    return FALSE;
}

static void slsi_ims_ho_check(SlsiIms* self);

static
gboolean
slsi_ims_peer_wait_over(
    gpointer user_data)
{
    SlsiIms* self = THIS(user_data);

    self->peer_wait_id = 0;
    self->peer_waited = TRUE;
    slsi_ims_ho_check(self);
    self->peer_waited = FALSE;
    return G_SOURCE_REMOVE;
}

/* Registered, and the other RAT is the one to be on */
static
void
slsi_ims_ho_check(
    SlsiIms* self)
{
    if (self->ho != HO_NONE || self->ho_retry_id || !self->vowifi_hold ||
        self->state != BINDER_EXT_IMS_STATE_REGISTERED ||
        self->pdn_state != PDN_SENT || !self->registration_on ||
        self->deregistering) {
        return;
    }
    if (!self->on_wifi && self->have_call && self->tunnel_pending &&
        (self->wifi_preferred || !slsi_ims_service_ok(self))) {
        if (slsi_ims_peer_busy(self)) {
            /* The radio is the other slot's for now: see the top */
            DBG_(self, "no handover to Wi-Fi during another slot's call");
            return;
        }
        if (!self->peer_waited && !self->in_call && self->peer_wait_ms &&
            slsi_ims_has_peer(self)) {
            /* That call may be about to show: see the top */
            if (!self->peer_wait_id) {
                DBG_(self, "handover to Wi-Fi unless another slot's call "
                    "shows");
                self->peer_wait_id = g_timeout_add(self->peer_wait_ms,
                    slsi_ims_peer_wait_over, self);
            }
            return;
        }
        INFO_(self, "handover to Wi-Fi");
        self->ho = HO_TO_WIFI;
        slsi_ims_ho_file(self, &self->pdn);
        slsi_ims_send(self, SLSI_REQ_AIMS_HO_TO_WIFI_READY,
            "AIMS_HO_TO_WIFI_READY",
            slsi_ims_msg_ho_to_wifi_ready(SLSI_HO_TO_WIFI_STARTED));
        self->ho_id = g_timeout_add(self->ho_ms, slsi_ims_ho_timeout, self);
    } else if (self->on_wifi && !self->wifi_preferred &&
        slsi_ims_service_ok(self)) {
        if (self->in_call) {
            /* It would end the call: see the top */
            DBG_(self, "no handover to LTE during a call");
            return;
        }
        INFO_(self, "handover to LTE");
        self->ho = HO_TO_LTE;
        self->ho_id = g_timeout_add(self->ho_ms, slsi_ims_ho_timeout, self);
    }
}

static
gboolean
slsi_ims_wifi_ok(
    const SlsiIms* self)
{
    return self->have_tunnel && self->stack == STACK_STARTED &&
        !self->radio_unavailable && self->sim_ready && !self->blocked &&
        (self->registration_on || self->deregistering);
}

static
void
slsi_ims_wifi_stop(
    SlsiIms* self)
{
    INFO_(self, "IMS over Wi-Fi ends");
    slsi_ims_ho_end(self, FALSE);
    slsi_ims_del_pdn(self, FALSE);
    if (self->deregistering) {
        self->deregistering = FALSE;
        gutil_source_clear(&self->dereg_id);
    }
    slsi_ims_set_state(self, BINDER_EXT_IMS_STATE_NOT_REGISTERED, 0, TRUE);
    self->on_wifi = FALSE;
}

/* Called first thing by slsi_ims_update_wanted() */
static
void
slsi_ims_update_wifi(
    SlsiIms* self)
{
    if (self->on_wifi) {
        if (!slsi_ims_wifi_ok(self)) {
            slsi_ims_wifi_stop(self);
        } else if (self->pdn_state == PDN_NONE && self->registration_on &&
            !self->deregistering) {
            /* Deregistered, and switched on again meanwhile */
            slsi_ims_start_pdn(self);
        }
    } else if (!self->have_call && self->registration_on &&
        !self->deregistering && slsi_ims_wifi_ok(self)) {
        /* Cellular first: there's no LTE IMS data call to keep */
        INFO_(self, "IMS over Wi-Fi");
        self->on_wifi = TRUE;
        self->pdn = self->tunnel.pdn;
        slsi_ims_start_pdn(self);
    }
    slsi_ims_ho_check(self);
}

/* The tunnel is still there, with something new about it */
static
void
slsi_ims_wifi_tunnel_changed(
    SlsiIms* self)
{
    const SlsiPdnInfo* pdn = &self->tunnel.pdn;

    if (!slsi_ims_pdn_info_equal_addr(&self->pdn, pdn)) {
        INFO_(self, "the Wi-Fi tunnel has a new address");
        slsi_ims_del_pdn(self, FALSE);
        self->pdn = *pdn;
        slsi_ims_start_pdn(self);
    } else if (!slsi_ims_pdn_info_equal_pcscf(&self->pdn, pdn)) {
        INFO_(self, "the Wi-Fi tunnel has new P-CSCF servers");
        self->pdn = *pdn;
        switch (self->pdn_state) {
        case PDN_SENT:
            slsi_ims_send(self, SLSI_REQ_AIMS_ADD_PDN_INFO,
                "AIMS_ADD_PDN_INFO", slsi_ims_add_pdn_bytes(self,
                SLSI_ADD_PDN_PCSCF_CHANGED));
            break;
        case PDN_SENDING:
            slsi_ims_cancel(self, &self->pdn_req);
            slsi_ims_send_pdn(self);
            break;
        case PDN_NONE:
        case PDN_NO_PCSCF:
            break;
        }
    } else {
        self->pdn = *pdn;
    }
}

/* luneos-vowifi keeps the tunnel down while IMS is (to be) on LTE */
static
void
slsi_ims_update_hold(
    SlsiIms* self)
{
    const gboolean hold = self->vowifi_hold && !self->on_wifi &&
        self->ho != HO_TO_WIFI && (self->wanted || self->have_call);

    if (!self->tunnel_ours) {
        /* The file is the tunnel's slot's, in this very process: ours
         * goes unless that slot has written its own already */
        if (slsi_ims_holder == self && self->vowifi_hold) {
            slsi_ims_holder = NULL;
            DBG_(self, "letting the Wi-Fi tunnel go");
            if (unlink(self->vowifi_hold) && errno != ENOENT) {
                WARN_(self, "%s: %s", self->vowifi_hold, strerror(errno));
            }
        }
        self->holding = FALSE;
    } else if ((self->holding != hold || self->hold_unknown) &&
        self->vowifi_hold) {
        GError* error = NULL;

        self->hold_unknown = FALSE;

        if (hold) {
            char* dir = g_path_get_dirname(self->vowifi_hold);
            char* pid = g_strdup_printf("%d\n", (int)getpid());

            DBG_(self, "holding the Wi-Fi tunnel down");
            g_mkdir_with_parents(dir, 0700);
            if (!g_file_set_contents_full(self->vowifi_hold, pid, -1,
                G_FILE_SET_CONTENTS_CONSISTENT, 0600, &error)) {
                WARN_(self, "%s", error->message);
                g_error_free(error);
            }
            g_free(pid);
            g_free(dir);
            slsi_ims_holder = self;
        } else {
            DBG_(self, "letting the Wi-Fi tunnel go");
            slsi_ims_holder = NULL;
            if (unlink(self->vowifi_hold) && errno != ENOENT) {
                WARN_(self, "%s: %s", self->vowifi_hold, strerror(errno));
            }
        }
        self->holding = hold;
    }
}

static
void
slsi_ims_vowifi_changed(
    GFileMonitor* monitor,
    GFile* file,
    GFile* other,
    GFileMonitorEvent event,
    gpointer user_data)
{
    switch (event) {
    case G_FILE_MONITOR_EVENT_CHANGES_DONE_HINT:
    case G_FILE_MONITOR_EVENT_DELETED:
    case G_FILE_MONITOR_EVENT_CREATED:
    case G_FILE_MONITOR_EVENT_MOVED_IN:
    case G_FILE_MONITOR_EVENT_MOVED_OUT:
    case G_FILE_MONITOR_EVENT_RENAMED:
        slsi_ims_vowifi_reload(BINDER_EXT_IMS(user_data));
        break;
    default:
        break;
    }
}

/*==========================================================================*
 * Indications
 *==========================================================================*/

static
void
slsi_ims_support_service_ind(
    SlsiRadioExt* ext,
    int slot,
    guint msg_id,
    const guint8* data,
    gsize len,
    void* user_data)
{
    SlsiIms* self = THIS(user_data);

    if (slsi_ims_msg_parse_support_service_ind(data, len, &self->service)) {
        self->have_service = TRUE;
        DBG_(self, "IMS_SUPPORT_SERVICE: VoPS %u, RAT %u, registration %u",
            self->service.vops, self->service.rat, self->service.reg_state);
        slsi_ims_update_wanted(self);
    } else {
        WARN_(self, "bad IMS_SUPPORT_SERVICE");
    }
}

/* Only said: the plugin's own retries decide when the data call is tried */
static
void
slsi_ims_throttled_ind(
    SlsiRadioExt* ext,
    int slot,
    guint msg_id,
    const guint8* data,
    gsize len,
    void* user_data)
{
    SlsiIms* self = THIS(user_data);
    guint64 ms;
    guint apn, cid;

    if (!slsi_ims_msg_parse_throttled_ind(data, len, &ms, &apn, &cid)) {
        WARN_(self, "bad IMS_THROTTLED_TIME");
    } else if ((apn & SLSI_APN_TYPE_IMS) && ms) {
        WARN_(self, "the network throttles the IMS data call for %"
            G_GUINT64_FORMAT " s", (ms + 999) / 1000);
    } else {
        DBG_(self, "IMS_THROTTLED_TIME: %" G_GUINT64_FORMAT " ms, APN "
            "types 0x%x, cid %u", ms, apn, cid);
    }
}

static
void
slsi_ims_registration_ind(
    SlsiRadioExt* ext,
    int slot,
    guint msg_id,
    const guint8* data,
    gsize len,
    void* user_data)
{
    SlsiIms* self = THIS(user_data);
    SlsiRegistration reg;

    if (!slsi_ims_msg_parse_registration(data, len, &reg)) {
        WARN_(self, "bad AIMS_REGISTRATION");
        return;
    }
    INFO_(self, "AIMS_REGISTRATION state %u, features 0x%02x, status %u%s%s",
        reg.state, reg.features, reg.status, reg.text ? ", " : "",
        reg.text ? reg.text : "");

    if (reg.state == SLSI_REG_VOLTE_REGISTERED) {
        self->retry_ms = self->retry_min_ms;
        slsi_ims_set_state(self, BINDER_EXT_IMS_STATE_REGISTERED,
            reg.features, TRUE);
    } else if (reg.state == SLSI_REG_VOLTE_NOT_REGISTERED) {
        if (self->deregistering) {
            slsi_ims_dereg_done(self);
        } else if (self->ho == HO_TO_WIFI && !self->have_call &&
            reg.status == SLSI_REG_STATUS_SUCCESS) {
            /*
             * The registration the handover was to carry over to Wi-Fi
             * ended with LTE's PDN, which the network took (a fall back
             * to 3G), before the tunnel came. Handing it over now fails
             * (status 5) and so would back off: register afresh over
             * Wi-Fi as soon as the tunnel is there. Seen on a Pixel 9a,
             * where this took 35 to 150 s instead of seconds.
             */
            INFO_(self, "the registration ended during the handover");
            slsi_ims_send(self, SLSI_REQ_AIMS_HO_TO_WIFI_READY,
                "AIMS_HO_TO_WIFI_READY (failed)",
                slsi_ims_msg_ho_to_wifi_ready(SLSI_HO_TO_WIFI_FAILED));
            slsi_ims_ho_end(self, FALSE);
            slsi_ims_del_pdn(self, TRUE);
            slsi_ims_set_state(self, BINDER_EXT_IMS_STATE_NOT_REGISTERED, 0,
                TRUE);
            slsi_ims_update_wanted(self);
        } else if (self->pdn_state == PDN_NONE ||
            self->pdn_state == PDN_NO_PCSCF) {
            /* Not about anything we asked for */
            slsi_ims_set_state(self, BINDER_EXT_IMS_STATE_NOT_REGISTERED, 0,
                TRUE);
        } else if (self->pdn_state == PDN_SENDING) {
            /*
             * The modem hasn't taken our AIMS_ADD_PDN_INFO yet, so this
             * is about the PDN before it: AIMS_DEL_PDN_INFO, sent when a
             * handover brings a new address, ends that registration and
             * the modem says so (status 0) before it answers the new
             * AIMS_ADD_PDN_INFO. Seen on the Pixel 9a, Wi-Fi to LTE.
             * Taking it for a failure dropped the new PDN and waited 30 s.
             */
            DBG_(self, "not about the PDN under way");
        } else {
            switch (reg.status) {
            case SLSI_REG_STATUS_FAIL_RETRY:
            case SLSI_REG_STATUS_NETWORK_TRIGGERED:
            case SLSI_REG_STATUS_FAIL_PCSCF_EXHAUSTED:
                /* The modem keeps trying, on the same PDN */
                slsi_ims_set_state(self, BINDER_EXT_IMS_STATE_REGISTERING,
                    0, TRUE);
                break;
            case SLSI_REG_STATUS_FAIL_ONGOING_CALL:
            case SLSI_REG_STATUS_FAIL_START_TIMER:
                /* Nothing to do about it */
                slsi_ims_set_state(self,
                    BINDER_EXT_IMS_STATE_NOT_REGISTERED, 0, TRUE);
                break;
            default:
                /*
                 * 403, no response, a failure the modem won't retry: let
                 * the PDN go and try again later from the start
                 */
                slsi_ims_del_pdn(self, FALSE);
                slsi_ims_set_state(self,
                    BINDER_EXT_IMS_STATE_NOT_REGISTERED, 0, TRUE);
                slsi_ims_block(self);
                break;
            }
        }
    }
    slsi_ims_registration_clear(&reg);
}

static
void
slsi_ims_radio_state_ind(
    SlsiRadioExt* ext,
    int slot,
    guint msg_id,
    const guint8* data,
    gsize len,
    void* user_data)
{
    SlsiIms* self = THIS(user_data);

    if (len >= 4) {
        const guint state = data[0] | (data[1] << 8) | (data[2] << 16) |
            ((guint)data[3] << 24);

        DBG_(self, "radio state %u", state);
        if (state == RADIO_STATE_UNAVAILABLE) {
            if (!self->radio_unavailable) {
                INFO_(self, "radio unavailable, starting over");
                self->radio_unavailable = TRUE;
                slsi_ims_forget(self);
                if (self->stack != STACK_NONE) {
                    self->stack = STACK_RESET;
                }
                slsi_ims_update_wanted(self);
            }
        } else if (state == RADIO_STATE_ON && self->radio_unavailable) {
            self->radio_unavailable = FALSE;
            slsi_ims_update(self);
        }
    }
}

static
void
slsi_ims_connected(
    SlsiRadioExt* ext,
    gboolean connected,
    void* user_data)
{
    SlsiIms* self = THIS(user_data);

    if (connected) {
        if (self->stack == STACK_NONE) {
            self->stack = STACK_RESET;
            slsi_ims_update(self);
        }
    } else {
        INFO_(self, "radioExternal gone");
        slsi_ims_forget(self);
        self->stack = STACK_NONE;
        self->radio_unavailable = FALSE;
        slsi_ims_update_wanted(self);
    }
}

/*==========================================================================*
 * Registration results
 *==========================================================================*/

static
void
slsi_ims_result_free(
    SlsiImsResult* r)
{
    if (r->destroy) {
        r->destroy(r->user_data);
    }
    g_free(r);
}

static
gboolean
slsi_ims_complete_results(
    gpointer user_data)
{
    SlsiIms* self = THIS(user_data);

    self->results_id = 0;
    g_object_ref(self);
    while (self->results) {
        GSList* first = self->results;
        SlsiImsResult* r = first->data;

        self->results = g_slist_delete_link(self->results, first);
        if (r->complete) {
            r->complete(BINDER_EXT_IMS(self), BINDER_EXT_IMS_RESULT_OK,
                r->user_data);
        }
        slsi_ims_result_free(r);
    }
    g_object_unref(self);
    return G_SOURCE_REMOVE;
}

/*==========================================================================*
 * BinderExtImsInterface
 *==========================================================================*/

static
BINDER_EXT_IMS_STATE
slsi_ims_get_state(
    BinderExtIms* ims)
{
    return THIS(ims)->state;
}

static
BINDER_EXT_IMS_REGISTRATION_TECHNOLOGY
slsi_ims_get_registration_technology(
    BinderExtIms* ims)
{
    SlsiIms* self = THIS(ims);

    return self->state != BINDER_EXT_IMS_STATE_REGISTERED ?
        BINDER_EXT_IMS_REGISTRATION_TECHNOLOGY_UNKNOWN : self->on_wifi ?
        BINDER_EXT_IMS_REGISTRATION_TECHNOLOGY_IWLAN :
        BINDER_EXT_IMS_REGISTRATION_TECHNOLOGY_CELLULAR;
}

static
guint
slsi_ims_set_registration(
    BinderExtIms* ims,
    BINDER_EXT_IMS_REGISTRATION registration,
    BinderExtImsResultFunc complete,
    GDestroyNotify destroy,
    void* user_data)
{
    SlsiIms* self = THIS(ims);
    const gboolean on = (registration == BINDER_EXT_IMS_REGISTRATION_ON);
    SlsiImsResult* r = g_new0(SlsiImsResult, 1);

    DBG_(self, "registration %s", on ? "on" : "off");
    if (self->registration_on != on) {
        self->registration_on = on;
        if (!on) {
            slsi_ims_ho_end(self, FALSE);
        }
        if (on) {
            slsi_ims_unblock_now(self);
        } else if (self->pdn_state == PDN_SENT &&
            (self->state == BINDER_EXT_IMS_STATE_REGISTERED ||
             self->state == BINDER_EXT_IMS_STATE_REGISTERING)) {
            /* Keep the data call until the modem has deregistered */
            self->deregistering = TRUE;
            slsi_ims_send(self, SLSI_REQ_AIMS_DEREGISTRATION,
                "AIMS_DEREGISTRATION", slsi_ims_msg_deregistration());
            gutil_source_clear(&self->dereg_id);
            self->dereg_id = g_timeout_add(self->dereg_ms,
                slsi_ims_dereg_timeout, self);
        } else {
            slsi_ims_del_pdn(self, FALSE);
            slsi_ims_set_state(self, BINDER_EXT_IMS_STATE_NOT_REGISTERED, 0,
                TRUE);
        }
        slsi_ims_update_wanted(self);
    }

    /* The modem doesn't answer this as such */
    r->id = ++self->last_result_id;
    if (!r->id) {
        r->id = ++self->last_result_id;
    }
    r->complete = complete;
    r->destroy = destroy;
    r->user_data = user_data;
    self->results = g_slist_append(self->results, r);
    if (!self->results_id) {
        self->results_id = g_idle_add(slsi_ims_complete_results, self);
    }
    return r->id;
}

static
void
slsi_ims_cancel_registration(
    BinderExtIms* ims,
    guint id)
{
    SlsiIms* self = THIS(ims);
    GSList* l;

    for (l = self->results; l; l = l->next) {
        SlsiImsResult* r = l->data;

        if (r->id == id) {
            self->results = g_slist_delete_link(self->results, l);
            slsi_ims_result_free(r);
            break;
        }
    }
}

static
gulong
slsi_ims_add_state_handler(
    BinderExtIms* ims,
    BinderExtImsFunc handler,
    void* user_data)
{
    return G_LIKELY(handler) ? g_signal_connect(THIS(ims),
        SIGNAL_STATE_CHANGED_NAME, G_CALLBACK(handler), user_data) : 0;
}

static
void
slsi_ims_remove_handler(
    BinderExtIms* ims,
    gulong id)
{
    if (G_LIKELY(id)) {
        g_signal_handler_disconnect(THIS(ims), id);
    }
}

static
gboolean
slsi_ims_get_data_call_wanted(
    BinderExtIms* ims)
{
    return THIS(ims)->wanted;
}

static
void
slsi_ims_set_data_call(
    BinderExtIms* ims,
    const BinderExtImsDataCall* call)
{
    SlsiIms* self = THIS(ims);

    if (call) {
        slsi_ims_data_call_changed(self, call);
    } else if (self->have_call) {
        slsi_ims_data_call_gone(self);
    }
}

static
void
slsi_ims_iface_init(
    BinderExtImsInterface* iface)
{
    iface->flags |= BINDER_EXT_IMS_INTERFACE_FLAG_SMS_SUPPORT |
        BINDER_EXT_IMS_INTERFACE_FLAG_VOICE_SUPPORT |
        BINDER_EXT_IMS_INTERFACE_FLAG_DATA_CALL;
    iface->version = BINDER_EXT_IMS_INTERFACE_VERSION;
    iface->get_state = slsi_ims_get_state;
    iface->set_registration = slsi_ims_set_registration;
    iface->cancel = slsi_ims_cancel_registration;
    iface->add_state_handler = slsi_ims_add_state_handler;
    iface->remove_handler = slsi_ims_remove_handler;
    iface->get_registration_technology =
        slsi_ims_get_registration_technology;
    iface->get_data_call_wanted = slsi_ims_get_data_call_wanted;
    iface->set_data_call = slsi_ims_set_data_call;
}

/*==========================================================================*
 * API
 *==========================================================================*/

BinderExtIms*
slsi_ims_new(
    SlsiRadioExt* ext,
    int slot,
    const SlsiImsConfig* config,
    const char* log_prefix)
{
    SlsiIms* self = g_object_new(THIS_TYPE, NULL);
    SlsiRadioExt* e = slsi_radio_ext_ref(ext);

    self->ext = e;
    self->slot = slot;
    self->peer_call_ms = PEER_CALL_MS;
    self->peer_wait_ms = PEER_WAIT_MS;
    slsi_ims_all = g_slist_prepend(slsi_ims_all, self);
    self->log_prefix = (log_prefix && log_prefix[0]) ?
        g_strconcat(log_prefix, " ", NULL) : g_strdup("");
    if (config) {
        self->config.stock_menu = config->stock_menu;
        self->config.manufacturer = self->id_strings[0] =
            g_strdup(config->manufacturer);
        self->config.model = self->id_strings[1] = g_strdup(config->model);
        self->config.build = self->id_strings[2] = g_strdup(config->build);
        self->config.product = self->id_strings[3] =
            g_strdup(config->product);
        self->config.os_version = self->id_strings[4] =
            g_strdup(config->os_version);
        self->config.user_agent = self->id_strings[5] =
            g_strdup(config->user_agent);
        if (config->vowifi_dir) {
            GFile* env;

            self->vowifi_env = g_build_filename(config->vowifi_dir,
                VOWIFI_ENV, NULL);
            self->vowifi_hold = g_build_filename(config->vowifi_dir,
                VOWIFI_HOLD, NULL);
            self->vowifi_pending = g_build_filename(config->vowifi_dir,
                VOWIFI_PENDING, NULL);
            self->vowifi_handover = g_build_filename(config->vowifi_dir,
                VOWIFI_HANDOVER, NULL);
            self->vowifi_modem = g_build_filename(config->vowifi_dir,
                VOWIFI_MODEM, NULL);
            self->modem = g_strdup(config->vowifi_modem);
            self->wifi_preferred = config->vowifi_wifi_preferred;
            /* The directory may come later: GLib watches for it */
            env = g_file_new_for_path(self->vowifi_env);
            self->vowifi_monitor = g_file_monitor_file(env,
                G_FILE_MONITOR_NONE, NULL, NULL);
            if (self->vowifi_monitor) {
                self->vowifi_monitor_id = g_signal_connect(
                    self->vowifi_monitor, "changed",
                    G_CALLBACK(slsi_ims_vowifi_changed), self);
            }
            g_object_unref(env);
            env = g_file_new_for_path(self->vowifi_pending);
            self->pending_monitor = g_file_monitor_file(env,
                G_FILE_MONITOR_NONE, NULL, NULL);
            if (self->pending_monitor) {
                self->pending_monitor_id = g_signal_connect(
                    self->pending_monitor, "changed",
                    G_CALLBACK(slsi_ims_vowifi_changed), self);
            }
            g_object_unref(env);
            env = g_file_new_for_path(self->vowifi_modem);
            self->modem_monitor = g_file_monitor_file(env,
                G_FILE_MONITOR_NONE, NULL, NULL);
            if (self->modem_monitor) {
                self->modem_monitor_id = g_signal_connect(
                    self->modem_monitor, "changed",
                    G_CALLBACK(slsi_ims_vowifi_changed), self);
            }
            g_object_unref(env);
        }
    }

    self->ext_id[EXT_EVENT_CONNECTED] =
        slsi_radio_ext_add_connected_handler(e, slsi_ims_connected, self);
    self->ext_id[EXT_EVENT_RADIO_STATE] =
        slsi_radio_ext_add_indication_handler(e, slot,
            SLSI_IND_RADIO_STATE_CHANGED, slsi_ims_radio_state_ind, self);
    self->ext_id[EXT_EVENT_SUPPORT_SERVICE] =
        slsi_radio_ext_add_indication_handler(e, slot,
            SLSI_IND_IMS_SUPPORT_SERVICE, slsi_ims_support_service_ind, self);
    self->ext_id[EXT_EVENT_THROTTLED] =
        slsi_radio_ext_add_indication_handler(e, slot,
            SLSI_IND_IMS_THROTTLED_TIME, slsi_ims_throttled_ind, self);
    self->ext_id[EXT_EVENT_REGISTRATION] =
        slsi_radio_ext_add_indication_handler(e, slot,
            SLSI_IND_AIMS_REGISTRATION, slsi_ims_registration_ind, self);

    self->tunnel_ours = TRUE;
    if (self->vowifi_env) {
        /* A hold or handover file left by an ofonod before us is no one's;
         * one of the tunnel's slot in this ofonod is not ours to take */
        self->tunnel_ours = slsi_ims_tunnel_ours(self);
        if (self->tunnel_ours && unlink(self->vowifi_hold) &&
            errno != ENOENT) {
            WARN_(self, "%s: %s", self->vowifi_hold, strerror(errno));
        }
        slsi_ims_ho_file(self, NULL);
        slsi_ims_vowifi_reload(BINDER_EXT_IMS(self));
    }
    if (slsi_radio_ext_is_connected(e)) {
        self->stack = STACK_RESET;
        slsi_ims_update(self);
    }
    return BINDER_EXT_IMS(self);
}

void
slsi_ims_set_sim_ready(
    BinderExtIms* ims,
    gboolean ready)
{
    SlsiIms* self = THIS(ims);

    if (self->sim_ready != ready) {
        DBG_(self, "SIM %sready", ready ? "" : "not ");
        self->sim_ready = ready;
        if (!ready) {
            slsi_ims_unblock_now(self);
        }
        slsi_ims_update(self);
    }
}

/* Whether luneos-vowifi's tunnel is for our SIM: its modem file names
 * our modem, or there is none (an older luneos-vowifi, or not yet) */
static
gboolean
slsi_ims_tunnel_ours(
    SlsiIms* self)
{
    gboolean ours = TRUE;
    char* text = NULL;

    if (self->modem && self->vowifi_modem &&
        g_file_get_contents(self->vowifi_modem, &text, NULL, NULL)) {
        ours = !strcmp(g_strstrip(text), self->modem);
        g_free(text);
    }
    return ours;
}

void
slsi_ims_vowifi_reload(
    BinderExtIms* ims)
{
    SlsiIms* self = THIS(ims);
    SlsiWifiTunnel tunnel;
    gboolean have = FALSE;
    char* text = NULL;
    const gboolean ours = slsi_ims_tunnel_ours(self);

    if (self->tunnel_ours != ours) {
        INFO_(self, "the Wi-Fi tunnel is %s", ours ? "for this SIM" :
            "for another SIM");
        self->tunnel_ours = ours;
        if (ours) {
            /* What the other slot left there goes or becomes ours */
            self->hold_unknown = TRUE;
            if (self->ho != HO_TO_WIFI) {
                slsi_ims_ho_file(self, NULL);
            }
        }
    }
    if (ours && self->vowifi_env && g_file_get_contents(self->vowifi_env,
        &text, NULL, NULL)) {
        have = slsi_wifi_tunnel_parse(&tunnel, text);
        g_free(text);
    }
    if (!have) {
        if (self->have_tunnel) {
            INFO_(self, "the Wi-Fi tunnel is gone");
            self->have_tunnel = FALSE;
        }
    } else {
        const gboolean had = self->have_tunnel;

        if (!had) {
            INFO_(self, "the Wi-Fi tunnel is up, %u + %u P-CSCF",
                tunnel.pdn.n_pcscf4, tunnel.pdn.n_pcscf6);
        }
        self->tunnel = tunnel;
        self->have_tunnel = TRUE;
        if (!had && self->ho == HO_TO_WIFI) {
            self->on_wifi = TRUE;
            slsi_ims_ho_done(self, &self->tunnel.pdn);
        } else if (had && self->on_wifi) {
            slsi_ims_wifi_tunnel_changed(self);
        }
    }
    self->tunnel_pending = ours && self->vowifi_pending &&
        g_file_test(self->vowifi_pending, G_FILE_TEST_EXISTS);
    slsi_ims_update_wanted(self);
}

void
slsi_ims_set_in_call(
    BinderExtIms* ims,
    gboolean in_call)
{
    SlsiIms* self = THIS(ims);
    GSList* l;

    if (self->in_call == in_call) {
        return;
    }
    self->in_call = in_call;
    if (!in_call) {
        /* A handover to LTE may have waited for the call to end */
        slsi_ims_update_wanted(self);
    }
    for (l = slsi_ims_all; l; l = l->next) {
        SlsiIms* other = l->data;

        if (other == self || other->ext != self->ext) {
            continue;
        }
        gutil_source_clear(&other->peer_call_id);
        if (!in_call) {
            /* Its voice over PS takes a moment to be back */
            other->peer_call_id = g_timeout_add(other->peer_call_ms,
                slsi_ims_peer_call_over, other);
        }
    }
}

void
slsi_ims_set_handover_timeouts(
    BinderExtIms* ims,
    guint ho_ms,
    guint ho_retry_ms)
{
    SlsiIms* self = THIS(ims);

    self->ho_ms = ho_ms;
    self->ho_retry_ms = ho_retry_ms;
}

void
slsi_ims_set_peer_call_timeout(
    BinderExtIms* ims,
    guint ms)
{
    THIS(ims)->peer_call_ms = ms;
}

void
slsi_ims_set_peer_wait(
    BinderExtIms* ims,
    guint ms)
{
    THIS(ims)->peer_wait_ms = ms;
}

void
slsi_ims_set_timeouts(
    BinderExtIms* ims,
    guint retry_min_ms,
    guint retry_max_ms,
    guint dereg_ms)
{
    SlsiIms* self = THIS(ims);

    self->retry_min_ms = self->retry_ms = retry_min_ms;
    self->retry_max_ms = retry_max_ms;
    self->dereg_ms = dereg_ms;
    self->support_retry_ms = MIN(SUPPORT_RETRY_MS, retry_min_ms);
}

/*==========================================================================*
 * Internals
 *==========================================================================*/

static
void
slsi_ims_init(
    SlsiIms* self)
{
    self->state = BINDER_EXT_IMS_STATE_NOT_REGISTERED;
    self->retry_min_ms = self->retry_ms = RETRY_MIN_MS;
    self->support_retry_ms = SUPPORT_RETRY_MS;
    self->retry_max_ms = RETRY_MAX_MS;
    self->dereg_ms = DEREG_MS;
    self->ho_ms = HO_WIFI_MS;
    self->ho_retry_ms = HO_RETRY_MS;
}

static
void
slsi_ims_finalize(
    GObject* object)
{
    SlsiIms* self = THIS(object);
    guint i;

    slsi_ims_cancel_all(self);
    gutil_source_clear(&self->retry_id);
    gutil_source_clear(&self->results_id);
    g_slist_free_full(self->results, (GDestroyNotify) slsi_ims_result_free);
    slsi_radio_ext_remove_all_handlers(self->ext, self->ext_id);
    slsi_radio_ext_unref(self->ext);
    if (self->vowifi_monitor) {
        g_signal_handler_disconnect(self->vowifi_monitor,
            self->vowifi_monitor_id);
        g_file_monitor_cancel(self->vowifi_monitor);
        g_object_unref(self->vowifi_monitor);
    }
    if (self->pending_monitor) {
        g_signal_handler_disconnect(self->pending_monitor,
            self->pending_monitor_id);
        g_file_monitor_cancel(self->pending_monitor);
        g_object_unref(self->pending_monitor);
    }
    if (self->modem_monitor) {
        g_signal_handler_disconnect(self->modem_monitor,
            self->modem_monitor_id);
        g_file_monitor_cancel(self->modem_monitor);
        g_object_unref(self->modem_monitor);
    }
    gutil_source_clear(&self->ho_id);
    gutil_source_clear(&self->ho_retry_id);
    gutil_source_clear(&self->peer_call_id);
    gutil_source_clear(&self->peer_wait_id);
    slsi_ims_all = g_slist_remove(slsi_ims_all, self);
    if (self->ho == HO_TO_WIFI) {
        slsi_ims_ho_file(self, NULL);
    }
    if (self->holding) {
        unlink(self->vowifi_hold);
    }
    if (slsi_ims_holder == self) {
        slsi_ims_holder = NULL;
    }
    g_free(self->vowifi_env);
    g_free(self->vowifi_hold);
    g_free(self->vowifi_pending);
    g_free(self->vowifi_handover);
    g_free(self->vowifi_modem);
    g_free(self->modem);
    for (i = 0; i < G_N_ELEMENTS(self->id_strings); i++) {
        g_free(self->id_strings[i]);
    }
    g_free(self->log_prefix);
    G_OBJECT_CLASS(PARENT_CLASS)->finalize(object);
}

static
void
slsi_ims_class_init(
    SlsiImsClass* klass)
{
    G_OBJECT_CLASS(klass)->finalize = slsi_ims_finalize;
    slsi_ims_signals[SIGNAL_STATE_CHANGED] =
        g_signal_new(SIGNAL_STATE_CHANGED_NAME, G_OBJECT_CLASS_TYPE(klass),
            G_SIGNAL_RUN_FIRST, 0, NULL, NULL, NULL, G_TYPE_NONE, 0);
}
