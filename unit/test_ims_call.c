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
#include "slsi_msg.h"
#include "slsi_ids.h"
#include "fake_transport.h"

#include <string.h>

/*==========================================================================*
 * Indication bytes, as the modem sends them
 *==========================================================================*/

static
GBytes*
test_take(
    SlsiWriter* w)
{
    gsize len;
    guint8* d = slsi_writer_free(w, &len);

    return g_bytes_new_take(d, len);
}

static
void
test_str16(
    SlsiWriter* w,
    const char* s)
{
    slsi_writer_u16(w, s ? (guint)strlen(s) : 0);
    slsi_writer_bytes(w, s, s ? strlen(s) : 0);
}

static
void
test_str8(
    SlsiWriter* w,
    const char* s)
{
    slsi_writer_u8(w, s ? (guint)strlen(s) : 0);
    slsi_writer_bytes(w, s, s ? strlen(s) : 0);
}

typedef struct test_member {
    guint id;
    guint state;
    const char* uri;
} TestMember;

/* AIMS_CALL_STATUS, everything up to sip_error_code, then the headers */
static
GBytes*
test_status_full(
    guint id,
    guint state,
    guint end_cause,
    const TestMember* members,
    guint n_members,
    const char* called,
    guint sip,
    gboolean with_reason)
{
    SlsiWriter w;
    guint i;

    slsi_writer_init(&w);
    slsi_writer_u16(&w, 1);
    slsi_writer_u8(&w, id);
    slsi_writer_u8(&w, state);
    slsi_writer_u8(&w, members ? 1 : 0);
    slsi_writer_u8(&w, n_members);
    for (i = 0; members && i < n_members; i++) {
        slsi_writer_u8(&w, members[i].id);
        slsi_writer_u8(&w, members[i].state);
        test_str16(&w, members[i].uri);
    }
    slsi_writer_u8(&w, 1);              /* state_reason */
    slsi_writer_u8(&w, end_cause);
    slsi_writer_u8(&w, 255);            /* ecc */
    test_str16(&w, "v=0");              /* sdp */
    slsi_writer_u16(&w, 1);             /* media_direction */
    test_str16(&w, "sip:conn@x");       /* connected party */
    slsi_writer_u16(&w, 0);             /* flags */
    slsi_writer_u8(&w, 0);              /* ecbm */
    test_str16(&w, called);
    slsi_writer_u32(&w, 2);             /* audio quality */
    slsi_writer_u8(&w, 0);
    slsi_writer_u16(&w, sip);
    if (with_reason) {
        slsi_writer_u8(&w, 2);
        test_str8(&w, " SIP ");
        slsi_writer_u32(&w, 486);
        test_str16(&w, "Busy Here");
        test_str8(&w, "Q.850");
        slsi_writer_u32(&w, 17);
        test_str16(&w, "");
    }
    return test_take(&w);
}

static
GBytes*
test_status(
    guint id,
    guint state,
    guint end_cause)
{
    return test_status_full(id, state, end_cause, NULL, 0, "", 0, FALSE);
}

/* AIMS_CALL_RING */
static
GBytes*
test_ring_full(
    guint call_type,
    guint id,
    const char* number,
    const char* name,
    guint release_cause)
{
    SlsiWriter w;

    slsi_writer_init(&w);
    slsi_writer_u16(&w, call_type);
    slsi_writer_u8(&w, id);
    test_str16(&w, number);
    test_str16(&w, "v=0\r\n");      /* sdp */
    slsi_writer_u8(&w, 0);          /* ussd_language */
    test_str8(&w, "");              /* ussd */
    slsi_writer_u8(&w, 0);          /* alerting pattern */
    slsi_writer_u8(&w, 0);          /* server initiated */
    slsi_writer_u8(&w, 1);          /* is_focus */
    test_str8(&w, name);
    slsi_writer_u8(&w, 0);          /* verstat */
    slsi_writer_u32(&w, 3);
    slsi_writer_bytes(&w, "INV", 3);
    slsi_writer_u8(&w, release_cause);
    slsi_writer_u8(&w, 0);          /* is_call_forward */
    return test_take(&w);
}

static
GBytes*
test_ring(
    guint id,
    const char* number)
{
    return test_ring_full(1, id, number, "", 0);
}

/*==========================================================================*
 * Messages
 *==========================================================================*/

static
void
test_msg_dial(
    void)
{
    char longer[600];
    gsize len, len2;
    const guint8* d2;
    GBytes* b2;
    GBytes* b = slsi_call_msg_dial(SLSI_PROTOCOL_1, "+15551234",
        SLSI_CLIR_INVOCATION);
    const guint8* d = g_bytes_get_data(b, &len);
    guint i;

    g_assert_cmpuint(len, == ,673);
    g_assert_cmpuint(d[0], == ,1);
    g_assert_cmpuint(d[1], == ,0);
    g_assert_cmpuint(d[2], == ,32);
    g_assert_cmpuint(d[3], == ,9);
    g_assert_cmpuint(d[4], == ,0);
    g_assert(!memcmp(d + 5, "+15551234", 9));
    for (i = 14; i < 522; i++) {
        g_assert_cmpuint(d[i], == ,0);
    }
    g_assert_cmpuint(d[522], == ,255);
    g_assert_cmpuint(d[523], == ,0);
    g_assert_cmpuint(d[524], == ,0);
    g_assert_cmpuint(d[525], == ,0);
    g_assert_cmpuint(d[526], == ,0);
    g_assert_cmpuint(d[527], == ,0xff);
    g_assert_cmpuint(d[528], == ,0xff);
    for (i = 529; i < 673; i++) {
        g_assert_cmpuint(d[i], == ,0);
    }
    g_bytes_unref(b);

    memset(longer, '7', sizeof(longer) - 1);
    longer[sizeof(longer) - 1] = 0;
    b = slsi_call_msg_dial(SLSI_PROTOCOL_1, longer, SLSI_CLIR_SUPPRESSION);
    d = g_bytes_get_data(b, &len);
    g_assert_cmpuint(len, == ,673);
    g_assert_cmpuint(d[2], == ,8);
    g_assert_cmpuint(d[3] | (d[4] << 8), == ,513);
    g_assert_cmpuint(d[517], == ,'7');
    g_assert_cmpuint(d[522], == ,255);
    g_bytes_unref(b);

    b = slsi_call_msg_dial(SLSI_PROTOCOL_1, NULL, SLSI_CLIR_DEFAULT);
    d = g_bytes_get_data(b, &len);
    g_assert_cmpuint(len, == ,673);
    g_assert_cmpuint(d[3], == ,0);
    g_bytes_unref(b);

    /* Protocol 2: the same, then 0, ecall_ui and an empty URN */
    b = slsi_call_msg_dial(SLSI_PROTOCOL_1, "+15551234",
        SLSI_CLIR_INVOCATION);
    b2 = slsi_call_msg_dial(SLSI_PROTOCOL_2, "+15551234",
        SLSI_CLIR_INVOCATION);
    d = g_bytes_get_data(b, &len);
    d2 = g_bytes_get_data(b2, &len2);
    g_assert_cmpuint(len2, == ,679);
    g_assert(!memcmp(d, d2, len));
    for (i = 673; i < 679; i++) {
        g_assert_cmpuint(d2[i], == ,0);
    }
    g_bytes_unref(b);
    g_bytes_unref(b2);
}

static
void
test_bytes_equal(
    GBytes* b,
    const guint8* expect,
    gsize expect_len)
{
    gsize len;
    const guint8* d = g_bytes_get_data(b, &len);

    g_assert_cmpuint(len, == ,expect_len);
    g_assert(!memcmp(d, expect, len));
    g_bytes_unref(b);
}

static
void
test_msg_requests(
    void)
{
    static const guint8 answer[] = { 1, 0, 1, 0, 0, 0 };
    static const guint8 hangup[] = { 7, 1, 2 };
    static const guint8 manage[] = { 6, 255 };
    static const guint8 dtmf[] = { 3, 0, '#' };
    static const guint8 frame[] = { 0, 2, 0x88, 0x77, 0x66, 0x55, 0x44,
        0x33, 0x22, 0x11 };
    static const guint8 media[] = { 9, 1 };
    guint8 media2[24];
    guint8 deflect[63];
    guint8 transfer[87];

    test_bytes_equal(slsi_call_msg_answer(), answer, sizeof(answer));
    test_bytes_equal(slsi_call_msg_hangup(7, SLSI_HANGUP_REJECT), hangup,
        sizeof(hangup));
    test_bytes_equal(slsi_call_msg_manage(SLSI_SS_MERGE, SLSI_CALL_ID_NONE),
        manage, sizeof(manage));
    test_bytes_equal(slsi_call_msg_dtmf(3, '#'), dtmf, sizeof(dtmf));
    test_bytes_equal(slsi_call_msg_frame_time(0x1122334455667788ULL), frame,
        sizeof(frame));
    test_bytes_equal(slsi_call_msg_media_state(SLSI_PROTOCOL_1, 9), media,
        sizeof(media));
    /* Protocol 2: no action, no RTP context */
    memset(media2, 0, sizeof(media2));
    media2[0] = 9;
    media2[1] = 1;
    test_bytes_equal(slsi_call_msg_media_state(SLSI_PROTOCOL_2, 9), media2,
        sizeof(media2));

    memset(deflect, 0, sizeof(deflect));
    deflect[0] = 4;
    deflect[1] = 1;
    deflect[2] = 4;
    memcpy(deflect + 3, "+123", 4);
    test_bytes_equal(slsi_call_msg_deflect(4, "+123"), deflect,
        sizeof(deflect));
    memset(deflect + 2, 0, sizeof(deflect) - 2);
    test_bytes_equal(slsi_call_msg_deflect(4, NULL), deflect,
        sizeof(deflect));

    memset(transfer, 0, sizeof(transfer));
    transfer[0] = 2;
    transfer[1] = 5;
    transfer[2] = SLSI_TRANSFER_CONSULTATIVE;
    test_bytes_equal(slsi_call_msg_transfer(2, 5), transfer,
        sizeof(transfer));
}

static
void
test_msg_ring(
    void)
{
    SlsiCallRing ring;
    gsize len;
    GBytes* b = test_ring_full(1, 3, "tel:+15550001", "Jo\\hn", 0);
    const guint8* d = g_bytes_get_data(b, &len);
    SlsiWriter w;
    guint i;

    g_assert(slsi_call_msg_parse_ring(d, len, &ring));
    g_assert_cmpuint(ring.call_type, == ,1);
    g_assert_cmpuint(ring.call_id, == ,3);
    g_assert_cmpstr(ring.number, == ,"tel:+15550001");
    g_assert_cmpstr(ring.name, == ,"John");
    g_assert_cmpuint(ring.release_cause, == ,0);
    slsi_call_ring_clear(&ring);

    /* Every cut of it either fails or gives what it has */
    for (i = 0; i < len; i++) {
        if (slsi_call_msg_parse_ring(d, i, &ring)) {
            g_assert(i >= 5 + 13);
            g_assert_cmpstr(ring.number, == ,"tel:+15550001");
            g_assert_cmpuint(ring.release_cause, == ,0);
            slsi_call_ring_clear(&ring);
        } else {
            g_assert(i < 5 + 13);
            g_assert(!ring.number);
        }
    }
    g_bytes_unref(b);

    b = test_ring_full(1, 4, "", "", 5);
    d = g_bytes_get_data(b, &len);
    g_assert(slsi_call_msg_parse_ring(d, len, &ring));
    g_assert_cmpstr(ring.number, == ,"");
    g_assert(!ring.name);
    g_assert_cmpuint(ring.release_cause, == ,5);
    slsi_call_ring_clear(&ring);
    g_bytes_unref(b);

    /* Too long a length is cut to what's allowed, the rest is skipped */
    slsi_writer_init(&w);
    slsi_writer_u16(&w, 1);
    slsi_writer_u8(&w, 1);
    slsi_writer_u16(&w, 600);
    slsi_writer_zeros(&w, 600);
    b = test_take(&w);
    d = g_bytes_get_data(b, &len);
    g_assert(slsi_call_msg_parse_ring(d, len, &ring));
    g_assert_cmpuint(strlen(ring.number), == ,0);
    slsi_call_ring_clear(&ring);
    g_bytes_unref(b);
}

static
void
test_msg_status(
    void)
{
    static const TestMember members[] = {
        { 1, SLSI_CALL_ACTIVE, "sip:+1@x" },
        { 2, SLSI_CALL_RELEASED, "tel:+2" }
    };
    SlsiCallStatus st;
    gsize len;
    GBytes* b = test_status_full(5, SLSI_CALL_RELEASED, 17, NULL, 0,
        "tel:+15550002", 486, TRUE);
    const guint8* d = g_bytes_get_data(b, &len);
    guint i;

    g_assert(slsi_call_msg_parse_status(d, len, &st));
    g_assert_cmpuint(st.call_type, == ,1);
    g_assert_cmpuint(st.call_id, == ,5);
    g_assert_cmpuint(st.state, == ,SLSI_CALL_RELEASED);
    g_assert(!st.mpty);
    g_assert_cmpuint(st.end_cause, == ,17);
    g_assert_cmpstr(st.called_party, == ,"tel:+15550002");
    g_assert_cmpuint(st.sip_code, == ,486);
    g_assert_cmpstr(st.reason, == ,"SIP 486 Busy Here, Q.850 17");
    slsi_call_status_clear(&st);

    /* Cut anywhere: the head or nothing */
    for (i = 0; i < len; i++) {
        if (slsi_call_msg_parse_status(d, i, &st)) {
            g_assert(i >= 8);
            g_assert_cmpuint(st.end_cause, == ,17);
            if (st.sip_code) {
                g_assert_cmpuint(st.sip_code, == ,486);
                g_assert_cmpstr(st.called_party, == ,"tel:+15550002");
            } else {
                g_assert(!st.called_party);
            }
            slsi_call_status_clear(&st);
        } else {
            g_assert(i < 8);
        }
    }
    g_bytes_unref(b);

    b = test_status_full(9, SLSI_CALL_ACTIVE, 0, members, 2, "", 0, FALSE);
    d = g_bytes_get_data(b, &len);
    g_assert(slsi_call_msg_parse_status(d, len, &st));
    g_assert(st.mpty);
    g_assert_cmpuint(st.n_members, == ,2);
    g_assert_cmpuint(st.members[0].call_id, == ,1);
    g_assert_cmpuint(st.members[1].state, == ,SLSI_CALL_RELEASED);
    g_assert_cmpstr(st.members[1].uri, == ,"tel:+2");
    g_assert(!st.called_party);
    g_assert(!st.reason);
    slsi_call_status_clear(&st);
    /* A member cut short */
    g_assert(!slsi_call_msg_parse_status(d, 14, &st));
    g_assert(!st.members);
    g_bytes_unref(b);
}

