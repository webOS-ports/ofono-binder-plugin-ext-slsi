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

#include <string.h>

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
void
test_run_until(
    gboolean (*done)(Test* t),
    Test* t)
{
    const gint64 end = g_get_monotonic_time() + 5 * G_USEC_PER_SEC;

    while (!done(t)) {
        g_assert_cmpint(g_get_monotonic_time(), < ,end);
        g_main_context_iteration(NULL, TRUE);
    }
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
    g_test_add_func(TEST_("not_ready"), test_not_ready);
    g_test_add_func(TEST_("no_pcscf"), test_no_pcscf);
    g_test_add_func(TEST_("pcscf_later"), test_pcscf_later);
    g_test_add_func(TEST_("ipv6"), test_ipv6);
    g_test_add_func(TEST_("disconnect_add_pdn"), test_disconnect_add_pdn);
    g_test_add_func(TEST_("disconnect_menu"), test_disconnect_menu);
    g_test_add_func(TEST_("rejected"), test_rejected);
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
