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

#include "slsi_msg.h"

#include <string.h>

void
slsi_writer_init(
    SlsiWriter* w)
{
    w->buf = g_byte_array_new();
}

guint8*
slsi_writer_free(
    SlsiWriter* w,
    gsize* len)
{
    guint8* data;

    *len = w->buf->len;
    data = g_byte_array_free(w->buf, FALSE);
    w->buf = NULL;
    return data;
}

void
slsi_writer_clear(
    SlsiWriter* w)
{
    if (w->buf) {
        g_byte_array_unref(w->buf);
        w->buf = NULL;
    }
}

gsize
slsi_writer_size(
    const SlsiWriter* w)
{
    return w->buf->len;
}

void
slsi_writer_u8(
    SlsiWriter* w,
    guint v)
{
    const guint8 b = (guint8)(v & 0xff);

    g_byte_array_append(w->buf, &b, 1);
}

void
slsi_writer_u16(
    SlsiWriter* w,
    guint v)
{
    const guint8 b[2] = { (guint8)(v & 0xff), (guint8)((v >> 8) & 0xff) };

    g_byte_array_append(w->buf, b, sizeof(b));
}

void
slsi_writer_u32(
    SlsiWriter* w,
    guint32 v)
{
    const guint8 b[4] = {
        (guint8)(v & 0xff), (guint8)((v >> 8) & 0xff),
        (guint8)((v >> 16) & 0xff), (guint8)((v >> 24) & 0xff)
    };

    g_byte_array_append(w->buf, b, sizeof(b));
}

void
slsi_writer_bytes(
    SlsiWriter* w,
    const void* data,
    gsize len)
{
    if (len) {
        g_byte_array_append(w->buf, data, (guint)len);
    }
}

void
slsi_writer_zeros(
    SlsiWriter* w,
    gsize len)
{
    const guint old = w->buf->len;

    g_byte_array_set_size(w->buf, (guint)(old + len));
    memset(w->buf->data + old, 0, len);
}

void
slsi_writer_fixed_str(
    SlsiWriter* w,
    const char* str,
    gsize len)
{
    const gsize n = str ? MIN(strlen(str), len) : 0;

    slsi_writer_bytes(w, str, n);
    slsi_writer_zeros(w, len - n);
}

void
slsi_reader_init(
    SlsiReader* r,
    const void* data,
    gsize len)
{
    r->ptr = data;
    r->end = r->ptr ? r->ptr + len : NULL;
    r->failed = FALSE;
}

gsize
slsi_reader_left(
    const SlsiReader* r)
{
    return r->failed ? 0 : (gsize)(r->end - r->ptr);
}

gboolean
slsi_reader_ok(
    const SlsiReader* r)
{
    return !r->failed;
}

static
const guint8*
slsi_reader_take(
    SlsiReader* r,
    gsize len)
{
    const guint8* p;

    if (r->failed || slsi_reader_left(r) < len) {
        r->failed = TRUE;
        return NULL;
    }
    p = r->ptr;
    r->ptr += len;
    return p;
}

gboolean
slsi_reader_u8(
    SlsiReader* r,
    guint* v)
{
    const guint8* p = slsi_reader_take(r, 1);

    if (p) {
        if (v) *v = p[0];
        return TRUE;
    }
    return FALSE;
}

gboolean
slsi_reader_u16(
    SlsiReader* r,
    guint* v)
{
    const guint8* p = slsi_reader_take(r, 2);

    if (p) {
        if (v) *v = (guint)p[0] | ((guint)p[1] << 8);
        return TRUE;
    }
    return FALSE;
}

gboolean
slsi_reader_u32(
    SlsiReader* r,
    guint32* v)
{
    const guint8* p = slsi_reader_take(r, 4);

    if (p) {
        if (v) {
            *v = (guint32)p[0] | ((guint32)p[1] << 8) |
                ((guint32)p[2] << 16) | ((guint32)p[3] << 24);
        }
        return TRUE;
    }
    return FALSE;
}

gboolean
slsi_reader_bytes(
    SlsiReader* r,
    gsize len,
    const guint8** data)
{
    const guint8* p = slsi_reader_take(r, len);

    if (p || !len) {
        if (data) *data = p;
        return !r->failed;
    }
    return FALSE;
}

gboolean
slsi_reader_skip(
    SlsiReader* r,
    gsize len)
{
    return slsi_reader_bytes(r, len, NULL);
}

gboolean
slsi_reader_fixed_str(
    SlsiReader* r,
    gsize len,
    char** str)
{
    const guint8* p = slsi_reader_take(r, len);

    if (p || !len) {
        if (str) {
            const guint8* nul = len ? memchr(p, 0, len) : NULL;

            *str = len ? g_strndup((const char*)p, nul ?
                (gsize)(nul - p) : len) : g_strdup("");
        }
        return !r->failed;
    }
    if (str) *str = NULL;
    return FALSE;
}
