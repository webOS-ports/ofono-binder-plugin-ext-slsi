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

#include "slsi_ims_msg.h"
#include "slsi_msg.h"

#include <arpa/inet.h>
#include <string.h>

/* Hidden menu tags (RegistrationAdaptor.HIDDENMENU_TAG_*) */
enum slsi_menu_tag {
    MENU_APN = 7,
    MENU_SELF_PORT = 9,
    MENU_PCSCF_PORT = 10,
    MENU_REG_EXPIRES = 11,
    MENU_AUDIO_PORT = 264,
    MENU_VIDEO_PORT = 266,
    MENU_USER_AGENT = 519,
    MENU_TIMER_A = 523,
    MENU_TIMER_E = 527,
    MENU_TIMER_G = 529,
    MENU_TIMER_I = 531,
    MENU_TIMER_K = 533,
    MENU_UA_MANUFACTURER = 772,
    MENU_UA_MODEL = 773,
    MENU_UA_SW_VERSION = 774,
    MENU_UA_PRODUCT = 775,
    MENU_OS_VERSION = 776,
    MENU_IS_OMA_DM_UPDATE = 777,
    MENU_VOWIFI_EMERGENCY_PIDF = 1044,
    MENU_VOLTE_EMERGENCY_PIDF = 1045,
    MENU_EPSFB_SILENT_RETRY_ERROR = 1080,
    MENU_SILENT_RETRY = 1081,
    MENU_SILENT_RETRY_ERROR = 1082,
    MENU_RTT_SUPPORTED = 1084
};

/* AIMS_ADD_PDN_INFO constants */
#define ADD_PDN_HD_INTERNET 17
#define ADD_PDN_ADDITIONAL_SIZE 500
#define ADD_PDN_ADDITIONAL_LTE 12
#define ADD_PDN_ADDITIONAL_WIFI 20
#define ADD_PDN_ADDITIONAL_WIFI_2 48
#define ADD_PDN_TLV_SIP_DELEGATE 1
#define ADD_PDN_TLV_BAND 2
#define ADD_PDN_TLV_CELL_ID 4
#define ADD_PDN_TLV_TAC 5
#define ADD_PDN_TLV_IFINDEX 6

static
GBytes*
slsi_ims_msg_take(
    SlsiWriter* w)
{
    gsize len;
    guint8* data = slsi_writer_free(w, &len);

    return g_bytes_new_take(data, len);
}

GBytes*
slsi_ims_msg_stack(
    gboolean sim_present,
    int slot)
{
    SlsiWriter w;

    /* RilReqStackStartReq: simStatus, stackType = slot + 1 */
    slsi_writer_init(&w);
    slsi_writer_u8(&w, sim_present ? 1 : 0);
    slsi_writer_u8(&w, (guint)(slot + 1));
    return slsi_ims_msg_take(&w);
}

static
void
slsi_menu_int(
    SlsiWriter* w,
    guint tag,
    gint32 value)
{
    slsi_writer_u16(w, tag);
    slsi_writer_u32(w, (guint32)value);
}

/* Strings end with "##"; no length, no terminator */
static
void
slsi_menu_str(
    SlsiWriter* w,
    guint tag,
    const char* value)
{
    if (value) {
        slsi_writer_u16(w, tag);
        slsi_writer_bytes(w, value, strlen(value));
        slsi_writer_bytes(w, "##", 2);
    }
}

/*
 * Shannon's DeviceInfoUtil keeps a system property as it is if it's all
 * [A-Za-z0-9_.-], and drops every other character otherwise.
 */
static
char*
slsi_menu_sanitize(
    const char* value)
{
    if (value) {
        char* out = g_strdup(value);
        char* d = out;
        const char* s;

        for (s = value; *s; s++) {
            if (g_ascii_isalnum(*s) || *s == '-' || *s == '_' || *s == '.') {
                *d++ = *s;
            }
        }
        *d = 0;
        return out;
    }
    return NULL;
}

static
void
slsi_menu_id(
    SlsiWriter* w,
    guint tag,
    const char* value)
{
    char* clean = slsi_menu_sanitize(value);

    slsi_menu_str(w, tag, clean);
    g_free(clean);
}