static
void
test_msg_small(
    void)
{
    static const guint8 manage_resp[] = { 1, 4, 31 };
    static const guint8 manage_ind[] = { 0, 4, 0, 2, 1, 0, 1 };
    static const guint8 ssn[] = { 4, 1, 0 };
    static const guint8 ringback[] = { 1, 0, 0, 0 };
    static const guint8 ringback0[] = { 0, 0, 0, 0 };
    static const guint8 ringback2[] = { 2, 0, 0, 0 };
    static const guint8 rsp_ok[] = { 2, 0, 0 };
    static const guint8 rsp_fail[] = { 2, 1, 31 };
    static const guint8 xfer_started[] = { 2, 1, 0, 0, 0 };
    static const guint8 xfer_ok[] = { 2, 1, 1, 0, 0 };
    static const guint8 xfer_fail[] = { 2, 1, 2 };
    static const guint8 srvcc_done[] = { 1, 1 };
    static const guint8 srvcc_started[] = { 1, 0 };
    static const guint8 ho_done[] = { 2, 1 };
    SlsiCallManage m;
    guint id, ind;
    gboolean b;

    g_assert(slsi_call_msg_parse_manage_resp(manage_resp, 3, &m));
    g_assert_cmpuint(m.result, == ,1);
    g_assert_cmpuint(m.call_id, == ,4);
    g_assert_cmpuint(m.error, == ,31);
    g_assert(!slsi_call_msg_parse_manage_resp(manage_resp, 2, &m));
    g_assert(slsi_call_msg_parse_manage_ind(manage_ind, 4, &m));
    g_assert_cmpuint(m.ss_type, == ,2);
    g_assert(slsi_call_msg_parse_manage_ind(manage_ind,
        sizeof(manage_ind), &m));
    g_assert(!slsi_call_msg_parse_manage_ind(manage_ind, 3, &m));

    g_assert(slsi_call_msg_parse_ssn(ssn, sizeof(ssn), &id, &ind));
    g_assert_cmpuint(id, == ,4);
    g_assert_cmpuint(ind, == ,SLSI_SSN_HOLD);
    g_assert(!slsi_call_msg_parse_ssn(ssn, 1, &id, &ind));

    g_assert(slsi_call_msg_parse_ringback(ringback, 4, &b));
    g_assert(b);
    g_assert(slsi_call_msg_parse_ringback(ringback0, 4, &b));
    g_assert(!b);
    g_assert(slsi_call_msg_parse_ringback(ringback2, 4, &b));
    g_assert(!b);
    g_assert(!slsi_call_msg_parse_ringback(ringback, 3, &b));

    g_assert(slsi_call_msg_parse_transfer_rsp(rsp_ok, 3, &b));
    g_assert(b);
    g_assert(slsi_call_msg_parse_transfer_rsp(rsp_fail, 3, &b));
    g_assert(!b);
    g_assert(!slsi_call_msg_parse_transfer_rsp(rsp_ok, 1, &b));
    g_assert(!slsi_call_msg_parse_transfer_ind(xfer_started, 5, &b));
    g_assert(slsi_call_msg_parse_transfer_ind(xfer_ok, 5, &b));
    g_assert(b);
    g_assert(slsi_call_msg_parse_transfer_ind(xfer_fail, 3, &b));
    g_assert(!b);
    g_assert(!slsi_call_msg_parse_transfer_ind(xfer_fail, 2, &b));

    g_assert(slsi_call_msg_srvcc_done(srvcc_done, 2));
    g_assert(!slsi_call_msg_srvcc_done(srvcc_done, 1));
    g_assert(!slsi_call_msg_srvcc_done(srvcc_started, 2));
    g_assert(!slsi_call_msg_srvcc_done(ho_done, 2));
}

static
void
test_msg_number(
    void)
{
    static const struct {
        const char* uri;
        const char* number;
        gboolean international;
    } tests[] = {
        { "tel:+15550003;phone-context=ims", "15550003", TRUE },
        { "sip:+15550004@ims.mnc260.mcc310.3gppnetwork.org;user=phone",
            "15550004", TRUE },
        { "SIPS:5550005@x", "5550005", FALSE },
        { "5550006", "5550006", FALSE },
        { "+5550007", "5550007", TRUE },
        { "sip:anonymous@anonymous.invalid", "", FALSE },
        { "Anonymous", "", FALSE },
        { "", "", FALSE },
        { NULL, "", FALSE }
    };
    guint i;

    for (i = 0; i < G_N_ELEMENTS(tests); i++) {
        gboolean intl = !tests[i].international;
        char* n = slsi_call_number(tests[i].uri, &intl);

        g_assert_cmpstr(n, == ,tests[i].number);
        g_assert_cmpint(intl, == ,tests[i].international);
        g_free(n);
    }
}

/*==========================================================================*
 * The object
 *==========================================================================*/

typedef struct test {
    TestTransport* tt;
    SlsiRadioExt* ext;
    BinderExtCall* call;
    gulong id[5];
    int changed;
    int rings;
    int disconnects;
    guint disconnect_id;
    BINDER_EXT_CALL_DISCONNECT_REASON disconnect_reason;
    int ssns;
    BinderExtCallSuppSvcNotify ssn;
    int ringbacks;
    gboolean ringback;
    int completed;
    int destroyed;
    BINDER_EXT_CALL_RESULT result;
    gboolean unref_in_complete;
} Test;

static
void
test_changed(
    BinderExtCall* call,
    void* user_data)
{
    ((Test*)user_data)->changed++;
}

static
void
test_rings(
    BinderExtCall* call,
    void* user_data)
{
    ((Test*)user_data)->rings++;
}

static
void
test_disconnected(
    BinderExtCall* call,
    guint call_id,
    BINDER_EXT_CALL_DISCONNECT_REASON reason,
    void* user_data)
{
    Test* t = user_data;
    const BinderExtCallInfo* const* calls = binder_ext_call_get_calls(call);

    /* Gone from the list by now */
    while (*calls) {
        g_assert_cmpuint((*calls)->call_id, != ,call_id);
        calls++;
    }
    t->disconnects++;
    t->disconnect_id = call_id;
    t->disconnect_reason = reason;
}

static
void
test_ssn(
    BinderExtCall* call,
    const BinderExtCallSuppSvcNotify* ssn,
    void* user_data)
{
    Test* t = user_data;

    t->ssns++;
    t->ssn = *ssn;
}

static
void
test_ringback(
    BinderExtCall* call,
    gboolean start,
    void* user_data)
{
    Test* t = user_data;

    t->ringbacks++;
    t->ringback = start;
}

static
void
test_init(
    Test* t)
{
    memset(t, 0, sizeof(*t));
    t->tt = test_transport_new();
    t->ext = slsi_radio_ext_new(&t->tt->t);
    t->call = slsi_ims_call_new(t->ext, 0, "test");
    t->id[0] = binder_ext_call_add_calls_changed_handler(t->call,
        test_changed, t);
    t->id[1] = binder_ext_call_add_ring_handler(t->call, test_rings, t);
    t->id[2] = binder_ext_call_add_disconnect_handler(t->call,
        test_disconnected, t);
    t->id[3] = binder_ext_call_add_ssn_handler(t->call, test_ssn, t);
    t->id[4] = binder_ext_call_add_ringback_tone_handler(t->call,
        test_ringback, t);
    g_assert(t->id[0] && t->id[1] && t->id[2] && t->id[3] && t->id[4]);
}

static
void
test_cleanup(
    Test* t)
{
    if (t->call) {
        guint i;

        for (i = 0; i < G_N_ELEMENTS(t->id); i++) {
            binder_ext_call_remove_handler(t->call, t->id[i]);
        }
        binder_ext_call_unref(t->call);
    }
    slsi_radio_ext_unref(t->ext);
}

