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
#include "slsi_sms_msg.h"
#include "slsi_ids.h"
#include "fake_transport.h"
#include "fake_prop.h"

#include <string.h>

static const guint8 test_tpdu[] = {
    0x21, 0x00, 0x0b, 0x91, 0x13, 0x56, 0x13, 0x13, 0x13, 0xf3,
    0x00, 0x00, 0x02, 0xc8, 0x34   /* SMS-SUBMIT with SRR, "hi" */
};

/*==========================================================================*
 * Messages
 *==========================================================================*/

static
void
test_msg_send(
    void)
{
    static const guint8 sca[] = { 0x07, 0x91, 0x13, 0x56, 0x13, 0x13, 0x13,
        0xf3 };
    static const guint8 bad_sca[] = { 0x09, 0x91, 0x13 };
    static const guint8 short_sca[] = { 0x03, 0x91, 0x13 };
    guint8 big[300];
    GBytes* b;
    GBytes* b2;
    gsize len, len2;
    const guint8* d;
    const guint8* d2;

    /* No SC address: a bare type of number, as Shannon's service */
    b = slsi_sms_msg_send(SLSI_PROTOCOL_1, NULL, 0, test_tpdu, sizeof(test_tpdu));
    d = g_bytes_get_data(b, &len);
    g_assert_cmpuint(len, == ,259);
    g_assert_cmpuint(d[0], == ,1);
    g_assert_cmpuint(d[1], == ,0x81);
    g_assert_cmpuint(d[2], == ,0);
    g_assert_cmpuint(d[13], == ,sizeof(test_tpdu));
    g_assert(!memcmp(d + 14, test_tpdu, sizeof(test_tpdu)));
    g_assert_cmpuint(d[14 + sizeof(test_tpdu)], == ,0);
    g_assert_cmpuint(d[258], == ,0);
    g_bytes_unref(b);

    /* One without its length octet */
    b = slsi_sms_msg_send(SLSI_PROTOCOL_1, sca, sizeof(sca), test_tpdu, sizeof(test_tpdu));
    d = g_bytes_get_data(b, &len);
    g_assert_cmpuint(len, == ,259);
    g_assert_cmpuint(d[0], == ,7);
    g_assert(!memcmp(d + 1, sca + 1, 7));
    g_assert_cmpuint(d[8], == ,0);
    g_bytes_unref(b);

    /* Longer than it is */
    b = slsi_sms_msg_send(SLSI_PROTOCOL_1, bad_sca, sizeof(bad_sca), test_tpdu,
        sizeof(test_tpdu));
    d = g_bytes_get_data(b, &len);
    g_assert_cmpuint(d[0], == ,1);
    g_assert_cmpuint(d[1], == ,0x81);
    g_bytes_unref(b);

    b = slsi_sms_msg_send(SLSI_PROTOCOL_1, short_sca, sizeof(short_sca), test_tpdu,
        sizeof(test_tpdu));
    d = g_bytes_get_data(b, &len);
    g_assert_cmpuint(d[0], == ,1);
    g_assert_cmpuint(d[1], == ,0x81);
    g_bytes_unref(b);

    /* Too long a TPDU is cut */
    memset(big, 0x55, sizeof(big));
    b = slsi_sms_msg_send(SLSI_PROTOCOL_1, NULL, 0, big, sizeof(big));
    d = g_bytes_get_data(b, &len);
    g_assert_cmpuint(len, == ,259);
    g_assert_cmpuint(d[13], == ,244);
    g_assert_cmpuint(d[257], == ,0x55);
    g_assert_cmpuint(d[258], == ,0);
    g_bytes_unref(b);
    /* Protocol 2: geolocation support (none) at the end */
    b = slsi_sms_msg_send(SLSI_PROTOCOL_1, sca, sizeof(sca), test_tpdu,
        sizeof(test_tpdu));
    b2 = slsi_sms_msg_send(SLSI_PROTOCOL_2, sca, sizeof(sca), test_tpdu,
        sizeof(test_tpdu));
    d = g_bytes_get_data(b, &len);
    d2 = g_bytes_get_data(b2, &len2);
    g_assert_cmpuint(len2, == ,260);
    g_assert(!memcmp(d, d2, len));
    g_assert_cmpuint(d2[259], == ,0);
    g_bytes_unref(b);
    g_bytes_unref(b2);
}

/* T-Mobile US's SC address: its BCD holds a 0x00 octet */
static const guint8 test_tmo_sca[] = { 0x07, 0x91, 0x21, 0x60, 0x13, 0x03,
    0x00, 0xf4 };

static
void
test_sca_check(
    const char* number,
    const guint8* expect,
    gsize expect_len)
{
    guint8 out[SLSI_SMS_SCA_MAX + 1];
    gsize i;

    memset(out, 0x55, sizeof(out));
    g_assert_cmpuint(slsi_sms_sca_from_number(number, out), == ,expect_len);
    g_assert(!memcmp(out, expect, expect_len));
    for (i = expect_len; i < sizeof(out); i++) {
        g_assert_cmpuint(out[i], == ,0);
    }
}