static
GBytes*
slsi_menu_finish(
    SlsiWriter* items)
{
    SlsiWriter w;
    gsize len;
    guint8* data = slsi_writer_free(items, &len);

    /* RilReqHiddenMenu: moreExpected, dataLength, data */
    slsi_writer_init(&w);
    slsi_writer_u8(&w, 0);
    slsi_writer_u16(&w, (guint)len);
    slsi_writer_bytes(&w, data, len);
    g_free(data);
    return slsi_ims_msg_take(&w);
}

static
void
slsi_menu_timers(
    SlsiWriter* w)
{
    slsi_menu_int(w, MENU_TIMER_A, 30);
    slsi_menu_int(w, MENU_TIMER_E, 30);
    slsi_menu_int(w, MENU_TIMER_G, 30);
    slsi_menu_int(w, MENU_TIMER_I, 30);
    slsi_menu_int(w, MENU_TIMER_K, 30);
}

GBytes*
slsi_ims_msg_hidden_menu(
    const SlsiImsConfig* config)
{
    SlsiWriter w;

    slsi_writer_init(&w);
    if (config->stock_menu) {
        /*
         * Shannon's service sends this as the first of two parts, the
         * second describing video media; here it is the only one.
         */
        slsi_menu_str(&w, MENU_APN, "IMS");
        slsi_menu_int(&w, MENU_SELF_PORT, 5060);
        slsi_menu_int(&w, MENU_PCSCF_PORT, 5060);
        slsi_menu_int(&w, MENU_REG_EXPIRES, 600000);
        slsi_menu_int(&w, MENU_AUDIO_PORT, 7010);
        slsi_menu_int(&w, MENU_VIDEO_PORT, 26300);
        slsi_menu_timers(&w);
        slsi_menu_id(&w, MENU_UA_MANUFACTURER, config->manufacturer);
        slsi_menu_id(&w, MENU_UA_MODEL, config->model);
        slsi_menu_id(&w, MENU_UA_SW_VERSION, config->build);
        slsi_menu_id(&w, MENU_UA_PRODUCT, config->product);
        slsi_menu_id(&w, MENU_OS_VERSION, config->os_version);
        slsi_menu_str(&w, MENU_USER_AGENT, config->user_agent);
        slsi_menu_int(&w, MENU_VOWIFI_EMERGENCY_PIDF, 1);
        slsi_menu_int(&w, MENU_VOLTE_EMERGENCY_PIDF, 0);
        /* No silent redial after a failed call, no real-time text: what
         * Shannon's service sends where the SIM's policy says nothing */
        slsi_menu_int(&w, MENU_EPSFB_SILENT_RETRY_ERROR, 0);
        slsi_menu_int(&w, MENU_SILENT_RETRY, 0);
        slsi_menu_int(&w, MENU_SILENT_RETRY_ERROR, 0);
        slsi_menu_int(&w, MENU_RTT_SUPPORTED, 0);
    } else {
        /* omamobile's: the timers and the identity, as they are */
        slsi_menu_timers(&w);
        slsi_menu_str(&w, MENU_UA_MANUFACTURER, config->manufacturer);
        slsi_menu_str(&w, MENU_UA_MODEL, config->model);
        slsi_menu_str(&w, MENU_UA_SW_VERSION, config->build);
        slsi_menu_str(&w, MENU_UA_PRODUCT, config->product);
        slsi_menu_str(&w, MENU_OS_VERSION, config->os_version);
        slsi_menu_str(&w, MENU_USER_AGENT, config->user_agent);
    }
    return slsi_menu_finish(&w);
}

GBytes*
slsi_ims_msg_oma_dm(
    void)
{
    SlsiWriter w;

    /*
     * Is-OMA-DM-update, then the provisioned values: with nothing
     * provisioned the numbers are -1 and left out, and so is the default
     * domain. The empty AMR mode sets are left out too, so that the modem
     * keeps its own (as omamobile does).
     */
    slsi_writer_init(&w);
    slsi_menu_int(&w, MENU_IS_OMA_DM_UPDATE, 1);
    return slsi_menu_finish(&w);
}

