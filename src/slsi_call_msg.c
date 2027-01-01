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

#include "slsi_call_msg.h"
#include "slsi_msg.h"

#include <string.h>

#define CALL_SDP_MAX 1750
#define CALL_USSD_MAX 32
#define DISPLAY_NAME_MAX 129
#define SIP_DUMP_MAX 8192
#define MSD_SIZE 140
#define ECC_NONE 255

static
GBytes*
slsi_call_msg_take(
    SlsiWriter* w)
{
    gsize len;
    guint8* data = slsi_writer_free(w, &len);

    return g_bytes_new_take(data, len);
}

GBytes*
slsi_call_msg_dial(
    SLSI_PROTOCOL protocol,
    const char* number,
    guint clir)
{
    const gsize n = number ? MIN(strlen(number), SLSI_CALL_NUMBER_MAX) : 0;
    SlsiWriter w;

    /* RilReqDial, 673 bytes (protocol 1) or 679 */
    slsi_writer_init(&w);
    slsi_writer_u16(&w, SLSI_CALL_TYPE_VOICE);
    slsi_writer_u8(&w, clir);
    slsi_writer_u16(&w, (guint)n);
    slsi_writer_bytes(&w, number, n);
    slsi_writer_zeros(&w, SLSI_CALL_NUMBER_MAX - n);
    slsi_writer_u8(&w, 0);              /* cug_call */
    slsi_writer_u8(&w, 0);              /* cug_index */
    slsi_writer_u8(&w, 0);              /* cug_info */
    slsi_writer_u8(&w, 0);              /* tty */
    slsi_writer_u8(&w, ECC_NONE);
    slsi_writer_u8(&w, 0);              /* ussd_language */
    slsi_writer_u8(&w, 0);              /* ussd_len */
    slsi_writer_u16(&w, 0);             /* video_rtp_port */
    slsi_writer_u16(&w, 0xffff);        /* dialog_info_id: none */
    slsi_writer_u8(&w, 0);              /* is_pulled_call */
    slsi_writer_u8(&w, 0);              /* ecall_variant */
    slsi_writer_u8(&w, 0);              /* msd_len */
    slsi_writer_zeros(&w, MSD_SIZE);
    slsi_writer_u8(&w, 0);              /* geolocation_support */
    if (protocol >= SLSI_PROTOCOL_2) {
        slsi_writer_u8(&w, 0);          /* (always 0) */
        slsi_writer_u8(&w, 0);          /* ecall_ui */
        slsi_writer_u32(&w, 0);         /* emergency_urn_len, no URN */
    }
    return slsi_call_msg_take(&w);
}

GBytes*
slsi_call_msg_answer(
    void)
{
    SlsiWriter w;

    /* RilReqAnswer: call_type, media_direction (audio send+receive) */
    slsi_writer_init(&w);
    slsi_writer_u16(&w, SLSI_CALL_TYPE_VOICE);
    slsi_writer_u16(&w, 1);
    slsi_writer_u16(&w, 0);             /* video_rtp_port */
    return slsi_call_msg_take(&w);
}

GBytes*
slsi_call_msg_hangup(
    guint call_id,
    guint reason)
{
    SlsiWriter w;

    /* RilReqHangup: call_id, call_type (always 1), rel_reason */
    slsi_writer_init(&w);
    slsi_writer_u8(&w, call_id);
    slsi_writer_u8(&w, 1);
    slsi_writer_u8(&w, reason);
    return slsi_call_msg_take(&w);
}

GBytes*
slsi_call_msg_manage(
    guint ss_type,
    guint call_id)
{
    SlsiWriter w;

    slsi_writer_init(&w);
    slsi_writer_u8(&w, ss_type);
    slsi_writer_u8(&w, call_id);
    return slsi_call_msg_take(&w);
}

GBytes*
slsi_call_msg_dtmf(
    guint call_id,
    char digit)
{
    SlsiWriter w;

    /*
     * RilReqSendDtmf: call_id, dtmf_type, the ASCII digit. A stop with
     * nothing started is refused (status 1).
     */
    slsi_writer_init(&w);
    slsi_writer_u8(&w, call_id);
    slsi_writer_u8(&w, SLSI_DTMF_SEND);
    slsi_writer_u8(&w, (guint8)digit);
    return slsi_call_msg_take(&w);
}

GBytes*
slsi_call_msg_frame_time(
    guint64 now_ms)
{
    SlsiWriter w;

    /* RilReqSetFrameTime: call_id (not set), operation 2 (NTP), time */
    slsi_writer_init(&w);
    slsi_writer_u8(&w, 0);
    slsi_writer_u8(&w, 2);
    slsi_writer_u32(&w, (guint32)(now_ms & 0xffffffff));
    slsi_writer_u32(&w, (guint32)(now_ms >> 32));
    return slsi_call_msg_take(&w);
}

