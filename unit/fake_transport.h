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

#ifndef FAKE_TRANSPORT_H
#define FAKE_TRANSPORT_H

/* An SlsiTransport that records what is sent and lets tests answer */

#include "slsi_transport.h"


typedef struct test_frame {
    int serial;
    int msg_id;
    int slot;
    GBytes* data;
    int seg_index;
    gsize total_len;
    gboolean answered;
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

TestTransport* test_transport_new(void);
TestFrame* test_frame(TestTransport* tt, guint i);

/* The last frame with this msg_id, NULL if none */
TestFrame* test_transport_find(TestTransport* tt, int msg_id);
guint test_transport_count(TestTransport* tt, int msg_id);
void test_transport_clear(TestTransport* tt);

/* Answers a frame; error 0 is success */
void test_transport_respond(TestTransport* tt, const TestFrame* f,
    int error, const void* data, gsize len);
/* Answers every unanswered frame with this msg_id (all if 0) */
guint test_transport_respond_all(TestTransport* tt, int msg_id, int error);
void test_transport_indicate(TestTransport* tt, int slot, int msg_id,
    const void* data, gsize len);
void test_transport_set_connected(TestTransport* tt, gboolean connected);

#endif /* FAKE_TRANSPORT_H */
