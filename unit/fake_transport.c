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

#include "fake_transport.h"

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

TestFrame*
test_frame(
    TestTransport* tt,
    guint i)
{
    g_assert_cmpuint(i, < ,tt->frames->len);
    return g_ptr_array_index(tt->frames, i);
}

TestFrame*
test_transport_find(
    TestTransport* tt,
    int msg_id)
{
    guint i;

    for (i = tt->frames->len; i > 0; i--) {
        TestFrame* f = g_ptr_array_index(tt->frames, i - 1);

        if (f->msg_id == msg_id) {
            return f;
        }
    }
    return NULL;
}

guint
test_transport_count(
    TestTransport* tt,
    int msg_id)
{
    guint i, n = 0;

    for (i = 0; i < tt->frames->len; i++) {
        const TestFrame* f = g_ptr_array_index(tt->frames, i);

        if (f->msg_id == msg_id) {
            n++;
        }
    }
    return n;
}

void
test_transport_clear(
    TestTransport* tt)
{
    g_ptr_array_set_size(tt->frames, 0);
}

void
test_transport_respond(
    TestTransport* tt,
    const TestFrame* f,
    int error,
    const void* data,
    gsize len)
{
    ((TestFrame*)f)->answered = TRUE;
    tt->events->response(f->slot, f->serial, f->msg_id, error, data, len,
        SLSI_NO_SEGMENT, len, tt->events_data);
}

guint
test_transport_respond_all(
    TestTransport* tt,
    int msg_id,
    int error)
{
    static const guint8 ok[] = { 0 };
    guint i, n = 0;

    /* Answering may send more frames; those are left alone */
    const guint len = tt->frames->len;

    for (i = 0; i < len && i < tt->frames->len; i++) {
        TestFrame* f = g_ptr_array_index(tt->frames, i);

        if (!f->answered && (!msg_id || f->msg_id == msg_id)) {
            test_transport_respond(tt, f, error, ok, sizeof(ok));
            n++;
        }
    }
    return n;
}

void
test_transport_indicate(
    TestTransport* tt,
    int slot,
    int msg_id,
    const void* data,
    gsize len)
{
    tt->events->indication(slot, msg_id, data, len, SLSI_NO_SEGMENT, len,
        tt->events_data);
}

void
test_transport_set_connected(
    TestTransport* tt,
    gboolean connected)
{
    tt->connected = connected;
    tt->events->connected(connected, tt->events_data);
}