static
void
test_msg_sca(
    void)
{
    static const guint8 none[] = { 0x01, 0x81 };
    static const guint8 plus[] = { 0x01, 0x91 };
    static const guint8 even[] = { 0x03, 0x81, 0x21, 0x43 };
    static const guint8 odd[] = { 0x03, 0x81, 0x21, 0xf3 };
    static const guint8 star[] = { 0x03, 0x91, 0x13, 0xba };
    static const guint8 two_plus[] = { 0x02, 0x91, 0x21 };
    static const guint8 late_plus[] = { 0x02, 0x81, 0x21 };
    guint8 longest[SLSI_SMS_SCA_MAX + 1];

    test_sca_check("+12063130004", test_tmo_sca, sizeof(test_tmo_sca));
    /* Formatting is not part of the network portion */
    test_sca_check("+1 (206) 313-0004", test_tmo_sca, sizeof(test_tmo_sca));
    test_sca_check(NULL, none, sizeof(none));
    test_sca_check("", none, sizeof(none));
    test_sca_check("+", plus, sizeof(plus));
    test_sca_check("1234", even, sizeof(even));
    test_sca_check("123", odd, sizeof(odd));
    test_sca_check("+31*#", star, sizeof(star));
    /* A pause or wait ends it */
    test_sca_check("123,456", odd, sizeof(odd));
    test_sca_check("123;456", odd, sizeof(odd));
    /* Only a leading '+' counts */
    test_sca_check("+1+2", two_plus, sizeof(two_plus));
    test_sca_check("1+2", late_plus, sizeof(late_plus));
    /* At most 22 digits after the type of address */
    memset(longest, 0x11, sizeof(longest));
    longest[0] = SLSI_SMS_SCA_MAX;
    longest[1] = 0x81;
    test_sca_check("111111111111111111111111111111", longest,
        sizeof(longest));
}

static
void
test_msg_status(
    void)
{
    g_assert_cmpint(slsi_sms_status(0), == ,SLSI_SMS_SENT);
    g_assert_cmpint(slsi_sms_status(10), == ,SLSI_SMS_ERROR_RETRY);
    g_assert_cmpint(slsi_sms_status(41), == ,SLSI_SMS_ERROR_RETRY);
    g_assert_cmpint(slsi_sms_status(127), == ,SLSI_SMS_ERROR);
    g_assert_cmpint(slsi_sms_status(14), == ,SLSI_SMS_ERROR_FALLBACK);
    g_assert_cmpint(slsi_sms_status(38), == ,SLSI_SMS_ERROR_FALLBACK);
    g_assert_cmpint(slsi_sms_status(332), == ,SLSI_SMS_ERROR_FALLBACK);
    g_assert_cmpint(slsi_sms_status(-1), == ,SLSI_SMS_ERROR_FALLBACK);
}

static
void
test_result_bytes(
    guint8* d,
    guint ref,
    guint error)
{
    memset(d, 0, 253);
    d[0] = ref;
    d[4] = 2;
    d[5] = 0x01;    /* an RP-ACK TPDU, not used */
    d[249] = error & 0xff;
    d[250] = (error >> 8) & 0xff;
}

static
void
test_msg_result(
    void)
{
    guint8 d[253];
    SlsiSmsSendResult r;

    memset(d, 0x77, sizeof(d));
    g_assert(slsi_sms_msg_parse_send_result(d, 0, &r));
    g_assert_cmpuint(r.msg_ref, == ,0);
    g_assert_cmpint(r.error_code, == ,0);
    test_result_bytes(d, 0x2a, 332);
    g_assert(slsi_sms_msg_parse_send_result(d, 3, &r));
    g_assert_cmpint(r.error_code, == ,0);
    g_assert(!slsi_sms_msg_parse_send_result(d, 4, &r));
    g_assert(slsi_sms_msg_parse_send_result(d, sizeof(d), &r));
    g_assert_cmpuint(r.msg_ref, == ,0x2a);
    g_assert_cmpint(r.error_code, == ,332);
    g_assert(!slsi_sms_msg_parse_send_result(d, sizeof(d) - 1, &r));
    /* -1, GENERIC_ERROR */
    memset(d + 249, 0xff, 4);
    g_assert(slsi_sms_msg_parse_send_result(d, sizeof(d), &r));
    g_assert_cmpint(r.error_code, == ,-1);
}

