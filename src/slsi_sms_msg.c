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

#include "slsi_sms_msg.h"
#include "slsi_msg.h"

#include <string.h>

SLSI_SMS_STATUS
slsi_sms_status(
    int error_code)
{
    switch (error_code) {
    case SLSI_SMS_ERROR_NONE:
        return SLSI_SMS_SENT;
    case SLSI_SMS_ERROR_SEND_FAIL_RETRY:
    case SLSI_SMS_ERROR_TEMP_FAILURE:
        return SLSI_SMS_ERROR_RETRY;
    case SLSI_SMS_ERROR_INTERWORKING_UNSPECIFIED:
        return SLSI_SMS_ERROR;
    default:
        /* Including FDN, which Shannon's service passes on as such */
        return SLSI_SMS_ERROR_FALLBACK;
    }
}

GBytes*
slsi_sms_msg_send(
    SLSI_PROTOCOL protocol,
    const guint8* sca,
    gsize sca_len,
    const guint8* tpdu,
    gsize tpdu_len)
{
    /* No SC address: Shannon's service sends a bare type of number */
    static const guint8 no_sca[] = { 0x01, 0x81 };
    SlsiWriter w;
    guint8* data;
    gsize n;

    if (!sca || sca_len < 2 || sca[0] < 1 || sca[0] >= sca_len) {
        sca = no_sca;
    }
    /* Without its length octet, at most 12 bytes */
    n = MIN(sca[0], SLSI_SMS_SCA_MAX);
    tpdu_len = MIN(tpdu_len, SLSI_SMS_TPDU_MAX);

    slsi_writer_init(&w);
    slsi_writer_u8(&w, (guint)n);
    slsi_writer_bytes(&w, sca + 1, n);
    slsi_writer_zeros(&w, SLSI_SMS_SCA_MAX - n);
    slsi_writer_u8(&w, (guint)tpdu_len);
    slsi_writer_bytes(&w, tpdu, tpdu_len);
    slsi_writer_zeros(&w, SLSI_SMS_TPDU_MAX - tpdu_len);
    slsi_writer_u8(&w, 0);      /* sms_type: normal, not emergency */
    if (protocol >= SLSI_PROTOCOL_2) {
        slsi_writer_u8(&w, 0);  /* geolocation_support */
    }
    data = slsi_writer_free(&w, &n);
    return g_bytes_new_take(data, n);
}

static
int
slsi_sms_bcd_digit(
    char c)
{
    if (c >= '0' && c <= '9') {
        return c - '0';
    } else if (c == '*') {
        return 0x0a;
    } else if (c == '#') {
        return 0x0b;
    } else {
        return -1;
    }
}

gsize
slsi_sms_sca_from_number(
    const char* number,
    guint8 out[SLSI_SMS_SCA_MAX + 1])
{
    /* After the type of address, two digits to an octet */
    const guint max_digits = (SLSI_SMS_SCA_MAX - 1) * 2;
    gboolean intl = FALSE;
    guint ndigits = 0;
    const char* p;

    memset(out, 0, SLSI_SMS_SCA_MAX + 1);
    /*
     * The network portion: digits, '*' and '#', and a '+' only before
     * any of them (PhoneNumberUtils.extractNetworkPortion). A pause or
     * wait (',' ';') ends it; anything else is left out.
     */
    for (p = number ? number : ""; *p && *p != ',' && *p != ';'; p++) {
        const int d = slsi_sms_bcd_digit(*p);

        if (*p == '+' && !intl && !ndigits) {
            intl = TRUE;
        } else if (d >= 0 && ndigits < max_digits) {
            out[2 + ndigits / 2] |= (ndigits & 1) ? (d << 4) : d;
            ndigits++;
        }
    }
    if (ndigits & 1) {
        out[2 + ndigits / 2] |= 0xf0;
    }
    out[1] = intl ? 0x91 : 0x81;
    out[0] = 1 + (ndigits + 1) / 2;
    return 1 + out[0];
}

gboolean
slsi_sms_msg_parse_send_result(
    const guint8* data,
    gsize len,
    SlsiSmsSendResult* out)
{
    out->msg_ref = 0;
    out->error_code = SLSI_SMS_ERROR_NONE;
    if (len > 3) {
        SlsiReader r;
        guint32 ref, error;

        /* msg_ref, ack_pdu_len, ack_pdu[244], error_code */
        slsi_reader_init(&r, data, len);
        slsi_reader_u32(&r, &ref);
        slsi_reader_skip(&r, 1 + SLSI_SMS_TPDU_MAX);
        slsi_reader_u32(&r, &error);
        if (!slsi_reader_ok(&r)) {
            return FALSE;
        }
        out->msg_ref = ref & 0xff;
        out->error_code = (gint32)error;
    }
    return TRUE;
}

gboolean
slsi_sms_msg_parse_new(
    const guint8* data,
    gsize len,
    SlsiSmsNew* out)
{
    SlsiReader r;
    guint tpid, n;
    const guint8* pdu;

    /* msg_tpid, tpdu_len, tpdu[244], optional verstat */
    slsi_reader_init(&r, data, len);
    slsi_reader_u8(&r, &tpid);
    slsi_reader_u8(&r, &n);
    if (slsi_reader_ok(&r)) {
        n = MIN(n, SLSI_SMS_TPDU_MAX);
        if (slsi_reader_bytes(&r, n, &pdu)) {
            out->tpid = tpid;
            out->pdu = pdu;
            out->pdu_len = n;
            return TRUE;
        }
    }
    return FALSE;
}

int
slsi_sms_report_mr(
    const guint8* pdu,
    guint len)
{
    /* SC address, first octet, TP-MR */
    if (len > 0) {
        const guint i = (guint)pdu[0] + 2;

        if (i < len) {
            return pdu[i];
        }
    }
    return -1;
}

GBytes*
slsi_sms_msg_ack(
    gboolean ok,
    guint tpid,
    guint cause)
{
    SlsiWriter w;
    guint8* data;
    gsize len;

    slsi_writer_init(&w);
    slsi_writer_u32(&w, ok ? 1 : 0);
    slsi_writer_u8(&w, tpid);
    slsi_writer_u32(&w, ok ? 0 : cause);
    data = slsi_writer_free(&w, &len);
    return g_bytes_new_take(data, len);
}
