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
#include "slsi_radio_ext.h"
#include "fake_transport.h"

#include "slsi_wifi.h"

#include <glib/gstdio.h>

#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* What the modem answers GET_IMS_SUPPORT_SERVICE with: VoPS on LTE, home */
static const guint8 support_lte[] = {
    1, 0, 0, 0,  0, 0, 0, 0,  0, 0, 0, 0,  14, 0, 0, 0,  1, 0, 0, 0
};
/* The same in protocol 2, without cell id, LAC/TAC and PLMN */
static const guint8 support_lte2[] = { 1, 0, 0, 14, 1 };

typedef struct test {
    TestTransport* tt;
    SlsiRadioExt* ext;
    BinderExtIms* ims;
    gulong state_id;
    int state_changes;
} Test;

static const char* test_addr[] = { "10.20.30.40/24", NULL };
static const char* test_addr2[] = { "10.20.30.41/24", NULL };
static const char* test_dns[] = { "8.8.8.8", NULL };
static const char* test_pcscf[] = { "10.1.1.1", NULL };
static const char* test_pcscf2[] = { "10.1.1.2", NULL };
static const char* test_addr6[] = { "2607:fb90:1:2::3/64", NULL };
static const char* test_pcscf6[] = { "fd00:976a::9", NULL };

static
void
test_state_changed(
    BinderExtIms* ims,
    void* user_data)
{
    ((Test*)user_data)->state_changes++;
}

static
void
test_init(
    Test* t)
{
    memset(t, 0, sizeof(*t));
    t->tt = test_transport_new();
    t->ext = slsi_radio_ext_new(&t->tt->t);
    t->ims = slsi_ims_new(t->ext, 0, NULL, "test");
    slsi_ims_set_timeouts(t->ims, 10, 40, 20);
    t->state_id = binder_ext_ims_add_state_handler(t->ims,
        test_state_changed, t);
}

static
void
test_cleanup(
    Test* t)
{
    binder_ext_ims_remove_handler(t->ims, t->state_id);
    binder_ext_ims_unref(t->ims);
    slsi_radio_ext_unref(t->ext);
}

static
guint
test_count(
    Test* t,
    int msg_id)
{
    return test_transport_count(t->tt, msg_id);
}

static
const guint8*
test_payload(
    Test* t,
    int msg_id,
    gsize* len)
{
    const TestFrame* f = test_transport_find(t->tt, msg_id);

    g_assert(f);
    return g_bytes_get_data(f->data, len);
}

static
void
test_respond(
    Test* t,
    int msg_id,
    int error)
{
    g_assert_cmpuint(test_transport_respond_all(t->tt, msg_id, error), > ,0);
}

static
void
test_respond_data(
    Test* t,
    int msg_id,
    const void* data,
    gsize len)
{
    const TestFrame* f = test_transport_find(t->tt, msg_id);

    g_assert(f);
    g_assert(!f->answered);
    test_transport_respond(t->tt, f, 0, data, len);
}

static
BINDER_EXT_IMS_STATE
test_state(
    Test* t)
{
    return binder_ext_ims_get_state(t->ims);
}

static
gboolean
test_wanted(
    Test* t)
{
    return binder_ext_ims_get_data_call_wanted(t->ims);
}

static
void
test_set_call(
    Test* t,
    const char* const* addr,
    const char* const* pcscf)
{
    BinderExtImsDataCall call;

    memset(&call, 0, sizeof(call));
    call.cid = 2;
    call.mtu = 1500;
    call.ifname = "rmnet1";
    call.addresses = addr;
    call.dnses = test_dns;
    call.pcscf = pcscf;
    binder_ext_ims_set_data_call(t->ims, &call);
}

static
void
test_registration(
    Test* t,
    guint state,
    guint features,
    guint status)
{
    const guint8 ind[] = {
        state, features, 0, 0, 0, 0, status, 0, 0, 0, 0, 0
    };

    test_transport_indicate(t->tt, 0, SLSI_IND_AIMS_REGISTRATION, ind,
        sizeof(ind));
}

static
void
test_radio_state(
    Test* t,
    guint state)
{
    const guint8 ind[] = { state, 0, 0, 0 };

    test_transport_indicate(t->tt, 0, SLSI_IND_RADIO_STATE_CHANGED, ind,
        sizeof(ind));
}

static
gboolean
test_tick(
    gpointer data)
{
    return G_SOURCE_CONTINUE;
}

static
void
test_run_until(
    gboolean (*done)(Test* t),
    Test* t)
{
    const gint64 end = g_get_monotonic_time() + 5 * G_USEC_PER_SEC;
    /* Wakes the loop, so that it gives up even if nothing else happens */
    const guint tick = g_timeout_add(100, test_tick, NULL);

    while (!done(t)) {
        g_assert_cmpint(g_get_monotonic_time(), < ,end);
        g_main_context_iteration(NULL, TRUE);
    }
    g_source_remove(tick);
}

static
void
test_set_registration(
    Test* t,
    gboolean on)
{
    binder_ext_ims_set_registration(t->ims, on ?
        BINDER_EXT_IMS_REGISTRATION_ON : BINDER_EXT_IMS_REGISTRATION_OFF,
        NULL, NULL, NULL);
}

/* Up to the point where the plugin is asked for the data call */
static
void
test_start(
    Test* t)
{
    gsize len;
    const guint8* d;

    test_init(t);
    g_assert_cmpuint(test_count(t, SLSI_REQ_AIMS_STACK_STOP_REQ), == ,1);
    g_assert_cmpuint(test_count(t, SLSI_REQ_AIMS_XCAPM_STOP_REQ), == ,1);
    d = test_payload(t, SLSI_REQ_AIMS_STACK_STOP_REQ, &len);
    g_assert_cmpuint(len, == ,2);
    g_assert_cmpuint(d[0], == ,0);
    g_assert_cmpuint(d[1], == ,1);
    test_respond(t, SLSI_REQ_AIMS_STACK_STOP_REQ, 0);
    test_respond(t, SLSI_REQ_AIMS_XCAPM_STOP_REQ, 0);

    /* Nothing starts without a SIM */
    g_assert_cmpuint(test_count(t, SLSI_REQ_AIMS_STACK_START_REQ), == ,0);
    slsi_ims_set_sim_ready(t->ims, TRUE);
    g_assert_cmpuint(test_count(t, SLSI_REQ_AIMS_STACK_START_REQ), == ,1);
    d = test_payload(t, SLSI_REQ_AIMS_STACK_START_REQ, &len);
    g_assert_cmpuint(len, == ,2);
    g_assert_cmpuint(d[0], == ,1);
    g_assert_cmpuint(d[1], == ,1);
    test_respond(t, SLSI_REQ_AIMS_STACK_START_REQ, 0);

    g_assert_cmpuint(test_count(t, SLSI_REQ_GET_IMS_SUPPORT_SERVICE), == ,1);
    test_respond_data(t, SLSI_REQ_GET_IMS_SUPPORT_SERVICE, support_lte,
        sizeof(support_lte));
    g_assert(!test_wanted(t));
    test_set_registration(t, TRUE);
    g_assert(test_wanted(t));
    g_assert_cmpint(test_state(t), == ,BINDER_EXT_IMS_STATE_NOT_REGISTERED);
}

/* Up to the modem's acceptance of AIMS_ADD_PDN_INFO */
static
void
test_start_pdn(
    Test* t)
{
    gsize len;
    const guint8* d;

    test_start(t);
    test_set_call(t, test_addr, test_pcscf);
    g_assert_cmpint(test_state(t), == ,BINDER_EXT_IMS_STATE_REGISTERING);
    g_assert_cmpuint(test_count(t, SLSI_REQ_AIMS_HIDDEN_MENU), == ,1);
    test_respond(t, SLSI_REQ_AIMS_HIDDEN_MENU, 0);
    g_assert_cmpuint(test_count(t, SLSI_REQ_AIMS_HIDDEN_MENU), == ,2);
    d = test_payload(t, SLSI_REQ_AIMS_HIDDEN_MENU, &len);
    g_assert_cmpuint(len, == ,9);   /* OMA-DM 777 = 1 */
    g_assert_cmpuint(d[3] | (d[4] << 8), == ,777);
    g_assert_cmpuint(test_count(t, SLSI_REQ_AIMS_ADD_PDN_INFO), == ,0);
    test_respond(t, SLSI_REQ_AIMS_HIDDEN_MENU, 0);
    g_assert_cmpuint(test_count(t, SLSI_REQ_AIMS_ADD_PDN_INFO), == ,1);
    d = test_payload(t, SLSI_REQ_AIMS_ADD_PDN_INFO, &len);
    g_assert_cmpuint(len, == ,663 + 4);
    g_assert_cmpuint(d[1], == ,1);  /* IPv4 */
    g_assert_cmpuint(d[2], == ,10);
    g_assert_cmpuint(d[28] | (d[29] << 8), == ,0x23);
    test_respond(t, SLSI_REQ_AIMS_ADD_PDN_INFO, 0);
    g_assert_cmpuint(test_count(t, SLSI_REQ_AIMS_DEL_PDN_INFO), == ,0);
}

static
void
test_start_registered(
    Test* t)
{
    test_start_pdn(t);
    test_registration(t, 2, 3, 0);
    g_assert_cmpint(test_state(t), == ,BINDER_EXT_IMS_STATE_REGISTERED);
}

/*==========================================================================*
 * Tests
 *==========================================================================*/

static
void
test_basic(
    void)
{
    Test t;
    gsize len;
    const guint8* d;

    test_start_registered(&t);
    g_assert_cmpint(binder_ext_ims_get_registration_technology(t.ims), == ,
        BINDER_EXT_IMS_REGISTRATION_TECHNOLOGY_CELLULAR);
    g_assert_cmpuint(test_count(&t, SLSI_REQ_SET_IMS_REGISTRATION_STATE),
        == ,1);
    d = test_payload(&t, SLSI_REQ_SET_IMS_REGISTRATION_STATE, &len);
    g_assert_cmpuint(len, == ,8);
    g_assert_cmpuint(d[0], == ,1);
    g_assert_cmpuint(d[4], == ,1);
    g_assert_cmpint(t.state_changes, > ,0);
    g_assert(binder_ext_ims_get_interface_flags(t.ims) &
        BINDER_EXT_IMS_INTERFACE_FLAG_DATA_CALL);
    test_cleanup(&t);
}

/*==========================================================================*
 * VoWiFi
 *==========================================================================*/

typedef struct test_wifi {
    Test t;
    char* dir;
    char* env;
    char* hold;
} TestWifi;

static const char test_env[] =
    "VOWIFI_REQID=1\n"
    "VOWIFI_EPDG=192.0.2.1\n"
    "VOWIFI_VIP4_1=10.45.0.7\n"
    "VOWIFI_PCSCF4_1=10.45.1.1\n"
    "VOWIFI_PCSCF6_1=fd00:976a::9\n"
    "VOWIFI_BSSID=aa:bb:cc:dd:ee:0f\n"
    "VOWIFI_MTU=1280\n"
    "VOWIFI_IFINDEX=42\n";

/* IMS_SUPPORT_SERVICE indications: VoPS on LTE, and none */
static const guint8 ind_lte[] = { 1, 0, 0, 14, 1 };
static const guint8 ind_none[] = { 0, 0, 0, 14, 1 };

/* No VoPS on LTE: the data call isn't wanted, Wi-Fi may go */
static const guint8 support_none[] = {
    0, 0, 0, 0,  0, 0, 0, 0,  0, 0, 0, 0,  14, 0, 0, 0,  1, 0, 0, 0
};

static
void
test_wifi_env(
    TestWifi* w,
    const char* text)
{
    if (text) {
        g_assert(g_file_set_contents(w->env, text, -1, NULL));
    } else {
        g_unlink(w->env);
    }
    slsi_ims_vowifi_reload(w->t.ims);
}

/* As test_start(), with VoWiFi and the given VoPS answer */
static
void
test_wifi_init_full(
    TestWifi* w,
    const guint8* support,
    gsize support_len,
    gboolean wifi_preferred)
{
    Test* t = &w->t;
    SlsiImsConfig config;

    memset(w, 0, sizeof(*w));
    w->dir = g_dir_make_tmp("test_ims_XXXXXX", NULL);
    g_assert(w->dir);
    w->env = g_build_filename(w->dir, "ims.env", NULL);
    w->hold = g_build_filename(w->dir, "hold", NULL);
    memset(&config, 0, sizeof(config));
    config.vowifi_dir = w->dir;
    config.vowifi_wifi_preferred = wifi_preferred;
    t->tt = test_transport_new();
    t->ext = slsi_radio_ext_new(&t->tt->t);
    t->ims = slsi_ims_new(t->ext, 0, &config, "test");
    slsi_ims_set_timeouts(t->ims, 10, 40, 20);
    slsi_ims_set_handover_timeouts(t->ims, 30, 60 * 1000);
    test_respond(t, SLSI_REQ_AIMS_STACK_STOP_REQ, 0);
    test_respond(t, SLSI_REQ_AIMS_XCAPM_STOP_REQ, 0);
    slsi_ims_set_sim_ready(t->ims, TRUE);
    test_respond(t, SLSI_REQ_AIMS_STACK_START_REQ, 0);
    test_respond_data(t, SLSI_REQ_GET_IMS_SUPPORT_SERVICE, support,
        support_len);
    test_set_registration(t, TRUE);
}

static
void
test_wifi_init(
    TestWifi* w,
    const guint8* support,
    gsize support_len)
{
    test_wifi_init_full(w, support, support_len, FALSE);
}

static
void
test_wifi_cleanup(
    TestWifi* w)
{
    test_cleanup(&w->t);
    /* Ours goes with us */
    g_assert(!g_file_test(w->hold, G_FILE_TEST_EXISTS));
    g_unlink(w->env);
    g_rmdir(w->dir);
    g_free(w->dir);
    g_free(w->env);
    g_free(w->hold);
}

/* The menus, then AIMS_ADD_PDN_INFO: returns its bytes */
static
const guint8*
test_wifi_menus(
    TestWifi* w,
    gsize* len)
{
    Test* t = &w->t;

    g_assert_cmpint(test_state(t), == ,BINDER_EXT_IMS_STATE_REGISTERING);
    test_respond(t, SLSI_REQ_AIMS_HIDDEN_MENU, 0);
    test_respond(t, SLSI_REQ_AIMS_HIDDEN_MENU, 0);
    g_assert_cmpuint(test_count(t, SLSI_REQ_AIMS_ADD_PDN_INFO), == ,1);
    return test_payload(t, SLSI_REQ_AIMS_ADD_PDN_INFO, len);
}