static
void
test_msg_new(
    void)
{
    guint8 d[247];
    SlsiSmsNew sms;

    memset(d, 0, sizeof(d));
    d[0] = 7;
    d[1] = 3;
    d[2] = 0x00;    /* no SC address */
    d[3] = 0x06;
    d[4] = 0x2a;
    g_assert(slsi_sms_msg_parse_new(d, sizeof(d), &sms));
    g_assert_cmpuint(sms.tpid, == ,7);
    g_assert_cmpuint(sms.pdu_len, == ,3);
    g_assert(sms.pdu == d + 2);
    g_assert_cmpint(slsi_sms_report_mr(sms.pdu, sms.pdu_len), == ,0x2a);
    g_assert_cmpint(slsi_sms_report_mr(sms.pdu, 2), == ,-1);
    g_assert_cmpint(slsi_sms_report_mr(sms.pdu, 0), == ,-1);
    g_assert(slsi_sms_msg_parse_new(d, 246, &sms));
    g_assert(slsi_sms_msg_parse_new(d, 5, &sms));
    g_assert(!slsi_sms_msg_parse_new(d, 4, &sms));
    g_assert(!slsi_sms_msg_parse_new(d, 1, &sms));

    /* Claims more than there can be */
    d[1] = 250;
    g_assert(slsi_sms_msg_parse_new(d, sizeof(d), &sms));
    g_assert_cmpuint(sms.pdu_len, == ,244);
    g_assert(!slsi_sms_msg_parse_new(d, 245, &sms));
}

static
void
test_msg_ack(
    void)
{
    static const guint8 ok[] = { 1, 0, 0, 0, 9, 0, 0, 0, 0 };
    static const guint8 fail[] = { 0, 0, 0, 0, 9, 0xd3, 0, 0, 0 };
    GBytes* b;
    gsize len;
    const guint8* d;

    b = slsi_sms_msg_ack(TRUE, 9, 0xd3);
    d = g_bytes_get_data(b, &len);
    g_assert_cmpuint(len, == ,sizeof(ok));
    g_assert(!memcmp(d, ok, len));
    g_bytes_unref(b);
    b = slsi_sms_msg_ack(FALSE, 9, 0xd3);
    d = g_bytes_get_data(b, &len);
    g_assert_cmpuint(len, == ,sizeof(fail));
    g_assert(!memcmp(d, fail, len));
    g_bytes_unref(b);
}

/*==========================================================================*
 * The extension
 *==========================================================================*/

typedef struct test {
    TestTransport* tt;
    SlsiRadioExt* ext;
    BinderExtSms* sms;
    int completed;
    int destroyed;
    BINDER_EXT_SMS_SEND_RESULT result;
    guint msg_ref;
    gboolean unref_in_complete;
    int incoming;
    int reports;
    guint8 pdu[256];
    guint pdu_len;
    guint report_mr;
} Test;

static
void
test_init(
    Test* t)
{
    memset(t, 0, sizeof(*t));
    t->tt = test_transport_new();
    t->ext = slsi_radio_ext_new(&t->tt->t);
    t->sms = slsi_ims_sms_new(t->ext, 0, "test");
}

static
void
test_cleanup(
    Test* t)
{
    binder_ext_sms_unref(t->sms);
    slsi_radio_ext_unref(t->ext);
}

static
void
test_complete(
    BinderExtSms* sms,
    BINDER_EXT_SMS_SEND_RESULT result,
    guint msg_ref,
    void* user_data)
{
    Test* t = user_data;

    t->completed++;
    t->result = result;
    t->msg_ref = msg_ref;
    if (t->unref_in_complete) {
        binder_ext_sms_unref(t->sms);
        t->sms = NULL;
    }
}

static
void
test_destroy(
    void* user_data)
{
    ((Test*)user_data)->destroyed++;
}

static
guint
test_send(
    Test* t,
    const char* smsc,
    BINDER_EXT_SMS_SEND_FLAGS flags)
{
    return binder_ext_sms_send(t->sms, smsc, test_tpdu, sizeof(test_tpdu),
        0, flags, test_complete, test_destroy, t);
}

static
void
test_answer(
    Test* t,
    int msg_id,
    guint ref,
    guint error)
{
    guint8 d[253];
    const TestFrame* f = test_transport_find(t->tt, msg_id);

    g_assert(f);
    test_result_bytes(d, ref, error);
    test_transport_respond(t->tt, f, 0, d, sizeof(d));
}

