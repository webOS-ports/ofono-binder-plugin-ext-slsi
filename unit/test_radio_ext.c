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

/* slsi_msg and slsi_radio_ext against a fake transport */

#include "slsi_msg.h"
#include "slsi_radio_ext.h"

#include <string.h>

/* ==== the fake transport ==== */

typedef struct test_frame {
    int serial;
    int msg_id;
    int slot;
    GBytes* data;
    int seg_index;
    gsize total_len;
} TestFrame;

typedef struct test_transport {
    SlsiTransport t;
    const SlsiTransportEvents* events;
    void* events_data;
    gboolean connected;
    gboolean fail_send;
    gboolean answer_at_once;    /* respond from inside send() */
    GPtrArray* frames;          /* TestFrame */
    gboolean* freed;
} TestTransport;

static
void
test_frame_free(
    gpointer data)
{
    TestFrame* f = data;

    g_bytes_unref(f->data);
    g_free(f);
}

static
void
test_transport_set_events(
    SlsiTransport* t,
    const SlsiTransportEvents* events,
    void* user_data)
{
    TestTransport* tt = (TestTransport*)t;

    tt->events = events;
    tt->events_data = user_data;
}

static
gboolean
test_transport_is_connected(
    SlsiTransport* t)
{
    return ((TestTransport*)t)->connected;
}

static
gboolean
test_transport_send(
    SlsiTransport* t,
    int serial,
    int msg_id,
    int slot,
    const guint8* data,
    gsize len,
    int seg_index,
    gsize total_len)
{
    TestTransport* tt = (TestTransport*)t;
    TestFrame* f;

    if (tt->fail_send) {
        return FALSE;
    }
    f = g_new0(TestFrame, 1);
    f->serial = serial;
    f->msg_id = msg_id;
    f->slot = slot;
    f->data = g_bytes_new(data, len);
    f->seg_index = seg_index;
    f->total_len = total_len;
    g_ptr_array_add(tt->frames, f);
    if (tt->answer_at_once) {
        static const guint8 ok[] = { 0x2a };

        tt->events->response(slot, serial, msg_id, 0, ok, sizeof(ok),
            SLSI_NO_SEGMENT, sizeof(ok), tt->events_data);
    }
    return TRUE;
}

static
void
test_transport_free(
    SlsiTransport* t)
{
    TestTransport* tt = (TestTransport*)t;

    if (tt->freed) {
        *tt->freed = TRUE;
    }
    g_ptr_array_free(tt->frames, TRUE);
    g_free(tt);
}

static const SlsiTransportFuncs test_transport_funcs = {
    test_transport_set_events,
    test_transport_is_connected,
    test_transport_send,
    test_transport_free
};

static
TestTransport*
test_transport_new(
    void)
{
    TestTransport* tt = g_new0(TestTransport, 1);

    tt->t.funcs = &test_transport_funcs;
    tt->connected = TRUE;
    tt->frames = g_ptr_array_new_with_free_func(test_frame_free);
    return tt;
}

static
TestFrame*
test_frame(
    TestTransport* tt,
    guint i)
{
    g_assert_cmpuint(i, < ,tt->frames->len);
    return g_ptr_array_index(tt->frames, i);
}

/* ==== response and indication recorders ==== */

typedef struct test_response {
    int calls;
    int status;
    GByteArray* data;
    int destroyed;
} TestResponse;

static
void
test_response_func(
    SlsiRadioExt* ext,
    int status,
    const guint8* data,
    gsize len,
    void* user_data)
{
    TestResponse* r = user_data;

    (void)ext;
    r->calls++;
    r->status = status;
    if (!r->data) {
        r->data = g_byte_array_new();
    }
    g_byte_array_set_size(r->data, 0);
    if (len) {
        g_byte_array_append(r->data, data, (guint)len);
    }
}

static
void
test_response_destroy(
    gpointer user_data)
{
    ((TestResponse*)user_data)->destroyed++;
}

static
void
test_response_clear(
    TestResponse* r)
{
    if (r->data) {
        g_byte_array_unref(r->data);
    }
    memset(r, 0, sizeof(*r));
}