static
GBytes*
slsi_ims_msg_add_pdn(
    const SlsiPdnInfo* pdn,
    SLSI_ADD_PDN_KIND kind,
    guint offering,
    const SlsiWifiAccess* wifi, /* NULL on cellular */
    SLSI_PROTOCOL protocol)
{
    const gboolean initial = (kind == SLSI_ADD_PDN_INITIAL);
    const gboolean v4 = (pdn->ip_type & SLSI_IP_V4) != 0;
    const gboolean v6 = (pdn->ip_type & SLSI_IP_V6) != 0;
    const guint n4 = v4 ? MIN(pdn->n_pcscf4, SLSI_PCSCF_MAX) : 0;
    const guint n6 = v6 ? MIN(pdn->n_pcscf6, SLSI_PCSCF_MAX) : 0;
    SlsiWriter w;
    guint i;

    /* RilReqAddPdnInfo; 663 + 4 * n4 + 16 * n6 bytes on LTE */
    slsi_writer_init(&w);
    slsi_writer_u8(&w, SLSI_PDN_TYPE_IMS);
    slsi_writer_u8(&w, pdn->ip_type);
    if (v4) {
        slsi_writer_bytes(&w, pdn->addr4, 4);
    } else {
        slsi_writer_zeros(&w, 4);
    }
    if (v6) {
        slsi_writer_bytes(&w, pdn->addr6, 16);
    } else {
        slsi_writer_zeros(&w, 16);
    }
    slsi_writer_u8(&w, ADD_PDN_HD_INTERNET);
    slsi_writer_u8(&w, 0);                      /* operatorId */
    slsi_writer_u8(&w, initial ? 0 : 1);        /* regStyle */
    slsi_writer_u8(&w, initial ? 1 : 0);        /* pdnNew */
    slsi_writer_u8(&w, 0);                      /* VoLTE auto-config */
    slsi_writer_u8(&w, 0);                      /* RCS auto-config */
    slsi_writer_u16(&w, offering);
    slsi_writer_u8(&w, 0);                      /* regType: IMS */
    /* initType */
    slsi_writer_u8(&w, initial ? 0 : (kind == SLSI_ADD_PDN_HANDOVER) ? 1 : 2);
    slsi_writer_u8(&w, wifi ? SLSI_IMS_NET_WIFI : SLSI_IMS_NET_CELLULAR);
    if (wifi) {
        slsi_writer_bytes(&w, wifi->bssid, 6);
    } else {
        slsi_writer_zeros(&w, 6);               /* Wi-Fi BSSID */
    }
    slsi_writer_u8(&w, n4);
    for (i = 0; i < n4; i++) {
        slsi_writer_bytes(&w, pdn->pcscf4[i], 4);
    }
    slsi_writer_u8(&w, n6);
    for (i = 0; i < n6; i++) {
        slsi_writer_bytes(&w, pdn->pcscf6[i], 16);
    }
    for (i = 0; i < 2; i++) {
        /* Primary, then secondary: IPv4, then IPv6 */
        if (v4) {
            slsi_writer_bytes(&w, pdn->dns4[i], 4);
        } else {
            slsi_writer_zeros(&w, 4);
        }
        if (v6) {
            slsi_writer_bytes(&w, pdn->dns6[i], 16);
        } else {
            slsi_writer_zeros(&w, 16);
        }
    }
    /*
     * The last cellular access: RAT, its time, the time now, TAC, cell.
     * All zeros, as Shannon's service sends before any registration on
     * cellular; on Wi-Fi it feeds the network info headers.
     */
    slsi_writer_zeros(&w, 23);
    slsi_writer_u32(&w, 0);                     /* E1 timer: emergency */
    slsi_writer_zeros(&w, 6);                   /* last PLMN, per digit */
    slsi_writer_zeros(&w, 2);                   /* its country */
    slsi_writer_u16(&w, wifi ? wifi->mtu : 0);  /* the tunnel's MTU */
    slsi_writer_u32(&w, 0);                     /* RCS capabilities */
    slsi_writer_u16(&w, 0);                     /* vendor capabilities */
    slsi_writer_u32(&w, 0);                     /* extended RCS */
    slsi_writer_u8(&w, 0);                      /* E911 AID */
    slsi_writer_zeros(&w, 32);
    /*
     * The additional fields: Shannon's service says 12 bytes on LTE (the
     * SIP delegate capability TLV) and always sends its whole 500-byte
     * buffer. So does this; whether the modem needs the tail is unknown.
     */
    if (!wifi) {
        slsi_writer_u16(&w, ADD_PDN_ADDITIONAL_LTE);
        slsi_writer_u16(&w, ADD_PDN_TLV_SIP_DELEGATE);
        slsi_writer_u16(&w, 8);
        slsi_writer_zeros(&w, 8);
        slsi_writer_zeros(&w, ADD_PDN_ADDITIONAL_SIZE -
            ADD_PDN_ADDITIONAL_LTE);
    } else {
        /* Protocol 2 adds the cell id, the TAC and the tunnel's ifindex */
        const guint n = (protocol >= SLSI_PROTOCOL_2) ?
            ADD_PDN_ADDITIONAL_WIFI_2 : ADD_PDN_ADDITIONAL_WIFI;

        slsi_writer_u16(&w, n);
        slsi_writer_u16(&w, ADD_PDN_TLV_SIP_DELEGATE);
        slsi_writer_u16(&w, 8);
        slsi_writer_zeros(&w, 8);
        slsi_writer_u16(&w, ADD_PDN_TLV_BAND);
        slsi_writer_u16(&w, 4);
        slsi_writer_u32(&w, 0);
        if (n == ADD_PDN_ADDITIONAL_WIFI_2) {
            slsi_writer_u16(&w, ADD_PDN_TLV_CELL_ID);
            slsi_writer_u16(&w, 8);
            slsi_writer_zeros(&w, 8);
            slsi_writer_u16(&w, ADD_PDN_TLV_TAC);
            slsi_writer_u16(&w, 4);
            slsi_writer_u32(&w, 0);
            slsi_writer_u16(&w, ADD_PDN_TLV_IFINDEX);
            slsi_writer_u16(&w, 4);
            slsi_writer_u32(&w, (guint32)wifi->ifindex);
        }
        slsi_writer_zeros(&w, ADD_PDN_ADDITIONAL_SIZE - n);
    }
    return slsi_ims_msg_take(&w);
}