static
void
test_sent(
    void)
{
    Test t;
    const TestFrame* f;
    guint id;

    test_init(&t);
    g_assert_cmpint(binder_ext_sms_get_interface_flags(t.sms), == ,
        BINDER_EXT_SMS_INTERFACE_FLAG_IMS_SUPPORT |
        BINDER_EXT_SMS_INTERFACE_FLAG_IMS_REQUIRED);
    id = test_send(&t, NULL, BINDER_EXT_SMS_SEND_NO_FLAGS);
    g_assert(id);
    f = test_transport_find(t.tt, SLSI_REQ_AIMS_SEND_SMS);
    g_assert(f);
    g_assert_cmpuint(g_bytes_get_size(f->data), == ,259);
    test_answer(&t, SLSI_REQ_AIMS_SEND_SMS, 0x2a, 0);
    g_assert_cmpint(t.completed, == ,1);
    g_assert_cmpint(t.result, == ,BINDER_EXT_SMS_SEND_RESULT_OK);
    g_assert_cmpuint(t.msg_ref, == ,0x2a);
    g_assert_cmpint(t.destroyed, == ,1);
    /* It's gone */
    binder_ext_sms_cancel(t.sms, id);
    g_assert_cmpint(t.destroyed, == ,1);
    test_cleanup(&t);

    /* Protocol 2: one byte more */
    test_init(&t);
    slsi_radio_ext_set_protocol(t.ext, SLSI_PROTOCOL_2);
    g_assert(test_send(&t, NULL, BINDER_EXT_SMS_SEND_NO_FLAGS));
    f = test_transport_find(t.tt, SLSI_REQ_AIMS_SEND_SMS);
    g_assert(f);
    g_assert_cmpuint(g_bytes_get_size(f->data), == ,260);
    test_cleanup(&t);
}

/*
 * oFono leaves the SC address to the SIM: the one rild keeps for it goes
 * out, as Shannon's IMS service sends it
 */
static
void
test_sim_smsc(
    void)
{
    /* strlen() of T-Mobile's SC address octets stops at its 0x00 */
    static const char cut[] = { 0x07, (char)0x91, 0x21, 0x60, 0x13, 0x03,
        0x00 };
    static const char given[] = { 0x03, (char)0x91, 0x13, 0x56, 0x00 };
    Test t;
    const TestFrame* f;
    const guint8* d;

    fake_prop_set("vendor.ril.sms.sim0.smsc", "+12063130004");
    fake_prop_set("vendor.ril.sms.sim1.smsc", "+3165");
    test_init(&t);
    g_assert(test_send(&t, NULL, BINDER_EXT_SMS_SEND_NO_FLAGS));
    f = test_transport_find(t.tt, SLSI_REQ_AIMS_SEND_SMS);
    g_assert(f);
    d = g_bytes_get_data(f->data, NULL);
    /* Without the length octet */
    g_assert_cmpuint(d[0], == ,sizeof(test_tmo_sca) - 1);
    g_assert(!memcmp(d + 1, test_tmo_sca + 1, sizeof(test_tmo_sca) - 1));
    g_assert_cmpuint(d[sizeof(test_tmo_sca)], == ,0);
    test_cleanup(&t);

    /* One cut short is no SC address either */
    test_init(&t);
    g_assert(test_send(&t, cut, BINDER_EXT_SMS_SEND_NO_FLAGS));
    f = test_transport_find(t.tt, SLSI_REQ_AIMS_SEND_SMS);
    d = g_bytes_get_data(f->data, NULL);
    g_assert_cmpuint(d[0], == ,sizeof(test_tmo_sca) - 1);
    g_assert(!memcmp(d + 1, test_tmo_sca + 1, sizeof(test_tmo_sca) - 1));
    test_cleanup(&t);

    /* One that oFono gives wins */
    test_init(&t);
    g_assert(test_send(&t, given, BINDER_EXT_SMS_SEND_NO_FLAGS));
    f = test_transport_find(t.tt, SLSI_REQ_AIMS_SEND_SMS);
    d = g_bytes_get_data(f->data, NULL);
    g_assert_cmpuint(d[0], == ,3);
    g_assert_cmpuint(d[1], == ,0x91);
    g_assert_cmpuint(d[2], == ,0x13);
    g_assert_cmpuint(d[3], == ,0x56);
    test_cleanup(&t);

    /* The slot's own property */
    test_init(&t);
    binder_ext_sms_unref(t.sms);
    t.sms = slsi_ims_sms_new(t.ext, 1, "test");
    g_assert(test_send(&t, NULL, BINDER_EXT_SMS_SEND_NO_FLAGS));
    f = test_transport_find(t.tt, SLSI_REQ_AIMS_SEND_SMS);
    d = g_bytes_get_data(f->data, NULL);
    g_assert_cmpuint(d[0], == ,3);
    g_assert_cmpuint(d[1], == ,0x91);
    g_assert_cmpuint(d[2], == ,0x13);
    g_assert_cmpuint(d[3], == ,0x56);
    g_assert_cmpuint(d[4], == ,0);
    test_cleanup(&t);

    /* None set: a bare type of number, as before */
    fake_prop_clear();
    test_init(&t);
    g_assert(test_send(&t, NULL, BINDER_EXT_SMS_SEND_NO_FLAGS));
    f = test_transport_find(t.tt, SLSI_REQ_AIMS_SEND_SMS);
    d = g_bytes_get_data(f->data, NULL);
    g_assert_cmpuint(d[0], == ,1);
    g_assert_cmpuint(d[1], == ,0x81);
    g_assert_cmpuint(d[2], == ,0);
    test_cleanup(&t);
}