static
void
test_wifi_parse(
    void)
{
    SlsiWifiTunnel tun;

    g_assert(slsi_wifi_tunnel_parse(&tun, test_env));
    g_assert_cmpuint(tun.pdn.ip_type, == ,SLSI_IP_V4);
    g_assert_cmpuint(tun.pdn.addr4[0], == ,10);
    g_assert_cmpuint(tun.pdn.addr4[3], == ,7);
    g_assert_cmpuint(tun.pdn.n_pcscf4, == ,1);
    g_assert_cmpuint(tun.pdn.n_pcscf6, == ,1);
    g_assert_cmpuint(tun.pdn.dns4[0][0], == ,8);   /* Google's */
    g_assert_cmpuint(tun.access.bssid[0], == ,0xaa);
    g_assert_cmpuint(tun.access.bssid[5], == ,0x0f);
    g_assert_cmpuint(tun.access.mtu, == ,1280);
    g_assert_cmpint(tun.access.ifindex, == ,42);

    /* The defaults, and bad values left out */
    g_assert(slsi_wifi_tunnel_parse(&tun, "VOWIFI_VIP6_1=2001:db8::5\n"
        "VOWIFI_DNS6_1=2001:db8::53\nVOWIFI_BSSID=aa:bb:cc:dd:ee\n"
        "VOWIFI_MTU=99999\nVOWIFI_IFINDEX=-3\nVOWIFI_PCSCF4_1=\n"
        "junk\n=x\n"));
    g_assert_cmpuint(tun.pdn.ip_type, == ,SLSI_IP_V6);
    g_assert_cmpuint(tun.pdn.n_pcscf4, == ,0);
    g_assert_cmpuint(tun.pdn.dns6[0][0], == ,0x20);
    g_assert_cmpuint(tun.pdn.dns4[0][0], == ,0);
    g_assert_cmpuint(tun.access.bssid[0], == ,0x02);
    g_assert_cmpuint(tun.access.bssid[1], == ,0);
    g_assert_cmpuint(tun.access.mtu, == ,1280);
    g_assert_cmpint(tun.access.ifindex, == ,-1);
    g_assert(slsi_wifi_tunnel_parse(&tun, "VOWIFI_BSSID=aa:bb:cc:dd:ee:fg\n"
        "VOWIFI_VIP4_1=10.0.0.1\nVOWIFI_MTU=1400x\n"));
    g_assert_cmpuint(tun.access.bssid[0], == ,0x02);
    g_assert_cmpuint(tun.access.mtu, == ,1280);

    /* No inner address, no tunnel */
    g_assert(!slsi_wifi_tunnel_parse(&tun, "VOWIFI_PCSCF4_1=10.45.1.1\n"));
    g_assert(!slsi_wifi_tunnel_parse(&tun, ""));
    g_assert(!slsi_wifi_tunnel_parse(&tun, NULL));
}

static
void
test_wifi_register(
    void)
{
    TestWifi w;
    Test* t = &w.t;
    const guint8* d;
    gsize len;

    test_wifi_init(&w, support_none, sizeof(support_none));
    g_assert(!test_wanted(t));
    g_assert_cmpuint(test_count(t, SLSI_REQ_AIMS_HIDDEN_MENU), == ,0);
    g_assert(!g_file_test(w.hold, G_FILE_TEST_EXISTS));

    /* The tunnel comes up */
    test_wifi_env(&w, test_env);
    g_assert(!test_wanted(t));
    d = test_wifi_menus(&w, &len);
    /* An IPv4 tunnel: its IPv4 P-CSCF alone */
    g_assert_cmpuint(len, == ,663 + 4);
    g_assert_cmpuint(d[1], == ,SLSI_IP_V4);
    g_assert_cmpuint(d[2], == ,10);
    g_assert_cmpuint(d[5], == ,7);
    g_assert_cmpuint(d[24], == ,0);     /* regStyle */
    g_assert_cmpuint(d[25], == ,1);     /* pdnNew */
    g_assert_cmpuint(d[28] | (d[29] << 8), == ,0x43);
    g_assert_cmpuint(d[31], == ,0);     /* initType */
    g_assert_cmpuint(d[32], == ,2);     /* imsNetType: Wi-Fi */
    g_assert_cmpuint(d[33], == ,0xaa);
    g_assert_cmpuint(d[38], == ,0x0f);
    /* B = 41 + 4: the MTU at B + 75, the additional fields at B + 120 */
    g_assert_cmpuint(d[45 + 75] | (d[45 + 76] << 8), == ,1280);
    g_assert_cmpuint(d[45 + 120] | (d[45 + 121] << 8), == ,20);
    g_assert_cmpuint(d[45 + 122 + 12], == ,2); /* the band TLV */
    /* AIMS_COMMON_IMS_SVC_INFO before it: not over another SIM */
    g_assert_cmpuint(test_count(t, SLSI_REQ_AIMS_COMMON_IMS_SVC_INFO), == ,1);
    d = test_payload(t, SLSI_REQ_AIMS_COMMON_IMS_SVC_INFO, &len);
    g_assert_cmpuint(len, == ,3);
    g_assert_cmpuint(d[0], == ,0);
    g_assert_cmpuint(d[1], == ,1);
    g_assert_cmpuint(d[2], == ,0);
    test_respond(t, SLSI_REQ_AIMS_ADD_PDN_INFO, 0);

    test_registration(t, 2, 3, 0);
    g_assert_cmpint(test_state(t), == ,BINDER_EXT_IMS_STATE_REGISTERED);
    g_assert_cmpint(binder_ext_ims_get_registration_technology(t->ims), == ,
        BINDER_EXT_IMS_REGISTRATION_TECHNOLOGY_IWLAN);
    d = test_payload(t, SLSI_REQ_SET_IMS_REGISTRATION_STATE, &len);
    g_assert_cmpuint(d[0], == ,1);
    g_assert_cmpuint(d[4], == ,2);      /* over Wi-Fi */
    g_assert(!g_file_test(w.hold, G_FILE_TEST_EXISTS));

    /* VoPS on LTE now: a handover to LTE starts, still on Wi-Fi */
    test_transport_indicate(t->tt, 0, SLSI_IND_IMS_SUPPORT_SERVICE,
        ind_lte, sizeof(ind_lte));
    g_assert(test_wanted(t));
    g_assert_cmpint(test_state(t), == ,BINDER_EXT_IMS_STATE_REGISTERED);
    g_assert(!g_file_test(w.hold, G_FILE_TEST_EXISTS));

    /* The tunnel goes: so does the PDN, and LTE takes over */
    test_wifi_env(&w, NULL);
    g_assert_cmpuint(test_count(t, SLSI_REQ_AIMS_DEL_PDN_INFO), == ,1);
    d = test_payload(t, SLSI_REQ_AIMS_DEL_PDN_INFO, &len);
    g_assert_cmpuint(len, == ,3);
    g_assert_cmpuint(d[0], == ,2);
    g_assert_cmpint(test_state(t), == ,BINDER_EXT_IMS_STATE_NOT_REGISTERED);
    d = test_payload(t, SLSI_REQ_SET_IMS_REGISTRATION_STATE, &len);
    g_assert_cmpuint(d[0], == ,0);
    g_assert(test_wanted(t));
    g_assert(g_file_test(w.hold, G_FILE_TEST_EXISTS));
    test_wifi_cleanup(&w);
}

static
void
test_wifi_protocol2(
    void)
{
    TestWifi w;
    Test* t = &w.t;
    const guint8* d;
    gsize len;

    test_wifi_init(&w, support_none, sizeof(support_none));
    slsi_radio_ext_set_protocol(t->ext, SLSI_PROTOCOL_2);
    test_wifi_env(&w, test_env);
    d = test_wifi_menus(&w, &len);
    g_assert_cmpuint(len, == ,663 + 4);
    g_assert_cmpuint(d[45 + 120] | (d[45 + 121] << 8), == ,48);
    /* The tunnel's ifindex, last */
    d += 45 + 122 + 40;
    g_assert_cmpuint(d[0], == ,6);
    g_assert_cmpuint(d[2], == ,4);
    g_assert_cmpuint(d[4], == ,42);
    /* Wi-Fi calling on, then not over another SIM */
    g_assert_cmpuint(test_count(t, SLSI_REQ_AIMS_COMMON_IMS_SVC_INFO), == ,2);
    d = test_payload(t, SLSI_REQ_AIMS_COMMON_IMS_SVC_INFO, &len);
    g_assert_cmpuint(d[0], == ,0);
    d = g_bytes_get_data(((TestFrame*)g_ptr_array_index(t->tt->frames,
        t->tt->frames->len - 3))->data, &len);
    g_assert_cmpuint(len, == ,3);
    g_assert_cmpuint(d[0], == ,5);
    g_assert_cmpuint(d[2], == ,1);
    test_wifi_cleanup(&w);
}

/* IMS on LTE holds the tunnel down, and a tunnel then is left alone */
static
void
test_wifi_hold(
    void)
{
    TestWifi w;
    Test* t = &w.t;
    char* text = NULL;

    test_wifi_init(&w, support_lte, sizeof(support_lte));
    g_assert(test_wanted(t));
    g_assert(g_file_get_contents(w.hold, &text, NULL, NULL));
    g_assert_cmpint(atoi(text), == ,(int)getpid());
    g_free(text);

    test_set_call(t, test_addr, test_pcscf);
    test_wifi_env(&w, test_env);
    test_respond(t, SLSI_REQ_AIMS_HIDDEN_MENU, 0);
    test_respond(t, SLSI_REQ_AIMS_HIDDEN_MENU, 0);
    g_assert_cmpuint(test_payload(t, SLSI_REQ_AIMS_ADD_PDN_INFO, NULL)[32],
        == ,1);
    g_assert_cmpuint(test_count(t, SLSI_REQ_AIMS_COMMON_IMS_SVC_INFO), == ,0);
    g_assert(g_file_test(w.hold, G_FILE_TEST_EXISTS));

    /* The LTE call goes with VoPS: over to Wi-Fi */
    test_transport_indicate(t->tt, 0, SLSI_IND_IMS_SUPPORT_SERVICE,
        ind_none, sizeof(ind_none));
    binder_ext_ims_set_data_call(t->ims, NULL);
    /* The LTE PDN's, imsNetType 1 */
    g_assert_cmpuint(test_count(t, SLSI_REQ_AIMS_DEL_PDN_INFO), == ,1);
    g_assert_cmpuint(test_payload(t, SLSI_REQ_AIMS_DEL_PDN_INFO, NULL)[0],
        == ,1);
    g_assert(!g_file_test(w.hold, G_FILE_TEST_EXISTS));
    g_assert_cmpuint(test_count(t, SLSI_REQ_AIMS_ADD_PDN_INFO), == ,2);
    g_assert_cmpuint(test_payload(t, SLSI_REQ_AIMS_ADD_PDN_INFO, NULL)[32],
        == ,2);
    g_assert(!test_wanted(t));

    /* An LTE call the plugin still reports isn't handed to the modem */
    test_set_call(t, test_addr2, test_pcscf2);
    g_assert_cmpuint(test_count(t, SLSI_REQ_AIMS_ADD_PDN_INFO), == ,2);
    binder_ext_ims_set_data_call(t->ims, NULL);
    g_assert_cmpuint(test_count(t, SLSI_REQ_AIMS_DEL_PDN_INFO), == ,1);
    g_assert_cmpint(test_state(t), == ,BINDER_EXT_IMS_STATE_REGISTERING);

    /* Registration off: nothing is held */
    test_set_registration(t, FALSE);
    g_assert(!g_file_test(w.hold, G_FILE_TEST_EXISTS));
    test_wifi_cleanup(&w);
}

static
void
test_wifi_changed(
    void)
{
    TestWifi w;
    Test* t = &w.t;
    const guint8* d;
    gsize len;

    test_wifi_init(&w, support_none, sizeof(support_none));
    test_wifi_env(&w, test_env);
    test_wifi_menus(&w, &len);
    test_respond(t, SLSI_REQ_AIMS_ADD_PDN_INFO, 0);
    test_registration(t, 2, 3, 0);

    /* The same again, and only the MTU new: nothing to tell */
    test_wifi_env(&w, test_env);
    test_wifi_env(&w, "VOWIFI_VIP4_1=10.45.0.7\nVOWIFI_PCSCF4_1=10.45.1.1\n"
        "VOWIFI_PCSCF6_1=fd00:976a::9\nVOWIFI_MTU=1300\n");
    g_assert_cmpuint(test_count(t, SLSI_REQ_AIMS_ADD_PDN_INFO), == ,1);

    /* New P-CSCF: a re-registration, initType 2 */
    test_wifi_env(&w, "VOWIFI_VIP4_1=10.45.0.7\nVOWIFI_PCSCF4_1=10.45.1.2\n");
    g_assert_cmpuint(test_count(t, SLSI_REQ_AIMS_ADD_PDN_INFO), == ,2);
    g_assert_cmpuint(test_count(t, SLSI_REQ_AIMS_COMMON_IMS_SVC_INFO), == ,2);
    d = test_payload(t, SLSI_REQ_AIMS_ADD_PDN_INFO, &len);
    g_assert_cmpuint(len, == ,663 + 4);
    g_assert_cmpuint(d[24], == ,1);
    g_assert_cmpuint(d[31], == ,2);
    g_assert_cmpuint(d[32], == ,2);
    g_assert_cmpuint(d[45 + 75] | (d[45 + 76] << 8), == ,1280);
    g_assert_cmpuint(test_count(t, SLSI_REQ_AIMS_DEL_PDN_INFO), == ,0);

    /* A new address: a new registration */
    test_wifi_env(&w, "VOWIFI_VIP4_1=10.45.0.8\nVOWIFI_PCSCF4_1=10.45.1.2\n");
    g_assert_cmpuint(test_count(t, SLSI_REQ_AIMS_DEL_PDN_INFO), == ,1);
    g_assert_cmpuint(test_payload(t, SLSI_REQ_AIMS_DEL_PDN_INFO, NULL)[0],
        == ,2);
    g_assert_cmpuint(test_count(t, SLSI_REQ_AIMS_ADD_PDN_INFO), == ,3);
    d = test_payload(t, SLSI_REQ_AIMS_ADD_PDN_INFO, &len);
    g_assert_cmpuint(d[5], == ,8);
    g_assert_cmpuint(d[31], == ,0);
    g_assert_cmpint(test_state(t), == ,BINDER_EXT_IMS_STATE_REGISTERING);

    /* New P-CSCF while that one is under way: the new one goes */
    test_wifi_env(&w, "VOWIFI_VIP4_1=10.45.0.8\nVOWIFI_PCSCF4_1=10.45.1.3\n");
    g_assert_cmpuint(test_count(t, SLSI_REQ_AIMS_ADD_PDN_INFO), == ,4);
    d = test_payload(t, SLSI_REQ_AIMS_ADD_PDN_INFO, &len);
    g_assert_cmpuint(d[40 + 3], == ,3);
    g_assert_cmpuint(d[31], == ,0);
    test_wifi_cleanup(&w);
}