typedef struct test_ind {
    int calls;
    int slot;
    guint msg_id;
    GByteArray* data;
} TestInd;

static
void
test_ind_func(
    SlsiRadioExt* ext,
    int slot,
    guint msg_id,
    const guint8* data,
    gsize len,
    void* user_data)
{
    TestInd* i = user_data;

    (void)ext;
    i->calls++;
    i->slot = slot;
    i->msg_id = msg_id;
    if (!i->data) {
        i->data = g_byte_array_new();
    }
    g_byte_array_set_size(i->data, 0);
    g_byte_array_append(i->data, data, (guint)len);
}

static
void
test_ind_clear(
    TestInd* i)
{
    if (i->data) {
        g_byte_array_unref(i->data);
    }
    memset(i, 0, sizeof(*i));
}

/* ==== slsi_msg ==== */

static
void
test_writer(
    void)
{
    static const guint8 expect[] = {
        0x01,                           /* u8 */
        0x34, 0x12,                     /* u16 */
        0x78, 0x56, 0x34, 0x12,         /* u32, little endian */
        'a', 'b', 0, 0,                 /* fixed string, padded */
        'x', 'y', 'z',                  /* fixed string, cut */
        0, 0, 0,                        /* zeros */
        0xde, 0xad                      /* bytes */
    };
    static const guint8 dead[] = { 0xde, 0xad };
    SlsiWriter w;
    guint8* data;
    gsize len;

    slsi_writer_init(&w);
    slsi_writer_u8(&w, 0x101);          /* only the low byte */
    slsi_writer_u16(&w, 0x1234);
    slsi_writer_u32(&w, 0x12345678);
    slsi_writer_fixed_str(&w, "ab", 4);
    slsi_writer_fixed_str(&w, "xyzzy", 3);
    slsi_writer_zeros(&w, 3);
    slsi_writer_bytes(&w, dead, sizeof(dead));
    g_assert_cmpuint(slsi_writer_size(&w), == ,sizeof(expect));
    data = slsi_writer_free(&w, &len);
    g_assert_cmpuint(len, == ,sizeof(expect));
    g_assert_cmpint(memcmp(data, expect, len), == ,0);
    g_free(data);

    /* NULL string: all zeros */
    slsi_writer_init(&w);
    slsi_writer_fixed_str(&w, NULL, 2);
    g_assert_cmpuint(slsi_writer_size(&w), == ,2);
    slsi_writer_clear(&w);
    slsi_writer_clear(&w);      /* twice is fine */
}

static
void
test_reader(
    void)
{
    static const guint8 in[] = {
        0x01, 0x34, 0x12, 0x78, 0x56, 0x34, 0x12, 'h', 'i', 0, 'x', 0xee
    };
    SlsiReader r;
    guint v8, v16;
    guint32 v32;
    char* str;
    const guint8* p;

    slsi_reader_init(&r, in, sizeof(in));
    g_assert_true(slsi_reader_u8(&r, &v8));
    g_assert_cmpuint(v8, == ,1);
    g_assert_true(slsi_reader_u16(&r, &v16));
    g_assert_cmpuint(v16, == ,0x1234);
    g_assert_true(slsi_reader_u32(&r, &v32));
    g_assert_cmpuint(v32, == ,0x12345678);
    g_assert_true(slsi_reader_fixed_str(&r, 4, &str));
    g_assert_cmpstr(str, == ,"hi");     /* stops at the NUL */
    g_free(str);
    g_assert_cmpuint(slsi_reader_left(&r), == ,1);
    g_assert_true(slsi_reader_bytes(&r, 1, &p));
    g_assert_cmpuint(p[0], == ,0xee);
    g_assert_cmpuint(slsi_reader_left(&r), == ,0);
    g_assert_true(slsi_reader_ok(&r));

    /* Past the end: fails, and stays failed */
    g_assert_false(slsi_reader_u8(&r, &v8));
    g_assert_false(slsi_reader_ok(&r));
    g_assert_false(slsi_reader_skip(&r, 0));

    /* A string with no NUL takes the whole field */
    slsi_reader_init(&r, "abc", 3);
    g_assert_true(slsi_reader_fixed_str(&r, 3, &str));
    g_assert_cmpstr(str, == ,"abc");
    g_free(str);

    /* A short field fails without reading */
    slsi_reader_init(&r, in, 3);
    g_assert_false(slsi_reader_u32(&r, &v32));
    g_assert_false(slsi_reader_fixed_str(&r, 8, &str));
    g_assert_null(str);

    /* Empty input, zero-length reads */
    slsi_reader_init(&r, NULL, 0);
    g_assert_true(slsi_reader_skip(&r, 0));
    g_assert_true(slsi_reader_fixed_str(&r, 0, &str));
    g_assert_cmpstr(str, == ,"");
    g_free(str);
    g_assert_false(slsi_reader_u8(&r, NULL));
}