static
void
test_expect_more(
    void)
{
    Test t;
    const TestFrame* f;
    const guint8* d;

    /* The plugin's SC address: the PDU's octets, as a string */
    test_init(&t);
    g_assert(test_send(&t, "\x02\x91\x21", BINDER_EXT_SMS_SEND_EXPECT_MORE));
    g_assert_cmpuint(test_transport_count(t.tt, SLSI_REQ_AIMS_SEND_SMS),
        == ,0);
    f = test_transport_find(t.tt, SLSI_REQ_AIMS_SEND_EXPECT_MORE);
    g_assert(f);
    d = g_bytes_get_data(f->data, NULL);
    g_assert_cmpuint(d[0], == ,2);
    g_assert_cmpuint(d[1], == ,0x91);
    g_assert_cmpuint(d[2], == ,0x21);
    test_cleanup(&t);
    g_assert_cmpint(t.completed, == ,0);
    g_assert_cmpint(t.destroyed, == ,1);
}

static
void
test_errors(
    void)
{
    static const struct {
        guint error;
        BINDER_EXT_SMS_SEND_RESULT result;
    } cases[] = {
        { 41, BINDER_EXT_SMS_SEND_RESULT_RETRY },
        { 10, BINDER_EXT_SMS_SEND_RESULT_RETRY },
        { 38, BINDER_EXT_SMS_SEND_RESULT_RETRY },
        { 332, BINDER_EXT_SMS_SEND_RESULT_RETRY },
        { 127, BINDER_EXT_SMS_SEND_RESULT_ERROR }
    };
    guint i;

    for (i = 0; i < G_N_ELEMENTS(cases); i++) {
        Test t;

        test_init(&t);
        g_assert(test_send(&t, NULL, BINDER_EXT_SMS_SEND_NO_FLAGS));
        test_answer(&t, SLSI_REQ_AIMS_SEND_SMS, 1, cases[i].error);
        g_assert_cmpint(t.completed, == ,1);
        g_assert_cmpint(t.result, == ,cases[i].result);
        test_cleanup(&t);
    }
}

static
void
test_status_errors(
    void)
{
    static const guint8 short_answer[] = { 1, 0, 0, 0, 0, 0 };
    Test t;

    /* rild's status takes the error code's place */
    test_init(&t);
    g_assert(test_send(&t, NULL, BINDER_EXT_SMS_SEND_NO_FLAGS));
    test_transport_respond_all(t.tt, SLSI_REQ_AIMS_SEND_SMS, 127);
    g_assert_cmpint(t.result, == ,BINDER_EXT_SMS_SEND_RESULT_ERROR);
    test_cleanup(&t);

    test_init(&t);
    g_assert(test_send(&t, NULL, BINDER_EXT_SMS_SEND_NO_FLAGS));
    test_transport_respond_all(t.tt, SLSI_REQ_AIMS_SEND_SMS, 2);
    g_assert_cmpint(t.result, == ,BINDER_EXT_SMS_SEND_RESULT_RETRY);
    test_cleanup(&t);

    /* An answer that can't be read: it may have gone */
    test_init(&t);
    g_assert(test_send(&t, NULL, BINDER_EXT_SMS_SEND_NO_FLAGS));
    test_transport_respond(t.tt, test_transport_find(t.tt,
        SLSI_REQ_AIMS_SEND_SMS), 0, short_answer, sizeof(short_answer));
    g_assert_cmpint(t.result, == ,BINDER_EXT_SMS_SEND_RESULT_ERROR_NO_RETRY);
    test_cleanup(&t);

    /* rild goes: it didn't */
    test_init(&t);
    g_assert(test_send(&t, NULL, BINDER_EXT_SMS_SEND_NO_FLAGS));
    test_transport_set_connected(t.tt, FALSE);
    g_assert_cmpint(t.result, == ,BINDER_EXT_SMS_SEND_RESULT_RETRY);
    g_assert_cmpint(t.destroyed, == ,1);
    test_cleanup(&t);
}

static
gboolean
test_timeout_done(
    gpointer user_data)
{
    return ((Test*)user_data)->completed > 0;
}

static
void
test_timeout(
    void)
{
    Test t;
    const gint64 end = g_get_monotonic_time() + 5 * G_USEC_PER_SEC;

    test_init(&t);
    slsi_radio_ext_set_timeout(t.ext, 10);
    g_assert(test_send(&t, NULL, BINDER_EXT_SMS_SEND_NO_FLAGS));
    while (!test_timeout_done(&t)) {
        g_assert_cmpint(g_get_monotonic_time(), < ,end);
        g_main_context_iteration(NULL, TRUE);
    }
    g_assert_cmpint(t.result, == ,
        BINDER_EXT_SMS_SEND_RESULT_ERROR_NETWORK_TIMEOUT);
    g_assert_cmpint(t.destroyed, == ,1);
    test_cleanup(&t);
}