static
void
test_wifi_deregister(
    void)
{
    TestWifi w;
    Test* t = &w.t;
    gsize len;

    test_wifi_init(&w, support_none, sizeof(support_none));
    test_wifi_env(&w, test_env);
    test_wifi_menus(&w, &len);
    test_respond(t, SLSI_REQ_AIMS_ADD_PDN_INFO, 0);
    test_registration(t, 2, 3, 0);

    test_set_registration(t, FALSE);
    g_assert_cmpuint(test_count(t, SLSI_REQ_AIMS_DEREGISTRATION), == ,1);
    g_assert_cmpuint(test_count(t, SLSI_REQ_AIMS_DEL_PDN_INFO), == ,0);
    test_registration(t, 1, 0, 0);
    g_assert_cmpuint(test_count(t, SLSI_REQ_AIMS_DEL_PDN_INFO), == ,1);
    g_assert_cmpuint(test_payload(t, SLSI_REQ_AIMS_DEL_PDN_INFO, NULL)[0],
        == ,2);
    g_assert_cmpint(test_state(t), == ,BINDER_EXT_IMS_STATE_NOT_REGISTERED);
    g_assert_cmpint(binder_ext_ims_get_registration_technology(t->ims), == ,
        BINDER_EXT_IMS_REGISTRATION_TECHNOLOGY_UNKNOWN);

    /* On again: over Wi-Fi again, the menus aren't sent twice */
    test_set_registration(t, TRUE);
    g_assert_cmpuint(test_count(t, SLSI_REQ_AIMS_ADD_PDN_INFO), == ,2);
    g_assert_cmpuint(test_count(t, SLSI_REQ_AIMS_HIDDEN_MENU), == ,2);

    /* Off and on before the modem has deregistered */
    test_respond(t, SLSI_REQ_AIMS_ADD_PDN_INFO, 0);
    test_registration(t, 2, 3, 0);
    test_set_registration(t, FALSE);
    test_set_registration(t, TRUE);
    test_registration(t, 1, 0, 0);
    g_assert_cmpuint(test_count(t, SLSI_REQ_AIMS_DEL_PDN_INFO), == ,2);
    g_assert_cmpuint(test_count(t, SLSI_REQ_AIMS_ADD_PDN_INFO), == ,3);

    /* The tunnel goes while deregistering: done with it at once */
    test_respond(t, SLSI_REQ_AIMS_ADD_PDN_INFO, 0);
    test_registration(t, 2, 3, 0);
    test_set_registration(t, FALSE);
    test_wifi_env(&w, NULL);
    g_assert_cmpuint(test_count(t, SLSI_REQ_AIMS_DEL_PDN_INFO), == ,3);
    g_assert_cmpint(test_state(t), == ,BINDER_EXT_IMS_STATE_NOT_REGISTERED);
    test_wifi_cleanup(&w);
}

static
gboolean
test_wifi_unblocked(
    Test* t)
{
    return test_count(t, SLSI_REQ_AIMS_ADD_PDN_INFO) > 0;
}

/* Without a P-CSCF it waits, and tries again later */
static
void
test_wifi_no_pcscf(
    void)
{
    TestWifi w;
    Test* t = &w.t;

    test_wifi_init(&w, support_none, sizeof(support_none));
    test_wifi_env(&w, "VOWIFI_VIP4_1=10.45.0.7\n");
    g_assert_cmpint(test_state(t), == ,BINDER_EXT_IMS_STATE_NOT_REGISTERED);
    g_assert_cmpuint(test_count(t, SLSI_REQ_AIMS_HIDDEN_MENU), == ,0);
    g_assert_cmpint(binder_ext_ims_get_registration_technology(t->ims), == ,
        BINDER_EXT_IMS_REGISTRATION_TECHNOLOGY_UNKNOWN);
    /* Given one meanwhile: it goes when the back-off ends */
    g_assert(g_file_set_contents(w.env, test_env, -1, NULL));
    slsi_ims_vowifi_reload(t->ims);
    g_assert_cmpuint(test_count(t, SLSI_REQ_AIMS_HIDDEN_MENU), == ,0);
    while (!test_wifi_unblocked(t)) {
        if (test_count(t, SLSI_REQ_AIMS_HIDDEN_MENU) &&
            !test_transport_find(t->tt, SLSI_REQ_AIMS_HIDDEN_MENU)->answered) {
            test_respond(t, SLSI_REQ_AIMS_HIDDEN_MENU, 0);
            continue;
        }
        g_main_context_iteration(NULL, TRUE);
    }
    g_assert_cmpuint(test_payload(t, SLSI_REQ_AIMS_ADD_PDN_INFO, NULL)[32],
        == ,2);
    test_wifi_cleanup(&w);
}

/* A hold file left by an ofonod before this one goes */
static
void
test_wifi_stale_hold(
    void)
{
    TestWifi w;
    char* dir = g_dir_make_tmp("test_ims_XXXXXX", NULL);
    char* hold = g_build_filename(dir, "hold", NULL);
    char* ho = g_build_filename(dir, "handover", NULL);
    SlsiImsConfig config;
    Test* t = &w.t;

    g_assert(g_file_set_contents(hold, "1\n", -1, NULL));
    g_assert(g_file_set_contents(ho, "VOWIFI_HO_VIP4=10.0.0.1\n", -1, NULL));
    memset(&w, 0, sizeof(w));
    memset(&config, 0, sizeof(config));
    config.vowifi_dir = dir;
    t->tt = test_transport_new();
    t->ext = slsi_radio_ext_new(&t->tt->t);
    t->ims = slsi_ims_new(t->ext, 0, &config, "test");
    g_assert(!g_file_test(hold, G_FILE_TEST_EXISTS));
    g_assert(!g_file_test(ho, G_FILE_TEST_EXISTS));
    test_cleanup(t);
    g_rmdir(dir);
    g_free(ho);
    g_free(hold);
    g_free(dir);
}

/* IMS_THROTTLED_TIME is only logged: nothing changes, whatever it says */
static
void
test_throttled(
    void)
{
    static const guint8 ims[] = {
        0x60, 0xea, 0, 0,  0, 0, 0, 0,  0x40, 0, 0, 0,  1, 0, 0, 0
    };
    static const guint8 other[] = {
        0x60, 0xea, 0, 0,  0, 0, 0, 0,  0x01, 0, 0, 0,  1, 0, 0, 0
    };
    static const guint8 over[] = {
        0, 0, 0, 0,  0, 0, 0, 0,  0x40, 0, 0, 0,  1, 0, 0, 0
    };
    TestWifi w;
    Test* t = &w.t;

    test_wifi_init(&w, support_lte, sizeof(support_lte));
    g_assert(test_wanted(t));
    test_transport_indicate(t->tt, 0, SLSI_IND_IMS_THROTTLED_TIME, ims,
        sizeof(ims));
    test_transport_indicate(t->tt, 0, SLSI_IND_IMS_THROTTLED_TIME, other,
        sizeof(other));
    test_transport_indicate(t->tt, 0, SLSI_IND_IMS_THROTTLED_TIME, over,
        sizeof(over));
    test_transport_indicate(t->tt, 0, SLSI_IND_IMS_THROTTLED_TIME, ims, 7);
    /* Another slot's is not ours */
    test_transport_indicate(t->tt, 1, SLSI_IND_IMS_THROTTLED_TIME, ims,
        sizeof(ims));
    g_assert(test_wanted(t));
    g_assert_cmpuint(test_count(t, SLSI_REQ_AIMS_DEREGISTRATION), == ,0);
    g_assert_cmpuint(test_count(t, SLSI_REQ_AIMS_DEL_PDN_INFO), == ,0);
    g_assert(g_file_test(w.hold, G_FILE_TEST_EXISTS));
    test_wifi_cleanup(&w);
}

/*==========================================================================*
 * Two SIMs, one tunnel
 *==========================================================================*/

typedef struct test_modems {
    char* dir;
    char* env;
    char* hold;
    char* modem;
    char* handover;
} TestModems;

static
void
test_modems_init(
    TestModems* m,
    const char* owner)
{
    m->dir = g_dir_make_tmp("test_ims_XXXXXX", NULL);
    g_assert(m->dir);
    m->env = g_build_filename(m->dir, "ims.env", NULL);
    m->hold = g_build_filename(m->dir, "hold", NULL);
    m->modem = g_build_filename(m->dir, "modem", NULL);
    m->handover = g_build_filename(m->dir, "handover", NULL);
    if (owner) {
        g_assert(g_file_set_contents(m->modem, owner, -1, NULL));
    }
}

static
void
test_modems_cleanup(
    TestModems* m)
{
    g_assert(!g_file_test(m->hold, G_FILE_TEST_EXISTS));
    g_unlink(m->env);
    g_unlink(m->modem);
    g_unlink(m->handover);
    g_assert_cmpint(g_rmdir(m->dir), == ,0);
    g_free(m->dir);
    g_free(m->env);
    g_free(m->hold);
    g_free(m->modem);
    g_free(m->handover);
}

/* A slot of the modem at that path, as far as test_wifi_init() goes */
static
void
test_modems_slot(
    TestModems* m,
    Test* t,
    const char* path,
    const guint8* support,
    gsize support_len,
    gboolean wifi_preferred)
{
    SlsiImsConfig config;

    memset(t, 0, sizeof(*t));
    memset(&config, 0, sizeof(config));
    config.vowifi_dir = m->dir;
    config.vowifi_modem = path;
    config.vowifi_wifi_preferred = wifi_preferred;
    t->tt = test_transport_new();
    t->ext = slsi_radio_ext_new(&t->tt->t);
    t->ims = slsi_ims_new(t->ext, 0, &config, path);
    slsi_ims_set_timeouts(t->ims, 10, 40, 20);
    slsi_ims_set_handover_timeouts(t->ims, 30, 60 * 1000);
    test_respond(t, SLSI_REQ_AIMS_STACK_STOP_REQ, 0);
    test_respond(t, SLSI_REQ_AIMS_XCAPM_STOP_REQ, 0);
    slsi_ims_set_sim_ready(t->ims, TRUE);
    test_respond(t, SLSI_REQ_AIMS_STACK_START_REQ, 0);
    test_respond_data(t, SLSI_REQ_GET_IMS_SUPPORT_SERVICE, support,
        support_len);
    test_set_registration(t, TRUE);
}

static
int
test_modems_holder(
    TestModems* m)
{
    char* text = NULL;
    int pid = 0;

    if (g_file_get_contents(m->hold, &text, NULL, NULL)) {
        pid = atoi(text);
        g_free(text);
    }
    return pid;
}

/* The tunnel is for another SIM: not there for us, and its files not ours */
static
void
test_modems_other(
    void)
{
    TestModems m;
    Test t;

    test_modems_init(&m, "/ril_0\n");
    /* The other slot's, in this ofonod */
    g_assert(g_file_set_contents(m.hold, "1\n", -1, NULL));
    g_assert(g_file_set_contents(m.handover, "VOWIFI_HO_VIP4=10.0.0.1\n",
        -1, NULL));
    g_assert(g_file_set_contents(m.env, test_env, -1, NULL));
    test_modems_slot(&m, &t, "/ril_1", support_none, sizeof(support_none),
        FALSE);
    g_assert_cmpint(test_modems_holder(&m), == ,1);
    g_assert(g_file_test(m.handover, G_FILE_TEST_EXISTS));
    /* No registration over the tunnel */
    g_assert(!test_wanted(&t));
    g_assert_cmpuint(test_count(&t, SLSI_REQ_AIMS_COMMON_IMS_SVC_INFO), == ,0);
    g_assert_cmpuint(test_count(&t, SLSI_REQ_AIMS_HIDDEN_MENU), == ,0);
    g_assert_cmpint(test_state(&t), == ,
        BINDER_EXT_IMS_STATE_NOT_REGISTERED);

    /* On LTE it holds nothing down */
    test_transport_indicate(t.tt, 0, SLSI_IND_IMS_SUPPORT_SERVICE,
        ind_lte, sizeof(ind_lte));
    g_assert(test_wanted(&t));
    g_assert_cmpint(test_modems_holder(&m), == ,1);
    test_transport_indicate(t.tt, 0, SLSI_IND_IMS_SUPPORT_SERVICE,
        ind_none, sizeof(ind_none));
    g_assert(!test_wanted(&t));
    g_assert_cmpint(test_modems_holder(&m), == ,1);
    g_assert_cmpuint(test_count(&t, SLSI_REQ_AIMS_COMMON_IMS_SVC_INFO), == ,0);

    /* The tunnel becomes ours: what was left there goes, and we register */
    g_assert(g_file_set_contents(m.modem, "/ril_1\n", -1, NULL));
    slsi_ims_vowifi_reload(t.ims);
    g_assert(!g_file_test(m.hold, G_FILE_TEST_EXISTS));
    g_assert(!g_file_test(m.handover, G_FILE_TEST_EXISTS));
    test_respond(&t, SLSI_REQ_AIMS_HIDDEN_MENU, 0);
    test_respond(&t, SLSI_REQ_AIMS_HIDDEN_MENU, 0);
    g_assert_cmpuint(test_count(&t, SLSI_REQ_AIMS_COMMON_IMS_SVC_INFO), == ,1);

    /* And another's again: gone for us */
    g_assert(g_file_set_contents(m.modem, "/ril_0", -1, NULL));
    g_assert(g_file_set_contents(m.handover, "VOWIFI_HO_VIP4=10.0.0.1\n",
        -1, NULL));
    slsi_ims_vowifi_reload(t.ims);
    g_assert(g_file_test(m.handover, G_FILE_TEST_EXISTS));
    test_set_registration(&t, FALSE);
    test_cleanup(&t);
    g_assert(g_file_test(m.handover, G_FILE_TEST_EXISTS));
    test_modems_cleanup(&m);
}

/* Without luneos-vowifi's modem file the tunnel is ours */
static
void
test_modems_no_file(
    void)
{
    TestModems m;
    Test t;

    test_modems_init(&m, NULL);
    g_assert(g_file_set_contents(m.hold, "1\n", -1, NULL));
    test_modems_slot(&m, &t, "/ril_1", support_lte, sizeof(support_lte),
        FALSE);
    g_assert(test_wanted(&t));
    g_assert_cmpint(test_modems_holder(&m), == ,(int)getpid());
    test_set_registration(&t, FALSE);
    g_assert(!g_file_test(m.hold, G_FILE_TEST_EXISTS));

    /* It comes, for the other one, while we hold */
    test_set_registration(&t, TRUE);
    g_assert_cmpint(test_modems_holder(&m), == ,(int)getpid());
    g_assert(g_file_set_contents(m.modem, "/ril_0\n", -1, NULL));
    slsi_ims_vowifi_reload(t.ims);
    g_assert(!g_file_test(m.hold, G_FILE_TEST_EXISTS));
    test_cleanup(&t);
    test_modems_cleanup(&m);
}

/* Wi-Fi first, registered over LTE, luneos-vowifi waiting for the hold to
 * go: a handover for the tunnel's slot (test_ho_to_wifi), none for us */
static
void
test_modems_no_handover(
    void)
{
    TestModems m;
    Test t;
    char* pending;

    test_modems_init(&m, "/ril_0\n");
    test_modems_slot(&m, &t, "/ril_1", support_lte, sizeof(support_lte),
        TRUE);
    test_set_call(&t, test_addr, test_pcscf);
    test_respond(&t, SLSI_REQ_AIMS_HIDDEN_MENU, 0);
    test_respond(&t, SLSI_REQ_AIMS_HIDDEN_MENU, 0);
    test_respond(&t, SLSI_REQ_AIMS_ADD_PDN_INFO, 0);
    test_registration(&t, 2, 3, 0);
    g_assert_cmpint(test_state(&t), == ,BINDER_EXT_IMS_STATE_REGISTERED);
    pending = g_build_filename(m.dir, "pending", NULL);
    g_assert(g_file_set_contents(pending, "", 0, NULL));
    slsi_ims_vowifi_reload(t.ims);
    g_assert_cmpuint(test_count(&t, SLSI_REQ_AIMS_HO_TO_WIFI_READY), == ,0);
    g_assert(!g_file_test(m.handover, G_FILE_TEST_EXISTS));
    g_assert_cmpint(test_state(&t), == ,BINDER_EXT_IMS_STATE_REGISTERED);

    /* Ours now: over it goes */
    g_assert(g_file_set_contents(m.modem, "/ril_1\n", -1, NULL));
    slsi_ims_vowifi_reload(t.ims);
    g_assert_cmpuint(test_count(&t, SLSI_REQ_AIMS_HO_TO_WIFI_READY), == ,1);
    g_assert(g_file_test(m.handover, G_FILE_TEST_EXISTS));
    g_unlink(pending);
    g_free(pending);
    test_cleanup(&t);
    g_assert(!g_file_test(m.handover, G_FILE_TEST_EXISTS));
    test_modems_cleanup(&m);
}