GBytes*
slsi_call_msg_media_state(
    SLSI_PROTOCOL protocol,
    guint call_id)
{
    SlsiWriter w;

    /* RilReqMediaStateInd: call_id, is_active/state (always 1) */
    slsi_writer_init(&w);
    slsi_writer_u8(&w, call_id);
    slsi_writer_u8(&w, 1);
    if (protocol >= SLSI_PROTOCOL_2) {
        /* What MediaAdaptor.sendMediaInd leaves: no action, no RTP */
        slsi_writer_u8(&w, 0);          /* action */
        slsi_writer_u8(&w, 0);          /* rtp_context_present */
        slsi_writer_zeros(&w, 8 + 8 + 4);   /* ssrc, timestamp, seq */
    }
    return slsi_call_msg_take(&w);
}

GBytes*
slsi_call_msg_deflect(
    guint call_id,
    const char* number)
{
    const gsize n = number ? MIN(strlen(number), SLSI_CALL_DEFLECT_MAX) : 0;
    SlsiWriter w;

    /* RilReqCallDeflection: call_id, is_enable, num_len, number[60] */
    slsi_writer_init(&w);
    slsi_writer_u8(&w, call_id);
    slsi_writer_u8(&w, 1);
    slsi_writer_u8(&w, (guint)n);
    slsi_writer_bytes(&w, number, n);
    slsi_writer_zeros(&w, SLSI_CALL_DEFLECT_MAX - n);
    return slsi_call_msg_take(&w);
}

static
GBytes*
slsi_call_msg_conf_user(
    guint op,
    guint conf_id,
    guint call_id,
    const char* number)
{
    const gsize n = number ? MIN(strlen(number),
        SLSI_CONF_USER_NUMBER_MAX) : 0;
    SlsiWriter w;

    /*
     * RilReqConfCallAddRemoveUser: operation, conf_call_id, the number of
     * participants, then for each: number_len, call_id, number[513].
     * Shannon's service adds and removes one at a time.
     */
    slsi_writer_init(&w);
    slsi_writer_u8(&w, op);
    slsi_writer_u8(&w, conf_id);
    slsi_writer_u16(&w, 1);
    slsi_writer_u32(&w, (guint32)n);
    slsi_writer_u8(&w, call_id);
    slsi_writer_fixed_str(&w, number, SLSI_CONF_USER_NUMBER_MAX);
    return slsi_call_msg_take(&w);
}

GBytes*
slsi_call_msg_conf_add(
    guint conf_id,
    guint call_id,
    const char* number)
{
    return slsi_call_msg_conf_user(SLSI_CONF_USER_ADD, conf_id, call_id,
        number);
}

GBytes*
slsi_call_msg_conf_remove(
    guint conf_id,
    guint call_id,
    const char* number)
{
    return slsi_call_msg_conf_user(SLSI_CONF_USER_REMOVE, conf_id, call_id,
        number);
}

GBytes*
slsi_call_msg_transfer(
    guint call_id,
    guint target_id)
{
    SlsiWriter w;

    /* RilReqCallTransfer: call_id, target_call_id, type, num_len, number */
    slsi_writer_init(&w);
    slsi_writer_u8(&w, call_id);
    slsi_writer_u8(&w, target_id);
    slsi_writer_u8(&w, SLSI_TRANSFER_CONSULTATIVE);
    slsi_writer_u16(&w, 0);
    slsi_writer_zeros(&w, SLSI_CALL_TRANSFER_MAX);
    return slsi_call_msg_take(&w);
}

/*==========================================================================*
 * Indications
 *==========================================================================*/

/* Length, then the bytes; Shannon's reader takes at most max of them */
static
gboolean
slsi_call_read_str(
    SlsiReader* r,
    gboolean u16_len,
    gsize max,
    char** out)
{
    guint len;
    const guint8* bytes;

    if (u16_len ? slsi_reader_u16(r, &len) : slsi_reader_u8(r, &len)) {
        len = MIN(len, max);
        if (slsi_reader_bytes(r, len, &bytes)) {
            if (out) {
                *out = len ? g_strndup((const char*)bytes, len) :
                    g_strdup("");
            }
            return TRUE;
        }
    }
    return FALSE;
}

static
gboolean
slsi_call_skip_str(
    SlsiReader* r,
    gboolean u16_len,
    gsize max)
{
    return slsi_call_read_str(r, u16_len, max, NULL);
}