static
void
test_not_sent(
    void)
{
    Test t;
    guint8 big[245];

    test_init(&t);
    memset(big, 0, sizeof(big));
    g_assert(!binder_ext_sms_send(t.sms, NULL, big, sizeof(big), 0, 0,
        test_complete, test_destroy, &t));
    g_assert(!binder_ext_sms_send(t.sms, NULL, big, 0, 0, 0,
        test_complete, test_destroy, &t));
    t.tt->fail_send = TRUE;
    g_assert(!test_send(&t, NULL, BINDER_EXT_SMS_SEND_NO_FLAGS));
    /* The plugin cleans up itself when it gets 0 */
    g_assert_cmpint(t.destroyed, == ,0);
    g_assert_cmpint(t.completed, == ,0);
    test_cleanup(&t);
}

static
void
test_cancel(
    void)
{
    Test t;
    guint id;

    test_init(&t);
    id = test_send(&t, NULL, BINDER_EXT_SMS_SEND_NO_FLAGS);
    binder_ext_sms_cancel(t.sms, id + 1);
    g_assert_cmpint(t.destroyed, == ,0);
    binder_ext_sms_cancel(t.sms, id);
    g_assert_cmpint(t.destroyed, == ,1);
    test_answer(&t, SLSI_REQ_AIMS_SEND_SMS, 1, 0);
    g_assert_cmpint(t.completed, == ,0);
    test_cleanup(&t);
}

static
void
test_unref_in_complete(
    void)
{
    Test t;

    test_init(&t);
    g_assert(test_send(&t, NULL, BINDER_EXT_SMS_SEND_NO_FLAGS));
    g_assert(test_send(&t, NULL, BINDER_EXT_SMS_SEND_NO_FLAGS));
    t.unref_in_complete = TRUE;
    /* The first answer frees it; the second send is cancelled */
    test_transport_respond(t.tt, test_frame(t.tt, 0), 0, NULL, 0);
    g_assert_cmpint(t.completed, == ,1);
    g_assert_cmpint(t.destroyed, == ,2);
    g_assert(!t.sms);
    test_transport_respond(t.tt, test_frame(t.tt, 1), 0, NULL, 0);
    g_assert_cmpint(t.completed, == ,1);
    slsi_radio_ext_unref(t.ext);
}

static
void
test_incoming_cb(
    BinderExtSms* sms,
    const void* pdu,
    guint len,
    void* user_data)
{
    Test* t = user_data;

    t->incoming++;
    g_assert_cmpuint(len, <= ,sizeof(t->pdu));
    memcpy(t->pdu, pdu, len);
    t->pdu_len = len;
}

static
void
test_report_cb(
    BinderExtSms* sms,
    const void* pdu,
    guint len,
    guint msg_ref,
    void* user_data)
{
    Test* t = user_data;

    t->reports++;
    t->report_mr = msg_ref;
}

static
void
test_indicate(
    Test* t,
    int slot,
    int msg_id,
    guint tpid,
    const guint8* pdu,
    guint len)
{
    guint8 d[247];

    memset(d, 0, sizeof(d));
    d[0] = tpid;
    d[1] = len;
    memcpy(d + 2, pdu, len);
    test_transport_indicate(t->tt, slot, msg_id, d, sizeof(d));
}

static
void
test_ack_payload(
    Test* t,
    guint result,
    guint tpid,
    guint cause)
{
    const TestFrame* f = test_transport_find(t->tt, SLSI_REQ_AIMS_SEND_SMS_ACK);
    const guint8* d;
    gsize len;

    g_assert(f);
    d = g_bytes_get_data(f->data, &len);
    g_assert_cmpuint(len, == ,9);
    g_assert_cmpuint(d[0], == ,result);
    g_assert_cmpuint(d[4], == ,tpid);
    g_assert_cmpuint(d[5], == ,cause);
}