/* Two slots: one hold file, the tunnel's slot's, whichever hears first */
static
void
test_modems_two(
    void)
{
    TestModems m;
    Test a, b;

    test_modems_init(&m, "/ril_0\n");
    test_modems_slot(&m, &a, "/ril_0", support_lte, sizeof(support_lte),
        FALSE);
    g_assert_cmpint(test_modems_holder(&m), == ,(int)getpid());
    /* The second slot's start leaves the first one's hold */
    test_modems_slot(&m, &b, "/ril_1", support_lte, sizeof(support_lte),
        FALSE);
    g_assert(test_wanted(&a));
    g_assert(test_wanted(&b));
    g_assert_cmpint(test_modems_holder(&m), == ,(int)getpid());

    /* The second slot off LTE doesn't let the tunnel go */
    test_transport_indicate(b.tt, 0, SLSI_IND_IMS_SUPPORT_SERVICE,
        ind_none, sizeof(ind_none));
    g_assert(!test_wanted(&b));
    g_assert_cmpint(test_modems_holder(&m), == ,(int)getpid());
    test_transport_indicate(b.tt, 0, SLSI_IND_IMS_SUPPORT_SERVICE,
        ind_lte, sizeof(ind_lte));

    /* The tunnel moves to the second: the new one hears first */
    g_assert(g_file_set_contents(m.modem, "/ril_1\n", -1, NULL));
    slsi_ims_vowifi_reload(b.ims);
    slsi_ims_vowifi_reload(a.ims);
    g_assert_cmpint(test_modems_holder(&m), == ,(int)getpid());
    /* ...and back: the old one hears first */
    g_assert(g_file_set_contents(m.modem, "/ril_0\n", -1, NULL));
    slsi_ims_vowifi_reload(b.ims);
    g_assert(!g_file_test(m.hold, G_FILE_TEST_EXISTS));
    slsi_ims_vowifi_reload(a.ims);
    g_assert_cmpint(test_modems_holder(&m), == ,(int)getpid());

    /* To the second, which holds nothing: in either order */
    test_transport_indicate(b.tt, 0, SLSI_IND_IMS_SUPPORT_SERVICE,
        ind_none, sizeof(ind_none));
    g_assert_cmpint(test_modems_holder(&m), == ,(int)getpid());
    g_assert(g_file_set_contents(m.modem, "/ril_1\n", -1, NULL));
    slsi_ims_vowifi_reload(b.ims);
    g_assert(!g_file_test(m.hold, G_FILE_TEST_EXISTS));
    slsi_ims_vowifi_reload(a.ims);
    g_assert(!g_file_test(m.hold, G_FILE_TEST_EXISTS));
    g_assert(g_file_set_contents(m.modem, "/ril_0\n", -1, NULL));
    slsi_ims_vowifi_reload(a.ims);
    slsi_ims_vowifi_reload(b.ims);
    g_assert_cmpint(test_modems_holder(&m), == ,(int)getpid());
    g_assert(g_file_set_contents(m.modem, "/ril_1\n", -1, NULL));
    slsi_ims_vowifi_reload(a.ims);
    slsi_ims_vowifi_reload(b.ims);
    g_assert(!g_file_test(m.hold, G_FILE_TEST_EXISTS));

    /* The second registers over the tunnel, the first stays on LTE */
    g_assert(g_file_set_contents(m.env, test_env, -1, NULL));
    slsi_ims_vowifi_reload(a.ims);
    slsi_ims_vowifi_reload(b.ims);
    test_respond(&b, SLSI_REQ_AIMS_HIDDEN_MENU, 0);
    test_respond(&b, SLSI_REQ_AIMS_HIDDEN_MENU, 0);
    g_assert_cmpuint(test_count(&b, SLSI_REQ_AIMS_COMMON_IMS_SVC_INFO), == ,1);
    g_assert_cmpuint(test_count(&a, SLSI_REQ_AIMS_HIDDEN_MENU), == ,0);
    g_assert(test_wanted(&a));
    g_assert(!g_file_test(m.hold, G_FILE_TEST_EXISTS));

    /* The holder goes first: its file with it, and no one's after */
    g_unlink(m.env);
    g_assert(g_file_set_contents(m.modem, "/ril_0\n", -1, NULL));
    slsi_ims_vowifi_reload(a.ims);
    slsi_ims_vowifi_reload(b.ims);
    g_assert_cmpint(test_modems_holder(&m), == ,(int)getpid());
    test_cleanup(&a);
    g_assert(!g_file_test(m.hold, G_FILE_TEST_EXISTS));
    g_assert(g_file_set_contents(m.hold, "1\n", -1, NULL));
    g_assert(g_file_set_contents(m.modem, "/ril_5\n", -1, NULL));
    slsi_ims_vowifi_reload(b.ims);
    g_assert_cmpint(test_modems_holder(&m), == ,1);
    g_unlink(m.hold);
    test_cleanup(&b);
    test_modems_cleanup(&m);
}

/*==========================================================================*
 * Handovers
 *==========================================================================*/

/* The tunnel with LTE's address (test_addr) */
static const char test_env_lte_addr[] =
    "VOWIFI_VIP4_1=10.20.30.40\n"
    "VOWIFI_PCSCF4_1=10.45.1.1\n"
    "VOWIFI_BSSID=aa:bb:cc:dd:ee:0f\n";

/* Registered over LTE on test_addr, luneos-vowifi waiting for our hold */
static
void
test_ho_lte_registered(
    TestWifi* w,
    gboolean wifi_preferred)
{
    Test* t = &w->t;
    char* pending;

    test_wifi_init_full(w, support_lte, sizeof(support_lte),
        wifi_preferred);
    test_set_call(t, test_addr, test_pcscf);
    test_respond(t, SLSI_REQ_AIMS_HIDDEN_MENU, 0);
    test_respond(t, SLSI_REQ_AIMS_HIDDEN_MENU, 0);
    test_respond(t, SLSI_REQ_AIMS_ADD_PDN_INFO, 0);
    test_registration(t, 2, 3, 0);
    g_assert_cmpint(test_state(t), == ,BINDER_EXT_IMS_STATE_REGISTERED);
    g_assert(g_file_test(w->hold, G_FILE_TEST_EXISTS));
    g_assert_cmpuint(test_count(t, SLSI_REQ_AIMS_HO_TO_WIFI_READY), == ,0);
    pending = g_build_filename(w->dir, "pending", NULL);
    g_assert(g_file_set_contents(pending, "", 0, NULL));
    slsi_ims_vowifi_reload(t->ims);
    g_free(pending);
}

static
void
test_ho_pending_gone(
    TestWifi* w)
{
    char* pending = g_build_filename(w->dir, "pending", NULL);

    g_unlink(pending);
    g_free(pending);
}

static
char*
test_ho_file(
    TestWifi* w)
{
    char* path = g_build_filename(w->dir, "handover", NULL);
    char* text = NULL;

    if (!g_file_get_contents(path, &text, NULL, NULL)) {
        text = NULL;
    }
    g_free(path);
    return text;
}

static
gboolean
test_ho_exists(
    TestWifi* w)
{
    char* text = test_ho_file(w);
    const gboolean exists = (text != NULL);

    g_free(text);
    return exists;
}

static
gboolean
test_ho_ended(
    Test* t)
{
    return test_wanted(t) == FALSE;
}

static
void
test_ho_to_wifi(
    void)
{
    TestWifi w;
    Test* t = &w.t;
    const guint8* d;
    char* text;
    gsize len;

    test_ho_lte_registered(&w, TRUE);
    /* AIMS_HO_TO_WIFI_READY, our address for the ePDG, no hold */
    g_assert_cmpuint(test_count(t, SLSI_REQ_AIMS_HO_TO_WIFI_READY), == ,1);
    d = test_payload(t, SLSI_REQ_AIMS_HO_TO_WIFI_READY, &len);
    g_assert_cmpuint(len, == ,2);
    g_assert_cmpuint(d[0], == ,2);
    g_assert_cmpuint(d[1], == ,0);
    text = test_ho_file(&w);
    g_assert_cmpstr(text, == ,"VOWIFI_HO_VIP4=10.20.30.40\n");
    g_free(text);
    g_assert(!g_file_test(w.hold, G_FILE_TEST_EXISTS));
    /* LTE carries on meanwhile */
    g_assert(test_wanted(t));
    g_assert_cmpint(test_state(t), == ,BINDER_EXT_IMS_STATE_REGISTERED);
    test_ho_pending_gone(&w);

    /* The tunnel, with the same address: the same PDN, on Wi-Fi */
    test_wifi_env(&w, test_env_lte_addr);
    g_assert_cmpuint(test_count(t, SLSI_REQ_AIMS_ADD_PDN_INFO), == ,2);
    d = test_payload(t, SLSI_REQ_AIMS_ADD_PDN_INFO, &len);
    g_assert_cmpuint(d[24], == ,1);     /* regStyle */
    g_assert_cmpuint(d[25], == ,0);     /* pdnNew */
    g_assert_cmpuint(d[31], == ,1);     /* initType: handover */
    g_assert_cmpuint(d[32], == ,2);
    g_assert_cmpuint(d[33], == ,0xaa);
    g_assert_cmpuint(test_count(t, SLSI_REQ_AIMS_COMMON_IMS_SVC_INFO), == ,1);
    g_assert_cmpuint(test_count(t, SLSI_REQ_AIMS_DEL_PDN_INFO), == ,0);
    g_assert_cmpuint(test_count(t, SLSI_REQ_AIMS_HIDDEN_MENU), == ,2);
    g_assert_cmpint(test_state(t), == ,BINDER_EXT_IMS_STATE_REGISTERED);
    g_assert(!test_ho_exists(&w));
    /* LTE's call goes, quietly */
    g_assert(!test_wanted(t));
    binder_ext_ims_set_data_call(t->ims, NULL);
    g_assert_cmpuint(test_count(t, SLSI_REQ_AIMS_DEL_PDN_INFO), == ,0);
    g_assert(!g_file_test(w.hold, G_FILE_TEST_EXISTS));

    /* The modem registered on Wi-Fi: it hears so */
    test_respond(t, SLSI_REQ_AIMS_ADD_PDN_INFO, 0);
    g_assert_cmpuint(test_count(t, SLSI_REQ_SET_IMS_REGISTRATION_STATE),
        == ,1);
    test_registration(t, 2, 3, 0);
    g_assert_cmpuint(test_count(t, SLSI_REQ_SET_IMS_REGISTRATION_STATE),
        == ,2);
    d = test_payload(t, SLSI_REQ_SET_IMS_REGISTRATION_STATE, &len);
    g_assert_cmpuint(d[0], == ,1);
    g_assert_cmpuint(d[4], == ,2);
    g_assert_cmpint(binder_ext_ims_get_registration_technology(t->ims), == ,
        BINDER_EXT_IMS_REGISTRATION_TECHNOLOGY_IWLAN);
    /* Wi-Fi preferred: no handover back with VoPS on LTE */
    test_transport_indicate(t->tt, 0, SLSI_IND_IMS_SUPPORT_SERVICE,
        ind_lte, sizeof(ind_lte));
    g_assert(!test_wanted(t));
    test_wifi_cleanup(&w);
}

static
void
test_ho_to_wifi_new_address(
    void)
{
    TestWifi w;
    Test* t = &w.t;
    const guint8* d;
    gsize len;

    test_ho_lte_registered(&w, TRUE);
    test_wifi_env(&w, test_env);
    /* AIMS_DEL_PDN_INFO, already Wi-Fi's, then a new registration */
    g_assert_cmpuint(test_count(t, SLSI_REQ_AIMS_DEL_PDN_INFO), == ,1);
    g_assert_cmpuint(test_payload(t, SLSI_REQ_AIMS_DEL_PDN_INFO, NULL)[0],
        == ,2);
    g_assert_cmpuint(test_count(t, SLSI_REQ_AIMS_ADD_PDN_INFO), == ,2);
    d = test_payload(t, SLSI_REQ_AIMS_ADD_PDN_INFO, &len);
    g_assert_cmpuint(d[24], == ,0);
    g_assert_cmpuint(d[25], == ,1);
    g_assert_cmpuint(d[31], == ,0);
    g_assert_cmpuint(d[32], == ,2);
    g_assert_cmpuint(d[5], == ,7);
    g_assert_cmpint(test_state(t), == ,BINDER_EXT_IMS_STATE_REGISTERING);
    g_assert(!test_wanted(t));
    g_assert(!test_ho_exists(&w));
    test_wifi_cleanup(&w);
}

static
void
test_ho_to_wifi_failed(
    void)
{
    TestWifi w;
    Test* t = &w.t;
    const guint8* d;
    gsize len;

    test_ho_lte_registered(&w, TRUE);
    test_ho_pending_gone(&w);
    g_assert(!g_file_test(w.hold, G_FILE_TEST_EXISTS));
    /* No tunnel in time: AIMS_HO_TO_WIFI_READY failed, and held again */
    while (test_count(t, SLSI_REQ_AIMS_HO_TO_WIFI_READY) < 2) {
        g_main_context_iteration(NULL, TRUE);
    }
    d = test_payload(t, SLSI_REQ_AIMS_HO_TO_WIFI_READY, &len);
    g_assert_cmpuint(d[1], == ,255);
    g_assert(g_file_test(w.hold, G_FILE_TEST_EXISTS));
    g_assert(!test_ho_exists(&w));
    g_assert(test_wanted(t));
    g_assert_cmpint(test_state(t), == ,BINDER_EXT_IMS_STATE_REGISTERED);
    /* Not again soon, pending or not */
    {
        char* pending = g_build_filename(w.dir, "pending", NULL);

        g_assert(g_file_set_contents(pending, "", 0, NULL));
        slsi_ims_vowifi_reload(t->ims);
        g_free(pending);
    }
    g_assert_cmpuint(test_count(t, SLSI_REQ_AIMS_HO_TO_WIFI_READY), == ,2);
    /* A tunnel coming up late is left alone: IMS is on LTE */
    test_wifi_env(&w, test_env_lte_addr);
    g_assert_cmpuint(test_count(t, SLSI_REQ_AIMS_ADD_PDN_INFO), == ,1);
    test_wifi_cleanup(&w);
}

/* Registration off during the handover: there's nothing to hand over */
static
void
test_ho_to_wifi_off(
    void)
{
    TestWifi w;
    Test* t = &w.t;

    test_ho_lte_registered(&w, TRUE);
    g_assert(test_ho_exists(&w));
    test_set_registration(t, FALSE);
    g_assert(!test_ho_exists(&w));
    g_assert_cmpuint(test_count(t, SLSI_REQ_AIMS_DEREGISTRATION), == ,1);
    /* A tunnel coming up meanwhile isn't a handover */
    test_wifi_env(&w, test_env_lte_addr);
    g_assert_cmpuint(test_count(t, SLSI_REQ_AIMS_ADD_PDN_INFO), == ,1);
    test_wifi_cleanup(&w);
}