/* ==== slsi_radio_ext ==== */

static
void
test_request_response(
    void)
{
    TestTransport* tt = test_transport_new();
    SlsiRadioExt* ext = slsi_radio_ext_new(&tt->t);
    static const guint8 req[] = { 1, 1 };
    static const guint8 rsp[] = { 9, 8, 7 };
    TestResponse r;
    TestFrame* f;
    guint id;

    memset(&r, 0, sizeof(r));
    g_assert_true(slsi_radio_ext_is_connected(ext));
    id = slsi_radio_ext_request(ext, 1, 137, req, sizeof(req),
        test_response_func, test_response_destroy, &r);
    g_assert_cmpuint(id, != ,0);
    g_assert_cmpuint(tt->frames->len, == ,1);
    f = test_frame(tt, 0);
    g_assert_cmpint(f->serial, == ,(int)id);
    g_assert_cmpint(f->msg_id, == ,137);
    g_assert_cmpint(f->slot, == ,1);
    g_assert_cmpint(f->seg_index, == ,SLSI_NO_SEGMENT);
    g_assert_cmpuint(g_bytes_get_size(f->data), == ,2);

    /* Some other serial: nothing */
    tt->events->response(1, (int)id + 1, 137, 0, rsp, sizeof(rsp),
        SLSI_NO_SEGMENT, sizeof(rsp), tt->events_data);
    g_assert_cmpint(r.calls, == ,0);

    /* Ours, with rild's error status passed on */
    tt->events->response(1, (int)id, 137, 15, rsp, sizeof(rsp),
        SLSI_NO_SEGMENT, sizeof(rsp), tt->events_data);
    g_assert_cmpint(r.calls, == ,1);
    g_assert_cmpint(r.status, == ,15);
    g_assert_cmpuint(r.data->len, == ,3);
    g_assert_cmpint(memcmp(r.data->data, rsp, 3), == ,0);
    g_assert_cmpint(r.destroyed, == ,1);

    /* A second response to the same serial is dropped */
    tt->events->response(1, (int)id, 137, 0, rsp, sizeof(rsp),
        SLSI_NO_SEGMENT, sizeof(rsp), tt->events_data);
    g_assert_cmpint(r.calls, == ,1);

    test_response_clear(&r);
    slsi_radio_ext_unref(ext);
}

static
void
test_request_serials(
    void)
{
    TestTransport* tt = test_transport_new();
    SlsiRadioExt* ext = slsi_radio_ext_new(&tt->t);
    guint a, b;

    a = slsi_radio_ext_request(ext, 0, 37, NULL, 0, NULL, NULL, NULL);
    b = slsi_radio_ext_request(ext, 1, 37, NULL, 0, NULL, NULL, NULL);
    g_assert_cmpuint(a, != ,0);
    g_assert_cmpuint(b, != ,0);
    g_assert_cmpuint(a, != ,b);
    slsi_radio_ext_cancel(ext, a);
    slsi_radio_ext_cancel(ext, a);      /* twice is fine */
    slsi_radio_ext_cancel(ext, 0);
    slsi_radio_ext_unref(ext);          /* b still pending: freed */
}