static
void
test_incoming(
    void)
{
    static const guint8 deliver[] = {
        0x00, 0x04, 0x0b, 0x91, 0x13, 0x56, 0x13, 0x13, 0x13, 0xf3, 0x00,
        0x00, 0x62, 0x21, 0x40, 0x71, 0x01, 0x22, 0x80, 0x02, 0xc8, 0x34
    };
    Test t;
    gulong id;

    test_init(&t);
    /* Nobody listens: refused, the network sends it again later */
    test_indicate(&t, 0, SLSI_IND_AIMS_NEW_SMS, 5, deliver, sizeof(deliver));
    test_ack_payload(&t, 0, 5, 0xff);
    test_transport_clear(t.tt);

    id = binder_ext_sms_add_incoming_handler(t.sms, test_incoming_cb, &t);
    g_assert(id);
    test_indicate(&t, 1, SLSI_IND_AIMS_NEW_SMS, 6, deliver, sizeof(deliver));
    g_assert_cmpint(t.incoming, == ,0);
    test_indicate(&t, 0, SLSI_IND_AIMS_NEW_SMS, 6, deliver, sizeof(deliver));
    test_indicate(&t, 0, SLSI_IND_AIMS_NEW_SMS, 0, deliver, sizeof(deliver));
    g_assert_cmpint(t.incoming, == ,2);
    g_assert_cmpuint(t.pdu_len, == ,sizeof(deliver));
    g_assert(!memcmp(t.pdu, deliver, sizeof(deliver)));
    g_assert_cmpuint(t.tt->frames->len, == ,0);

    /* Acked in order */
    binder_ext_sms_ack_incoming(t.sms, TRUE);
    test_ack_payload(&t, 1, 6, 0);
    binder_ext_sms_ack_incoming(t.sms, FALSE);
    test_ack_payload(&t, 0, 0, 0xff);
    test_transport_clear(t.tt);
    binder_ext_sms_ack_incoming(t.sms, TRUE);
    g_assert_cmpuint(t.tt->frames->len, == ,0);

    /* Too short to tell */
    test_transport_indicate(t.tt, 0, SLSI_IND_AIMS_NEW_SMS, deliver, 1);
    g_assert_cmpint(t.incoming, == ,2);
    binder_ext_sms_remove_handler(t.sms, id);
    test_cleanup(&t);
}

static
void
test_report(
    void)
{
    static const guint8 report[] = {
        0x00, 0x06, 0x2a, 0x0b, 0x91, 0x13, 0x56, 0x13, 0x13, 0x13, 0xf3,
        0x62, 0x21, 0x40, 0x71, 0x01, 0x22, 0x80,
        0x62, 0x21, 0x40, 0x71, 0x01, 0x32, 0x80, 0x00
    };
    Test t;
    gulong id;

    test_init(&t);
    test_indicate(&t, 0, SLSI_IND_AIMS_NEW_SMS_STATUS_REPORT, 3, report,
        sizeof(report));
    test_ack_payload(&t, 0, 3, 0);
    test_transport_clear(t.tt);

    id = binder_ext_sms_add_report_handler(t.sms, test_report_cb, &t);
    test_indicate(&t, 0, SLSI_IND_AIMS_NEW_SMS_STATUS_REPORT, 4, report,
        sizeof(report));
    g_assert_cmpint(t.reports, == ,1);
    g_assert_cmpuint(t.report_mr, == ,0x2a);
    binder_ext_sms_ack_report(t.sms, 0x2b, TRUE);
    g_assert_cmpuint(t.tt->frames->len, == ,0);
    binder_ext_sms_ack_report(t.sms, 0x2a, TRUE);
    test_ack_payload(&t, 1, 4, 0);
    test_transport_clear(t.tt);
    binder_ext_sms_ack_report(t.sms, 0x2a, TRUE);
    g_assert_cmpuint(t.tt->frames->len, == ,0);

    /* No TP-MR in it */
    test_indicate(&t, 0, SLSI_IND_AIMS_NEW_SMS_STATUS_REPORT, 4, report, 2);
    g_assert_cmpint(t.reports, == ,1);

    /* Left unacked: freed with it */
    test_indicate(&t, 0, SLSI_IND_AIMS_NEW_SMS_STATUS_REPORT, 4, report,
        sizeof(report));
    binder_ext_sms_remove_handler(t.sms, id);
    test_cleanup(&t);
}