gboolean
slsi_call_msg_parse_ring(
    const guint8* data,
    gsize len,
    SlsiCallRing* out)
{
    SlsiReader r;

    memset(out, 0, sizeof(*out));
    slsi_reader_init(&r, data, len);
    slsi_reader_u16(&r, &out->call_type);
    slsi_reader_u8(&r, &out->call_id);
    if (!slsi_reader_ok(&r) ||
        !slsi_call_read_str(&r, TRUE, SLSI_CALL_NUMBER_MAX, &out->number)) {
        slsi_call_ring_clear(out);
        return FALSE;
    }

    /*
     * The rest is there for a while; a short one is taken as far as it
     * goes. The display name and the autodrop cause are what we want.
     */
    if (slsi_call_skip_str(&r, TRUE, CALL_SDP_MAX) &&
        slsi_reader_skip(&r, 1) &&                  /* ussd_language */
        slsi_call_skip_str(&r, FALSE, CALL_USSD_MAX) &&
        slsi_reader_skip(&r, 3)) {                  /* alerting, ...focus */
        char* name = NULL;

        if (slsi_reader_left(&r) &&
            slsi_call_read_str(&r, FALSE, DISPLAY_NAME_MAX, &name)) {
            guint32 dump_len;

            if (name[0]) {
                /* Shannon's service drops backslashes */
                char* d = name;
                const char* s;

                for (s = name; *s; s++) {
                    if (*s != '\\') {
                        *d++ = *s;
                    }
                }
                *d = 0;
                out->name = name;
            } else {
                g_free(name);
            }
            if (slsi_reader_skip(&r, 1) &&          /* verstat */
                slsi_reader_left(&r) >= 4 &&
                slsi_reader_u32(&r, &dump_len) &&
                slsi_reader_skip(&r, MIN(dump_len, SIP_DUMP_MAX)) &&
                slsi_reader_left(&r)) {
                slsi_reader_u8(&r, &out->release_cause);
            }
        }
    }
    return TRUE;
}

void
slsi_call_ring_clear(
    SlsiCallRing* ring)
{
    g_free(ring->number);
    g_free(ring->name);
    ring->number = ring->name = NULL;
}

gboolean
slsi_call_msg_parse_status(
    const guint8* data,
    gsize len,
    SlsiCallStatus* out)
{
    SlsiReader r;
    guint mpty = 0, users = 0, i;

    memset(out, 0, sizeof(*out));
    slsi_reader_init(&r, data, len);
    slsi_reader_u16(&r, &out->call_type);
    slsi_reader_u8(&r, &out->call_id);
    slsi_reader_u8(&r, &out->state);
    slsi_reader_u8(&r, &mpty);
    slsi_reader_u8(&r, &users);
    if (!slsi_reader_ok(&r)) {
        return FALSE;
    }
    out->mpty = (mpty == 1);
    if (out->mpty && users) {
        out->members = g_new0(SlsiCallMember, users);
        for (i = 0; i < users; i++) {
            SlsiCallMember* m = out->members + i;

            out->n_members = i + 1;
            if (!slsi_reader_u8(&r, &m->call_id) ||
                !slsi_reader_u8(&r, &m->state) ||
                !slsi_call_read_str(&r, TRUE, SLSI_CALL_NUMBER_MAX,
                    &m->uri)) {
                slsi_call_status_clear(out);
                return FALSE;
            }
        }
    }
    slsi_reader_skip(&r, 1);                    /* state_reason */
    if (!slsi_reader_u8(&r, &out->end_cause)) {
        slsi_call_status_clear(out);
        return FALSE;
    }

    /* The rest is for the log and the number of a call started elsewhere */
    if (slsi_reader_skip(&r, 1) &&              /* ecc_category */
        slsi_call_skip_str(&r, TRUE, CALL_SDP_MAX) &&
        slsi_reader_skip(&r, 2) &&              /* media_direction */
        slsi_call_skip_str(&r, TRUE, SLSI_CALL_NUMBER_MAX) &&
        slsi_reader_skip(&r, 2 + 1) &&          /* flags, ecbm */
        slsi_call_read_str(&r, TRUE, SLSI_CALL_NUMBER_MAX,
            &out->called_party) &&
        slsi_reader_skip(&r, 4 + 1) &&          /* audio_quality, ? */
        slsi_reader_u16(&r, &out->sip_code)) {
        guint headers;

        if (!out->called_party[0]) {
            g_free(out->called_party);
            out->called_party = NULL;
        }
        if (slsi_reader_left(&r) && slsi_reader_u8(&r, &headers)) {
            GString* reason = g_string_new(NULL);

            for (i = 0; i < headers; i++) {
                char* protocol = NULL;
                char* text = NULL;
                guint32 cause;

                if (slsi_call_read_str(&r, FALSE, 255, &protocol) &&
                    slsi_reader_u32(&r, &cause) &&
                    slsi_call_read_str(&r, TRUE, 0xffff, &text)) {
                    g_string_append_printf(reason, "%s%s %d%s%s",
                        reason->len ? ", " : "", g_strstrip(protocol),
                        (gint32)cause, text[0] ? " " : "", text);
                }
                g_free(protocol);
                g_free(text);
            }
            if (reason->len) {
                out->reason = g_string_free(reason, FALSE);
            } else {
                g_string_free(reason, TRUE);
            }
        }
    } else {
        g_free(out->called_party);
        out->called_party = NULL;
        out->sip_code = 0;
    }
    return TRUE;
}

