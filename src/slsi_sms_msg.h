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

#ifndef SLSI_SMS_MSG_H
#define SLSI_SMS_MSG_H

/*
 * SMS over IMS messages, as Shannon's IMS service (sms/ImsSms,
 * network/adaptor/SmsAdaptor) sends and reads them. Little-endian.
 */

#include "slsi_ids.h"

#include <glib.h>

#define SLSI_SMS_TPDU_MAX 244
#define SLSI_SMS_SCA_MAX 12

/* AIMS_SEND_SMS's error_code (sms/SendSmsErrorCode) */
#define SLSI_SMS_ERROR_NONE 0
#define SLSI_SMS_ERROR_SEND_FAIL_RETRY 10
#define SLSI_SMS_ERROR_FDN_CHECK_FAILURE 14
#define SLSI_SMS_ERROR_NW_OUT_OF_ORDER 38
#define SLSI_SMS_ERROR_TEMP_FAILURE 41
#define SLSI_SMS_ERROR_CONGESTION 42
#define SLSI_SMS_ERROR_FACILITY_NOT_IMPLEMENTED 69
#define SLSI_SMS_ERROR_INTERWORKING_UNSPECIFIED 127
#define SLSI_SMS_ERROR_SIP_480 256
#define SLSI_SMS_ERROR_NW_TIMEOUT 332

/* What Shannon's service makes of an error_code (its sendStatus) */
typedef enum slsi_sms_status {
    SLSI_SMS_SENT = 1,
    SLSI_SMS_ERROR = 2,
    SLSI_SMS_ERROR_RETRY = 3,     /* again, over IMS */
    SLSI_SMS_ERROR_FALLBACK = 4   /* again, over CS or SGs */
} SLSI_SMS_STATUS;

SLSI_SMS_STATUS slsi_sms_status(int error_code);

/*
 * AIMS_SEND_SMS, AIMS_SEND_EXPECT_MORE: 259 bytes. sca is the SC address
 * with its length octet in front, as in a 3GPP PDU, and NULL or an empty
 * one for none; tpdu is the SMS-SUBMIT without it.
 */
GBytes* slsi_sms_msg_send(SLSI_PROTOCOL protocol,
    const guint8* sca, gsize sca_len,
    const guint8* tpdu, gsize tpdu_len);

/*
 * The SC address of a number such as "+12063130004", as Android's
 * PhoneNumberUtils.networkPortionToCalledPartyBCDWithLength() builds it
 * for Shannon's IMS service from vendor.ril.sms.sim<slot>.smsc: a length
 * octet, the type of address (0x91 with a leading '+', else 0x81), then
 * the digits two to an octet. Writes at most SLSI_SMS_SCA_MAX + 1 bytes
 * to out and returns how many; an empty number gives the type alone.
 */
gsize slsi_sms_sca_from_number(const char* number,
    guint8 out[SLSI_SMS_SCA_MAX + 1]);

typedef struct slsi_sms_send_result {
    guint msg_ref;
    int error_code;
} SlsiSmsSendResult;

/* Its answer: up to 3 bytes is "sent, reference 0", as Shannon's */
gboolean slsi_sms_msg_parse_send_result(const guint8* data, gsize len,
    SlsiSmsSendResult* out);

/* AIMS_NEW_SMS, AIMS_NEW_SMS_STATUS_REPORT */
typedef struct slsi_sms_new {
    guint tpid;
    const guint8* pdu;  /* SC address with its length octet, then TPDU */
    guint pdu_len;
} SlsiSmsNew;

gboolean slsi_sms_msg_parse_new(const guint8* data, gsize len,
    SlsiSmsNew* out);

/* The TP-MR of a status report PDU (SC address first), -1 if none */
int slsi_sms_report_mr(const guint8* pdu, guint len);

/* AIMS_SEND_SMS_ACK: 0 or 0xd3 (memory full) or 0xff as TP-FCS */
GBytes* slsi_sms_msg_ack(gboolean ok, guint tpid, guint cause);

#endif /* SLSI_SMS_MSG_H */