GBytes*
slsi_ims_msg_add_pdn_info(
    const SlsiPdnInfo* pdn,
    SLSI_ADD_PDN_KIND kind,
    guint offering)
{
    return slsi_ims_msg_add_pdn(pdn, kind, offering, NULL, SLSI_PROTOCOL_1);
}

GBytes*
slsi_ims_msg_add_pdn_info_wifi(
    const SlsiPdnInfo* pdn,
    SLSI_ADD_PDN_KIND kind,
    guint offering,
    const SlsiWifiAccess* wifi,
    SLSI_PROTOCOL protocol)
{
    return slsi_ims_msg_add_pdn(pdn, kind, offering, wifi, protocol);
}

GBytes*
slsi_ims_msg_del_pdn_info(
    gboolean by_network)
{
    return slsi_ims_msg_del_pdn_info_net(SLSI_IMS_NET_CELLULAR, by_network);
}

GBytes*
slsi_ims_msg_del_pdn_info_net(
    guint ims_net_type,
    gboolean by_network)
{
    SlsiWriter w;

    /* RilReqDelPdnInfo: imsNetType, pdnType, reasonType */
    slsi_writer_init(&w);
    slsi_writer_u8(&w, ims_net_type);
    slsi_writer_u8(&w, SLSI_PDN_TYPE_IMS);
    slsi_writer_u8(&w, by_network ? 1 : 0);
    return slsi_ims_msg_take(&w);
}

GBytes*
slsi_ims_msg_deregistration(
    void)
{
    SlsiWriter w;

    /* RilReqDeregistration: apnType, feature (all of them), cause */
    slsi_writer_init(&w);
    slsi_writer_u8(&w, SLSI_PDN_TYPE_IMS);
    slsi_writer_u16(&w, 126);
    slsi_writer_u8(&w, 0);
    return slsi_ims_msg_take(&w);
}

GBytes*
slsi_ims_msg_registration_state(
    gboolean registered)
{
    return slsi_ims_msg_registration_state_net(registered,
        SLSI_IMS_NET_CELLULAR);
}

GBytes*
slsi_ims_msg_registration_state_net(
    gboolean registered,
    guint ims_net_type)
{
    SlsiWriter w;

    /* RilReqSetImsRegistrationState: state, rat (1 cellular, 2 Wi-Fi) */
    slsi_writer_init(&w);
    slsi_writer_u32(&w, registered ? 1 : 0);
    slsi_writer_u32(&w, registered ? ims_net_type : 0);
    return slsi_ims_msg_take(&w);
}