/* Cellular first: VoPS gone on LTE is a handover to Wi-Fi */
static
void
test_ho_to_wifi_no_vops(
    void)
{
    TestWifi w;
    Test* t = &w.t;

    test_ho_lte_registered(&w, FALSE);
    g_assert_cmpuint(test_count(t, SLSI_REQ_AIMS_HO_TO_WIFI_READY), == ,0);
    test_transport_indicate(t->tt, 0, SLSI_IND_IMS_SUPPORT_SERVICE,
        ind_none, sizeof(ind_none));
    g_assert_cmpuint(test_count(t, SLSI_REQ_AIMS_HO_TO_WIFI_READY), == ,1);
    g_assert(!g_file_test(w.hold, G_FILE_TEST_EXISTS));
    /* The network ends the LTE call before the tunnel is up: still ours */
    binder_ext_ims_set_data_call(t->ims, NULL);
    g_assert_cmpuint(test_count(t, SLSI_REQ_AIMS_DEL_PDN_INFO), == ,0);
    g_assert_cmpint(test_state(t), == ,BINDER_EXT_IMS_STATE_REGISTERED);
    g_assert(test_ho_exists(&w));
    g_assert(!g_file_test(w.hold, G_FILE_TEST_EXISTS));
    test_wifi_env(&w, test_env_lte_addr);
    g_assert_cmpuint(test_count(t, SLSI_REQ_AIMS_ADD_PDN_INFO), == ,2);
    g_assert_cmpuint(test_payload(t, SLSI_REQ_AIMS_ADD_PDN_INFO, NULL)[31],
        == ,1);
    g_assert_cmpuint(test_count(t, SLSI_REQ_AIMS_DEL_PDN_INFO), == ,0);
    g_assert(!test_ho_exists(&w));
    test_wifi_cleanup(&w);
}

static
gboolean
test_ho_started(
    Test* t)
{
    return test_count(t, SLSI_REQ_AIMS_HO_TO_WIFI_READY) > 0;
}

static
gboolean
test_wait_done(
    Test* t)
{
    return t->state_changes < 0;
}

static
gboolean
test_wait_end(
    gpointer user_data)
{
    Test* t = user_data;

    t->state_changes = -1;
    return G_SOURCE_REMOVE;
}

/*
 * Two SIMs, one radio: VoPS gone while the other slot is in a call, or
 * just after, is not LTE without voice. No handover to Wi-Fi, which on a
 * Pixel 6a took the other slot's call down.
 */
static
void
test_ho_to_wifi_peer_call(
    void)
{
    TestWifi w;
    Test* t = &w.t;
    BinderExtIms* peer;

    test_ho_lte_registered(&w, FALSE);
    peer = slsi_ims_new(t->ext, 1, NULL, "peer");
    slsi_ims_set_peer_call_timeout(t->ims, 30);

    /* The other slot's call takes the radio */
    slsi_ims_set_in_call(peer, TRUE);
    slsi_ims_set_in_call(peer, TRUE);
    test_transport_indicate(t->tt, 0, SLSI_IND_IMS_SUPPORT_SERVICE,
        ind_none, sizeof(ind_none));
    g_assert_cmpuint(test_count(t, SLSI_REQ_AIMS_HO_TO_WIFI_READY), == ,0);
    g_assert(g_file_test(w.hold, G_FILE_TEST_EXISTS));
    g_assert(!test_ho_exists(&w));
    g_assert_cmpint(test_state(t), == ,BINDER_EXT_IMS_STATE_REGISTERED);

    /* It ends, and VoPS is back before the wait is over: nothing */
    slsi_ims_set_in_call(peer, FALSE);
    g_assert_cmpuint(test_count(t, SLSI_REQ_AIMS_HO_TO_WIFI_READY), == ,0);
    test_transport_indicate(t->tt, 0, SLSI_IND_IMS_SUPPORT_SERVICE,
        ind_lte, sizeof(ind_lte));
    g_timeout_add(80, test_wait_end, t);
    test_run_until(test_wait_done, t);
    g_assert_cmpuint(test_count(t, SLSI_REQ_AIMS_HO_TO_WIFI_READY), == ,0);
    g_assert(g_file_test(w.hold, G_FILE_TEST_EXISTS));

    /* Another call, and this time VoPS stays away: LTE has no voice */
    slsi_ims_set_in_call(peer, TRUE);
    test_transport_indicate(t->tt, 0, SLSI_IND_IMS_SUPPORT_SERVICE,
        ind_none, sizeof(ind_none));
    slsi_ims_set_in_call(peer, FALSE);
    g_assert_cmpuint(test_count(t, SLSI_REQ_AIMS_HO_TO_WIFI_READY), == ,0);
    /* Whatever has us look again meanwhile: the wait holds */
    slsi_ims_vowifi_reload(t->ims);
    g_assert_cmpuint(test_count(t, SLSI_REQ_AIMS_HO_TO_WIFI_READY), == ,0);
    g_assert(g_file_test(w.hold, G_FILE_TEST_EXISTS));
    test_run_until(test_ho_started, t);
    g_assert_cmpuint(test_count(t, SLSI_REQ_AIMS_HO_TO_WIFI_READY), == ,1);
    g_assert(test_ho_exists(&w));
    g_assert(!g_file_test(w.hold, G_FILE_TEST_EXISTS));

    binder_ext_ims_unref(peer);
    test_wifi_cleanup(&w);
}

/* VoPS goes before the other slot's call shows: the handover waits for it */
static
void
test_ho_to_wifi_peer_wait(
    void)
{
    TestWifi w;
    Test* t = &w.t;
    BinderExtIms* peer;

    test_ho_lte_registered(&w, FALSE);
    peer = slsi_ims_new(t->ext, 1, NULL, "peer");
    slsi_ims_set_peer_call_timeout(t->ims, 30);
    slsi_ims_set_peer_wait(t->ims, 40);

    /* VoPS goes, and the call shows a moment later: no handover */
    test_transport_indicate(t->tt, 0, SLSI_IND_IMS_SUPPORT_SERVICE,
        ind_none, sizeof(ind_none));
    g_assert_cmpuint(test_count(t, SLSI_REQ_AIMS_HO_TO_WIFI_READY), == ,0);
    g_assert(g_file_test(w.hold, G_FILE_TEST_EXISTS));
    /* Whatever has us look again meanwhile: one wait */
    slsi_ims_vowifi_reload(t->ims);
    slsi_ims_set_in_call(peer, TRUE);
    g_timeout_add(100, test_wait_end, t);
    test_run_until(test_wait_done, t);
    t->state_changes = 0;
    g_assert_cmpuint(test_count(t, SLSI_REQ_AIMS_HO_TO_WIFI_READY), == ,0);
    g_assert(!test_ho_exists(&w));
    g_assert(g_file_test(w.hold, G_FILE_TEST_EXISTS));

    /* The call ends and VoPS is back: nothing */
    test_transport_indicate(t->tt, 0, SLSI_IND_IMS_SUPPORT_SERVICE,
        ind_lte, sizeof(ind_lte));
    slsi_ims_set_in_call(peer, FALSE);
    g_timeout_add(100, test_wait_end, t);
    test_run_until(test_wait_done, t);
    t->state_changes = 0;
    g_assert_cmpuint(test_count(t, SLSI_REQ_AIMS_HO_TO_WIFI_READY), == ,0);

    /* VoPS back in the wait, with no call: nothing either */
    test_transport_indicate(t->tt, 0, SLSI_IND_IMS_SUPPORT_SERVICE,
        ind_none, sizeof(ind_none));
    test_transport_indicate(t->tt, 0, SLSI_IND_IMS_SUPPORT_SERVICE,
        ind_lte, sizeof(ind_lte));
    g_timeout_add(100, test_wait_end, t);
    test_run_until(test_wait_done, t);
    t->state_changes = 0;
    g_assert_cmpuint(test_count(t, SLSI_REQ_AIMS_HO_TO_WIFI_READY), == ,0);

    /* VoPS goes and no call shows: LTE has no voice, after the wait */
    test_transport_indicate(t->tt, 0, SLSI_IND_IMS_SUPPORT_SERVICE,
        ind_none, sizeof(ind_none));
    g_assert_cmpuint(test_count(t, SLSI_REQ_AIMS_HO_TO_WIFI_READY), == ,0);
    test_run_until(test_ho_started, t);
    g_assert_cmpuint(test_count(t, SLSI_REQ_AIMS_HO_TO_WIFI_READY), == ,1);
    g_assert(test_ho_exists(&w));

    binder_ext_ims_unref(peer);
    test_wifi_cleanup(&w);
}

/* In a call of our own there is no waiting: the call needs the handover */
static
void
test_ho_to_wifi_own_call(
    void)
{
    TestWifi w;
    Test* t = &w.t;
    BinderExtIms* peer;

    test_ho_lte_registered(&w, FALSE);
    peer = slsi_ims_new(t->ext, 1, NULL, "peer");
    slsi_ims_set_peer_wait(t->ims, 60 * 1000);
    slsi_ims_set_in_call(t->ims, TRUE);
    test_transport_indicate(t->tt, 0, SLSI_IND_IMS_SUPPORT_SERVICE,
        ind_none, sizeof(ind_none));
    g_assert_cmpuint(test_count(t, SLSI_REQ_AIMS_HO_TO_WIFI_READY), == ,1);
    slsi_ims_set_in_call(t->ims, FALSE);
    binder_ext_ims_unref(peer);
    test_wifi_cleanup(&w);
}

/* Waiting for a call to show, and gone: nothing left behind */
static
void
test_ho_peer_wait_unref(
    void)
{
    TestWifi w;
    Test* t = &w.t;
    BinderExtIms* peer;

    test_ho_lte_registered(&w, FALSE);
    peer = slsi_ims_new(t->ext, 1, NULL, "peer");
    slsi_ims_set_peer_wait(t->ims, 20);
    test_transport_indicate(t->tt, 0, SLSI_IND_IMS_SUPPORT_SERVICE,
        ind_none, sizeof(ind_none));
    /* Looking again meanwhile starts no second wait */
    slsi_ims_vowifi_reload(t->ims);
    g_assert_cmpuint(test_count(t, SLSI_REQ_AIMS_HO_TO_WIFI_READY), == ,0);
    binder_ext_ims_unref(peer);
    test_wifi_cleanup(&w);
    /* The wait would have ended by now */
    g_usleep(40 * 1000);
    while (g_main_context_iteration(NULL, FALSE));
}

/* Another rild's radio is not ours: its calls change nothing here */
static
void
test_ho_to_wifi_other_rild(
    void)
{
    TestWifi w;
    Test* t = &w.t;
    Test o;

    test_ho_lte_registered(&w, FALSE);
    test_init(&o);
    slsi_ims_set_in_call(o.ims, TRUE);
    test_transport_indicate(t->tt, 0, SLSI_IND_IMS_SUPPORT_SERVICE,
        ind_none, sizeof(ind_none));
    g_assert_cmpuint(test_count(t, SLSI_REQ_AIMS_HO_TO_WIFI_READY), == ,1);
    slsi_ims_set_in_call(o.ims, FALSE);
    test_cleanup(&o);
    test_wifi_cleanup(&w);
}

/* A slot of its own with a call ends before the wait: nothing left behind */
static
void
test_ho_peer_call_unref(
    void)
{
    TestWifi w;
    Test* t = &w.t;
    BinderExtIms* peer;

    test_ho_lte_registered(&w, FALSE);
    peer = slsi_ims_new(t->ext, 1, NULL, "peer");
    slsi_ims_set_in_call(peer, TRUE);
    slsi_ims_set_in_call(peer, FALSE);
    /* The wait is the default's 15 s: cleared with the object */
    binder_ext_ims_unref(peer);
    test_wifi_cleanup(&w);
}

/*
 * LTE goes (a fall back to 3G): the handover starts, the network takes
 * LTE's PDN and the modem ends the registration, all before the tunnel is
 * up. There's nothing to hand over: IMS registers afresh over Wi-Fi when
 * the tunnel comes, without a back-off. The order seen on a Pixel 9a.
 */
static
void
test_ho_to_wifi_reg_ended(
    void)
{
    TestWifi w;
    Test* t = &w.t;
    const guint8* d;
    gsize len;

    test_ho_lte_registered(&w, FALSE);
    test_transport_indicate(t->tt, 0, SLSI_IND_IMS_SUPPORT_SERVICE,
        ind_none, sizeof(ind_none));
    g_assert_cmpuint(test_count(t, SLSI_REQ_AIMS_HO_TO_WIFI_READY), == ,1);
    binder_ext_ims_set_data_call(t->ims, NULL);
    g_assert_cmpint(test_state(t), == ,BINDER_EXT_IMS_STATE_REGISTERED);

    /* The modem: LTE's registration is over */
    test_registration(t, 1, 3, 0);
    g_assert_cmpint(test_state(t), == ,BINDER_EXT_IMS_STATE_NOT_REGISTERED);
    g_assert_cmpuint(test_count(t, SLSI_REQ_AIMS_HO_TO_WIFI_READY), == ,2);
    d = test_payload(t, SLSI_REQ_AIMS_HO_TO_WIFI_READY, &len);
    g_assert_cmpuint(d[1], == ,255);
    g_assert_cmpuint(test_count(t, SLSI_REQ_AIMS_DEL_PDN_INFO), == ,1);
    d = test_payload(t, SLSI_REQ_AIMS_DEL_PDN_INFO, &len);
    g_assert_cmpuint(d[2], == ,1);      /* by the network */
    g_assert(!test_ho_exists(&w));
    g_assert(!g_file_test(w.hold, G_FILE_TEST_EXISTS));
    /* The second report, about no PDN of ours now, changes nothing */
    test_registration(t, 1, 0, 0);
    g_assert_cmpuint(test_count(t, SLSI_REQ_AIMS_DEL_PDN_INFO), == ,1);

    /* The tunnel: a new registration over Wi-Fi, right away */
    test_wifi_env(&w, test_env);
    g_assert_cmpuint(test_count(t, SLSI_REQ_AIMS_ADD_PDN_INFO), == ,2);
    d = test_payload(t, SLSI_REQ_AIMS_ADD_PDN_INFO, &len);
    g_assert_cmpuint(d[31], == ,0);     /* initType: initial */
    g_assert_cmpuint(d[32], == ,2);     /* over Wi-Fi */
    g_assert_cmpint(test_state(t), == ,BINDER_EXT_IMS_STATE_REGISTERING);
    test_respond(t, SLSI_REQ_AIMS_ADD_PDN_INFO, 0);
    test_registration(t, 2, 3, 0);
    g_assert_cmpint(test_state(t), == ,BINDER_EXT_IMS_STATE_REGISTERED);
    g_assert_cmpint(binder_ext_ims_get_registration_technology(t->ims), == ,
        BINDER_EXT_IMS_REGISTRATION_TECHNOLOGY_IWLAN);
    test_wifi_cleanup(&w);
}

static
gboolean
test_ho_failed_sent(
    Test* t)
{
    return test_count(t, SLSI_REQ_AIMS_HO_TO_WIFI_READY) > 1;
}

/* The LTE call ended and no tunnel came: the PDN is gone */
static
void
test_ho_to_wifi_lost_both(
    void)
{
    TestWifi w;
    Test* t = &w.t;
    const guint8* d;
    gsize len;

    test_ho_lte_registered(&w, TRUE);
    test_ho_pending_gone(&w);
    binder_ext_ims_set_data_call(t->ims, NULL);
    g_assert_cmpuint(test_count(t, SLSI_REQ_AIMS_DEL_PDN_INFO), == ,0);
    test_run_until(test_ho_failed_sent, t);
    d = test_payload(t, SLSI_REQ_AIMS_DEL_PDN_INFO, &len);
    g_assert_cmpuint(len, == ,3);
    g_assert_cmpuint(d[0], == ,1);
    g_assert_cmpuint(d[2], == ,1);      /* by the network */
    g_assert_cmpint(test_state(t), == ,BINDER_EXT_IMS_STATE_NOT_REGISTERED);
    g_assert(!test_ho_exists(&w));
    test_wifi_cleanup(&w);
}