static
void
test_request_segmented(
    void)
{
    TestTransport* tt = test_transport_new();
    SlsiRadioExt* ext = slsi_radio_ext_new(&tt->t);
    const gsize len = 2 * SLSI_SEGMENT_MAX + 5;
    guint8* big = g_malloc(len);
    GByteArray* sent = g_byte_array_new();
    TestResponse r;
    gsize i;
    guint id;

    memset(&r, 0, sizeof(r));
    for (i = 0; i < len; i++) {
        big[i] = (guint8)(i * 7);
    }
    id = slsi_radio_ext_request(ext, 0, 104, big, len, test_response_func,
        NULL, &r);
    g_assert_cmpuint(id, != ,0);

    /* Three segments: 2048, 2048, 5, numbered, each with the total */
    g_assert_cmpuint(tt->frames->len, == ,3);
    for (i = 0; i < 3; i++) {
        TestFrame* f = test_frame(tt, (guint)i);

        g_assert_cmpint(f->seg_index, == ,(int)i);
        g_assert_cmpuint(f->total_len, == ,len);
        g_assert_cmpint(f->serial, == ,(int)id);
        g_byte_array_append(sent, g_bytes_get_data(f->data, NULL),
            (guint)g_bytes_get_size(f->data));
    }
    g_assert_cmpuint(g_bytes_get_size(test_frame(tt, 2)->data), == ,5);
    g_assert_cmpuint(sent->len, == ,len);
    g_assert_cmpint(memcmp(sent->data, big, len), == ,0);

    /* The response in segments, out of order */
    tt->events->response(0, (int)id, 104, 0, big + SLSI_SEGMENT_MAX,
        SLSI_SEGMENT_MAX, 1, len, tt->events_data);
    tt->events->response(0, (int)id, 104, 0, big + 2 * SLSI_SEGMENT_MAX,
        5, 2, len, tt->events_data);
    g_assert_cmpint(r.calls, == ,0);
    tt->events->response(0, (int)id, 104, 0, big, SLSI_SEGMENT_MAX, 0,
        len, tt->events_data);
    g_assert_cmpint(r.calls, == ,1);
    g_assert_cmpint(r.status, == ,0);
    g_assert_cmpuint(r.data->len, == ,len);
    g_assert_cmpint(memcmp(r.data->data, big, len), == ,0);

    /* Exactly one segment's worth goes unsegmented */
    g_ptr_array_set_size(tt->frames, 0);
    id = slsi_radio_ext_request(ext, 0, 104, big, SLSI_SEGMENT_MAX, NULL,
        NULL, NULL);
    g_assert_cmpuint(tt->frames->len, == ,1);
    g_assert_cmpint(test_frame(tt, 0)->seg_index, == ,SLSI_NO_SEGMENT);

    /* Two exact segments: no empty third one */
    g_ptr_array_set_size(tt->frames, 0);
    slsi_radio_ext_request(ext, 0, 104, big, 2 * SLSI_SEGMENT_MAX, NULL,
        NULL, NULL);
    g_assert_cmpuint(tt->frames->len, == ,2);
    g_assert_cmpuint(g_bytes_get_size(test_frame(tt, 1)->data), == ,
        SLSI_SEGMENT_MAX);

    test_response_clear(&r);
    g_byte_array_unref(sent);
    g_free(big);
    slsi_radio_ext_unref(ext);
}