GBytes*
slsi_ims_msg_ho_to_wifi_ready(
    guint status)
{
    SlsiWriter w;

    /* RilReqHoToWifiReadyReq: apnType, status */
    slsi_writer_init(&w);
    slsi_writer_u8(&w, SLSI_PDN_TYPE_IMS);
    slsi_writer_u8(&w, status);
    return slsi_ims_msg_take(&w);
}

GBytes*
slsi_ims_msg_common_svc_info(
    guint type,
    guint value)
{
    SlsiWriter w;

    /* RilReqCommonImsService: dataType, dataLen, data (one byte) */
    slsi_writer_init(&w);
    slsi_writer_u8(&w, type);
    slsi_writer_u8(&w, 1);
    slsi_writer_u8(&w, value);
    return slsi_ims_msg_take(&w);
}

/*==========================================================================*
 * Data call
 *==========================================================================*/

/* "a.b.c.d", "a.b.c.d/n", "x::y", "x::y/n" */
static
int
slsi_parse_addr(
    const char* str,
    guint8* out /* 16 bytes */)
{
    int family = 0;

    if (str && *str) {
        char* addr = g_strstrip(g_strdup(str));
        char* slash = strchr(addr, '/');

        if (slash) {
            *slash = 0;
        }
        if (inet_pton(AF_INET, addr, out) == 1) {
            family = AF_INET;
        } else if (inet_pton(AF_INET6, addr, out) == 1) {
            family = AF_INET6;
        }
        g_free(addr);
    }
    return family;
}

gboolean
slsi_ims_pdn_info_parse(
    SlsiPdnInfo* pdn,
    const char* const* addresses,
    const char* const* dnses,
    const char* const* pcscf)
{
    const char* const* s;
    guint8 buf[16];
    guint n_dns4 = 0, n_dns6 = 0;

    memset(pdn, 0, sizeof(*pdn));
    for (s = addresses; s && *s; s++) {
        switch (slsi_parse_addr(*s, buf)) {
        case AF_INET:
            if (!(pdn->ip_type & SLSI_IP_V4)) {
                pdn->ip_type |= SLSI_IP_V4;
                memcpy(pdn->addr4, buf, 4);
            }
            break;
        case AF_INET6:
            if (!(pdn->ip_type & SLSI_IP_V6)) {
                pdn->ip_type |= SLSI_IP_V6;
                memcpy(pdn->addr6, buf, 16);
            }
            break;
        default:
            break;
        }
    }
    for (s = dnses; s && *s; s++) {
        switch (slsi_parse_addr(*s, buf)) {
        case AF_INET:
            if (n_dns4 < 2) {
                memcpy(pdn->dns4[n_dns4++], buf, 4);
            }
            break;
        case AF_INET6:
            if (n_dns6 < 2) {
                memcpy(pdn->dns6[n_dns6++], buf, 16);
            }
            break;
        default:
            break;
        }
    }
    for (s = pcscf; s && *s; s++) {
        switch (slsi_parse_addr(*s, buf)) {
        case AF_INET:
            if (pdn->n_pcscf4 < SLSI_PCSCF_MAX) {
                memcpy(pdn->pcscf4[pdn->n_pcscf4++], buf, 4);
            }
            break;
        case AF_INET6:
            if (pdn->n_pcscf6 < SLSI_PCSCF_MAX) {
                memcpy(pdn->pcscf6[pdn->n_pcscf6++], buf, 16);
            }
            break;
        default:
            break;
        }
    }
    return pdn->ip_type != 0;
}

gboolean
slsi_ims_pdn_info_equal_pcscf(
    const SlsiPdnInfo* a,
    const SlsiPdnInfo* b)
{
    return a->n_pcscf4 == b->n_pcscf4 && a->n_pcscf6 == b->n_pcscf6 &&
        !memcmp(a->pcscf4, b->pcscf4, sizeof(a->pcscf4[0]) * a->n_pcscf4) &&
        !memcmp(a->pcscf6, b->pcscf6, sizeof(a->pcscf6[0]) * a->n_pcscf6);
}

gboolean
slsi_ims_pdn_info_equal_addr(
    const SlsiPdnInfo* a,
    const SlsiPdnInfo* b)
{
    return a->ip_type == b->ip_type &&
        !memcmp(a->addr4, b->addr4, sizeof(a->addr4)) &&
        !memcmp(a->addr6, b->addr6, sizeof(a->addr6));
}