/* Registered over Wi-Fi on test_env's 10.45.0.7, no VoPS on LTE */
static
void
test_ho_wifi_registered(
    TestWifi* w)
{
    Test* t = &w->t;
    gsize len;

    test_wifi_init(w, support_none, sizeof(support_none));
    test_wifi_env(w, test_env);
    test_wifi_menus(w, &len);
    test_respond(t, SLSI_REQ_AIMS_ADD_PDN_INFO, 0);
    test_registration(t, 2, 3, 0);
    g_assert_cmpint(binder_ext_ims_get_registration_technology(t->ims), == ,
        BINDER_EXT_IMS_REGISTRATION_TECHNOLOGY_IWLAN);
    g_assert(!test_wanted(t));
    /* VoPS on LTE: cellular first, a handover */
    test_transport_indicate(t->tt, 0, SLSI_IND_IMS_SUPPORT_SERVICE,
        ind_lte, sizeof(ind_lte));
    g_assert(test_wanted(t));
    g_assert(!g_file_test(w->hold, G_FILE_TEST_EXISTS));
}

static
void
test_ho_to_lte(
    void)
{
    static const char* addr[] = { "10.45.0.7/32", NULL };
    TestWifi w;
    Test* t = &w.t;
    const guint8* d;
    gsize len;

    test_ho_wifi_registered(&w);
    test_set_call(t, addr, test_pcscf);
    g_assert_cmpuint(test_count(t, SLSI_REQ_AIMS_ADD_PDN_INFO), == ,2);
    d = test_payload(t, SLSI_REQ_AIMS_ADD_PDN_INFO, &len);
    g_assert_cmpuint(len, == ,663 + 4);
    g_assert_cmpuint(d[24], == ,1);
    g_assert_cmpuint(d[25], == ,0);
    g_assert_cmpuint(d[31], == ,1);
    g_assert_cmpuint(d[32], == ,1);
    g_assert_cmpuint(d[33], == ,0);     /* no BSSID on LTE */
    /* None of Wi-Fi's messages, no DEL_PDN */
    g_assert_cmpuint(test_count(t, SLSI_REQ_AIMS_COMMON_IMS_SVC_INFO), == ,1);
    g_assert_cmpuint(test_count(t, SLSI_REQ_AIMS_DEL_PDN_INFO), == ,0);
    g_assert_cmpuint(test_count(t, SLSI_REQ_AIMS_HO_TO_WIFI_READY), == ,0);
    g_assert_cmpint(test_state(t), == ,BINDER_EXT_IMS_STATE_REGISTERED);
    /* The tunnel may go now */
    g_assert(g_file_test(w.hold, G_FILE_TEST_EXISTS));
    test_wifi_env(&w, NULL);
    g_assert_cmpuint(test_count(t, SLSI_REQ_AIMS_DEL_PDN_INFO), == ,0);
    g_assert(test_wanted(t));
    test_respond(t, SLSI_REQ_AIMS_ADD_PDN_INFO, 0);
    test_registration(t, 2, 3, 0);
    d = test_payload(t, SLSI_REQ_SET_IMS_REGISTRATION_STATE, &len);
    g_assert_cmpuint(d[0], == ,1);
    g_assert_cmpuint(d[4], == ,1);
    g_assert_cmpint(binder_ext_ims_get_registration_technology(t->ims), == ,
        BINDER_EXT_IMS_REGISTRATION_TECHNOLOGY_CELLULAR);
    test_wifi_cleanup(&w);
}

/* LTE is back under a call over Wi-Fi: the handover waits for its end */
static
void
test_ho_to_lte_in_call(
    void)
{
    static const char* addr[] = { "10.45.0.7/32", NULL };
    TestWifi w;
    Test* t = &w.t;
    gsize len;

    test_wifi_init(&w, support_none, sizeof(support_none));
    test_wifi_env(&w, test_env);
    test_wifi_menus(&w, &len);
    test_respond(t, SLSI_REQ_AIMS_ADD_PDN_INFO, 0);
    test_registration(t, 2, 3, 0);
    slsi_ims_set_in_call(t->ims, TRUE);
    test_transport_indicate(t->tt, 0, SLSI_IND_IMS_SUPPORT_SERVICE,
        ind_lte, sizeof(ind_lte));
    g_assert(!test_wanted(t));
    /* Whatever has us look again: still not */
    slsi_ims_vowifi_reload(t->ims);
    g_assert(!test_wanted(t));
    g_assert(!g_file_test(w.hold, G_FILE_TEST_EXISTS));
    g_assert_cmpint(binder_ext_ims_get_registration_technology(t->ims), == ,
        BINDER_EXT_IMS_REGISTRATION_TECHNOLOGY_IWLAN);
    g_assert_cmpuint(test_count(t, SLSI_REQ_AIMS_ADD_PDN_INFO), == ,1);

    /* The call ends: over to LTE */
    slsi_ims_set_in_call(t->ims, FALSE);
    g_assert(test_wanted(t));
    test_set_call(t, addr, test_pcscf);
    g_assert_cmpuint(test_count(t, SLSI_REQ_AIMS_ADD_PDN_INFO), == ,2);
    g_assert_cmpuint(test_payload(t, SLSI_REQ_AIMS_ADD_PDN_INFO, &len)[32],
        == ,1);
    test_wifi_env(&w, NULL);
    test_wifi_cleanup(&w);
}

static
void
test_ho_to_lte_new_address(
    void)
{
    TestWifi w;
    Test* t = &w.t;
    const guint8* d;
    gsize len;

    test_ho_wifi_registered(&w);
    test_set_call(t, test_addr, test_pcscf);
    /* Already LTE's: imsNetType 1 */
    g_assert_cmpuint(test_count(t, SLSI_REQ_AIMS_DEL_PDN_INFO), == ,1);
    g_assert_cmpuint(test_payload(t, SLSI_REQ_AIMS_DEL_PDN_INFO, NULL)[0],
        == ,1);
    g_assert_cmpuint(test_count(t, SLSI_REQ_AIMS_ADD_PDN_INFO), == ,2);
    d = test_payload(t, SLSI_REQ_AIMS_ADD_PDN_INFO, &len);
    g_assert_cmpuint(d[31], == ,0);
    g_assert_cmpuint(d[32], == ,1);
    g_assert_cmpuint(d[2], == ,10);
    g_assert_cmpuint(d[3], == ,20);
    g_assert_cmpint(test_state(t), == ,BINDER_EXT_IMS_STATE_REGISTERING);
    g_assert(g_file_test(w.hold, G_FILE_TEST_EXISTS));

    /*
     * The old registration ends (status 0) before the modem answers
     * the new AIMS_ADD_PDN_INFO: that's not this PDN failing
     */
    test_registration(t, 1, 3, 0);
    g_assert_cmpuint(test_count(t, SLSI_REQ_AIMS_DEL_PDN_INFO), == ,1);
    g_assert_cmpint(test_state(t), == ,BINDER_EXT_IMS_STATE_REGISTERING);
    g_assert(test_wanted(t));
    test_respond(t, SLSI_REQ_AIMS_ADD_PDN_INFO, 0);
    test_registration(t, 2, 3, 0);
    g_assert_cmpint(test_state(t), == ,BINDER_EXT_IMS_STATE_REGISTERED);
    g_assert_cmpint(binder_ext_ims_get_registration_technology(t->ims), == ,
        BINDER_EXT_IMS_REGISTRATION_TECHNOLOGY_CELLULAR);
    test_wifi_cleanup(&w);
}

static
void
test_ho_to_lte_failed(
    void)
{
    TestWifi w;
    Test* t = &w.t;

    test_ho_wifi_registered(&w);
    test_run_until(test_ho_ended, t);
    g_assert_cmpint(binder_ext_ims_get_registration_technology(t->ims), == ,
        BINDER_EXT_IMS_REGISTRATION_TECHNOLOGY_IWLAN);
    /* Not again soon */
    test_transport_indicate(t->tt, 0, SLSI_IND_IMS_SUPPORT_SERVICE,
        ind_lte, sizeof(ind_lte));
    g_assert(!test_wanted(t));
    test_wifi_cleanup(&w);
}

/* The tunnel goes during the handover: LTE registers afresh */
static
void
test_ho_to_lte_wifi_lost(
    void)
{
    TestWifi w;
    Test* t = &w.t;

    test_ho_wifi_registered(&w);
    test_wifi_env(&w, NULL);
    g_assert_cmpuint(test_count(t, SLSI_REQ_AIMS_DEL_PDN_INFO), == ,1);
    g_assert_cmpint(test_state(t), == ,BINDER_EXT_IMS_STATE_NOT_REGISTERED);
    g_assert(test_wanted(t));
    test_set_call(t, test_addr, test_pcscf);
    g_assert_cmpuint(test_count(t, SLSI_REQ_AIMS_ADD_PDN_INFO), == ,2);
    g_assert_cmpuint(test_payload(t, SLSI_REQ_AIMS_ADD_PDN_INFO, NULL)[31],
        == ,0);
    g_assert_cmpuint(test_payload(t, SLSI_REQ_AIMS_ADD_PDN_INFO, NULL)[32],
        == ,1);
    test_respond(t, SLSI_REQ_AIMS_ADD_PDN_INFO, 0);
    test_registration(t, 2, 3, 0);

    /* The handover ended with the tunnel: no timeout of it holds the next */
    {
        const gint64 end = g_get_monotonic_time() + 100 * 1000;
        char* pending = g_build_filename(w.dir, "pending", NULL);

        while (g_get_monotonic_time() < end) {
            g_main_context_iteration(NULL, FALSE);
        }
        g_assert(g_file_set_contents(pending, "", 0, NULL));
        slsi_ims_vowifi_reload(t->ims);
        g_free(pending);
    }
    test_transport_indicate(t->tt, 0, SLSI_IND_IMS_SUPPORT_SERVICE,
        ind_none, sizeof(ind_none));
    g_assert_cmpuint(test_count(t, SLSI_REQ_AIMS_HO_TO_WIFI_READY), == ,1);
    test_wifi_cleanup(&w);
}

static
void
test_not_ready(
    void)
{
    Test t;

    /* No VoPS: the data call isn't wanted */
    static const guint8 no_vops[] = { 0, 0, 0, 14, 1 };
    static const guint8 nr[] = { 1, 0, 0, 20, 5 };
    static const guint8 umts[] = { 1, 0, 0, 3, 1 };
    static const guint8 searching[] = { 1, 0, 0, 14, 2 };

    test_start(&t);
    test_transport_indicate(t.tt, 0, SLSI_IND_IMS_SUPPORT_SERVICE, no_vops,
        sizeof(no_vops));
    g_assert(!test_wanted(&t));
    test_transport_indicate(t.tt, 0, SLSI_IND_IMS_SUPPORT_SERVICE, nr,
        sizeof(nr));
    g_assert(test_wanted(&t));
    test_transport_indicate(t.tt, 0, SLSI_IND_IMS_SUPPORT_SERVICE, umts,
        sizeof(umts));
    g_assert(!test_wanted(&t));
    test_transport_indicate(t.tt, 0, SLSI_IND_IMS_SUPPORT_SERVICE, searching,
        sizeof(searching));
    g_assert(!test_wanted(&t));
    /* Another slot's doesn't count, nor a short one */
    test_transport_indicate(t.tt, 1, SLSI_IND_IMS_SUPPORT_SERVICE, nr,
        sizeof(nr));
    g_assert(!test_wanted(&t));
    test_transport_indicate(t.tt, 0, SLSI_IND_IMS_SUPPORT_SERVICE, nr, 4);
    g_assert(!test_wanted(&t));

    /* Once the call is up, it's kept as long as registration is on */
    test_transport_indicate(t.tt, 0, SLSI_IND_IMS_SUPPORT_SERVICE, nr,
        sizeof(nr));
    test_set_call(&t, test_addr, test_pcscf);
    test_transport_indicate(t.tt, 0, SLSI_IND_IMS_SUPPORT_SERVICE, umts,
        sizeof(umts));
    g_assert(test_wanted(&t));
    test_cleanup(&t);
}

static
gboolean
test_is_wanted(
    Test* t)
{
    return test_wanted(t);
}

static
void
test_no_pcscf(
    void)
{
    Test t;

    test_start(&t);
    test_set_call(&t, test_addr, NULL);
    g_assert_cmpuint(test_count(&t, SLSI_REQ_AIMS_HIDDEN_MENU), == ,0);
    g_assert_cmpint(test_state(&t), == ,BINDER_EXT_IMS_STATE_NOT_REGISTERED);
    g_assert(!test_wanted(&t));

    /* The plugin drops the call, and it's wanted again later */
    binder_ext_ims_set_data_call(t.ims, NULL);
    g_assert_cmpuint(test_count(&t, SLSI_REQ_AIMS_DEL_PDN_INFO), == ,0);
    test_run_until(test_is_wanted, &t);

    /* This time it has one */
    test_set_call(&t, test_addr, test_pcscf);
    g_assert_cmpuint(test_count(&t, SLSI_REQ_AIMS_HIDDEN_MENU), == ,1);
    test_cleanup(&t);
}

static
void
test_pcscf_later(
    void)
{
    Test t;

    /* The P-CSCF arrives while the call is still up */
    test_start(&t);
    test_set_call(&t, test_addr, NULL);
    g_assert(!test_wanted(&t));
    test_set_call(&t, test_addr, test_pcscf);
    g_assert(test_wanted(&t));
    g_assert_cmpint(test_state(&t), == ,BINDER_EXT_IMS_STATE_REGISTERING);
    g_assert_cmpuint(test_count(&t, SLSI_REQ_AIMS_HIDDEN_MENU), == ,1);
    test_cleanup(&t);
}

static
void
test_ipv6(
    void)
{
    Test t;
    gsize len;
    const guint8* d;

    /* An IPv6 call with an IPv6 P-CSCF only, as T-Mobile's */
    test_start(&t);
    test_set_call(&t, test_addr6, test_pcscf6);
    g_assert_cmpint(test_state(&t), == ,BINDER_EXT_IMS_STATE_REGISTERING);
    test_respond(&t, SLSI_REQ_AIMS_HIDDEN_MENU, 0);
    test_respond(&t, SLSI_REQ_AIMS_HIDDEN_MENU, 0);
    d = test_payload(&t, SLSI_REQ_AIMS_ADD_PDN_INFO, &len);
    g_assert_cmpuint(len, == ,663 + 16);
    g_assert_cmpuint(d[1], == ,SLSI_IP_V6);
    g_assert_cmpuint(d[39], == ,0);
    g_assert_cmpuint(d[40], == ,1);
    test_cleanup(&t);
}