static
void
test_response_bad_segments(
    void)
{
    TestTransport* tt = test_transport_new();
    SlsiRadioExt* ext = slsi_radio_ext_new(&tt->t);
    static const guint8 part[8] = { 0 };
    TestResponse r;
    guint id;

    /* The same segment twice */
    memset(&r, 0, sizeof(r));
    id = slsi_radio_ext_request(ext, 0, 31, NULL, 0, test_response_func,
        NULL, &r);
    tt->events->response(0, (int)id, 31, 0, part, 8, 0, 16,
        tt->events_data);
    tt->events->response(0, (int)id, 31, 0, part, 8, 0, 16,
        tt->events_data);
    g_assert_cmpint(r.calls, == ,1);
    g_assert_cmpint(r.status, == ,SLSI_STATUS_SEND_FAILED);

    /* More bytes than the total */
    id = slsi_radio_ext_request(ext, 0, 31, NULL, 0, test_response_func,
        NULL, &r);
    tt->events->response(0, (int)id, 31, 0, part, 8, 0, 12,
        tt->events_data);
    tt->events->response(0, (int)id, 31, 0, part, 8, 1, 12,
        tt->events_data);
    g_assert_cmpint(r.calls, == ,2);
    g_assert_cmpint(r.status, == ,SLSI_STATUS_SEND_FAILED);

    /* A total that changes half way */
    id = slsi_radio_ext_request(ext, 0, 31, NULL, 0, test_response_func,
        NULL, &r);
    tt->events->response(0, (int)id, 31, 0, part, 8, 0, 16,
        tt->events_data);
    tt->events->response(0, (int)id, 31, 0, part, 8, 1, 24,
        tt->events_data);
    g_assert_cmpint(r.calls, == ,3);
    g_assert_cmpint(r.status, == ,SLSI_STATUS_SEND_FAILED);

    /* An absurd total */
    id = slsi_radio_ext_request(ext, 0, 31, NULL, 0, test_response_func,
        NULL, &r);
    tt->events->response(0, (int)id, 31, 0, part, 8, 0, 64 * 1024 * 1024,
        tt->events_data);
    g_assert_cmpint(r.calls, == ,4);
    g_assert_cmpint(r.status, == ,SLSI_STATUS_SEND_FAILED);

    test_response_clear(&r);
    slsi_radio_ext_unref(ext);
}

static
void
test_request_not_sent(
    void)
{
    TestTransport* tt = test_transport_new();
    SlsiRadioExt* ext = slsi_radio_ext_new(&tt->t);
    TestResponse r;

    memset(&r, 0, sizeof(r));

    /* Transport refuses: 0, no callback, destroy called */
    tt->fail_send = TRUE;
    g_assert_cmpuint(slsi_radio_ext_request(ext, 0, 100, NULL, 0,
        test_response_func, test_response_destroy, &r), == ,0);
    g_assert_cmpint(r.calls, == ,0);
    g_assert_cmpint(r.destroyed, == ,1);

    /* Not connected: the same */
    tt->fail_send = FALSE;
    tt->connected = FALSE;
    g_assert_false(slsi_radio_ext_is_connected(ext));
    g_assert_cmpuint(slsi_radio_ext_request(ext, 0, 100, NULL, 0,
        test_response_func, test_response_destroy, &r), == ,0);
    g_assert_cmpint(r.calls, == ,0);
    g_assert_cmpint(r.destroyed, == ,2);

    /* NULL ext */
    g_assert_cmpuint(slsi_radio_ext_request(NULL, 0, 100, NULL, 0,
        test_response_func, test_response_destroy, &r), == ,0);
    g_assert_cmpint(r.destroyed, == ,3);
    g_assert_false(slsi_radio_ext_is_connected(NULL));

    test_response_clear(&r);
    slsi_radio_ext_unref(ext);
}

static
void
test_request_answered_at_once(
    void)
{
    TestTransport* tt = test_transport_new();
    SlsiRadioExt* ext = slsi_radio_ext_new(&tt->t);
    TestResponse r;
    guint id;

    /* The response comes from inside send(): no timeout may be left */
    memset(&r, 0, sizeof(r));
    tt->answer_at_once = TRUE;
    id = slsi_radio_ext_request(ext, 0, 48, NULL, 0, test_response_func,
        test_response_destroy, &r);
    g_assert_cmpuint(id, != ,0);
    g_assert_cmpint(r.calls, == ,1);
    g_assert_cmpint(r.destroyed, == ,1);
    g_assert_cmpuint(r.data->len, == ,1);
    g_assert_false(g_main_context_iteration(NULL, FALSE));
    test_response_clear(&r);
    slsi_radio_ext_unref(ext);
}