/* What came in before rild or the modem went isn't acked afterwards */
static
void
test_forget(
    void)
{
    static const guint8 deliver[] = {
        0x00, 0x04, 0x0b, 0x91, 0x13, 0x56, 0x13, 0x13, 0x13, 0xf3, 0x00,
        0x00, 0x62, 0x21, 0x40, 0x71, 0x01, 0x22, 0x80, 0x02, 0xc8, 0x34
    };
    static const guint8 report[] = {
        0x00, 0x06, 0x2a, 0x0b, 0x91, 0x13, 0x56, 0x13, 0x13, 0x13, 0xf3,
        0x62, 0x21, 0x40, 0x71, 0x01, 0x22, 0x80,
        0x62, 0x21, 0x40, 0x71, 0x01, 0x32, 0x80, 0x00
    };
    static const guint8 unavailable[] = { 1, 0, 0, 0 };
    static const guint8 on[] = { 10, 0, 0, 0 };
    Test t;
    gulong id, id2;

    test_init(&t);
    id = binder_ext_sms_add_incoming_handler(t.sms, test_incoming_cb, &t);
    id2 = binder_ext_sms_add_report_handler(t.sms, test_report_cb, &t);

    /* Nothing to forget; and it's the going that forgets */
    test_transport_set_connected(t.tt, FALSE);
    test_indicate(&t, 0, SLSI_IND_AIMS_NEW_SMS, 3, deliver, sizeof(deliver));
    test_transport_set_connected(t.tt, TRUE);
    test_transport_clear(t.tt);
    binder_ext_sms_ack_incoming(t.sms, TRUE);
    test_ack_payload(&t, 1, 3, 0);
    test_transport_clear(t.tt);
    t.incoming = 0;

    /* rild goes with one of each unacked */
    test_indicate(&t, 0, SLSI_IND_AIMS_NEW_SMS, 5, deliver, sizeof(deliver));
    test_indicate(&t, 0, SLSI_IND_AIMS_NEW_SMS_STATUS_REPORT, 4, report,
        sizeof(report));
    g_assert_cmpint(t.incoming, == ,1);
    g_assert_cmpint(t.reports, == ,1);
    test_transport_set_connected(t.tt, FALSE);
    test_transport_set_connected(t.tt, TRUE);
    test_transport_clear(t.tt);
    binder_ext_sms_ack_report(t.sms, 0x2a, TRUE);
    g_assert_cmpuint(t.tt->frames->len, == ,0);
    test_indicate(&t, 0, SLSI_IND_AIMS_NEW_SMS, 7, deliver, sizeof(deliver));
    binder_ext_sms_ack_incoming(t.sms, TRUE);
    test_ack_payload(&t, 1, 7, 0);
    test_transport_clear(t.tt);
    binder_ext_sms_ack_incoming(t.sms, TRUE);
    g_assert_cmpuint(t.tt->frames->len, == ,0);

    /* The modem resets; other radio states are nothing */
    test_indicate(&t, 0, SLSI_IND_AIMS_NEW_SMS, 8, deliver, sizeof(deliver));
    test_transport_indicate(t.tt, 0, SLSI_IND_RADIO_STATE_CHANGED, on,
        sizeof(on));
    test_transport_indicate(t.tt, 0, SLSI_IND_RADIO_STATE_CHANGED,
        unavailable, 3);
    test_transport_indicate(t.tt, 1, SLSI_IND_RADIO_STATE_CHANGED,
        unavailable, sizeof(unavailable));
    binder_ext_sms_ack_incoming(t.sms, TRUE);
    test_ack_payload(&t, 1, 8, 0);
    test_indicate(&t, 0, SLSI_IND_AIMS_NEW_SMS, 8, deliver, sizeof(deliver));
    test_indicate(&t, 0, SLSI_IND_AIMS_NEW_SMS_STATUS_REPORT, 6, report,
        sizeof(report));
    test_transport_indicate(t.tt, 0, SLSI_IND_RADIO_STATE_CHANGED,
        unavailable, sizeof(unavailable));
    test_transport_clear(t.tt);
    binder_ext_sms_ack_report(t.sms, 0x2a, TRUE);
    g_assert_cmpuint(t.tt->frames->len, == ,0);
    test_indicate(&t, 0, SLSI_IND_AIMS_NEW_SMS, 9, deliver, sizeof(deliver));
    binder_ext_sms_ack_incoming(t.sms, TRUE);
    test_ack_payload(&t, 1, 9, 0);

    binder_ext_sms_remove_handler(t.sms, id);
    binder_ext_sms_remove_handler(t.sms, id2);
    test_cleanup(&t);
}

#define TEST_(name) "/ims_sms/" name

int
main(
    int argc,
    char* argv[])
{
    g_test_init(&argc, &argv, NULL);
    g_test_add_func(TEST_("msg_send"), test_msg_send);
    g_test_add_func(TEST_("msg_sca"), test_msg_sca);
    g_test_add_func(TEST_("msg_status"), test_msg_status);
    g_test_add_func(TEST_("msg_result"), test_msg_result);
    g_test_add_func(TEST_("msg_new"), test_msg_new);
    g_test_add_func(TEST_("msg_ack"), test_msg_ack);
    g_test_add_func(TEST_("sent"), test_sent);
    g_test_add_func(TEST_("sim_smsc"), test_sim_smsc);
    g_test_add_func(TEST_("expect_more"), test_expect_more);
    g_test_add_func(TEST_("errors"), test_errors);
    g_test_add_func(TEST_("status_errors"), test_status_errors);
    g_test_add_func(TEST_("timeout"), test_timeout);
    g_test_add_func(TEST_("not_sent"), test_not_sent);
    g_test_add_func(TEST_("cancel"), test_cancel);
    g_test_add_func(TEST_("unref_in_complete"), test_unref_in_complete);
    g_test_add_func(TEST_("incoming"), test_incoming);
    g_test_add_func(TEST_("report"), test_report);
    g_test_add_func(TEST_("forget"), test_forget);
    return g_test_run();
}