static
void
test_disconnect_menu(
    void)
{
    Test t;

    /* rild goes with the hidden menu pending: it's sent again, all of it */
    test_start(&t);
    test_set_call(&t, test_addr, test_pcscf);
    g_assert_cmpuint(test_count(&t, SLSI_REQ_AIMS_HIDDEN_MENU), == ,1);
    test_transport_set_connected(t.tt, FALSE);
    test_transport_clear(t.tt);
    test_transport_set_connected(t.tt, TRUE);
    test_respond(&t, SLSI_REQ_AIMS_STACK_STOP_REQ, 0);
    test_respond(&t, SLSI_REQ_AIMS_XCAPM_STOP_REQ, 0);
    test_respond(&t, SLSI_REQ_AIMS_STACK_START_REQ, 0);
    test_respond_data(&t, SLSI_REQ_GET_IMS_SUPPORT_SERVICE, support_lte,
        sizeof(support_lte));
    g_assert_cmpuint(test_count(&t, SLSI_REQ_AIMS_HIDDEN_MENU), == ,1);
    /* The menu, then the OMA-DM one, then AIMS_ADD_PDN_INFO */
    test_respond(&t, SLSI_REQ_AIMS_HIDDEN_MENU, 0);
    g_assert_cmpuint(test_count(&t, SLSI_REQ_AIMS_ADD_PDN_INFO), == ,0);
    g_assert_cmpuint(test_count(&t, SLSI_REQ_AIMS_HIDDEN_MENU), == ,2);
    test_respond(&t, SLSI_REQ_AIMS_HIDDEN_MENU, 0);
    g_assert_cmpuint(test_count(&t, SLSI_REQ_AIMS_ADD_PDN_INFO), == ,1);
    test_cleanup(&t);
}

static
void
test_disconnect_add_pdn(
    void)
{
    Test t;

    /* rild goes with AIMS_ADD_PDN_INFO pending: that's no rejection */
    test_start(&t);
    test_set_call(&t, test_addr, test_pcscf);
    test_respond(&t, SLSI_REQ_AIMS_HIDDEN_MENU, 0);
    test_respond(&t, SLSI_REQ_AIMS_HIDDEN_MENU, 0);
    g_assert_cmpuint(test_count(&t, SLSI_REQ_AIMS_ADD_PDN_INFO), == ,1);
    test_transport_set_connected(t.tt, FALSE);
    test_transport_clear(t.tt);
    test_transport_set_connected(t.tt, TRUE);
    test_respond(&t, SLSI_REQ_AIMS_STACK_STOP_REQ, 0);
    test_respond(&t, SLSI_REQ_AIMS_XCAPM_STOP_REQ, 0);
    test_respond(&t, SLSI_REQ_AIMS_STACK_START_REQ, 0);
    /* Registers again on the call at once, no back-off */
    g_assert_cmpuint(test_count(&t, SLSI_REQ_AIMS_HIDDEN_MENU), == ,1);
    test_respond_data(&t, SLSI_REQ_GET_IMS_SUPPORT_SERVICE, support_lte,
        sizeof(support_lte));
    g_assert(test_wanted(&t));
    test_cleanup(&t);
}

static
void
test_protocol2(
    void)
{
    Test t;

    /* GET_IMS_SUPPORT_SERVICE's answer is read as the protocol says */
    test_start(&t);
    g_assert(test_wanted(&t));
    slsi_radio_ext_set_protocol(t.ext, SLSI_PROTOCOL_2);
    test_transport_set_connected(t.tt, FALSE);
    test_transport_clear(t.tt);
    test_transport_set_connected(t.tt, TRUE);
    test_respond(&t, SLSI_REQ_AIMS_STACK_STOP_REQ, 0);
    test_respond(&t, SLSI_REQ_AIMS_XCAPM_STOP_REQ, 0);
    test_respond(&t, SLSI_REQ_AIMS_STACK_START_REQ, 0);
    g_assert(!test_wanted(&t));
    /* A protocol 1 answer gives no LTE: VoPS 1, then all 0 */
    test_respond_data(&t, SLSI_REQ_GET_IMS_SUPPORT_SERVICE, support_lte,
        sizeof(support_lte));
    g_assert(!test_wanted(&t));
    test_transport_set_connected(t.tt, FALSE);
    test_transport_clear(t.tt);
    test_transport_set_connected(t.tt, TRUE);
    test_respond(&t, SLSI_REQ_AIMS_STACK_STOP_REQ, 0);
    test_respond(&t, SLSI_REQ_AIMS_XCAPM_STOP_REQ, 0);
    test_respond(&t, SLSI_REQ_AIMS_STACK_START_REQ, 0);
    test_respond_data(&t, SLSI_REQ_GET_IMS_SUPPORT_SERVICE, support_lte2,
        sizeof(support_lte2));
    g_assert(test_wanted(&t));
    test_cleanup(&t);
}

static
void
test_rejected(
    void)
{
    Test t;
    gsize len;
    const guint8* d;

    test_start_registered(&t);
    test_transport_clear(t.tt);

    /* 403: the PDN goes, and the data call */
    test_registration(&t, 1, 0, 7);
    g_assert_cmpint(test_state(&t), == ,BINDER_EXT_IMS_STATE_NOT_REGISTERED);
    g_assert_cmpuint(test_count(&t, SLSI_REQ_AIMS_DEL_PDN_INFO), == ,1);
    d = test_payload(&t, SLSI_REQ_AIMS_DEL_PDN_INFO, &len);
    g_assert_cmpuint(len, == ,3);
    g_assert_cmpuint(d[2], == ,0);
    d = test_payload(&t, SLSI_REQ_SET_IMS_REGISTRATION_STATE, &len);
    g_assert_cmpuint(d[0], == ,0);
    g_assert(!test_wanted(&t));
    binder_ext_ims_set_data_call(t.ims, NULL);
    g_assert_cmpuint(test_count(&t, SLSI_REQ_AIMS_DEL_PDN_INFO), == ,1);

    /* And after the back-off it's wanted again */
    test_run_until(test_is_wanted, &t);
    test_cleanup(&t);
}

/* Up to the stack's start, with GET_IMS_SUPPORT_SERVICE unanswered */
static
void
test_start_no_support(
    Test* t)
{
    test_init(t);
    test_respond(t, SLSI_REQ_AIMS_STACK_STOP_REQ, 0);
    test_respond(t, SLSI_REQ_AIMS_XCAPM_STOP_REQ, 0);
    slsi_ims_set_sim_ready(t->ims, TRUE);
    test_respond(t, SLSI_REQ_AIMS_STACK_START_REQ, 0);
    test_set_registration(t, TRUE);
    g_assert_cmpuint(test_count(t, SLSI_REQ_GET_IMS_SUPPORT_SERVICE), == ,1);
}

static
gboolean
test_support_asked_again(
    Test* t)
{
    return test_count(t, SLSI_REQ_GET_IMS_SUPPORT_SERVICE) == 2;
}

/* GET_IMS_SUPPORT_SERVICE failed or timed out: it's asked again */
static
void
test_support_retry(
    void)
{
    static const int errors[] = { SLSI_STATUS_TIMEOUT, 2 };
    guint i;

    for (i = 0; i < G_N_ELEMENTS(errors); i++) {
        Test t;

        test_start_no_support(&t);
        test_respond(&t, SLSI_REQ_GET_IMS_SUPPORT_SERVICE, errors[i]);
        /* No VoPS known, no IMS data call */
        g_assert(!test_wanted(&t));
        test_run_until(test_support_asked_again, &t);
        test_respond_data(&t, SLSI_REQ_GET_IMS_SUPPORT_SERVICE, support_lte,
            sizeof(support_lte));
        g_assert(test_wanted(&t));
        test_cleanup(&t);
    }
}

/* IMS_SUPPORT_SERVICE came before the retry: no need to ask again */
static
void
test_support_retry_ind(
    void)
{
    Test t;

    test_start_no_support(&t);
    test_respond(&t, SLSI_REQ_GET_IMS_SUPPORT_SERVICE, SLSI_STATUS_TIMEOUT);
    test_transport_indicate(t.tt, 0, SLSI_IND_IMS_SUPPORT_SERVICE, ind_lte,
        sizeof(ind_lte));
    g_assert(test_wanted(&t));
    /* Well past the retry (retry_min_ms, 10 ms) */
    {
        const gint64 end = g_get_monotonic_time() + 100 * 1000;

        while (g_get_monotonic_time() < end) {
            g_main_context_iteration(NULL, FALSE);
        }
    }
    g_assert_cmpuint(test_count(&t, SLSI_REQ_GET_IMS_SUPPORT_SERVICE), == ,1);
    test_cleanup(&t);
}

static
void
test_retrying(
    void)
{
    static const guint statuses[] = { 2, 8, 12 };
    guint i;

    for (i = 0; i < G_N_ELEMENTS(statuses); i++) {
        Test t;

        /* The modem retries itself, on the same PDN */
        test_start_registered(&t);
        test_registration(&t, 1, 0, statuses[i]);
        g_assert_cmpint(test_state(&t), == ,
            BINDER_EXT_IMS_STATE_REGISTERING);
        g_assert_cmpuint(test_count(&t, SLSI_REQ_AIMS_DEL_PDN_INFO), == ,0);
        g_assert(test_wanted(&t));
        test_registration(&t, 2, 1, 0);
        g_assert_cmpint(test_state(&t), == ,
            BINDER_EXT_IMS_STATE_REGISTERED);
        test_cleanup(&t);
    }
}

static
void
test_add_pdn_failed(
    void)
{
    Test t;

    test_start(&t);
    test_set_call(&t, test_addr, test_pcscf);
    test_respond(&t, SLSI_REQ_AIMS_HIDDEN_MENU, 0);
    /* A failed hidden menu is only logged */
    test_respond(&t, SLSI_REQ_AIMS_HIDDEN_MENU, 2);
    test_respond(&t, SLSI_REQ_AIMS_ADD_PDN_INFO, 2);
    g_assert_cmpint(test_state(&t), == ,BINDER_EXT_IMS_STATE_NOT_REGISTERED);
    g_assert(!test_wanted(&t));
    test_cleanup(&t);
}

static
void
test_deregister(
    void)
{
    Test t;
    gsize len;
    const guint8* d;

    test_start_registered(&t);
    test_set_registration(&t, FALSE);
    g_assert_cmpuint(test_count(&t, SLSI_REQ_AIMS_DEREGISTRATION), == ,1);
    d = test_payload(&t, SLSI_REQ_AIMS_DEREGISTRATION, &len);
    g_assert_cmpuint(len, == ,4);
    g_assert_cmpuint(d[0], == ,2);
    g_assert_cmpuint(d[1], == ,0x7e);
    /* The call stays until the modem has deregistered */
    g_assert(test_wanted(&t));
    g_assert_cmpuint(test_count(&t, SLSI_REQ_AIMS_DEL_PDN_INFO), == ,0);
    test_registration(&t, 1, 0, 0);
    g_assert_cmpuint(test_count(&t, SLSI_REQ_AIMS_DEL_PDN_INFO), == ,1);
    g_assert_cmpint(test_state(&t), == ,BINDER_EXT_IMS_STATE_NOT_REGISTERED);
    g_assert(!test_wanted(&t));
    test_cleanup(&t);
}

static
gboolean
test_is_not_wanted(
    Test* t)
{
    return !test_wanted(t);
}

static
void
test_deregister_timeout(
    void)
{
    Test t;

    test_start_registered(&t);
    test_set_registration(&t, FALSE);
    test_run_until(test_is_not_wanted, &t);
    g_assert_cmpuint(test_count(&t, SLSI_REQ_AIMS_DEL_PDN_INFO), == ,1);
    g_assert_cmpint(test_state(&t), == ,BINDER_EXT_IMS_STATE_NOT_REGISTERED);
    test_cleanup(&t);
}

static
void
test_deregister_on_again(
    void)
{
    Test t;

    /* Switched back on before the modem has deregistered */
    test_start_registered(&t);
    test_set_registration(&t, FALSE);
    test_set_registration(&t, TRUE);
    g_assert(test_wanted(&t));
    test_transport_clear(t.tt);
    test_registration(&t, 1, 0, 0);
    g_assert_cmpuint(test_count(&t, SLSI_REQ_AIMS_DEL_PDN_INFO), == ,1);
    /* Registers again on the same call; the menus went already */
    g_assert(test_wanted(&t));
    g_assert_cmpint(test_state(&t), == ,BINDER_EXT_IMS_STATE_REGISTERING);
    g_assert_cmpuint(test_count(&t, SLSI_REQ_AIMS_HIDDEN_MENU), == ,0);
    g_assert_cmpuint(test_count(&t, SLSI_REQ_AIMS_ADD_PDN_INFO), == ,1);
    test_cleanup(&t);
}

static
void
test_off_before_pdn(
    void)
{
    Test t;

    /* Off while the menus are under way: nothing to deregister */
    test_start(&t);
    test_set_call(&t, test_addr, test_pcscf);
    test_set_registration(&t, FALSE);
    g_assert_cmpuint(test_count(&t, SLSI_REQ_AIMS_DEREGISTRATION), == ,0);
    g_assert_cmpuint(test_count(&t, SLSI_REQ_AIMS_DEL_PDN_INFO), == ,1);
    g_assert(!test_wanted(&t));
    g_assert_cmpint(test_state(&t), == ,BINDER_EXT_IMS_STATE_NOT_REGISTERED);
    /* The menu's answer doesn't carry on */
    test_transport_respond_all(t.tt, SLSI_REQ_AIMS_HIDDEN_MENU, 0);
    g_assert_cmpuint(test_count(&t, SLSI_REQ_AIMS_HIDDEN_MENU), == ,1);
    test_cleanup(&t);
}

static
void
test_call_lost(
    void)
{
    Test t;
    gsize len;
    const guint8* d;

    test_start_registered(&t);
    binder_ext_ims_set_data_call(t.ims, NULL);
    g_assert_cmpuint(test_count(&t, SLSI_REQ_AIMS_DEL_PDN_INFO), == ,1);
    d = test_payload(&t, SLSI_REQ_AIMS_DEL_PDN_INFO, &len);
    g_assert_cmpuint(d[2], == ,1); /* by the network */
    g_assert_cmpint(test_state(&t), == ,BINDER_EXT_IMS_STATE_NOT_REGISTERED);
    /* Still VoPS: the plugin sets it up again */
    g_assert(test_wanted(&t));
    test_cleanup(&t);
}

static
void
test_pcscf_changed(
    void)
{
    Test t;
    gsize len;
    const guint8* d;

    test_start_registered(&t);
    test_transport_clear(t.tt);
    test_set_call(&t, test_addr, test_pcscf2);
    g_assert_cmpuint(test_count(&t, SLSI_REQ_AIMS_ADD_PDN_INFO), == ,1);
    g_assert_cmpuint(test_count(&t, SLSI_REQ_AIMS_DEL_PDN_INFO), == ,0);
    d = test_payload(&t, SLSI_REQ_AIMS_ADD_PDN_INFO, &len);
    g_assert_cmpuint(d[24], == ,1);    /* regStyle */
    g_assert_cmpuint(d[31], == ,2);    /* initType */
    g_assert_cmpuint(d[39], == ,1);    /* one IPv4 P-CSCF */
    g_assert_cmpuint(d[43], == ,2);    /* 10.1.1.2 */
    /* The same again changes nothing */
    test_set_call(&t, test_addr, test_pcscf2);
    g_assert_cmpuint(test_count(&t, SLSI_REQ_AIMS_ADD_PDN_INFO), == ,1);
    test_cleanup(&t);
}