static
gboolean
test_quit(
    gpointer loop)
{
    g_main_loop_quit(loop);
    return G_SOURCE_REMOVE;
}

static
void
test_timeout(
    void)
{
    TestTransport* tt = test_transport_new();
    SlsiRadioExt* ext = slsi_radio_ext_new(&tt->t);
    GMainLoop* loop = g_main_loop_new(NULL, FALSE);
    TestResponse r;
    guint id;

    memset(&r, 0, sizeof(r));
    slsi_radio_ext_set_timeout(ext, 10);
    id = slsi_radio_ext_request(ext, 0, 137, NULL, 0, test_response_func,
        test_response_destroy, &r);
    g_assert_cmpuint(id, != ,0);
    g_timeout_add(200, test_quit, loop);
    g_main_loop_run(loop);
    g_assert_cmpint(r.calls, == ,1);
    g_assert_cmpint(r.status, == ,SLSI_STATUS_TIMEOUT);
    g_assert_cmpint(r.destroyed, == ,1);

    /* A late response is dropped */
    tt->events->response(0, (int)id, 137, 0, NULL, 0, SLSI_NO_SEGMENT, 0,
        tt->events_data);
    g_assert_cmpint(r.calls, == ,1);

    test_response_clear(&r);
    g_main_loop_unref(loop);
    slsi_radio_ext_unref(ext);
}

static
void
test_connected_handler_func(
    SlsiRadioExt* ext,
    gboolean connected,
    void* user_data)
{
    int* count = user_data;

    (void)ext;
    *count += connected ? 1 : 100;
}

static
void
test_disconnect(
    void)
{
    TestTransport* tt = test_transport_new();
    SlsiRadioExt* ext = slsi_radio_ext_new(&tt->t);
    TestResponse r1, r2;
    TestInd ind;
    int conn = 0;
    gulong h;
    static const guint8 part[4] = { 1, 2, 3, 4 };

    memset(&r1, 0, sizeof(r1));
    memset(&r2, 0, sizeof(r2));
    memset(&ind, 0, sizeof(ind));
    h = slsi_radio_ext_add_connected_handler(ext,
        test_connected_handler_func, &conn);
    g_assert_cmpuint(h, != ,0);
    slsi_radio_ext_add_indication_handler(ext, SLSI_ANY_SLOT, 3016,
        test_ind_func, &ind);
    slsi_radio_ext_request(ext, 0, 121, NULL, 0, test_response_func,
        test_response_destroy, &r1);
    slsi_radio_ext_request(ext, 1, 121, NULL, 0, test_response_func,
        test_response_destroy, &r2);

    /* Half of a segmented indication, then rild dies */
    tt->events->indication(0, 3016, part, 4, 0, 8, tt->events_data);
    tt->connected = FALSE;
    tt->events->connected(FALSE, tt->events_data);
    g_assert_cmpint(conn, == ,100);
    g_assert_cmpint(r1.calls, == ,1);
    g_assert_cmpint(r1.status, == ,SLSI_STATUS_DISCONNECTED);
    g_assert_cmpint(r2.status, == ,SLSI_STATUS_DISCONNECTED);
    g_assert_cmpint(r1.destroyed + r2.destroyed, == ,2);

    /* Back: the old half is gone, a new whole message starts over */
    tt->connected = TRUE;
    tt->events->connected(TRUE, tt->events_data);
    g_assert_cmpint(conn, == ,101);
    tt->events->indication(0, 3016, part, 4, 1, 8, tt->events_data);
    g_assert_cmpint(ind.calls, == ,0);

    slsi_radio_ext_remove_handler(ext, h);
    tt->events->connected(TRUE, tt->events_data);
    g_assert_cmpint(conn, == ,101);

    test_response_clear(&r1);
    test_response_clear(&r2);
    test_ind_clear(&ind);
    slsi_radio_ext_unref(ext);
}