void
slsi_call_status_clear(
    SlsiCallStatus* status)
{
    guint i;

    for (i = 0; i < status->n_members; i++) {
        g_free(status->members[i].uri);
    }
    g_free(status->members);
    g_free(status->called_party);
    g_free(status->reason);
    status->members = NULL;
    status->n_members = 0;
    status->called_party = NULL;
    status->reason = NULL;
}

gboolean
slsi_call_msg_parse_manage_resp(
    const guint8* data,
    gsize len,
    SlsiCallManage* out)
{
    SlsiReader r;

    memset(out, 0, sizeof(*out));
    slsi_reader_init(&r, data, len);
    slsi_reader_u8(&r, &out->result);
    slsi_reader_u8(&r, &out->call_id);
    slsi_reader_u8(&r, &out->error);
    return slsi_reader_ok(&r);
}

gboolean
slsi_call_msg_parse_manage_ind(
    const guint8* data,
    gsize len,
    SlsiCallManage* out)
{
    SlsiReader r;

    memset(out, 0, sizeof(*out));
    slsi_reader_init(&r, data, len);
    slsi_reader_u8(&r, &out->result);
    slsi_reader_u8(&r, &out->call_id);
    slsi_reader_u8(&r, &out->error);
    slsi_reader_u8(&r, &out->ss_type);
    return slsi_reader_ok(&r);
}

gboolean
slsi_call_msg_parse_ssn(
    const guint8* data,
    gsize len,
    guint* call_id,
    guint* indication)
{
    SlsiReader r;

    slsi_reader_init(&r, data, len);
    slsi_reader_u8(&r, call_id);
    slsi_reader_u8(&r, indication);
    return slsi_reader_ok(&r);
}

gboolean
slsi_call_msg_parse_ringback(
    const guint8* data,
    gsize len,
    gboolean* local)
{
    SlsiReader r;
    guint32 state;

    slsi_reader_init(&r, data, len);
    if (slsi_reader_u32(&r, &state)) {
        *local = (state == 1);
        return TRUE;
    }
    return FALSE;
}

gboolean
slsi_call_msg_parse_transfer_rsp(
    const guint8* data,
    gsize len,
    gboolean* ok)
{
    SlsiReader r;
    guint call_id, result;

    /* call_id, result (0 = success), error */
    slsi_reader_init(&r, data, len);
    slsi_reader_u8(&r, &call_id);
    slsi_reader_u8(&r, &result);
    if (slsi_reader_ok(&r)) {
        *ok = (result == 0);
        return TRUE;
    }
    return FALSE;
}

gboolean
slsi_call_msg_parse_transfer_ind(
    const guint8* data,
    gsize len,
    gboolean* ok)
{
    SlsiReader r;
    guint call_id, actor, status;

    /* call_id, ect_actor_type, status: 0 initiated, 1 done, 2 failed */
    slsi_reader_init(&r, data, len);
    slsi_reader_u8(&r, &call_id);
    slsi_reader_u8(&r, &actor);
    slsi_reader_u8(&r, &status);
    if (slsi_reader_ok(&r) && (status == 1 || status == 2)) {
        *ok = (status == 1);
        return TRUE;
    }
    return FALSE;
}

gboolean
slsi_call_msg_srvcc_done(
    const guint8* data,
    gsize len)
{
    /* ho_type 1 (SRVCC), ho_status 1 (completed) */
    return len >= 2 && data[0] == 1 && data[1] == 1;
}

char*
slsi_call_number(
    const char* uri,
    gboolean* international)
{
    const char* s = uri ? uri : "";
    const char* end;

    *international = FALSE;
    if (!g_ascii_strncasecmp(s, "tel:", 4) ||
        !g_ascii_strncasecmp(s, "sip:", 4)) {
        s += 4;
    } else if (!g_ascii_strncasecmp(s, "sips:", 5)) {
        s += 5;
    }
    /* Parameters and the host go */
    for (end = s; *end && *end != ';' && *end != '@'; end++);
    if (!g_ascii_strncasecmp(s, "anonymous", 9)) {
        return g_strdup("");
    }
    if (*s == '+') {
        *international = TRUE;
        s++;
    }
    return g_strndup(s, end - s);
}