static
void
test_pcscf_changed_sending(
    void)
{
    Test t;
    gsize len;
    const guint8* d;

    /* New P-CSCF while the first menu is under way */
    test_start(&t);
    test_set_call(&t, test_addr, test_pcscf);
    test_set_call(&t, test_addr, test_pcscf2);
    g_assert_cmpuint(test_count(&t, SLSI_REQ_AIMS_HIDDEN_MENU), == ,2);
    test_transport_respond_all(t.tt, SLSI_REQ_AIMS_HIDDEN_MENU, 0);
    test_respond(&t, SLSI_REQ_AIMS_HIDDEN_MENU, 0);
    g_assert_cmpuint(test_count(&t, SLSI_REQ_AIMS_ADD_PDN_INFO), == ,1);
    d = test_payload(&t, SLSI_REQ_AIMS_ADD_PDN_INFO, &len);
    g_assert_cmpuint(d[31], == ,0);    /* initial */
    g_assert_cmpuint(d[39], == ,1);    /* one IPv4 P-CSCF */
    g_assert_cmpuint(d[43], == ,2);    /* 10.1.1.2 */
    test_cleanup(&t);
}

static
void
test_address_changed(
    void)
{
    Test t;
    gsize len;
    const guint8* d;

    test_start_registered(&t);
    test_transport_clear(t.tt);
    test_set_call(&t, test_addr2, test_pcscf);
    g_assert_cmpuint(test_count(&t, SLSI_REQ_AIMS_DEL_PDN_INFO), == ,1);
    g_assert_cmpuint(test_count(&t, SLSI_REQ_AIMS_HIDDEN_MENU), == ,0);
    g_assert_cmpuint(test_count(&t, SLSI_REQ_AIMS_ADD_PDN_INFO), == ,1);
    d = test_payload(&t, SLSI_REQ_AIMS_ADD_PDN_INFO, &len);
    g_assert_cmpuint(d[5], == ,41);
    g_assert_cmpint(test_state(&t), == ,BINDER_EXT_IMS_STATE_REGISTERING);
    test_cleanup(&t);
}

static
void
test_radio_reset(
    void)
{
    Test t;

    test_start_registered(&t);
    test_transport_clear(t.tt);
    test_radio_state(&t, 1);
    g_assert_cmpint(test_state(&t), == ,BINDER_EXT_IMS_STATE_NOT_REGISTERED);
    g_assert(!test_wanted(&t));
    g_assert_cmpuint(t.tt->frames->len, == ,0);
    test_radio_state(&t, 1);
    test_radio_state(&t, 10);
    g_assert_cmpuint(test_count(&t, SLSI_REQ_AIMS_STACK_STOP_REQ), == ,1);
    g_assert_cmpuint(test_count(&t, SLSI_REQ_AIMS_XCAPM_STOP_REQ), == ,1);
    test_respond(&t, SLSI_REQ_AIMS_STACK_STOP_REQ, 0);
    test_respond(&t, SLSI_REQ_AIMS_XCAPM_STOP_REQ, 0);
    test_respond(&t, SLSI_REQ_AIMS_STACK_START_REQ, 0);
    test_respond_data(&t, SLSI_REQ_GET_IMS_SUPPORT_SERVICE, support_lte,
        sizeof(support_lte));
    /* The call is still there; the modem has forgotten it */
    g_assert(test_wanted(&t));
    g_assert_cmpuint(test_count(&t, SLSI_REQ_AIMS_HIDDEN_MENU), == ,1);
    g_assert_cmpint(test_state(&t), == ,BINDER_EXT_IMS_STATE_REGISTERING);
    test_cleanup(&t);
}

static
void
test_rild_restart(
    void)
{
    Test t;

    test_start_pdn(&t);
    test_transport_set_connected(t.tt, FALSE);
    g_assert_cmpint(test_state(&t), == ,BINDER_EXT_IMS_STATE_NOT_REGISTERED);
    g_assert(!test_wanted(&t));
    test_transport_clear(t.tt);
    test_transport_set_connected(t.tt, TRUE);
    g_assert_cmpuint(test_count(&t, SLSI_REQ_AIMS_STACK_STOP_REQ), == ,1);
    test_cleanup(&t);
}

static
void
test_disconnect_pending(
    void)
{
    Test t;

    /* rild goes while the menu is under way: no back-off after it */
    test_start(&t);
    test_set_call(&t, test_addr, test_pcscf);
    test_transport_set_connected(t.tt, FALSE);
    test_transport_set_connected(t.tt, TRUE);
    test_respond(&t, SLSI_REQ_AIMS_STACK_STOP_REQ, 0);
    test_respond(&t, SLSI_REQ_AIMS_XCAPM_STOP_REQ, 0);
    test_respond(&t, SLSI_REQ_AIMS_STACK_START_REQ, 0);
    test_respond_data(&t, SLSI_REQ_GET_IMS_SUPPORT_SERVICE, support_lte,
        sizeof(support_lte));
    g_assert(test_wanted(&t));
    test_cleanup(&t);
}

static
void
test_sim_removed(
    void)
{
    Test t;
    gsize len;
    const guint8* d;

    test_start_registered(&t);
    test_transport_clear(t.tt);
    slsi_ims_set_sim_ready(t.ims, FALSE);
    g_assert_cmpint(test_state(&t), == ,BINDER_EXT_IMS_STATE_NOT_REGISTERED);
    g_assert(!test_wanted(&t));
    g_assert_cmpuint(test_count(&t, SLSI_REQ_AIMS_STACK_STOP_REQ), == ,1);
    g_assert_cmpuint(test_count(&t, SLSI_REQ_AIMS_XCAPM_STOP_REQ), == ,0);
    d = test_payload(&t, SLSI_REQ_AIMS_STACK_STOP_REQ, &len);
    g_assert_cmpuint(d[0], == ,0);
    test_respond(&t, SLSI_REQ_AIMS_STACK_STOP_REQ, 0);
    /* And back */
    slsi_ims_set_sim_ready(t.ims, TRUE);
    g_assert_cmpuint(test_count(&t, SLSI_REQ_AIMS_STACK_START_REQ), == ,1);
    test_cleanup(&t);
}

static
void
test_start_failed(
    void)
{
    Test t;

    test_init(&t);
    test_respond(&t, SLSI_REQ_AIMS_STACK_STOP_REQ, 2);
    test_respond(&t, SLSI_REQ_AIMS_XCAPM_STOP_REQ, 2);
    slsi_ims_set_sim_ready(t.ims, TRUE);
    test_respond(&t, SLSI_REQ_AIMS_STACK_START_REQ, 2);
    test_set_registration(&t, TRUE);
    g_assert(!test_wanted(&t));
    /* No new start until the retry */
    slsi_ims_set_sim_ready(t.ims, FALSE);
    slsi_ims_set_sim_ready(t.ims, TRUE);
    g_assert_cmpuint(test_count(&t, SLSI_REQ_AIMS_STACK_START_REQ), == ,1);
    test_cleanup(&t);
}

static
void
test_not_connected(
    void)
{
    Test t;

    memset(&t, 0, sizeof(t));
    t.tt = test_transport_new();
    t.tt->connected = FALSE;
    t.ext = slsi_radio_ext_new(&t.tt->t);
    t.ims = slsi_ims_new(t.ext, 1, NULL, NULL);
    slsi_ims_set_sim_ready(t.ims, TRUE);
    g_assert_cmpuint(t.tt->frames->len, == ,0);
    test_transport_set_connected(t.tt, TRUE);
    g_assert_cmpuint(test_count(&t, SLSI_REQ_AIMS_STACK_STOP_REQ), == ,1);
    g_assert_cmpint(test_frame(t.tt, 0)->slot, == ,1);
    binder_ext_ims_unref(t.ims);
    slsi_radio_ext_unref(t.ext);
}

typedef struct test_result {
    int calls;
    int destroyed;
    BINDER_EXT_IMS_RESULT result;
} TestResult;

static
void
test_result_cb(
    BinderExtIms* ims,
    BINDER_EXT_IMS_RESULT result,
    void* user_data)
{
    TestResult* r = user_data;

    r->calls++;
    r->result = result;
}

static
void
test_result_destroy(
    void* user_data)
{
    ((TestResult*)user_data)->destroyed++;
}

static
gboolean
test_results_done(
    Test* t)
{
    return !g_main_context_pending(NULL);
}

static
void
test_results(
    void)
{
    Test t;
    TestResult r1, r2, r3;
    guint id1, id2, id3;

    memset(&r1, 0, sizeof(r1));
    memset(&r2, 0, sizeof(r2));
    memset(&r3, 0, sizeof(r3));
    test_init(&t);
    id1 = binder_ext_ims_set_registration(t.ims,
        BINDER_EXT_IMS_REGISTRATION_ON, test_result_cb, test_result_destroy,
        &r1);
    id2 = binder_ext_ims_set_registration(t.ims,
        BINDER_EXT_IMS_REGISTRATION_ON, test_result_cb, test_result_destroy,
        &r2);
    g_assert(id1);
    g_assert(id2);
    g_assert_cmpuint(id1, != ,id2);
    binder_ext_ims_cancel(t.ims, id2);
    g_assert_cmpint(r2.destroyed, == ,1);
    binder_ext_ims_cancel(t.ims, id2);  /* Not there anymore */
    test_run_until(test_results_done, &t);
    g_assert_cmpint(r1.calls, == ,1);
    g_assert_cmpint(r1.result, == ,BINDER_EXT_IMS_RESULT_OK);
    g_assert_cmpint(r1.destroyed, == ,1);
    g_assert_cmpint(r2.calls, == ,0);

    /* Pending when it's freed: destroyed, not called */
    id3 = binder_ext_ims_set_registration(t.ims,
        BINDER_EXT_IMS_REGISTRATION_OFF, test_result_cb, test_result_destroy,
        &r3);
    g_assert(id3);
    test_cleanup(&t);
    g_assert_cmpint(r3.calls, == ,0);
    g_assert_cmpint(r3.destroyed, == ,1);
}

static
void
test_unref_pending(
    void)
{
    Test t;

    /* Freed with requests and timers pending */
    test_start(&t);
    test_set_call(&t, test_addr, NULL);
    test_cleanup(&t);
    g_assert(!g_main_context_pending(NULL) ||
        g_main_context_iteration(NULL, FALSE) || TRUE);
}

#define TEST_(name) "/ims/" name

int
main(
    int argc,
    char* argv[])
{
    g_test_init(&argc, &argv, NULL);
    g_test_add_func(TEST_("basic"), test_basic);
    g_test_add_func(TEST_("wifi_parse"), test_wifi_parse);
    g_test_add_func(TEST_("wifi_register"), test_wifi_register);
    g_test_add_func(TEST_("wifi_protocol2"), test_wifi_protocol2);
    g_test_add_func(TEST_("wifi_hold"), test_wifi_hold);
    g_test_add_func(TEST_("wifi_changed"), test_wifi_changed);
    g_test_add_func(TEST_("wifi_deregister"), test_wifi_deregister);
    g_test_add_func(TEST_("wifi_no_pcscf"), test_wifi_no_pcscf);
    g_test_add_func(TEST_("wifi_stale_hold"), test_wifi_stale_hold);
    g_test_add_func(TEST_("throttled"), test_throttled);
    g_test_add_func(TEST_("modems_other"), test_modems_other);
    g_test_add_func(TEST_("modems_no_file"), test_modems_no_file);
    g_test_add_func(TEST_("modems_no_handover"), test_modems_no_handover);
    g_test_add_func(TEST_("modems_two"), test_modems_two);
    g_test_add_func(TEST_("ho_to_wifi"), test_ho_to_wifi);
    g_test_add_func(TEST_("ho_to_wifi_new_address"),
        test_ho_to_wifi_new_address);
    g_test_add_func(TEST_("ho_to_wifi_failed"), test_ho_to_wifi_failed);
    g_test_add_func(TEST_("ho_to_wifi_no_vops"), test_ho_to_wifi_no_vops);
    g_test_add_func(TEST_("ho_to_wifi_peer_call"), test_ho_to_wifi_peer_call);
    g_test_add_func(TEST_("ho_to_wifi_peer_wait"), test_ho_to_wifi_peer_wait);
    g_test_add_func(TEST_("ho_to_wifi_own_call"), test_ho_to_wifi_own_call);
    g_test_add_func(TEST_("ho_peer_wait_unref"), test_ho_peer_wait_unref);
    g_test_add_func(TEST_("ho_to_wifi_other_rild"), test_ho_to_wifi_other_rild);
    g_test_add_func(TEST_("ho_peer_call_unref"), test_ho_peer_call_unref);
    g_test_add_func(TEST_("ho_to_wifi_reg_ended"), test_ho_to_wifi_reg_ended);
    g_test_add_func(TEST_("ho_to_wifi_off"), test_ho_to_wifi_off);
    g_test_add_func(TEST_("ho_to_wifi_lost_both"),
        test_ho_to_wifi_lost_both);
    g_test_add_func(TEST_("ho_to_lte"), test_ho_to_lte);
    g_test_add_func(TEST_("ho_to_lte_in_call"), test_ho_to_lte_in_call);
    g_test_add_func(TEST_("ho_to_lte_new_address"),
        test_ho_to_lte_new_address);
    g_test_add_func(TEST_("ho_to_lte_failed"), test_ho_to_lte_failed);
    g_test_add_func(TEST_("ho_to_lte_wifi_lost"), test_ho_to_lte_wifi_lost);
    g_test_add_func(TEST_("not_ready"), test_not_ready);
    g_test_add_func(TEST_("no_pcscf"), test_no_pcscf);
    g_test_add_func(TEST_("pcscf_later"), test_pcscf_later);
    g_test_add_func(TEST_("ipv6"), test_ipv6);
    g_test_add_func(TEST_("disconnect_add_pdn"), test_disconnect_add_pdn);
    g_test_add_func(TEST_("disconnect_menu"), test_disconnect_menu);
    g_test_add_func(TEST_("rejected"), test_rejected);
    g_test_add_func(TEST_("support_retry"), test_support_retry);
    g_test_add_func(TEST_("support_retry_ind"), test_support_retry_ind);
    g_test_add_func(TEST_("retrying"), test_retrying);
    g_test_add_func(TEST_("add_pdn_failed"), test_add_pdn_failed);
    g_test_add_func(TEST_("deregister"), test_deregister);
    g_test_add_func(TEST_("deregister_timeout"), test_deregister_timeout);
    g_test_add_func(TEST_("deregister_on_again"), test_deregister_on_again);
    g_test_add_func(TEST_("off_before_pdn"), test_off_before_pdn);
    g_test_add_func(TEST_("call_lost"), test_call_lost);
    g_test_add_func(TEST_("pcscf_changed"), test_pcscf_changed);
    g_test_add_func(TEST_("pcscf_changed_sending"),
        test_pcscf_changed_sending);
    g_test_add_func(TEST_("address_changed"), test_address_changed);
    g_test_add_func(TEST_("radio_reset"), test_radio_reset);
    g_test_add_func(TEST_("rild_restart"), test_rild_restart);
    g_test_add_func(TEST_("disconnect_pending"), test_disconnect_pending);
    g_test_add_func(TEST_("sim_removed"), test_sim_removed);
    g_test_add_func(TEST_("start_failed"), test_start_failed);
    g_test_add_func(TEST_("not_connected"), test_not_connected);
    g_test_add_func(TEST_("results"), test_results);
    g_test_add_func(TEST_("unref_pending"), test_unref_pending);
    g_test_add_func(TEST_("protocol2"), test_protocol2);
    return g_test_run();
}