static
void
test_indications(
    void)
{
    TestTransport* tt = test_transport_new();
    SlsiRadioExt* ext = slsi_radio_ext_new(&tt->t);
    TestInd any, slot1, reg, other;
    gulong ids[4];
    static const guint8 payload[] = { 3, 0, 1 };

    memset(&any, 0, sizeof(any));
    memset(&slot1, 0, sizeof(slot1));
    memset(&reg, 0, sizeof(reg));
    memset(&other, 0, sizeof(other));
    ids[0] = slsi_radio_ext_add_indication_handler(ext, SLSI_ANY_SLOT,
        SLSI_ANY_MSG, test_ind_func, &any);
    ids[1] = slsi_radio_ext_add_indication_handler(ext, 1, SLSI_ANY_MSG,
        test_ind_func, &slot1);
    ids[2] = slsi_radio_ext_add_indication_handler(ext, SLSI_ANY_SLOT,
        3012, test_ind_func, &reg);
    ids[3] = slsi_radio_ext_add_indication_handler(ext, 0, 3011,
        test_ind_func, &other);
    g_assert_cmpuint(slsi_radio_ext_add_indication_handler(ext, 0, 1, NULL,
        NULL), == ,0);

    tt->events->indication(0, 3012, payload, sizeof(payload),
        SLSI_NO_SEGMENT, sizeof(payload), tt->events_data);
    g_assert_cmpint(any.calls, == ,1);
    g_assert_cmpint(slot1.calls, == ,0);
    g_assert_cmpint(reg.calls, == ,1);
    g_assert_cmpint(reg.slot, == ,0);
    g_assert_cmpuint(reg.msg_id, == ,3012);
    g_assert_cmpuint(reg.data->len, == ,3);
    g_assert_cmpint(other.calls, == ,0);

    tt->events->indication(1, 3011, payload, sizeof(payload),
        SLSI_NO_SEGMENT, sizeof(payload), tt->events_data);
    g_assert_cmpint(any.calls, == ,2);
    g_assert_cmpint(slot1.calls, == ,1);
    g_assert_cmpint(other.calls, == ,0);   /* slot 0 only */

    /* Nonsense ids are dropped */
    tt->events->indication(-1, 3011, payload, 1, SLSI_NO_SEGMENT, 1,
        tt->events_data);
    tt->events->indication(0, 0, payload, 1, SLSI_NO_SEGMENT, 1,
        tt->events_data);
    g_assert_cmpint(any.calls, == ,2);

    /* Segmented, two slots interleaved */
    tt->events->indication(0, 3016, payload, 2, 0, 3, tt->events_data);
    tt->events->indication(1, 3016, payload, 1, 0, 3, tt->events_data);
    g_assert_cmpint(any.calls, == ,2);
    tt->events->indication(0, 3016, payload + 2, 1, 1, 3, tt->events_data);
    g_assert_cmpint(any.calls, == ,3);
    g_assert_cmpint(any.slot, == ,0);
    g_assert_cmpint(memcmp(any.data->data, payload, 3), == ,0);
    tt->events->indication(1, 3016, payload + 1, 2, 1, 3, tt->events_data);
    g_assert_cmpint(any.calls, == ,4);
    g_assert_cmpint(any.slot, == ,1);
    g_assert_cmpint(memcmp(any.data->data, payload, 3), == ,0);

    /* A broken sequence is dropped; the next one works */
    tt->events->indication(0, 3016, payload, 2, 0, 3, tt->events_data);
    tt->events->indication(0, 3016, payload, 2, 0, 3, tt->events_data);
    g_assert_cmpint(any.calls, == ,4);
    tt->events->indication(0, 3016, payload, 3, 0, 3, tt->events_data);
    g_assert_cmpint(any.calls, == ,5);
    tt->events->indication(0, 3016, payload, 1, 0, 64 * 1024 * 1024,
        tt->events_data);
    g_assert_cmpint(any.calls, == ,5);

    slsi_radio_ext_remove_all_handlers(ext, ids);
    g_assert_cmpuint(ids[0], == ,0);
    tt->events->indication(0, 3012, payload, sizeof(payload),
        SLSI_NO_SEGMENT, sizeof(payload), tt->events_data);
    g_assert_cmpint(any.calls, == ,5);

    test_ind_clear(&any);
    test_ind_clear(&slot1);
    test_ind_clear(&reg);
    test_ind_clear(&other);
    slsi_radio_ext_unref(ext);
}