/*==========================================================================*
 * Indications
 *==========================================================================*/

gboolean
slsi_ims_msg_parse_support_service_ind(
    const guint8* data,
    gsize len,
    SlsiSupportService* out)
{
    SlsiReader r;
    guint sim;

    /* RilIndImsSupportService: VoPS, EMC, simIdx, RAT, regState, ... */
    slsi_reader_init(&r, data, len);
    slsi_reader_u8(&r, &out->vops);
    slsi_reader_u8(&r, &out->emc);
    slsi_reader_u8(&r, &sim);
    slsi_reader_u8(&r, &out->rat);
    slsi_reader_u8(&r, &out->reg_state);
    return slsi_reader_ok(&r);
}

gboolean
slsi_ims_msg_parse_throttled_ind(
    const guint8* data,
    gsize len,
    guint64* ms,
    guint* apn_types,
    guint* cid)
{
    SlsiReader r;
    guint32 lo = 0, hi = 0, apn = 0, id = 0;

    /* RilIndThrottledTime: i64 ms, i32 apnTypeBitmask, i32 cid */
    slsi_reader_init(&r, data, len);
    slsi_reader_u32(&r, &lo);
    slsi_reader_u32(&r, &hi);
    slsi_reader_u32(&r, &apn);
    slsi_reader_u32(&r, &id);
    *ms = ((guint64)hi << 32) | lo;
    *apn_types = apn;
    *cid = id;
    return slsi_reader_ok(&r);
}

gboolean
slsi_ims_msg_parse_support_service_resp(
    SLSI_PROTOCOL protocol,
    const guint8* data,
    gsize len,
    SlsiSupportService* out)
{
    SlsiReader r;
    guint vops, emc, socket, rat, reg_state;

    /*
     * RilReqGetImsSupportService: the same as the indication, with the
     * socket id. As i32s in protocol 1, as bytes since. What follows
     * (cell id, LAC/TAC, PLMN) isn't used.
     */
    slsi_reader_init(&r, data, len);
    if (protocol >= SLSI_PROTOCOL_2) {
        slsi_reader_u8(&r, &vops);
        slsi_reader_u8(&r, &emc);
        slsi_reader_u8(&r, &socket);
        slsi_reader_u8(&r, &rat);
        slsi_reader_u8(&r, &reg_state);
    } else {
        guint32 v[5];
        guint i;

        for (i = 0; i < G_N_ELEMENTS(v); i++) {
            slsi_reader_u32(&r, v + i);
        }
        vops = v[0];
        emc = v[1];
        socket = v[2];
        rat = v[3];
        reg_state = v[4];
    }
    (void)socket;
    if (slsi_reader_ok(&r)) {
        out->vops = vops;
        out->emc = emc;
        out->rat = rat;
        out->reg_state = reg_state;
        return TRUE;
    }
    return FALSE;
}

gboolean
slsi_ims_msg_parse_registration(
    const guint8* data,
    gsize len,
    SlsiRegistration* out)
{
    SlsiReader r;
    guint32 bitmask;
    guint uri_len = 0, reason_len = 0;
    const guint8* text;

    /*
     * RilIndRegistration: regState, feature, featureBitmask, statusCode,
     * uriLength, reasonLength, then the URIs and the reason as one string
     */
    memset(out, 0, sizeof(*out));
    slsi_reader_init(&r, data, len);
    slsi_reader_u8(&r, &out->state);
    slsi_reader_u8(&r, &out->features);
    slsi_reader_u32(&r, &bitmask);
    slsi_reader_u16(&r, &out->status);
    slsi_reader_u16(&r, &uri_len);
    slsi_reader_u16(&r, &reason_len);
    if (!slsi_reader_ok(&r)) {
        return FALSE;
    }
    /* Shannon's parser clamps these to 1000 and 256 */
    uri_len = MIN(uri_len, 1000);
    reason_len = MIN(reason_len, 256);
    if (uri_len + reason_len > 0) {
        /* A short string is taken as far as it goes */
        const gsize n = MIN(uri_len + reason_len, slsi_reader_left(&r));

        if (n && slsi_reader_bytes(&r, n, &text)) {
            out->text = g_strndup((const char*)text, n);
        }
    }
    return TRUE;
}

void
slsi_ims_registration_clear(
    SlsiRegistration* reg)
{
    g_free(reg->text);
    reg->text = NULL;
}
