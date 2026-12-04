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

#ifndef SLSI_MSG_H
#define SLSI_MSG_H

/*
 * The payloads the modem's IMS stack takes through radioExternal are packed
 * little-endian structures with fixed-size byte arrays. SlsiWriter builds
 * one, SlsiReader takes one apart and never reads past its end: a read that
 * does not fit fails, and so does every read after it.
 */

#include <glib.h>

typedef struct slsi_writer {
    GByteArray* buf;
} SlsiWriter;

void slsi_writer_init(SlsiWriter* w);
guint8* slsi_writer_free(SlsiWriter* w, gsize* len); /* returns the bytes */
void slsi_writer_clear(SlsiWriter* w);
gsize slsi_writer_size(const SlsiWriter* w);
void slsi_writer_u8(SlsiWriter* w, guint v);
void slsi_writer_u16(SlsiWriter* w, guint v);
void slsi_writer_u32(SlsiWriter* w, guint32 v);
void slsi_writer_bytes(SlsiWriter* w, const void* data, gsize len);
void slsi_writer_zeros(SlsiWriter* w, gsize len);

/* len bytes: as much of str as fits, zero padded */
void slsi_writer_fixed_str(SlsiWriter* w, const char* str, gsize len);

typedef struct slsi_reader {
    const guint8* ptr;
    const guint8* end;
    gboolean failed;
} SlsiReader;

void slsi_reader_init(SlsiReader* r, const void* data, gsize len);
gboolean slsi_reader_u8(SlsiReader* r, guint* v);
gboolean slsi_reader_u16(SlsiReader* r, guint* v);
gboolean slsi_reader_u32(SlsiReader* r, guint32* v);
gboolean slsi_reader_bytes(SlsiReader* r, gsize len, const guint8** data);
gboolean slsi_reader_skip(SlsiReader* r, gsize len);

/* len bytes holding a string up to its first NUL; returns a new string */
gboolean slsi_reader_fixed_str(SlsiReader* r, gsize len, char** str);
gsize slsi_reader_left(const SlsiReader* r);
gboolean slsi_reader_ok(const SlsiReader* r);

#endif /* SLSI_MSG_H */