/* A handler that removes itself and another one while being called */
typedef struct test_remove_self {
    SlsiRadioExt* ext;
    gulong self;
    gulong other;
    int calls;
} TestRemoveSelf;

static
void
test_remove_self_func(
    SlsiRadioExt* ext,
    int slot,
    guint msg_id,
    const guint8* data,
    gsize len,
    void* user_data)
{
    TestRemoveSelf* t = user_data;

    (void)ext; (void)slot; (void)msg_id; (void)data; (void)len;
    t->calls++;
    slsi_radio_ext_remove_handler(t->ext, t->self);
    slsi_radio_ext_remove_handler(t->ext, t->other);
}

static
void
test_remove_in_handler(
    void)
{
    TestTransport* tt = test_transport_new();
    SlsiRadioExt* ext = slsi_radio_ext_new(&tt->t);
    TestRemoveSelf t;
    TestInd ind;

    memset(&ind, 0, sizeof(ind));
    t.ext = ext;
    t.calls = 0;
    t.self = slsi_radio_ext_add_indication_handler(ext, SLSI_ANY_SLOT,
        SLSI_ANY_MSG, test_remove_self_func, &t);
    t.other = slsi_radio_ext_add_indication_handler(ext, SLSI_ANY_SLOT,
        SLSI_ANY_MSG, test_ind_func, &ind);
    tt->events->indication(0, 3012, NULL, 0, SLSI_NO_SEGMENT, 0,
        tt->events_data);
    g_assert_cmpint(t.calls, == ,1);
    g_assert_cmpint(ind.calls, == ,0);  /* removed before its turn */
    tt->events->indication(0, 3012, NULL, 0, SLSI_NO_SEGMENT, 0,
        tt->events_data);
    g_assert_cmpint(t.calls, == ,1);
    test_ind_clear(&ind);
    slsi_radio_ext_unref(ext);
}

/* A response callback that drops the last reference */
static
void
test_unref_in_callback_func(
    SlsiRadioExt* ext,
    int status,
    const guint8* data,
    gsize len,
    void* user_data)
{
    (void)status; (void)data; (void)len;
    *(int*)user_data += 1;
    slsi_radio_ext_unref(ext);
}

static
void
test_unref_in_callback(
    void)
{
    TestTransport* tt = test_transport_new();
    SlsiRadioExt* ext = slsi_radio_ext_new(&tt->t);
    gboolean freed = FALSE;
    int calls = 0;
    guint id;

    tt->freed = &freed;
    id = slsi_radio_ext_request(ext, 0, 37, NULL, 0,
        test_unref_in_callback_func, NULL, &calls);
    tt->events->response(0, (int)id, 37, 0, NULL, 0, SLSI_NO_SEGMENT, 0,
        tt->events_data);
    g_assert_cmpint(calls, == ,1);
    g_assert_true(freed);
}

int
main(
    int argc,
    char* argv[])
{
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/msg/writer", test_writer);
    g_test_add_func("/msg/reader", test_reader);
    g_test_add_func("/radio_ext/request_response", test_request_response);
    g_test_add_func("/radio_ext/request_serials", test_request_serials);
    g_test_add_func("/radio_ext/request_segmented", test_request_segmented);
    g_test_add_func("/radio_ext/response_bad_segments",
        test_response_bad_segments);
    g_test_add_func("/radio_ext/request_not_sent", test_request_not_sent);
    g_test_add_func("/radio_ext/request_answered_at_once",
        test_request_answered_at_once);
    g_test_add_func("/radio_ext/timeout", test_timeout);
    g_test_add_func("/radio_ext/disconnect", test_disconnect);
    g_test_add_func("/radio_ext/indications", test_indications);
    g_test_add_func("/radio_ext/remove_in_handler", test_remove_in_handler);
    g_test_add_func("/radio_ext/unref_in_callback", test_unref_in_callback);
    return g_test_run();
}