static
void
test_complete(
    BinderExtCall* call,
    BINDER_EXT_CALL_RESULT result,
    void* user_data)
{
    Test* t = user_data;

    t->completed++;
    t->result = result;
    if (t->unref_in_complete) {
        binder_ext_call_unref(t->call);
        t->call = NULL;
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
void
test_indicate(
    Test* t,
    int msg_id,
    GBytes* bytes)
{
    gsize len;
    const void* d = g_bytes_get_data(bytes, &len);

    test_transport_indicate(t->tt, 0, msg_id, d, len);
    g_bytes_unref(bytes);
}

static
void
test_indicate_data(
    Test* t,
    int msg_id,
    const void* d,
    gsize len)
{
    test_transport_indicate(t->tt, 0, msg_id, d, len);
}

static
guint
test_ncalls(
    Test* t)
{
    const BinderExtCallInfo* const* calls = binder_ext_call_get_calls(t->call);
    guint n = 0;

    while (calls[n]) {
        n++;
    }
    return n;
}

static
const BinderExtCallInfo*
test_call(
    Test* t,
    guint call_id)
{
    const BinderExtCallInfo* const* calls = binder_ext_call_get_calls(t->call);

    while (*calls) {
        if ((*calls)->call_id == call_id) {
            return *calls;
        }
        calls++;
    }
    return NULL;
}

/* The last frame of a request, which must be there */
static
const guint8*
test_sent(
    Test* t,
    int msg_id,
    gsize* len)
{
    TestFrame* f = test_transport_find(t->tt, msg_id);

    g_assert(f);
    return g_bytes_get_data(f->data, len);
}

static
void
test_respond(
    Test* t,
    int msg_id,
    int error,
    const void* data,
    gsize len)
{
    TestFrame* f = test_transport_find(t->tt, msg_id);

    g_assert(f);
    g_assert(!f->answered);
    test_transport_respond(t->tt, f, error, data, len);
}

static
guint
test_dial(
    Test* t,
    const char* number,
    BINDER_EXT_TOA toa)
{
    return binder_ext_call_dial(t->call, number, toa,
        BINDER_EXT_CALL_CLIR_DEFAULT, BINDER_EXT_CALL_DIAL_FLAGS_NONE,
        test_complete, test_destroy, t);
}

/* An outgoing call, dialled and active: oFono's id 1, the modem's cp_id */
static
void
test_active_mo(
    Test* t,
    guint cp_id)
{
    g_assert(test_dial(t, "5550001", BINDER_EXT_TOA_LOCAL));
    test_respond(t, SLSI_REQ_AIMS_DIAL, 0, NULL, 0);
    test_indicate(t, SLSI_IND_AIMS_CALL_STATUS,
        test_status(cp_id, SLSI_CALL_DIALING, 0));
    test_indicate(t, SLSI_IND_AIMS_CALL_STATUS,
        test_status(cp_id, SLSI_CALL_ACTIVE, 0));
    t->completed = t->destroyed = 0;
}

static
void
test_basic(
    void)
{
    Test t;

    test_init(&t);
    g_assert(binder_ext_call_get_interface_flags(t.call) ==
        (BINDER_EXT_CALL_INTERFACE_FLAG_IMS_SUPPORT |
         BINDER_EXT_CALL_INTERFACE_FLAG_IMS_REQUIRED));
    g_assert_cmpuint(test_ncalls(&t), == ,0);

    /* Nothing to do these on */
    g_assert(!binder_ext_call_answer(t.call, BINDER_EXT_CALL_ANSWER_NO_FLAGS,
        test_complete, test_destroy, &t));
    g_assert(!binder_ext_call_hangup(t.call, 1,
        BINDER_EXT_CALL_HANGUP_TERMINATE, BINDER_EXT_CALL_HANGUP_NO_FLAGS,
        test_complete, test_destroy, &t));
    g_assert(!binder_ext_call_swap(t.call, BINDER_EXT_CALL_SWAP_NO_FLAGS,
        BINDER_EXT_CALL_ANSWER_NO_FLAGS, test_complete, test_destroy, &t));
    g_assert(!binder_ext_call_conference(t.call,
        BINDER_EXT_CALL_CONFERENCE_FLAGS_NONE, test_complete, test_destroy,
        &t));
    g_assert(!binder_ext_call_transfer(t.call,
        BINDER_EXT_CALL_TRANSFER_FLAGS_NONE, test_complete, test_destroy, &t));
    g_assert(!binder_ext_call_send_dtmf(t.call, "1", test_complete,
        test_destroy, &t));
    g_assert(!binder_ext_call_deflect(t.call, "123",
        BINDER_EXT_TOA_LOCAL, BINDER_EXT_CALL_DEFLECT_FLAGS_NONE,
        test_complete, test_destroy, &t));
    g_assert(!test_dial(&t, "", BINDER_EXT_TOA_LOCAL));
    g_assert(!test_dial(&t, "+", BINDER_EXT_TOA_INTERNATIONAL));
    g_assert(!test_dial(&t, NULL, BINDER_EXT_TOA_LOCAL));
    g_assert(!test_dial(&t, "112", BINDER_EXT_TOA_LOCAL));
    g_assert(!test_dial(&t, "+911", BINDER_EXT_TOA_LOCAL));
    g_assert(!test_dial(&t, "999", BINDER_EXT_TOA_LOCAL));
    g_assert_cmpuint(t.tt->frames->len, == ,0);
    g_assert_cmpint(t.completed, == ,0);
    g_assert_cmpint(t.destroyed, == ,0);
    binder_ext_call_cancel(t.call, 0);
    binder_ext_call_cancel(t.call, 1234);

    /* Not connected: nothing goes */
    test_transport_set_connected(t.tt, FALSE);
    g_assert(!test_dial(&t, "5550001", BINDER_EXT_TOA_LOCAL));
    test_transport_set_connected(t.tt, TRUE);
    t.tt->fail_send = TRUE;
    g_assert(!test_dial(&t, "5550001", BINDER_EXT_TOA_LOCAL));
    t.tt->fail_send = FALSE;
    g_assert_cmpint(t.completed, == ,0);
    g_assert_cmpint(t.destroyed, == ,0);
    /* It can dial again */
    g_assert(test_dial(&t, "5550001", BINDER_EXT_TOA_LOCAL));
    test_cleanup(&t);
    /* Cancelled with it */
    g_assert_cmpint(t.completed, == ,0);
    g_assert_cmpint(t.destroyed, == ,1);
}

static
void
test_mo(
    void)
{
    static const guint8 hangup[] = { 5, 1, 0 };
    static const guint8 media[] = { 5, 1 };
    static const guint8 ringback[] = { 1, 0, 0, 0 };
    Test t;
    gsize len;
    const guint8* d;
    const BinderExtCallInfo* ci;
    guint id;

    test_init(&t);
    g_assert(test_dial(&t, "+15550001", BINDER_EXT_TOA_LOCAL));
    g_assert(!test_dial(&t, "5550002", BINDER_EXT_TOA_LOCAL));
    /* GET_IMS_SUPPORT_SERVICE first, as Shannon's service */
    g_assert_cmpuint(t.tt->frames->len, == ,2);
    g_assert_cmpint(test_frame(t.tt, 0)->msg_id, == ,
        SLSI_REQ_GET_IMS_SUPPORT_SERVICE);
    g_assert_cmpuint(g_bytes_get_size(test_frame(t.tt, 0)->data), == ,0);
    d = test_sent(&t, SLSI_REQ_AIMS_DIAL, &len);
    g_assert_cmpuint(len, == ,673);
    g_assert_cmpuint(d[3], == ,9);
    g_assert(!memcmp(d + 5, "+15550001", 9));

    /* Accepted, but not there yet */
    test_respond(&t, SLSI_REQ_AIMS_DIAL, 0, NULL, 0);
    g_assert_cmpint(t.completed, == ,0);
    g_assert_cmpuint(test_ncalls(&t), == ,0);
    g_assert(!test_transport_find(t.tt, SLSI_REQ_AIMS_SET_FRAME_TIME));

    /* There, and listed before the dial completes */
    test_indicate(&t, SLSI_IND_AIMS_CALL_STATUS,
        test_status(5, SLSI_CALL_DIALING, 0));
    g_assert_cmpint(t.changed, == ,1);
    g_assert_cmpint(t.completed, == ,1);
    g_assert_cmpint(t.destroyed, == ,1);
    g_assert_cmpint(t.result, == ,BINDER_EXT_CALL_RESULT_OK);
    g_assert_cmpuint(test_ncalls(&t), == ,1);
    ci = test_call(&t, 1);
    g_assert(ci);
    g_assert_cmpint(ci->state, == ,BINDER_EXT_CALL_STATE_DIALING);
    g_assert_cmpint(ci->type, == ,BINDER_EXT_CALL_TYPE_VOICE);
    g_assert(ci->flags & BINDER_EXT_CALL_FLAG_IMS);
    g_assert(!(ci->flags & BINDER_EXT_CALL_FLAG_INCOMING));
    g_assert_cmpstr(ci->number, == ,"15550001");
    g_assert_cmpint(ci->toa, == ,BINDER_EXT_TOA_INTERNATIONAL);
    d = test_sent(&t, SLSI_REQ_AIMS_SET_FRAME_TIME, &len);
    g_assert_cmpuint(len, == ,10);
    g_assert_cmpuint(d[1], == ,2);

    /* The same again changes nothing */
    test_indicate(&t, SLSI_IND_AIMS_CALL_STATUS,
        test_status(5, SLSI_CALL_DIALING, 0));
    g_assert_cmpint(t.changed, == ,1);

    test_indicate_data(&t, SLSI_IND_AUDIO_RINGBACK, ringback, 4);
    g_assert_cmpint(t.ringbacks, == ,1);
    g_assert(t.ringback);
    test_indicate_data(&t, SLSI_IND_AUDIO_RINGBACK, ringback, 2);
    g_assert_cmpint(t.ringbacks, == ,1);

    test_indicate(&t, SLSI_IND_AIMS_CALL_STATUS,
        test_status(5, SLSI_CALL_ALERTING, 0));
    g_assert_cmpint(t.changed, == ,2);
    g_assert_cmpint(test_call(&t, 1)->state, == ,
        BINDER_EXT_CALL_STATE_ALERTING);
    g_assert(!test_transport_find(t.tt, SLSI_REQ_AIMS_MEDIA_STATE_IND));

    test_indicate(&t, SLSI_IND_AIMS_CALL_STATUS,
        test_status(5, SLSI_CALL_ACTIVE, 0));
    g_assert_cmpint(t.changed, == ,3);
    g_assert_cmpint(test_call(&t, 1)->state, == ,
        BINDER_EXT_CALL_STATE_ACTIVE);
    d = test_sent(&t, SLSI_REQ_AIMS_MEDIA_STATE_IND, &len);
    g_assert_cmpuint(len, == ,2);
    g_assert(!memcmp(d, media, 2));

    /* Hang up */
    t.completed = t.destroyed = 0;
    g_assert(!binder_ext_call_hangup(t.call, 2,
        BINDER_EXT_CALL_HANGUP_TERMINATE, BINDER_EXT_CALL_HANGUP_NO_FLAGS,
        test_complete, test_destroy, &t));
    id = binder_ext_call_hangup(t.call, 1, BINDER_EXT_CALL_HANGUP_TERMINATE,
        BINDER_EXT_CALL_HANGUP_NO_FLAGS, test_complete, test_destroy, &t);
    g_assert(id);
    d = test_sent(&t, SLSI_REQ_AIMS_HANGUP, &len);
    g_assert_cmpuint(len, == ,3);
    g_assert(!memcmp(d, hangup, 3));
    test_respond(&t, SLSI_REQ_AIMS_HANGUP, 0, NULL, 0);
    g_assert_cmpint(t.completed, == ,1);
    g_assert_cmpint(t.result, == ,BINDER_EXT_CALL_RESULT_OK);
    g_assert_cmpint(t.destroyed, == ,1);
    g_assert_cmpuint(test_ncalls(&t), == ,1);

    test_indicate(&t, SLSI_IND_AIMS_CALL_STATUS,
        test_status_full(5, SLSI_CALL_RELEASED, 16, NULL, 0, "", 0, TRUE));
    g_assert_cmpint(t.disconnects, == ,1);
    g_assert_cmpuint(t.disconnect_id, == ,1);
    g_assert_cmpint(t.disconnect_reason, == ,BINDER_EXT_CALL_DISCONNECT_LOCAL);
    g_assert_cmpint(t.changed, == ,4);
    g_assert_cmpuint(test_ncalls(&t), == ,0);

    /* Released again, or one we never knew: nothing */
    test_indicate(&t, SLSI_IND_AIMS_CALL_STATUS,
        test_status(5, SLSI_CALL_RELEASED, 16));
    test_indicate(&t, SLSI_IND_AIMS_CALL_STATUS,
        test_status(5, 99, 16));
    test_indicate_data(&t, SLSI_IND_AIMS_CALL_STATUS, hangup, 3);
    g_assert_cmpint(t.disconnects, == ,1);
    g_assert_cmpint(t.changed, == ,4);
    test_cleanup(&t);
}

static
void
test_mo_fail(
    void)
{
    Test t;

    /* The modem says no */
    test_init(&t);
    g_assert(test_dial(&t, "5550001", BINDER_EXT_TOA_LOCAL));
    test_respond(&t, SLSI_REQ_AIMS_DIAL, 2, NULL, 0);
    g_assert_cmpint(t.completed, == ,1);
    g_assert_cmpint(t.result, == ,BINDER_EXT_CALL_RESULT_ERROR);
    g_assert_cmpint(t.destroyed, == ,1);
    g_assert_cmpuint(test_ncalls(&t), == ,0);

    /* Released before it got as far as DIALING */
    t.completed = t.destroyed = 0;
    g_assert(test_dial(&t, "5550001", BINDER_EXT_TOA_LOCAL));
    /* Before the modem's answer, that's someone else's */
    test_indicate(&t, SLSI_IND_AIMS_CALL_STATUS,
        test_status(7, SLSI_CALL_RELEASED, 31));
    g_assert_cmpint(t.completed, == ,0);
    test_respond(&t, SLSI_REQ_AIMS_DIAL, 0, NULL, 0);
    test_indicate(&t, SLSI_IND_AIMS_CALL_STATUS,
        test_status(7, SLSI_CALL_RELEASED, 31));
    g_assert_cmpint(t.completed, == ,1);
    g_assert_cmpint(t.result, == ,BINDER_EXT_CALL_RESULT_ERROR);
    g_assert_cmpint(t.destroyed, == ,1);
    g_assert_cmpint(t.changed, == ,0);
    g_assert_cmpint(t.disconnects, == ,0);

    /* Released by the network before it was answered */
    t.completed = t.destroyed = 0;
    g_assert(test_dial(&t, "5550001", BINDER_EXT_TOA_LOCAL));
    test_respond(&t, SLSI_REQ_AIMS_DIAL, 0, NULL, 0);
    test_indicate(&t, SLSI_IND_AIMS_CALL_STATUS,
        test_status(8, SLSI_CALL_DIALING, 0));
    g_assert_cmpint(t.result, == ,BINDER_EXT_CALL_RESULT_OK);
    test_indicate(&t, SLSI_IND_AIMS_CALL_STATUS,
        test_status(8, SLSI_CALL_RELEASED, 31));
    g_assert_cmpint(t.disconnects, == ,1);
    g_assert_cmpint(t.disconnect_reason, == ,BINDER_EXT_CALL_DISCONNECT_ERROR);

    /* Busy is the other end */
    g_assert(test_dial(&t, "5550001", BINDER_EXT_TOA_LOCAL));
    test_respond(&t, SLSI_REQ_AIMS_DIAL, 0, NULL, 0);
    test_indicate(&t, SLSI_IND_AIMS_CALL_STATUS,
        test_status(8, SLSI_CALL_DIALING, 0));
    test_indicate(&t, SLSI_IND_AIMS_CALL_STATUS,
        test_status(8, SLSI_CALL_RELEASED, 17));
    g_assert_cmpint(t.disconnects, == ,2);
    g_assert_cmpint(t.disconnect_reason, == ,
        BINDER_EXT_CALL_DISCONNECT_REMOTE);

    /* Hung up by the other end once active, whatever the cause */
    test_active_mo(&t, 8);
    test_indicate(&t, SLSI_IND_AIMS_CALL_STATUS,
        test_status(8, SLSI_CALL_RELEASED, 31));
    g_assert_cmpint(t.disconnects, == ,3);
    g_assert_cmpint(t.disconnect_reason, == ,
        BINDER_EXT_CALL_DISCONNECT_REMOTE);
    test_cleanup(&t);
}

static
void
test_csfb(
    void)
{
    Test t;

    test_init(&t);
    g_assert(test_dial(&t, "5550001", BINDER_EXT_TOA_LOCAL));
    test_respond(&t, SLSI_REQ_AIMS_DIAL, 0, NULL, 0);
    test_indicate(&t, SLSI_IND_AIMS_CALL_STATUS,
        test_status(3, SLSI_CALL_RELEASED, 128));
    g_assert_cmpint(t.result, == ,BINDER_EXT_CALL_RESULT_ERROR);
    /* The plugin dials it on CS now */
    test_transport_clear(t.tt);
    g_assert(!test_dial(&t, "5550001", BINDER_EXT_TOA_LOCAL));
    g_assert_cmpuint(t.tt->frames->len, == ,0);
    test_cleanup(&t);

    /* Once the call is there */
    test_init(&t);
    g_assert(test_dial(&t, "5550001", BINDER_EXT_TOA_LOCAL));
    test_respond(&t, SLSI_REQ_AIMS_DIAL, 0, NULL, 0);
    test_indicate(&t, SLSI_IND_AIMS_CALL_STATUS,
        test_status(3, SLSI_CALL_DIALING, 0));
    test_indicate(&t, SLSI_IND_AIMS_CALL_STATUS,
        test_status(3, SLSI_CALL_RELEASED, 125));
    g_assert_cmpint(t.disconnects, == ,1);
    g_assert_cmpint(t.disconnect_reason, == ,BINDER_EXT_CALL_DISCONNECT_ERROR);
    g_assert(!test_dial(&t, "5550001", BINDER_EXT_TOA_LOCAL));
    test_cleanup(&t);
}

static
void
test_mt(
    void)
{
    static const guint8 answer[] = { 1, 0, 1, 0, 0, 0 };
    Test t;
    gsize len;
    const guint8* d;
    const BinderExtCallInfo* ci;

    test_init(&t);
    test_indicate(&t, SLSI_IND_AIMS_CALL_RING,
        test_ring_full(1, 6, "sip:+15550009@ims.x;user=phone", "Jane", 0));
    g_assert_cmpint(t.rings, == ,1);
    g_assert_cmpint(t.changed, == ,1);
    ci = test_call(&t, 1);
    g_assert(ci);
    g_assert_cmpint(ci->state, == ,BINDER_EXT_CALL_STATE_INCOMING);
    g_assert(ci->flags & BINDER_EXT_CALL_FLAG_INCOMING);
    g_assert(ci->flags & BINDER_EXT_CALL_FLAG_IMS);
    g_assert_cmpstr(ci->number, == ,"15550009");
    g_assert_cmpint(ci->toa, == ,BINDER_EXT_TOA_INTERNATIONAL);
    g_assert_cmpstr(ci->name, == ,"Jane");
    g_assert(test_transport_find(t.tt, SLSI_REQ_AIMS_SET_FRAME_TIME));

    /* The same one again */
    test_indicate(&t, SLSI_IND_AIMS_CALL_RING, test_ring(6, "tel:1"));
    g_assert_cmpint(t.rings, == ,1);
    /* The modem's INCOMING for it */
    test_indicate(&t, SLSI_IND_AIMS_CALL_STATUS,
        test_status(6, SLSI_CALL_INCOMING, 0));
    g_assert_cmpint(t.changed, == ,1);

    g_assert(binder_ext_call_answer(t.call, BINDER_EXT_CALL_ANSWER_NO_FLAGS,
        test_complete, test_destroy, &t));
    d = test_sent(&t, SLSI_REQ_AIMS_ANSWER, &len);
    g_assert_cmpuint(len, == ,sizeof(answer));
    g_assert(!memcmp(d, answer, len));
    test_respond(&t, SLSI_REQ_AIMS_ANSWER, 0, NULL, 0);
    g_assert_cmpint(t.completed, == ,1);
    g_assert_cmpint(t.result, == ,BINDER_EXT_CALL_RESULT_OK);

    test_indicate(&t, SLSI_IND_AIMS_CALL_STATUS,
        test_status(6, SLSI_CALL_ACTIVE, 0));
    g_assert_cmpint(test_call(&t, 1)->state, == ,
        BINDER_EXT_CALL_STATE_ACTIVE);

    /* The other end holds and retrieves */
    test_transport_clear(t.tt);
    test_indicate(&t, SLSI_IND_AIMS_CALL_STATUS,
        test_status(6, SLSI_CALL_HELD_BY_MT, 0));
    g_assert_cmpint(test_call(&t, 1)->state, == ,
        BINDER_EXT_CALL_STATE_ACTIVE);
    g_assert(!test_transport_find(t.tt, SLSI_REQ_AIMS_MEDIA_STATE_IND));
    {
        static const guint8 hold[] = { 6, SLSI_SSN_HOLD, 0 };
        static const guint8 retrieve[] = { 6, SLSI_SSN_RETRIEVE, 0 };
        static const guint8 other[] = { 6, 0, 0 };
        static const guint8 unknown[] = { 9, SLSI_SSN_HOLD, 0 };

        test_indicate_data(&t, SLSI_IND_SUPP_SVC_NOTIFICATION, hold, 3);
        g_assert_cmpint(t.ssns, == ,1);
        g_assert(t.ssn.mt);
        g_assert_cmpint(t.ssn.code, == ,2);
        g_assert_cmpuint(t.ssn.call_id, == ,1);
        g_assert_cmpuint(test_transport_count(t.tt,
            SLSI_REQ_AIMS_MEDIA_STATE_IND), == ,1);
        test_indicate_data(&t, SLSI_IND_SUPP_SVC_NOTIFICATION, retrieve, 3);
        g_assert_cmpint(t.ssns, == ,2);
        g_assert_cmpint(t.ssn.code, == ,3);
        test_indicate_data(&t, SLSI_IND_SUPP_SVC_NOTIFICATION, other, 3);
        test_indicate_data(&t, SLSI_IND_SUPP_SVC_NOTIFICATION, unknown, 3);
        test_indicate_data(&t, SLSI_IND_SUPP_SVC_NOTIFICATION, hold, 1);
        g_assert_cmpint(t.ssns, == ,2);
    }

    /* The other end hangs up */
    test_indicate(&t, SLSI_IND_AIMS_CALL_STATUS,
        test_status(6, SLSI_CALL_RELEASED, 16));
    g_assert_cmpint(t.disconnects, == ,1);
    g_assert_cmpint(t.disconnect_reason, == ,
        BINDER_EXT_CALL_DISCONNECT_REMOTE);
    test_cleanup(&t);
}

static
void
test_mt_reject(
    void)
{
    static const guint8 reject[] = { 6, 1, SLSI_HANGUP_REJECT };
    static const guint8 busy[] = { 7, 1, SLSI_HANGUP_BUSY };
    Test t;
    gsize len;
    const guint8* d;

    test_init(&t);
    test_indicate(&t, SLSI_IND_AIMS_CALL_RING, test_ring(6, "tel:+1"));
    g_assert(binder_ext_call_hangup(t.call, 1, BINDER_EXT_CALL_HANGUP_REJECT,
        BINDER_EXT_CALL_HANGUP_NO_FLAGS, test_complete, test_destroy, &t));
    d = test_sent(&t, SLSI_REQ_AIMS_HANGUP, &len);
    g_assert_cmpuint(len, == ,3);
    g_assert(!memcmp(d, reject, 3));
    /* The modem says no */
    test_respond(&t, SLSI_REQ_AIMS_HANGUP, 2, NULL, 0);
    g_assert_cmpint(t.result, == ,BINDER_EXT_CALL_RESULT_ERROR);
    test_indicate(&t, SLSI_IND_AIMS_CALL_STATUS,
        test_status(6, SLSI_CALL_RELEASED, 21));
    g_assert_cmpint(t.disconnect_reason, == ,BINDER_EXT_CALL_DISCONNECT_LOCAL);

    test_indicate(&t, SLSI_IND_AIMS_CALL_RING, test_ring(7, "tel:+1"));
    g_assert_cmpuint(test_call(&t, 1)->call_id, == ,1);
    g_assert(binder_ext_call_hangup(t.call, 1, BINDER_EXT_CALL_HANGUP_IGNORE,
        BINDER_EXT_CALL_HANGUP_NO_FLAGS, test_complete, test_destroy, &t));
    d = test_sent(&t, SLSI_REQ_AIMS_HANGUP, &len);
    g_assert(!memcmp(d, busy, 3));
    test_cleanup(&t);
}

static
void
test_ring_other(
    void)
{
    static const guint8 bad[] = { 1, 0, 2, 9, 0 };
    Test t;

    test_init(&t);
    /* Dropped on the way: a missed call */
    test_indicate(&t, SLSI_IND_AIMS_CALL_RING,
        test_ring_full(1, 6, "tel:+15550009", "Jane", 3));
    g_assert_cmpint(t.rings, == ,0);
    g_assert_cmpint(t.changed, == ,2);
    g_assert_cmpint(t.disconnects, == ,1);
    g_assert_cmpuint(t.disconnect_id, == ,1);
    g_assert_cmpint(t.disconnect_reason, == ,
        BINDER_EXT_CALL_DISCONNECT_REMOTE);
    g_assert_cmpuint(test_ncalls(&t), == ,0);

    /* QoS failure and unknown causes: nothing at all */
    test_indicate(&t, SLSI_IND_AIMS_CALL_RING,
        test_ring_full(1, 6, "tel:+1", "", 1));
    test_indicate(&t, SLSI_IND_AIMS_CALL_RING,
        test_ring_full(1, 6, "tel:+1", "", 9));
    /* Video: not here */
    test_indicate(&t, SLSI_IND_AIMS_CALL_RING,
        test_ring_full(3, 6, "tel:+1", "", 0));
    test_indicate(&t, SLSI_IND_AIMS_CALL_RING,
        test_ring_full(3, 6, "tel:+1", "", 4));
    test_indicate_data(&t, SLSI_IND_AIMS_CALL_RING, bad, sizeof(bad));
    g_assert_cmpint(t.changed, == ,2);
    g_assert_cmpint(t.rings, == ,0);
    g_assert_cmpint(t.disconnects, == ,1);
    g_assert_cmpuint(test_ncalls(&t), == ,0);
    test_cleanup(&t);
}

static
void
test_waiting(
    void)
{
    static const guint8 hold[] = { 1, 5 };
    static const guint8 ok[] = { 0, 5, 0 };
    static const guint8 held[] = { 0, 5, 0, 1 };
    Test t;
    gsize len;
    const guint8* d;

    test_init(&t);
    test_active_mo(&t, 5);
    test_indicate(&t, SLSI_IND_AIMS_CALL_RING, test_ring(6, "tel:2"));
    g_assert_cmpint(test_call(&t, 2)->state, == ,
        BINDER_EXT_CALL_STATE_WAITING);
    g_assert_cmpint(test_call(&t, 2)->toa, == ,BINDER_EXT_TOA_LOCAL);

    /* Hold the active one, answer the waiting one */
    test_transport_clear(t.tt);
    g_assert(binder_ext_call_swap(t.call, BINDER_EXT_CALL_SWAP_NO_FLAGS,
        BINDER_EXT_CALL_ANSWER_NO_FLAGS, test_complete, test_destroy, &t));
    d = test_sent(&t, SLSI_REQ_AIMS_CALL_MANAGE, &len);
    g_assert_cmpuint(len, == ,2);
    g_assert(!memcmp(d, hold, 2));
    test_respond(&t, SLSI_REQ_AIMS_CALL_MANAGE, 0, ok, sizeof(ok));
    g_assert(!test_transport_find(t.tt, SLSI_REQ_AIMS_ANSWER));
    test_indicate_data(&t, SLSI_IND_AIMS_CALL_MANAGE, held, sizeof(held));
    test_respond(&t, SLSI_REQ_AIMS_ANSWER, 0, NULL, 0);
    g_assert_cmpint(t.completed, == ,1);
    g_assert_cmpint(t.result, == ,BINDER_EXT_CALL_RESULT_OK);
    g_assert_cmpint(t.destroyed, == ,1);
    test_cleanup(&t);
}

static
void
test_swap(
    void)
{
    static const guint8 hold[] = { 1, 5 };
    static const guint8 resume[] = { 2, 6 };
    static const guint8 ok5[] = { 0, 5, 0 };
    static const guint8 ok6[] = { 0, 6, 0 };
    static const guint8 hangup[] = { 5, 1, 0 };
    Test t;
    gsize len;
    const guint8* d;

    test_init(&t);
    test_active_mo(&t, 5);
    test_indicate(&t, SLSI_IND_AIMS_CALL_RING, test_ring(6, "tel:2"));
    test_indicate(&t, SLSI_IND_AIMS_CALL_STATUS,
        test_status(6, SLSI_CALL_ACTIVE, 0));
    test_indicate(&t, SLSI_IND_AIMS_CALL_STATUS,
        test_status(5, SLSI_CALL_HELD_BY_MO, 0));
    test_indicate(&t, SLSI_IND_AIMS_CALL_STATUS,
        test_status(6, SLSI_CALL_HOLDING, 0));
    test_indicate(&t, SLSI_IND_AIMS_CALL_STATUS,
        test_status(5, SLSI_CALL_ACTIVE, 0));
    g_assert_cmpint(test_call(&t, 1)->state, == ,
        BINDER_EXT_CALL_STATE_ACTIVE);
    g_assert_cmpint(test_call(&t, 2)->state, == ,
        BINDER_EXT_CALL_STATE_HOLDING);

    /* Hold 5 (CALL_STATUS says so), then resume 6 (the indication does) */
    test_transport_clear(t.tt);
    g_assert(binder_ext_call_swap(t.call, BINDER_EXT_CALL_SWAP_NO_FLAGS,
        BINDER_EXT_CALL_ANSWER_NO_FLAGS, test_complete, test_destroy, &t));
    d = test_sent(&t, SLSI_REQ_AIMS_CALL_MANAGE, &len);
    g_assert(!memcmp(d, hold, 2));
    /* A short answer is taken as fine */
    test_respond(&t, SLSI_REQ_AIMS_CALL_MANAGE, 0, NULL, 0);
    /* Not the one we're waiting for */
    test_indicate(&t, SLSI_IND_AIMS_CALL_STATUS,
        test_status(6, SLSI_CALL_HOLDING, 0));
    g_assert_cmpuint(test_transport_count(t.tt, SLSI_REQ_AIMS_CALL_MANAGE),
        == ,1);
    g_assert(!test_transport_find(t.tt, SLSI_REQ_AIMS_MEDIA_STATE_IND));
    test_indicate(&t, SLSI_IND_AIMS_CALL_STATUS,
        test_status(5, SLSI_CALL_HELD_BY_MO, 0));
    d = test_sent(&t, SLSI_REQ_AIMS_MEDIA_STATE_IND, &len);
    g_assert_cmpuint(d[0], == ,5);
    g_assert_cmpuint(test_transport_count(t.tt, SLSI_REQ_AIMS_CALL_MANAGE),
        == ,2);
    d = test_sent(&t, SLSI_REQ_AIMS_CALL_MANAGE, &len);
    g_assert(!memcmp(d, resume, 2));
    test_respond(&t, SLSI_REQ_AIMS_CALL_MANAGE, 0, ok6, sizeof(ok6));
    g_assert_cmpint(t.completed, == ,0);
    {
        static const guint8 resumed[] = { 0, 6, 0, 2, 1, 0 };
        static const guint8 other[] = { 0, 6, 0, 1 };

        test_indicate_data(&t, SLSI_IND_AIMS_CALL_MANAGE, other,
            sizeof(other));
        test_indicate_data(&t, SLSI_IND_AIMS_CALL_MANAGE, resumed, 3);
        g_assert_cmpint(t.completed, == ,0);
        test_indicate_data(&t, SLSI_IND_AIMS_CALL_MANAGE, resumed,
            sizeof(resumed));
    }
    g_assert_cmpint(t.completed, == ,1);
    g_assert_cmpint(t.result, == ,BINDER_EXT_CALL_RESULT_OK);

    /* The modem won't */
    test_indicate(&t, SLSI_IND_AIMS_CALL_STATUS,
        test_status(6, SLSI_CALL_ACTIVE, 0));
    test_transport_clear(t.tt);
    t.completed = 0;
    g_assert(binder_ext_call_swap(t.call, BINDER_EXT_CALL_SWAP_NO_FLAGS,
        BINDER_EXT_CALL_ANSWER_NO_FLAGS, test_complete, test_destroy, &t));
    {
        static const guint8 no[] = { 1, 6, 31 };

        test_respond(&t, SLSI_REQ_AIMS_CALL_MANAGE, 0, no, sizeof(no));
    }
    g_assert_cmpint(t.completed, == ,1);
    g_assert_cmpint(t.result, == ,BINDER_EXT_CALL_RESULT_ERROR);

    /* Or says it didn't */
    test_transport_clear(t.tt);
    t.completed = 0;
    g_assert(binder_ext_call_swap(t.call, BINDER_EXT_CALL_SWAP_NO_FLAGS,
        BINDER_EXT_CALL_ANSWER_NO_FLAGS, test_complete, test_destroy, &t));
    test_respond(&t, SLSI_REQ_AIMS_CALL_MANAGE, 0, ok6, sizeof(ok6));
    {
        static const guint8 failed[] = { 1, 6, 31, 1 };

        test_indicate_data(&t, SLSI_IND_AIMS_CALL_MANAGE, failed,
            sizeof(failed));
    }
    g_assert_cmpint(t.completed, == ,1);
    g_assert_cmpint(t.result, == ,BINDER_EXT_CALL_RESULT_ERROR);

    /* Hang up the active one, resume the held one */
    test_transport_clear(t.tt);
    t.completed = 0;
    g_assert(binder_ext_call_swap(t.call, BINDER_EXT_CALL_SWAP_FLAG_HANGUP,
        BINDER_EXT_CALL_ANSWER_NO_FLAGS, test_complete, test_destroy, &t));
    g_assert(!test_transport_find(t.tt, SLSI_REQ_AIMS_CALL_MANAGE));
    {
        static const guint8 hangup6[] = { 6, 1, 0 };

        d = test_sent(&t, SLSI_REQ_AIMS_HANGUP, &len);
        g_assert(!memcmp(d, hangup6, 3));
    }
    test_respond(&t, SLSI_REQ_AIMS_HANGUP, 0, NULL, 0);
    d = test_sent(&t, SLSI_REQ_AIMS_CALL_MANAGE, &len);
    {
        static const guint8 resume5[] = { 2, 5 };

        g_assert(!memcmp(d, resume5, 2));
    }
    test_respond(&t, SLSI_REQ_AIMS_CALL_MANAGE, 0, ok5, sizeof(ok5));
    test_indicate(&t, SLSI_IND_AIMS_CALL_STATUS,
        test_status(6, SLSI_CALL_RELEASED, 16));
    g_assert_cmpint(t.disconnect_reason, == ,BINDER_EXT_CALL_DISCONNECT_LOCAL);
    test_indicate(&t, SLSI_IND_AIMS_CALL_STATUS,
        test_status(5, SLSI_CALL_ACTIVE, 0));
    g_assert_cmpint(t.completed, == ,1);
    g_assert_cmpint(t.result, == ,BINDER_EXT_CALL_RESULT_OK);
    (void)hangup;
    test_cleanup(&t);
}

static
void
test_conference(
    void)
{
    static const guint8 hold[] = { 1, 6 };
    static const guint8 merge[] = { 6, 255 };
    static const guint8 merged[] = { 0, 9, 0, 6 };
    static const TestMember members[] = {
        { 5, SLSI_CALL_ACTIVE, "tel:1" },
        { 6, SLSI_CALL_ACTIVE, "tel:2" }
    };
    static const TestMember left[] = {
        { 5, SLSI_CALL_ACTIVE, "tel:1" },
        { 6, SLSI_CALL_RELEASED, "tel:2" }
    };
    Test t;
    gsize len;
    const guint8* d;
    const BinderExtCallInfo* ci;

    test_init(&t);
    test_active_mo(&t, 5);
    test_indicate(&t, SLSI_IND_AIMS_CALL_STATUS,
        test_status(5, SLSI_CALL_HELD_BY_MO, 0));
    /* One held call alone: nothing to merge */
    g_assert(!binder_ext_call_conference(t.call,
        BINDER_EXT_CALL_CONFERENCE_FLAGS_NONE, test_complete, test_destroy,
        &t));
    test_indicate(&t, SLSI_IND_AIMS_CALL_RING, test_ring(6, "tel:2"));
    test_indicate(&t, SLSI_IND_AIMS_CALL_STATUS,
        test_status(6, SLSI_CALL_ACTIVE, 0));

    test_transport_clear(t.tt);
    g_assert(binder_ext_call_conference(t.call,
        BINDER_EXT_CALL_CONFERENCE_FLAGS_NONE, test_complete, test_destroy,
        &t));
    d = test_sent(&t, SLSI_REQ_AIMS_CALL_MANAGE, &len);
    g_assert(!memcmp(d, hold, 2));
    test_respond(&t, SLSI_REQ_AIMS_CALL_MANAGE, 0, NULL, 0);
    test_indicate(&t, SLSI_IND_AIMS_CALL_STATUS,
        test_status(6, SLSI_CALL_HELD_BY_MO, 0));
    d = test_sent(&t, SLSI_REQ_AIMS_CALL_MANAGE, &len);
    g_assert(!memcmp(d, merge, 2));
    test_respond(&t, SLSI_REQ_AIMS_CALL_MANAGE, 0, merged, 3);

    /* The conference, with the two in it */
    t.changed = 0;
    test_indicate(&t, SLSI_IND_AIMS_CALL_STATUS,
        test_status_full(9, SLSI_CALL_ACTIVE, 0, members, 2, "", 0, FALSE));
    g_assert_cmpint(t.changed, == ,1);
    g_assert_cmpuint(test_ncalls(&t), == ,3);
    ci = test_call(&t, 3);
    g_assert(ci);
    g_assert(ci->flags & BINDER_EXT_CALL_FLAG_MPTY);
    g_assert_cmpint(test_call(&t, 1)->state, == ,
        BINDER_EXT_CALL_STATE_ACTIVE);
    g_assert_cmpint(test_call(&t, 2)->state, == ,
        BINDER_EXT_CALL_STATE_ACTIVE);
    g_assert_cmpint(t.completed, == ,0);
    test_indicate_data(&t, SLSI_IND_AIMS_CALL_MANAGE, merged,
        sizeof(merged));
    g_assert_cmpint(t.completed, == ,1);
    g_assert_cmpint(t.result, == ,BINDER_EXT_CALL_RESULT_OK);

    /* DTMF goes to the conference */
    test_transport_clear(t.tt);
    g_assert(binder_ext_call_send_dtmf(t.call, "5", test_complete,
        test_destroy, &t));
    d = test_sent(&t, SLSI_REQ_AIMS_SEND_DTMF, &len);
    g_assert_cmpuint(d[0], == ,9);

    /* One leaves */
    t.disconnects = 0;
    test_indicate(&t, SLSI_IND_AIMS_CALL_STATUS,
        test_status_full(9, SLSI_CALL_ACTIVE, 0, left, 2, "", 0, FALSE));
    g_assert_cmpint(t.disconnects, == ,1);
    g_assert_cmpuint(t.disconnect_id, == ,2);
    g_assert_cmpuint(test_ncalls(&t), == ,2);
    test_cleanup(&t);
}

/*==========================================================================*
 * Hanging up in a conference
 *==========================================================================*/

static const TestMember test_conf_two[] = {
    { 5, SLSI_CALL_ACTIVE, "tel:1" },
    { 6, SLSI_CALL_ACTIVE, "tel:2" }
};

static const TestMember test_conf_three[] = {
    { 5, SLSI_CALL_ACTIVE, "tel:1" },
    { 6, SLSI_CALL_ACTIVE, "tel:2" },
    { 7, SLSI_CALL_ACTIVE, "tel:+3" }
};

/* AIMS_CONF_CALL_ADD_REMOVE_USER: result, the conference, error, remove */
static const guint8 test_conf_removed[] = { 0, 9, 0, 1 };
static const guint8 test_conf_kept[] = { 1, 9, 3, 1 };
static const guint8 test_conf_added[] = { 0, 9, 0, 0 };

/* Calls 1 (the modem's 5) and 2 (6), with 3 (7) if three, in the modem's
 * conference 9, which gets the id after theirs */
static
void
test_conf_init(
    Test* t,
    gboolean three)
{
    test_init(t);
    test_active_mo(t, 5);
    test_indicate(t, SLSI_IND_AIMS_CALL_RING, test_ring(6, "tel:2"));
    test_indicate(t, SLSI_IND_AIMS_CALL_STATUS,
        test_status(6, SLSI_CALL_ACTIVE, 0));
    if (three) {
        test_indicate(t, SLSI_IND_AIMS_CALL_RING, test_ring(7, "tel:+3"));
        test_indicate(t, SLSI_IND_AIMS_CALL_STATUS,
            test_status(7, SLSI_CALL_ACTIVE, 0));
    }
    test_indicate(t, SLSI_IND_AIMS_CALL_STATUS, test_status_full(9,
        SLSI_CALL_ACTIVE, 0, three ? test_conf_three : test_conf_two,
        three ? 3 : 2, "", 0, FALSE));
    g_assert_cmpuint(test_ncalls(t), == ,three ? 4 : 3);
    g_assert(test_call(t, three ? 4 : 3)->flags & BINDER_EXT_CALL_FLAG_MPTY);
    g_assert(test_call(t, 1)->flags & BINDER_EXT_CALL_FLAG_MPTY_PARTY);
    g_assert(test_call(t, 2)->flags & BINDER_EXT_CALL_FLAG_MPTY_PARTY);
    g_assert(!(test_call(t, 1)->flags & BINDER_EXT_CALL_FLAG_MPTY));
    test_transport_clear(t->tt);
    t->changed = t->disconnects = t->completed = t->destroyed = 0;
}

/* A USSD session over IMS has a status like a call's: it's no call */
static
void
test_ussd_status(
    void)
{
    Test t;
    GBytes* b = test_status(5, SLSI_CALL_ACTIVE, 0);
    gsize len;
    const guint8* d = g_bytes_get_data(b, &len);
    guint8* ussd = g_malloc(len);

    memcpy(ussd, d, len);
    g_assert_cmpuint(ussd[0], == ,SLSI_CALL_TYPE_VOICE);
    ussd[0] = 16;
    test_init(&t);
    test_indicate_data(&t, SLSI_IND_AIMS_CALL_STATUS, ussd, len);
    g_assert_cmpuint(test_ncalls(&t), == ,0);
    g_assert_cmpint(t.changed, == ,0);

    /* The same as a voice call's is one */
    test_indicate_data(&t, SLSI_IND_AIMS_CALL_STATUS, d, len);
    g_assert_cmpuint(test_ncalls(&t), == ,1);

    /* And its end doesn't take a call with the same id along */
    ussd[3] = SLSI_CALL_RELEASED;
    test_indicate_data(&t, SLSI_IND_AIMS_CALL_STATUS, ussd, len);
    g_assert_cmpuint(test_ncalls(&t), == ,1);
    g_free(ussd);
    g_bytes_unref(b);
    test_cleanup(&t);
}

/* A conference on hold: its members are still listed as active */
static
void
test_conf_hold(
    void)
{
    Test t;

    test_conf_init(&t, FALSE);
    test_indicate(&t, SLSI_IND_AIMS_CALL_STATUS, test_status_full(9,
        SLSI_CALL_HOLDING, 0, test_conf_two, 2, "", 0, FALSE));
    g_assert_cmpint(test_call(&t, 1)->state, == ,
        BINDER_EXT_CALL_STATE_HOLDING);
    g_assert_cmpint(test_call(&t, 2)->state, == ,
        BINDER_EXT_CALL_STATE_HOLDING);
    g_assert_cmpint(test_call(&t, 3)->state, == ,
        BINDER_EXT_CALL_STATE_HOLDING);
    g_assert_cmpint(t.changed, == ,1);
    g_assert(test_call(&t, 1)->flags & BINDER_EXT_CALL_FLAG_MPTY_PARTY);

    /* The same again changes nothing */
    test_indicate(&t, SLSI_IND_AIMS_CALL_STATUS, test_status_full(9,
        SLSI_CALL_HOLDING, 0, test_conf_two, 2, "", 0, FALSE));
    g_assert_cmpint(t.changed, == ,1);

    /* And back */
    test_indicate(&t, SLSI_IND_AIMS_CALL_STATUS, test_status_full(9,
        SLSI_CALL_ACTIVE, 0, test_conf_two, 2, "", 0, FALSE));
    g_assert_cmpint(test_call(&t, 1)->state, == ,
        BINDER_EXT_CALL_STATE_ACTIVE);
    g_assert_cmpint(test_call(&t, 2)->state, == ,
        BINDER_EXT_CALL_STATE_ACTIVE);
    g_assert_cmpint(t.changed, == ,2);
    g_assert_cmpuint(test_ncalls(&t), == ,3);
    test_cleanup(&t);
}

/* The conference 9 on hold and a call of its own, 4 (the modem's 7) */
static
void
test_conf_single(
    Test* t,
    guint conf_state,
    guint single_state)
{
    test_conf_init(t, FALSE);
    test_indicate(t, SLSI_IND_AIMS_CALL_STATUS, test_status_full(9,
        SLSI_CALL_HOLDING, 0, test_conf_two, 2, "", 0, FALSE));
    test_indicate(t, SLSI_IND_AIMS_CALL_RING, test_ring(7, "tel:+3"));
    test_indicate(t, SLSI_IND_AIMS_CALL_STATUS,
        test_status(7, single_state, 0));
    if (conf_state != SLSI_CALL_HOLDING) {
        test_indicate(t, SLSI_IND_AIMS_CALL_STATUS, test_status_full(9,
            conf_state, 0, test_conf_two, 2, "", 0, FALSE));
    }
    g_assert_cmpuint(test_ncalls(t), == ,4);
    g_assert(!(test_call(t, 4)->flags & BINDER_EXT_CALL_FLAG_MPTY_PARTY));
    test_transport_clear(t->tt);
    t->changed = t->disconnects = t->completed = t->destroyed = 0;
}

/* A third call joins the conference there is: no merge, it's added */
static
void
test_conf_add(
    void)
{
    static const guint8 hold[] = { 1, 7 };
    static const guint8 resume[] = { 2, 9 };
    Test t;
    gsize len;
    const guint8* d;

    test_conf_single(&t, SLSI_CALL_HOLDING, SLSI_CALL_ACTIVE);
    g_assert(binder_ext_call_conference(t.call,
        BINDER_EXT_CALL_CONFERENCE_FLAGS_NONE, test_complete, test_destroy,
        &t));
    g_assert_cmpuint(t.tt->frames->len, == ,1);
    d = test_sent(&t, SLSI_REQ_AIMS_CALL_MANAGE, &len);
    g_assert(!memcmp(d, hold, 2));
    test_respond(&t, SLSI_REQ_AIMS_CALL_MANAGE, 0, NULL, 0);
    test_indicate(&t, SLSI_IND_AIMS_CALL_STATUS,
        test_status(7, SLSI_CALL_HELD_BY_MO, 0));

    d = test_sent(&t, SLSI_REQ_AIMS_CONF_CALL_ADD_REMOVE_USER, &len);
    g_assert_cmpuint(len, == ,522);
    g_assert_cmpuint(d[0], == ,0);      /* add */
    g_assert_cmpuint(d[1], == ,9);
    g_assert_cmpuint(d[4], == ,2);
    g_assert_cmpuint(d[8], == ,7);
    g_assert(!memcmp(d + 9, "+3", 3));
    test_respond(&t, SLSI_REQ_AIMS_CONF_CALL_ADD_REMOVE_USER, 0, NULL, 0);
    test_transport_clear(t.tt);
    g_assert_cmpuint(t.tt->frames->len, == ,0);
    g_assert_cmpint(t.completed, == ,0);

    /* A removal's indication isn't this one's */
    test_indicate_data(&t, SLSI_IND_AIMS_CONF_CALL_ADD_REMOVE_USER,
        test_conf_removed, sizeof(test_conf_removed));
    g_assert_cmpuint(t.tt->frames->len, == ,0);
    test_indicate_data(&t, SLSI_IND_AIMS_CONF_CALL_ADD_REMOVE_USER,
        test_conf_added, sizeof(test_conf_added));

    /* In: the conference comes back */
    d = test_sent(&t, SLSI_REQ_AIMS_CALL_MANAGE, &len);
    g_assert(!memcmp(d, resume, 2));
    test_respond(&t, SLSI_REQ_AIMS_CALL_MANAGE, 0, NULL, 0);
    g_assert_cmpint(t.completed, == ,0);
    test_indicate(&t, SLSI_IND_AIMS_CALL_STATUS, test_status_full(9,
        SLSI_CALL_ACTIVE, 0, test_conf_three, 3, "", 0, FALSE));
    g_assert_cmpint(t.completed, == ,1);
    g_assert_cmpint(t.result, == ,BINDER_EXT_CALL_RESULT_OK);
    g_assert_cmpuint(test_ncalls(&t), == ,4);
    g_assert_cmpint(test_call(&t, 1)->state, == ,
        BINDER_EXT_CALL_STATE_ACTIVE);
    g_assert_cmpint(test_call(&t, 4)->state, == ,
        BINDER_EXT_CALL_STATE_ACTIVE);
    g_assert(test_call(&t, 4)->flags & BINDER_EXT_CALL_FLAG_MPTY_PARTY);

    /* A late one more has no one to tell */
    test_indicate_data(&t, SLSI_IND_AIMS_CONF_CALL_ADD_REMOVE_USER,
        test_conf_added, sizeof(test_conf_added));
    g_assert_cmpint(t.completed, == ,1);
    test_cleanup(&t);
}

/* The modem won't add it; and what's held first */
static
void
test_conf_add_fail(
    void)
{
    static const guint8 hold_conf[] = { 1, 9 };
    static const guint8 not_added[] = { 1, 9, 3, 0 };
    Test t;
    gsize len;
    const guint8* d;

    /* The conference active, the call held: the conference is held */
    test_conf_single(&t, SLSI_CALL_ACTIVE, SLSI_CALL_HELD_BY_MO);
    g_assert(binder_ext_call_conference(t.call,
        BINDER_EXT_CALL_CONFERENCE_FLAGS_NONE, test_complete, test_destroy,
        &t));
    d = test_sent(&t, SLSI_REQ_AIMS_CALL_MANAGE, &len);
    g_assert(!memcmp(d, hold_conf, 2));
    test_respond(&t, SLSI_REQ_AIMS_CALL_MANAGE, 0, NULL, 0);
    test_indicate(&t, SLSI_IND_AIMS_CALL_STATUS, test_status_full(9,
        SLSI_CALL_HOLDING, 0, test_conf_two, 2, "", 0, FALSE));
    d = test_sent(&t, SLSI_REQ_AIMS_CONF_CALL_ADD_REMOVE_USER, &len);
    g_assert_cmpuint(d[0], == ,0);
    test_respond(&t, SLSI_REQ_AIMS_CONF_CALL_ADD_REMOVE_USER, 0, NULL, 0);
    test_transport_clear(t.tt);
    test_indicate_data(&t, SLSI_IND_AIMS_CONF_CALL_ADD_REMOVE_USER,
        not_added, sizeof(not_added));
    g_assert_cmpint(t.completed, == ,1);
    g_assert_cmpint(t.result, == ,BINDER_EXT_CALL_RESULT_ERROR);
    g_assert_cmpuint(t.tt->frames->len, == ,0);
    g_assert(!(test_call(&t, 4)->flags & BINDER_EXT_CALL_FLAG_MPTY_PARTY));
    test_cleanup(&t);

    /* Both held: nothing to hold first. The request itself refused */
    test_conf_single(&t, SLSI_CALL_HOLDING, SLSI_CALL_HELD_BY_MO);
    g_assert(binder_ext_call_conference(t.call,
        BINDER_EXT_CALL_CONFERENCE_FLAGS_NONE, test_complete, test_destroy,
        &t));
    g_assert_cmpuint(t.tt->frames->len, == ,1);
    g_assert(test_sent(&t, SLSI_REQ_AIMS_CONF_CALL_ADD_REMOVE_USER, &len));
    test_respond(&t, SLSI_REQ_AIMS_CONF_CALL_ADD_REMOVE_USER, 1, NULL, 0);
    g_assert_cmpint(t.completed, == ,1);
    g_assert_cmpint(t.result, == ,BINDER_EXT_CALL_RESULT_ERROR);
    test_cleanup(&t);

    /* Dropped while the modem is at it */
    test_conf_single(&t, SLSI_CALL_HOLDING, SLSI_CALL_HELD_BY_MO);
    g_assert(binder_ext_call_conference(t.call,
        BINDER_EXT_CALL_CONFERENCE_FLAGS_NONE, test_complete, test_destroy,
        &t));
    test_respond(&t, SLSI_REQ_AIMS_CONF_CALL_ADD_REMOVE_USER, 0, NULL, 0);
    test_cleanup(&t);
}

static
guint
test_hangup(
    Test* t,
    guint call_id)
{
    return binder_ext_call_hangup(t->call, call_id,
        BINDER_EXT_CALL_HANGUP_TERMINATE, BINDER_EXT_CALL_HANGUP_NO_FLAGS,
        test_complete, test_destroy, t);
}

/* What was asked for in this turn of the main loop is now begun */
static
void
test_turn(
    void)
{
    while (g_main_context_iteration(NULL, FALSE));
}

static
void
test_msg_conf_remove(
    void)
{
    gsize len;
    GBytes* b = slsi_call_msg_conf_remove(9, 6, "+15551234");
    const guint8* d = g_bytes_get_data(b, &len);
    guint i;

    g_assert_cmpuint(len, == ,522);
    g_assert_cmpuint(d[0], == ,1);      /* remove */
    g_assert_cmpuint(d[1], == ,9);
    g_assert_cmpuint(d[2] | (d[3] << 8), == ,1);
    g_assert_cmpuint(d[4], == ,9);
    g_assert_cmpuint(d[5] | d[6] | d[7], == ,0);
    g_assert_cmpuint(d[8], == ,6);
    g_assert(!memcmp(d + 9, "+15551234", 9));
    for (i = 18; i < 522; i++) {
        g_assert_cmpuint(d[i], == ,0);
    }
    g_bytes_unref(b);

    b = slsi_call_msg_conf_remove(1, 2, NULL);
    d = g_bytes_get_data(b, &len);
    g_assert_cmpuint(len, == ,522);
    g_assert_cmpuint(d[4], == ,0);
    g_assert_cmpuint(d[8], == ,2);
    g_assert_cmpuint(d[9], == ,0);
    g_bytes_unref(b);

    b = slsi_call_msg_conf_add(9, 7, "0612");
    d = g_bytes_get_data(b, &len);
    g_assert_cmpuint(len, == ,522);
    g_assert_cmpuint(d[0], == ,0);      /* add */
    g_assert_cmpuint(d[1], == ,9);
    g_assert_cmpuint(d[4], == ,4);
    g_assert_cmpuint(d[8], == ,7);
    g_assert(!memcmp(d + 9, "0612", 5));
    g_bytes_unref(b);
}

/* One party of two is hung up: it leaves, the conference stays */
static
void
test_conf_remove(
    void)
{
    static const TestMember left[] = {
        { 5, SLSI_CALL_ACTIVE, "tel:1" },
        { 6, SLSI_CALL_RELEASED, "tel:2" }
    };
    Test t;
    gsize len;
    const guint8* d;

    test_conf_init(&t, FALSE);
    g_assert(test_hangup(&t, 2));
    /* Not before the turn is over: more may be hung up */
    g_assert(!test_transport_find(t.tt,
        SLSI_REQ_AIMS_CONF_CALL_ADD_REMOVE_USER));
    test_turn();
    g_assert(!test_transport_find(t.tt, SLSI_REQ_AIMS_HANGUP));
    d = test_sent(&t, SLSI_REQ_AIMS_CONF_CALL_ADD_REMOVE_USER, &len);
    g_assert_cmpuint(len, == ,522);
    g_assert_cmpuint(d[0], == ,1);
    g_assert_cmpuint(d[1], == ,9);
    g_assert_cmpuint(d[2], == ,1);
    g_assert_cmpuint(d[4], == ,1);
    g_assert_cmpuint(d[8], == ,6);
    g_assert_cmpuint(d[9], == ,'2');
    test_respond(&t, SLSI_REQ_AIMS_CONF_CALL_ADD_REMOVE_USER, 0, NULL, 0);
    g_assert_cmpint(t.completed, == ,0);
    /* Someone added isn't it */
    test_indicate_data(&t, SLSI_IND_AIMS_CONF_CALL_ADD_REMOVE_USER,
        test_conf_added, sizeof(test_conf_added));
    g_assert_cmpint(t.completed, == ,0);
    test_indicate_data(&t, SLSI_IND_AIMS_CONF_CALL_ADD_REMOVE_USER,
        test_conf_removed, 2);  /* too short */
    g_assert_cmpint(t.completed, == ,0);
    test_indicate_data(&t, SLSI_IND_AIMS_CONF_CALL_ADD_REMOVE_USER,
        test_conf_removed, sizeof(test_conf_removed));
    g_assert_cmpint(t.completed, == ,1);
    g_assert_cmpint(t.result, == ,BINDER_EXT_CALL_RESULT_OK);
    g_assert_cmpint(t.destroyed, == ,1);
    /* One more does nothing */
    test_indicate_data(&t, SLSI_IND_AIMS_CONF_CALL_ADD_REMOVE_USER,
        test_conf_removed, sizeof(test_conf_removed));
    g_assert_cmpint(t.completed, == ,1);

    /* The modem lets it go: we hung it up */
    test_indicate(&t, SLSI_IND_AIMS_CALL_STATUS,
        test_status_full(9, SLSI_CALL_ACTIVE, 0, left, 2, "", 0, FALSE));
    g_assert_cmpint(t.disconnects, == ,1);
    g_assert_cmpuint(t.disconnect_id, == ,2);
    g_assert_cmpint(t.disconnect_reason, == ,BINDER_EXT_CALL_DISCONNECT_LOCAL);
    g_assert_cmpuint(test_ncalls(&t), == ,2);

    /* The one that is left is all of the conference: that ends it */
    test_transport_clear(t.tt);
    g_assert(test_hangup(&t, 1));
    test_turn();
    g_assert(!test_transport_find(t.tt,
        SLSI_REQ_AIMS_CONF_CALL_ADD_REMOVE_USER));
    d = test_sent(&t, SLSI_REQ_AIMS_HANGUP, &len);
    g_assert_cmpuint(d[0], == ,9);
    test_respond(&t, SLSI_REQ_AIMS_HANGUP, 0, NULL, 0);
    g_assert_cmpint(t.completed, == ,2);
    g_assert_cmpint(t.result, == ,BINDER_EXT_CALL_RESULT_OK);
    test_cleanup(&t);
}

/* The modem won't, doesn't answer, or the call goes before it says */
static
void
test_conf_remove_fail(
    void)
{
    static const TestMember left[] = {
        { 5, SLSI_CALL_RELEASED, "tel:1" },
        { 6, SLSI_CALL_ACTIVE, "tel:2" }
    };
    Test t;

    test_conf_init(&t, FALSE);
    slsi_ims_call_set_timeout(t.call, 20);

    /* The indication says no */
    g_assert(test_hangup(&t, 1));
    test_turn();
    test_respond(&t, SLSI_REQ_AIMS_CONF_CALL_ADD_REMOVE_USER, 0, NULL, 0);
    test_indicate_data(&t, SLSI_IND_AIMS_CONF_CALL_ADD_REMOVE_USER,
        test_conf_kept, sizeof(test_conf_kept));
    g_assert_cmpint(t.completed, == ,1);
    g_assert_cmpint(t.result, == ,BINDER_EXT_CALL_RESULT_ERROR);
    g_assert_cmpuint(test_ncalls(&t), == ,3);

    /* The request fails */
    test_transport_clear(t.tt);
    g_assert(test_hangup(&t, 1));
    test_turn();
    test_respond(&t, SLSI_REQ_AIMS_CONF_CALL_ADD_REMOVE_USER, 1, NULL, 0);
    g_assert_cmpint(t.completed, == ,2);
    g_assert_cmpint(t.result, == ,BINDER_EXT_CALL_RESULT_ERROR);

    /* Nothing comes after the answer */
    test_transport_clear(t.tt);
    g_assert(test_hangup(&t, 1));
    test_turn();
    test_respond(&t, SLSI_REQ_AIMS_CONF_CALL_ADD_REMOVE_USER, 0, NULL, 0);
    while (t.completed < 3) {
        g_main_context_iteration(NULL, TRUE);
    }
    g_assert_cmpint(t.result, == ,BINDER_EXT_CALL_RESULT_ERROR);

    /* The call is gone before the request is answered: done */
    test_transport_clear(t.tt);
    g_assert(test_hangup(&t, 1));
    test_turn();
    g_assert(test_transport_find(t.tt,
        SLSI_REQ_AIMS_CONF_CALL_ADD_REMOVE_USER));
    test_indicate(&t, SLSI_IND_AIMS_CALL_STATUS,
        test_status_full(9, SLSI_CALL_ACTIVE, 0, left, 2, "", 0, FALSE));
    g_assert_cmpint(t.completed, == ,4);
    g_assert_cmpint(t.result, == ,BINDER_EXT_CALL_RESULT_OK);
    g_assert_cmpint(t.disconnect_reason, == ,BINDER_EXT_CALL_DISCONNECT_LOCAL);
    g_assert_cmpuint(test_ncalls(&t), == ,2);
    /* The answer that comes after all has no one to tell */
    test_respond(&t, SLSI_REQ_AIMS_CONF_CALL_ADD_REMOVE_USER, 1, NULL, 0);
    g_assert_cmpint(t.completed, == ,4);
    test_cleanup(&t);
    g_assert_cmpint(t.destroyed, == ,4);
}

/* Every party hung up in one turn, as oFono's HangupAll does: the
 * conference ends, with one request */
static
void
test_conf_hangup_all(
    void)
{
    Test t;
    gsize len;
    const guint8* d;

    test_conf_init(&t, FALSE);
    g_assert(test_hangup(&t, 1));
    g_assert(test_hangup(&t, 2));
    g_assert(!test_transport_find(t.tt, SLSI_REQ_AIMS_HANGUP));
    test_turn();
    g_assert(!test_transport_find(t.tt,
        SLSI_REQ_AIMS_CONF_CALL_ADD_REMOVE_USER));
    g_assert_cmpuint(test_transport_count(t.tt, SLSI_REQ_AIMS_HANGUP), == ,1);
    d = test_sent(&t, SLSI_REQ_AIMS_HANGUP, &len);
    g_assert_cmpuint(len, == ,3);
    g_assert_cmpuint(d[0], == ,9);
    g_assert_cmpuint(d[1], == ,1);
    g_assert_cmpuint(d[2], == ,0);
    /* The second one has nothing more to wait for */
    g_assert_cmpint(t.completed, == ,1);
    test_respond(&t, SLSI_REQ_AIMS_HANGUP, 0, NULL, 0);
    g_assert_cmpint(t.completed, == ,2);
    g_assert_cmpint(t.result, == ,BINDER_EXT_CALL_RESULT_OK);
    g_assert_cmpint(t.destroyed, == ,2);

    /* The conference is released, and says nothing of its parties */
    test_indicate(&t, SLSI_IND_AIMS_CALL_STATUS,
        test_status(9, SLSI_CALL_RELEASED, 16));
    g_assert_cmpint(t.disconnects, == ,3);
    g_assert_cmpint(t.disconnect_reason, == ,BINDER_EXT_CALL_DISCONNECT_LOCAL);
    g_assert_cmpuint(test_ncalls(&t), == ,0);
    g_assert_cmpint(t.changed, == ,1);
    test_cleanup(&t);
}

/* The other end of the conference ends it: the parties go, not by us */
static
void
test_conf_released(
    void)
{
    Test t;

    test_conf_init(&t, FALSE);
    test_indicate(&t, SLSI_IND_AIMS_CALL_STATUS,
        test_status(9, SLSI_CALL_RELEASED, 16));
    g_assert_cmpint(t.disconnects, == ,3);
    g_assert_cmpint(t.disconnect_reason, == ,
        BINDER_EXT_CALL_DISCONNECT_REMOTE);
    g_assert_cmpuint(test_ncalls(&t), == ,0);
    test_cleanup(&t);

    /* oFono's ReleaseAndAnswer ends the active conference as one call */
    test_conf_init(&t, FALSE);
    g_assert(binder_ext_call_swap(t.call, BINDER_EXT_CALL_SWAP_FLAG_HANGUP,
        BINDER_EXT_CALL_ANSWER_NO_FLAGS, test_complete, test_destroy, &t));
    g_assert_cmpuint(test_sent(&t, SLSI_REQ_AIMS_HANGUP, NULL)[0], == ,9);
    test_respond(&t, SLSI_REQ_AIMS_HANGUP, 0, NULL, 0);
    g_assert_cmpint(t.completed, == ,1);
    test_indicate(&t, SLSI_IND_AIMS_CALL_STATUS,
        test_status(9, SLSI_CALL_RELEASED, 16));
    g_assert_cmpint(t.disconnects, == ,3);
    g_assert_cmpint(t.disconnect_reason, == ,BINDER_EXT_CALL_DISCONNECT_LOCAL);
    g_assert_cmpuint(test_ncalls(&t), == ,0);
    test_cleanup(&t);
}

/* Two of three: one after the other, the conference stays */
static
void
test_conf_remove_two(
    void)
{
    static const TestMember one_left[] = {
        { 5, SLSI_CALL_RELEASED, "tel:1" },
        { 6, SLSI_CALL_ACTIVE, "tel:2" },
        { 7, SLSI_CALL_ACTIVE, "tel:+3" }
    };
    Test t;
    gsize len;
    const guint8* d;

    test_conf_init(&t, TRUE);
    g_assert(test_call(&t, 3)->flags & BINDER_EXT_CALL_FLAG_MPTY_PARTY);
    g_assert(test_hangup(&t, 1));
    g_assert(test_hangup(&t, 3));
    test_turn();
    g_assert(!test_transport_find(t.tt, SLSI_REQ_AIMS_HANGUP));
    g_assert_cmpuint(test_transport_count(t.tt,
        SLSI_REQ_AIMS_CONF_CALL_ADD_REMOVE_USER), == ,1);
    d = test_sent(&t, SLSI_REQ_AIMS_CONF_CALL_ADD_REMOVE_USER, &len);
    g_assert_cmpuint(d[8], == ,5);
    g_assert_cmpuint(d[4], == ,7);
    g_assert(!memcmp(d + 9, "5550001", 7));
    test_respond(&t, SLSI_REQ_AIMS_CONF_CALL_ADD_REMOVE_USER, 0, NULL, 0);
    test_indicate_data(&t, SLSI_IND_AIMS_CONF_CALL_ADD_REMOVE_USER,
        test_conf_removed, sizeof(test_conf_removed));
    g_assert_cmpint(t.completed, == ,1);
    test_indicate(&t, SLSI_IND_AIMS_CALL_STATUS,
        test_status_full(9, SLSI_CALL_ACTIVE, 0, one_left, 3, "", 0, FALSE));
    g_assert_cmpuint(test_ncalls(&t), == ,3);

    /* Now the second */
    test_transport_clear(t.tt);
    test_turn();
    g_assert(!test_transport_find(t.tt, SLSI_REQ_AIMS_HANGUP));
    d = test_sent(&t, SLSI_REQ_AIMS_CONF_CALL_ADD_REMOVE_USER, &len);
    g_assert_cmpuint(d[8], == ,7);
    g_assert_cmpuint(d[4], == ,2);
    g_assert(!memcmp(d + 9, "+3", 2));
    test_respond(&t, SLSI_REQ_AIMS_CONF_CALL_ADD_REMOVE_USER, 0, NULL, 0);
    test_indicate_data(&t, SLSI_IND_AIMS_CONF_CALL_ADD_REMOVE_USER,
        test_conf_removed, sizeof(test_conf_removed));
    g_assert_cmpint(t.completed, == ,2);
    g_assert_cmpint(t.result, == ,BINDER_EXT_CALL_RESULT_OK);
    test_cleanup(&t);
}

/* Cancelled, or the object gone, with hang-ups not begun or under way */
static
void
test_conf_cancel(
    void)
{
    static const TestMember gone[] = {
        { 5, SLSI_CALL_RELEASED, "tel:1" },
        { 6, SLSI_CALL_ACTIVE, "tel:2" },
        { 7, SLSI_CALL_ACTIVE, "tel:+3" }
    };
    Test t;
    guint id;

    /* Before its turn: nothing is sent */
    test_conf_init(&t, TRUE);
    id = test_hangup(&t, 1);
    g_assert(id);
    binder_ext_call_cancel(t.call, id);
    g_assert_cmpint(t.destroyed, == ,1);
    test_turn();
    g_assert(!test_transport_find(t.tt,
        SLSI_REQ_AIMS_CONF_CALL_ADD_REMOVE_USER));
    g_assert_cmpint(t.completed, == ,0);

    /* The one under way: the next goes */
    g_assert(test_hangup(&t, 1));
    id = test_hangup(&t, 2);
    test_turn();
    g_assert_cmpuint(test_transport_count(t.tt,
        SLSI_REQ_AIMS_CONF_CALL_ADD_REMOVE_USER), == ,1);
    binder_ext_call_cancel(t.call, id - 1);
    test_turn();
    g_assert_cmpuint(test_transport_count(t.tt,
        SLSI_REQ_AIMS_CONF_CALL_ADD_REMOVE_USER), == ,2);
    g_assert_cmpint(t.completed, == ,0);

    /* A party that went by itself before its turn has nothing to do */
    g_assert(test_hangup(&t, 1));
    test_indicate(&t, SLSI_IND_AIMS_CALL_STATUS,
        test_status_full(9, SLSI_CALL_ACTIVE, 0, gone, 3, "", 0, FALSE));
    binder_ext_call_cancel(t.call, id);
    test_turn();
    g_assert_cmpint(t.completed, == ,1);
    g_assert_cmpint(t.result, == ,BINDER_EXT_CALL_RESULT_OK);

    /* Gone with one under way and one waiting for its turn */
    g_assert(test_hangup(&t, 2));
    test_turn();
    g_assert(test_hangup(&t, 3));
    test_cleanup(&t);

    /* And with the turn still to come */
    test_conf_init(&t, FALSE);
    g_assert(test_hangup(&t, 1));
    test_cleanup(&t);
    test_turn();
    g_assert_cmpint(t.completed, == ,0);
    g_assert_cmpint(t.destroyed, == ,1);
}

/* The radio goes with hang-ups waiting: they fail, nothing is begun */
static
void
test_conf_gone(
    void)
{
    static const guint8 unavailable[] = { 1, 0, 0, 0 };
    Test t;

    test_conf_init(&t, TRUE);
    g_assert(test_hangup(&t, 1));
    g_assert(test_hangup(&t, 2));
    test_turn();
    g_assert(test_hangup(&t, 3));
    test_indicate_data(&t, SLSI_IND_RADIO_STATE_CHANGED, unavailable,
        sizeof(unavailable));
    g_assert_cmpint(t.completed, == ,3);
    g_assert_cmpint(t.result, == ,BINDER_EXT_CALL_RESULT_ERROR);
    g_assert_cmpuint(test_ncalls(&t), == ,0);
    test_turn();
    g_assert_cmpuint(test_transport_count(t.tt,
        SLSI_REQ_AIMS_CONF_CALL_ADD_REMOVE_USER), == ,1);
    test_cleanup(&t);
}

static
void
test_dtmf(
    void)
{
    Test t;
    gsize len;
    const guint8* d;

    test_init(&t);
    test_active_mo(&t, 5);
    test_transport_clear(t.tt);
    /* Nothing to send */
    g_assert(!binder_ext_call_send_dtmf(t.call, "xyz", test_complete,
        test_destroy, &t));
    g_assert(!binder_ext_call_send_dtmf(t.call, NULL, test_complete,
        test_destroy, &t));
    g_assert_cmpint(t.destroyed, == ,0);

    g_assert(binder_ext_call_send_dtmf(t.call, "1a#x*D", test_complete,
        test_destroy, &t));
    /* One at a time */
    g_assert_cmpuint(t.tt->frames->len, == ,1);
    d = test_sent(&t, SLSI_REQ_AIMS_SEND_DTMF, &len);
    g_assert_cmpuint(len, == ,3);
    g_assert_cmpuint(d[0], == ,5);
    g_assert_cmpuint(d[1], == ,0); /* one whole tone */
    g_assert_cmpuint(d[2], == ,'1');
    test_respond(&t, SLSI_REQ_AIMS_SEND_DTMF, 0, NULL, 0);
    d = test_sent(&t, SLSI_REQ_AIMS_SEND_DTMF, &len);
    g_assert_cmpuint(d[2], == ,'A');
    test_respond(&t, SLSI_REQ_AIMS_SEND_DTMF, 0, NULL, 0);
    d = test_sent(&t, SLSI_REQ_AIMS_SEND_DTMF, &len);
    g_assert_cmpuint(d[2], == ,'#');
    test_respond(&t, SLSI_REQ_AIMS_SEND_DTMF, 0, NULL, 0);
    d = test_sent(&t, SLSI_REQ_AIMS_SEND_DTMF, &len);
    g_assert_cmpuint(d[2], == ,'*');
    test_respond(&t, SLSI_REQ_AIMS_SEND_DTMF, 0, NULL, 0);
    d = test_sent(&t, SLSI_REQ_AIMS_SEND_DTMF, &len);
    g_assert_cmpuint(d[2], == ,'D');
    g_assert_cmpint(t.completed, == ,0);
    test_respond(&t, SLSI_REQ_AIMS_SEND_DTMF, 0, NULL, 0);
    g_assert_cmpint(t.completed, == ,1);
    g_assert_cmpint(t.result, == ,BINDER_EXT_CALL_RESULT_OK);
    g_assert_cmpuint(t.tt->frames->len, == ,5);

    /* One fails, the rest don't go */
    test_transport_clear(t.tt);
    t.completed = 0;
    g_assert(binder_ext_call_send_dtmf(t.call, "12", test_complete,
        test_destroy, &t));
    test_respond(&t, SLSI_REQ_AIMS_SEND_DTMF, 2, NULL, 0);
    g_assert_cmpint(t.completed, == ,1);
    g_assert_cmpint(t.result, == ,BINDER_EXT_CALL_RESULT_ERROR);
    g_assert_cmpuint(t.tt->frames->len, == ,1);

    /* The next one can't be sent */
    test_transport_clear(t.tt);
    t.completed = 0;
    g_assert(binder_ext_call_send_dtmf(t.call, "12", test_complete,
        test_destroy, &t));
    t.tt->fail_send = TRUE;
    test_respond(&t, SLSI_REQ_AIMS_SEND_DTMF, 0, NULL, 0);
    t.tt->fail_send = FALSE;
    g_assert_cmpint(t.completed, == ,1);
    g_assert_cmpint(t.result, == ,BINDER_EXT_CALL_RESULT_ERROR);
    test_cleanup(&t);
}

static
void
test_transfer(
    void)
{
    static const guint8 done[] = { 5, 1, 1, 0, 0 };
    static const guint8 started[] = { 5, 1, 0, 0, 0 };
    static const guint8 rsp_fail[] = { 5, 1, 31 };
    Test t;
    gsize len;
    const guint8* d;

    test_init(&t);
    test_active_mo(&t, 5);
    g_assert(!binder_ext_call_transfer(t.call,
        BINDER_EXT_CALL_TRANSFER_FLAGS_NONE, test_complete, test_destroy, &t));
    test_indicate(&t, SLSI_IND_AIMS_CALL_STATUS,
        test_status(5, SLSI_CALL_HELD_BY_MO, 0));
    test_indicate(&t, SLSI_IND_AIMS_CALL_RING, test_ring(6, "tel:2"));
    test_indicate(&t, SLSI_IND_AIMS_CALL_STATUS,
        test_status(6, SLSI_CALL_ACTIVE, 0));

    g_assert(binder_ext_call_transfer(t.call,
        BINDER_EXT_CALL_TRANSFER_FLAGS_NONE, test_complete, test_destroy, &t));
    d = test_sent(&t, SLSI_REQ_CALL_TRANSFER, &len);
    g_assert_cmpuint(len, == ,87);
    g_assert_cmpuint(d[0], == ,5);
    g_assert_cmpuint(d[1], == ,6);
    g_assert_cmpuint(d[2], == ,SLSI_TRANSFER_CONSULTATIVE);
    test_respond(&t, SLSI_REQ_CALL_TRANSFER, 0, NULL, 0);
    test_indicate_data(&t, SLSI_IND_CALL_TRANSFER, started, sizeof(started));
    g_assert_cmpint(t.completed, == ,0);
    test_indicate_data(&t, SLSI_IND_CALL_TRANSFER, done, sizeof(done));
    g_assert_cmpint(t.completed, == ,1);
    g_assert_cmpint(t.result, == ,BINDER_EXT_CALL_RESULT_OK);

    t.completed = 0;
    g_assert(binder_ext_call_transfer(t.call,
        BINDER_EXT_CALL_TRANSFER_FLAGS_NONE, test_complete, test_destroy, &t));
    test_respond(&t, SLSI_REQ_CALL_TRANSFER, 0, NULL, 0);
    test_indicate_data(&t, SLSI_IND_CALL_TRANSFER_RSP, rsp_fail, 1);
    g_assert_cmpint(t.completed, == ,0);
    test_indicate_data(&t, SLSI_IND_CALL_TRANSFER_RSP, rsp_fail,
        sizeof(rsp_fail));
    g_assert_cmpint(t.completed, == ,1);
    g_assert_cmpint(t.result, == ,BINDER_EXT_CALL_RESULT_ERROR);
    /* Nobody's waiting for these */
    test_indicate_data(&t, SLSI_IND_CALL_TRANSFER, done, sizeof(done));
    test_indicate_data(&t, SLSI_IND_CALL_TRANSFER_RSP, rsp_fail,
        sizeof(rsp_fail));
    g_assert_cmpint(t.completed, == ,1);
    test_cleanup(&t);
}

static
void
test_deflect(
    void)
{
    Test t;
    gsize len;
    const guint8* d;

    test_init(&t);
    test_indicate(&t, SLSI_IND_AIMS_CALL_RING, test_ring(6, "tel:2"));
    g_assert(!binder_ext_call_deflect(t.call, "", BINDER_EXT_TOA_LOCAL,
        BINDER_EXT_CALL_DEFLECT_FLAGS_NONE, test_complete, test_destroy, &t));
    g_assert(binder_ext_call_deflect(t.call, "15550001",
        BINDER_EXT_TOA_INTERNATIONAL, BINDER_EXT_CALL_DEFLECT_FLAGS_NONE,
        test_complete, test_destroy, &t));
    d = test_sent(&t, SLSI_REQ_CALL_DEFLECTION, &len);
    g_assert_cmpuint(len, == ,63);
    g_assert_cmpuint(d[0], == ,6);
    g_assert_cmpuint(d[1], == ,1);
    g_assert_cmpuint(d[2], == ,9);
    g_assert(!memcmp(d + 3, "+15550001", 9));
    test_respond(&t, SLSI_REQ_CALL_DEFLECTION, 0, NULL, 0);
    g_assert_cmpint(t.result, == ,BINDER_EXT_CALL_RESULT_OK);
    test_indicate(&t, SLSI_IND_AIMS_CALL_STATUS,
        test_status(6, SLSI_CALL_RELEASED, 16));
    g_assert_cmpint(t.disconnect_reason, == ,BINDER_EXT_CALL_DISCONNECT_LOCAL);

    /* A waiting one, already with a '+' */
    test_active_mo(&t, 5);
    test_indicate(&t, SLSI_IND_AIMS_CALL_RING, test_ring(7, "tel:3"));
    test_transport_clear(t.tt);
    g_assert(binder_ext_call_deflect(t.call, "+4", BINDER_EXT_TOA_INTERNATIONAL,
        BINDER_EXT_CALL_DEFLECT_FLAGS_NONE, test_complete, test_destroy, &t));
    d = test_sent(&t, SLSI_REQ_CALL_DEFLECTION, &len);
    g_assert_cmpuint(d[0], == ,7);
    g_assert_cmpuint(d[2], == ,2);
    test_cleanup(&t);
}

static
void
test_unknown_dialing(
    void)
{
    Test t;
    const BinderExtCallInfo* ci;

    /* A call the modem started on its own (or one we've let go of) */
    test_init(&t);
    test_indicate(&t, SLSI_IND_AIMS_CALL_STATUS,
        test_status_full(4, SLSI_CALL_DIALING, 0, NULL, 0, "tel:+16", 0,
        FALSE));
    ci = test_call(&t, 1);
    g_assert(ci);
    g_assert_cmpstr(ci->number, == ,"16");
    g_assert(!(ci->flags & BINDER_EXT_CALL_FLAG_INCOMING));
    /* An INCOMING one the ring didn't tell us about */
    test_indicate(&t, SLSI_IND_AIMS_CALL_STATUS,
        test_status(8, SLSI_CALL_WAITING, 0));
    ci = test_call(&t, 2);
    g_assert(ci);
    g_assert(ci->flags & BINDER_EXT_CALL_FLAG_INCOMING);
    g_assert_cmpint(ci->state, == ,BINDER_EXT_CALL_STATE_WAITING);
    g_assert_cmpint(t.rings, == ,0);
    test_cleanup(&t);
}

static
void
test_ids(
    void)
{
    Test t;
    guint i;

    /* 31 at most, as oFono's mask */
    test_init(&t);
    for (i = 0; i < 40; i++) {
        test_indicate(&t, SLSI_IND_AIMS_CALL_RING, test_ring(100 + i,
            "tel:1"));
    }
    g_assert_cmpuint(test_ncalls(&t), == ,31);
    g_assert(test_call(&t, 31));
    g_assert(!test_call(&t, 32));
    /* A released id goes to the next */
    test_indicate(&t, SLSI_IND_AIMS_CALL_STATUS,
        test_status(102, SLSI_CALL_RELEASED, 16));
    g_assert(!test_call(&t, 3));
    test_indicate(&t, SLSI_IND_AIMS_CALL_RING, test_ring(200, "tel:1"));
    g_assert(test_call(&t, 3));
    test_cleanup(&t);
}

static
gboolean
test_completed(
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
    slsi_ims_call_set_timeout(t.call, 10);
    g_assert(test_dial(&t, "5550001", BINDER_EXT_TOA_LOCAL));
    test_respond(&t, SLSI_REQ_AIMS_DIAL, 0, NULL, 0);
    while (!test_completed(&t)) {
        g_assert_cmpint(g_get_monotonic_time(), < ,end);
        g_main_context_iteration(NULL, TRUE);
    }
    g_assert_cmpint(t.result, == ,BINDER_EXT_CALL_RESULT_ERROR);
    g_assert_cmpint(t.destroyed, == ,1);
    /* Its call comes after all: one oFono doesn't know about */
    test_indicate(&t, SLSI_IND_AIMS_CALL_STATUS,
        test_status(5, SLSI_CALL_DIALING, 0));
    g_assert_cmpuint(test_ncalls(&t), == ,1);
    g_assert_cmpint(t.completed, == ,1);
    slsi_ims_call_set_timeout(t.call, 0);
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
    id = test_dial(&t, "5550001", BINDER_EXT_TOA_LOCAL);
    g_assert(id);
    binder_ext_call_cancel(t.call, id + 1);
    g_assert_cmpint(t.destroyed, == ,0);
    binder_ext_call_cancel(t.call, id);
    g_assert_cmpint(t.completed, == ,0);
    g_assert_cmpint(t.destroyed, == ,1);
    /* The request went too */
    test_respond(&t, SLSI_REQ_AIMS_DIAL, 0, NULL, 0);
    g_assert_cmpint(t.completed, == ,0);
    /* And another dial can go */
    g_assert(test_dial(&t, "5550001", BINDER_EXT_TOA_LOCAL) != id);
    test_cleanup(&t);
    g_assert_cmpint(t.destroyed, == ,2);
}

static
void
test_unref_in_complete(
    void)
{
    Test t;

    test_init(&t);
    t.unref_in_complete = TRUE;
    g_assert(test_dial(&t, "5550001", BINDER_EXT_TOA_LOCAL));
    test_respond(&t, SLSI_REQ_AIMS_DIAL, 2, NULL, 0);
    g_assert_cmpint(t.completed, == ,1);
    g_assert_cmpint(t.destroyed, == ,1);
    g_assert(!t.call);
    test_cleanup(&t);
}

static
void
test_gone(
    void)
{
    static const guint8 unavailable[] = { 1, 0, 0, 0 };
    static const guint8 on[] = { 10, 0, 0, 0 };
    static const guint8 not_one[] = { 1, 0, 0, 1 };
    Test t;

    /* rild goes away */
    test_init(&t);
    test_active_mo(&t, 5);
    test_indicate(&t, SLSI_IND_AIMS_CALL_RING, test_ring(6, "tel:2"));
    g_assert(binder_ext_call_answer(t.call, BINDER_EXT_CALL_ANSWER_NO_FLAGS,
        test_complete, test_destroy, &t));
    t.changed = 0;
    test_transport_set_connected(t.tt, FALSE);
    g_assert_cmpint(t.completed, == ,1);
    g_assert_cmpint(t.result, == ,BINDER_EXT_CALL_RESULT_ERROR);
    g_assert_cmpint(t.disconnects, == ,2);
    g_assert_cmpint(t.disconnect_reason, == ,BINDER_EXT_CALL_DISCONNECT_ERROR);
    g_assert_cmpint(t.changed, == ,1);
    g_assert_cmpuint(test_ncalls(&t), == ,0);
    test_transport_set_connected(t.tt, TRUE);
    g_assert_cmpint(t.changed, == ,1);
    test_cleanup(&t);

    /* The modem resets */
    test_init(&t);
    test_indicate_data(&t, SLSI_IND_RADIO_STATE_CHANGED, unavailable, 4);
    g_assert_cmpint(t.changed, == ,0);
    test_active_mo(&t, 5);
    t.changed = 0;
    test_indicate_data(&t, SLSI_IND_RADIO_STATE_CHANGED, on, 4);
    test_indicate_data(&t, SLSI_IND_RADIO_STATE_CHANGED, not_one, 4);
    test_indicate_data(&t, SLSI_IND_RADIO_STATE_CHANGED, unavailable, 3);
    g_assert_cmpint(t.changed, == ,0);
    g_assert(test_dial(&t, "5550002", BINDER_EXT_TOA_LOCAL));
    test_indicate_data(&t, SLSI_IND_RADIO_STATE_CHANGED, unavailable, 4);
    g_assert_cmpint(t.changed, == ,1);
    g_assert_cmpint(t.disconnects, == ,1);
    g_assert_cmpint(t.completed, == ,1);
    g_assert_cmpint(t.result, == ,BINDER_EXT_CALL_RESULT_ERROR);
    g_assert_cmpuint(test_ncalls(&t), == ,0);
    test_cleanup(&t);
}

static
void
test_protocol2(
    void)
{
    Test t;
    gsize len;
    const guint8* d;
    guint i;

    /* What's sent follows the radio ext's protocol */
    test_init(&t);
    slsi_radio_ext_set_protocol(t.ext, SLSI_PROTOCOL_2);
    g_assert(test_dial(&t, "+15550001", BINDER_EXT_TOA_LOCAL));
    d = test_sent(&t, SLSI_REQ_AIMS_DIAL, &len);
    g_assert_cmpuint(len, == ,679);
    g_assert_cmpuint(d[3], == ,9);
    g_assert(!memcmp(d + 5, "+15550001", 9));
    test_respond(&t, SLSI_REQ_AIMS_DIAL, 0, NULL, 0);
    test_indicate(&t, SLSI_IND_AIMS_CALL_STATUS,
        test_status(5, SLSI_CALL_DIALING, 0));
    g_assert_cmpint(t.result, == ,BINDER_EXT_CALL_RESULT_OK);
    test_indicate(&t, SLSI_IND_AIMS_CALL_STATUS,
        test_status(5, SLSI_CALL_ACTIVE, 0));
    d = test_sent(&t, SLSI_REQ_AIMS_MEDIA_STATE_IND, &len);
    g_assert_cmpuint(len, == ,24);
    g_assert_cmpuint(d[0], == ,5);
    g_assert_cmpuint(d[1], == ,1);
    for (i = 2; i < len; i++) {
        g_assert_cmpuint(d[i], == ,0);
    }
    test_cleanup(&t);
}

static
void
test_srvcc(
    void)
{
    static const guint8 started[] = { 1, 0 };
    static const guint8 done[] = { 1, 1 };
    Test t;

    test_init(&t);
    test_indicate_data(&t, SLSI_IND_IMS_SRVCC_HO, done, sizeof(done));
    g_assert_cmpint(t.changed, == ,0);
    test_active_mo(&t, 5);
    g_assert(binder_ext_call_send_dtmf(t.call, "1", test_complete,
        test_destroy, &t));
    t.changed = 0;
    test_indicate_data(&t, SLSI_IND_IMS_SRVCC_HO, started, sizeof(started));
    g_assert_cmpint(t.changed, == ,0);
    test_indicate_data(&t, SLSI_IND_IMS_SRVCC_HO, done, sizeof(done));
    /* On CS now: gone from here, not disconnected */
    g_assert_cmpint(t.changed, == ,1);
    g_assert_cmpint(t.disconnects, == ,0);
    g_assert_cmpuint(test_ncalls(&t), == ,0);
    g_assert_cmpint(t.completed, == ,1);
    g_assert_cmpint(t.result, == ,BINDER_EXT_CALL_RESULT_ERROR);
    test_cleanup(&t);
}

#define TEST_(name) "/ims_call/" name

int
main(
    int argc,
    char* argv[])
{
    g_test_init(&argc, &argv, NULL);
    g_test_add_func(TEST_("msg_dial"), test_msg_dial);
    g_test_add_func(TEST_("msg_requests"), test_msg_requests);
    g_test_add_func(TEST_("msg_ring"), test_msg_ring);
    g_test_add_func(TEST_("msg_status"), test_msg_status);
    g_test_add_func(TEST_("msg_small"), test_msg_small);
    g_test_add_func(TEST_("msg_number"), test_msg_number);
    g_test_add_func(TEST_("basic"), test_basic);
    g_test_add_func(TEST_("mo"), test_mo);
    g_test_add_func(TEST_("mo_fail"), test_mo_fail);
    g_test_add_func(TEST_("csfb"), test_csfb);
    g_test_add_func(TEST_("mt"), test_mt);
    g_test_add_func(TEST_("mt_reject"), test_mt_reject);
    g_test_add_func(TEST_("ring_other"), test_ring_other);
    g_test_add_func(TEST_("waiting"), test_waiting);
    g_test_add_func(TEST_("swap"), test_swap);
    g_test_add_func(TEST_("conference"), test_conference);
    g_test_add_func(TEST_("msg_conf_remove"), test_msg_conf_remove);
    g_test_add_func(TEST_("conf_remove"), test_conf_remove);
    g_test_add_func(TEST_("conf_remove_fail"), test_conf_remove_fail);
    g_test_add_func(TEST_("conf_remove_two"), test_conf_remove_two);
    g_test_add_func(TEST_("conf_hangup_all"), test_conf_hangup_all);
    g_test_add_func(TEST_("conf_released"), test_conf_released);
    g_test_add_func(TEST_("conf_cancel"), test_conf_cancel);
    g_test_add_func(TEST_("conf_gone"), test_conf_gone);
    g_test_add_func(TEST_("ussd_status"), test_ussd_status);
    g_test_add_func(TEST_("conf_hold"), test_conf_hold);
    g_test_add_func(TEST_("conf_add"), test_conf_add);
    g_test_add_func(TEST_("conf_add_fail"), test_conf_add_fail);
    g_test_add_func(TEST_("dtmf"), test_dtmf);
    g_test_add_func(TEST_("transfer"), test_transfer);
    g_test_add_func(TEST_("deflect"), test_deflect);
    g_test_add_func(TEST_("unknown_dialing"), test_unknown_dialing);
    g_test_add_func(TEST_("ids"), test_ids);
    g_test_add_func(TEST_("timeout"), test_timeout);
    g_test_add_func(TEST_("cancel"), test_cancel);
    g_test_add_func(TEST_("unref_in_complete"), test_unref_in_complete);
    g_test_add_func(TEST_("gone"), test_gone);
    g_test_add_func(TEST_("srvcc"), test_srvcc);
    g_test_add_func(TEST_("protocol2"), test_protocol2);
    return g_test_run();
}
