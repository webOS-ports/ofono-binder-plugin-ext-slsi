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

#ifndef SLSI_CALL_MSG_H
#define SLSI_CALL_MSG_H

/*
 * VoLTE call messages, as Shannon's IMS service (network/adaptor/
 * CallSessionAdaptor and its RilReq/RilInd classes) sends and reads
 * them. Little-endian; strings are bytes, not NUL-terminated.
 */

#include "slsi_ids.h"

#include <glib.h>

#define SLSI_CALL_NUMBER_MAX 513
#define SLSI_CALL_DEFLECT_MAX 60
#define SLSI_CALL_TRANSFER_MAX 82

/* Call types (DialCallType) */
#define SLSI_CALL_TYPE_VOICE 1
#define SLSI_CALL_TYPE_USSD 16      /* a USSD session over IMS */

/* AIMS_DIAL clir */
#define SLSI_CLIR_DEFAULT 0
#define SLSI_CLIR_SUPPRESSION 8     /* show our number */
#define SLSI_CLIR_INVOCATION 32     /* hide it */

/* AIMS_HANGUP reasons (CallHangupReason CP codes) */
#define SLSI_HANGUP_NORMAL 0
#define SLSI_HANGUP_REJECT 2
#define SLSI_HANGUP_BUSY 6

/* AIMS_CALL_MANAGE ss_type */
#define SLSI_SS_HOLD 1
#define SLSI_SS_RESUME 2
#define SLSI_SS_MERGE 6
#define SLSI_CALL_ID_NONE 255

/* AIMS_CALL_STATUS states (CallStateEventType) */
typedef enum slsi_call_state {
    SLSI_CALL_ACTIVE = 0,
    SLSI_CALL_HOLDING = 1,
    SLSI_CALL_DIALING = 2,
    SLSI_CALL_ALERTING = 3,
    SLSI_CALL_INCOMING = 4,
    SLSI_CALL_WAITING = 5,
    SLSI_CALL_RELEASED = 6,
    SLSI_CALL_HELD_BY_MO = 7,
    SLSI_CALL_HELD_BY_MT = 8
} SLSI_CALL_STATE;

/* SUPP_SVC_NOTIFICATION */
#define SLSI_SSN_HOLD 1
#define SLSI_SSN_RETRIEVE 2

GBytes* slsi_call_msg_dial(SLSI_PROTOCOL protocol, const char* number,
    guint clir);
GBytes* slsi_call_msg_answer(void);
GBytes* slsi_call_msg_hangup(guint call_id, guint reason);
GBytes* slsi_call_msg_manage(guint ss_type, guint call_id);
GBytes* slsi_call_msg_dtmf(guint call_id, char digit);
GBytes* slsi_call_msg_frame_time(guint64 now_ms);
GBytes* slsi_call_msg_media_state(SLSI_PROTOCOL protocol, guint call_id);
GBytes* slsi_call_msg_deflect(guint call_id, const char* number);

/* AIMS_CONF_CALL_ADD_REMOVE_USER: call_id leaves the conference conf_id.
 * Its AIMS_CONF_CALL_ADD_REMOVE_USER indication reads as AIMS_CALL_MANAGE's
 * (slsi_call_msg_parse_manage_ind), with the operation for ss_type. */
/* AIMS_SEND_DTMF: one whole tone, or one that goes on until it's stopped */
#define SLSI_DTMF_SEND          0
#define SLSI_DTMF_START         1
#define SLSI_DTMF_STOP          2

#define SLSI_CONF_USER_ADD      0
#define SLSI_CONF_USER_REMOVE   1
#define SLSI_CONF_USER_NUMBER_MAX 513
GBytes* slsi_call_msg_conf_add(guint conf_id, guint call_id,
    const char* number);
GBytes* slsi_call_msg_conf_remove(guint conf_id, guint call_id,
    const char* number);

/* CALL_TRANSFER, consultative: call_id goes to target_id's other end */
#define SLSI_TRANSFER_CONSULTATIVE 4
GBytes* slsi_call_msg_transfer(guint call_id, guint target_id);

/* AIMS_CALL_RING */
typedef struct slsi_call_ring {
    guint call_type;
    guint call_id;
    char* number;       /* as it came, often a URI */
    char* name;         /* NULL if none */
    guint release_cause;
} SlsiCallRing;

gboolean slsi_call_msg_parse_ring(const guint8* data, gsize len,
    SlsiCallRing* out);
void slsi_call_ring_clear(SlsiCallRing* ring);

/* AIMS_CALL_STATUS */
typedef struct slsi_call_member {
    guint call_id;
    guint state;
    char* uri;
} SlsiCallMember;

typedef struct slsi_call_status {
    guint call_type;
    guint call_id;
    guint state;
    gboolean mpty;
    guint n_members;
    SlsiCallMember* members;
    guint end_cause;        /* CallReleaseReason CP code */
    char* called_party;     /* NULL if not there */
    guint sip_code;         /* 0 if not there */
    char* reason;           /* "SIP 486 Busy Here" etc, NULL if none */
} SlsiCallStatus;

gboolean slsi_call_msg_parse_status(const guint8* data, gsize len,
    SlsiCallStatus* out);
void slsi_call_status_clear(SlsiCallStatus* status);

/* AIMS_CALL_MANAGE answer and indication */
typedef struct slsi_call_manage {
    guint result;       /* 0 = done */
    guint call_id;
    guint error;
    guint ss_type;      /* indication only */
} SlsiCallManage;

gboolean slsi_call_msg_parse_manage_resp(const guint8* data, gsize len,
    SlsiCallManage* out);
gboolean slsi_call_msg_parse_manage_ind(const guint8* data, gsize len,
    SlsiCallManage* out);

/* SUPP_SVC_NOTIFICATION: call id and SLSI_SSN_* */
gboolean slsi_call_msg_parse_ssn(const guint8* data, gsize len,
    guint* call_id, guint* indication);

/* AUDIO_RINGBACK: TRUE if we play the ringback tone ourselves */
gboolean slsi_call_msg_parse_ringback(const guint8* data, gsize len,
    gboolean* local);

/*
 * CALL_TRANSFER_RSP and CALL_TRANSFER: whether the transfer has gone
 * through. FALSE if it says nothing yet (or can't be read).
 */
gboolean slsi_call_msg_parse_transfer_rsp(const guint8* data, gsize len,
    gboolean* ok);
gboolean slsi_call_msg_parse_transfer_ind(const guint8* data, gsize len,
    gboolean* ok);

/* IMS_SRVCC_HO: TRUE if an SRVCC has moved the calls to CS */
gboolean slsi_call_msg_srvcc_done(const guint8* data, gsize len);

/*
 * The number in a tel: or sip: URI, or the string as it is. international
 * says whether it had a '+', which goes. "" for anonymous ones.
 */
char* slsi_call_number(const char* uri, gboolean* international);

#endif /* SLSI_CALL_MSG_H */
