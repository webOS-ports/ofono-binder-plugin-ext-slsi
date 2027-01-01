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

#ifndef SLSI_IDS_H
#define SLSI_IDS_H

/*
 * rild's message ids on radioExternal, as Shannon's IMS service names them
 * (its ImsRilHelper.RilMessageId). Only those used here.
 */

typedef enum slsi_req {
    SLSI_REQ_GET_IMS_SUPPORT_SERVICE = 37,
    SLSI_REQ_SET_IMS_REGISTRATION_STATE = 48,
    SLSI_REQ_AIMS_DIAL = 100,
    SLSI_REQ_AIMS_ANSWER = 101,
    SLSI_REQ_AIMS_HANGUP = 102,
    SLSI_REQ_AIMS_DEREGISTRATION = 103,
    SLSI_REQ_AIMS_HIDDEN_MENU = 104,
    SLSI_REQ_AIMS_ADD_PDN_INFO = 105,
    SLSI_REQ_AIMS_CALL_MANAGE = 106,
    SLSI_REQ_AIMS_SEND_DTMF = 107,
    SLSI_REQ_AIMS_SET_FRAME_TIME = 108,
    SLSI_REQ_AIMS_CONF_CALL_ADD_REMOVE_USER = 113,
    SLSI_REQ_AIMS_SEND_SMS = 121,
    SLSI_REQ_AIMS_SEND_EXPECT_MORE = 122,
    SLSI_REQ_AIMS_SEND_SMS_ACK = 123,
    SLSI_REQ_AIMS_SEND_ACK_INCOMING_SMS = 124,
    SLSI_REQ_AIMS_HO_TO_WIFI_READY = 130,
    SLSI_REQ_AIMS_MEDIA_STATE_IND = 135,
    SLSI_REQ_AIMS_DEL_PDN_INFO = 136,
    SLSI_REQ_AIMS_STACK_START_REQ = 137,
    SLSI_REQ_AIMS_STACK_STOP_REQ = 138,
    SLSI_REQ_AIMS_XCAPM_START_REQ = 139,
    SLSI_REQ_AIMS_XCAPM_STOP_REQ = 140,
    SLSI_REQ_CALL_TRANSFER = 150,
    SLSI_REQ_AIMS_COMMON_IMS_SVC_INFO = 161,
    SLSI_REQ_CALL_DEFLECTION = 170
} SLSI_REQ;

typedef enum slsi_ind {
    SLSI_IND_RADIO_STATE_CHANGED = 1002,
    SLSI_IND_AUDIO_RINGBACK = 2003,
    SLSI_IND_CP_SILENT_RESET = 2005,
    SLSI_IND_IMS_SRVCC_HO = 3003,
    SLSI_IND_IMS_THROTTLED_TIME = 2020,
    SLSI_IND_IMS_SUPPORT_SERVICE = 3005,
    SLSI_IND_AIMS_CALL_RING = 3010,
    SLSI_IND_AIMS_CALL_STATUS = 3011,
    SLSI_IND_AIMS_REGISTRATION = 3012,
    SLSI_IND_SUPP_SVC_NOTIFICATION = 3015,
    SLSI_IND_AIMS_NEW_SMS = 3016,
    SLSI_IND_AIMS_NEW_SMS_STATUS_REPORT = 3017,
    SLSI_IND_AIMS_CALL_MANAGE = 3023,
    SLSI_IND_AIMS_CONF_CALL_ADD_REMOVE_USER = 3024,
    SLSI_IND_AIMS_DTMF_EVENT = 3031,
    SLSI_IND_CALL_TRANSFER_RSP = 3056,
    SLSI_IND_CALL_TRANSFER = 3057,
    SLSI_IND_CP_CARRIER_CONFIG_CHANGED = 9000
} SLSI_IND;

/*
 * The message ids above are the same in every build looked at, but some
 * layouts grew. Which one rild expects goes with the vendor firmware, not
 * with the phone, and rild doesn't say which requests it wants, so it's set
 * per device (the "protocol" key of the extension's configuration).
 *
 * SLSI_PROTOCOL_1: ShannonIms of bluejay SD2A.220601.002.B1 (Android 12).
 * SLSI_PROTOCOL_2: ShannonIms of panther CP2A.260705.006 and tokay
 *   CP4A.261205.008.B2. Against 1: AIMS_DIAL ends with an ecall UI byte
 *   and an emergency URN, AIMS_SEND_SMS with geolocation support,
 *   AIMS_MEDIA_STATE_IND carries an action and an RTP context, and
 *   GET_IMS_SUPPORT_SERVICE answers in bytes instead of i32s.
 */
typedef enum slsi_protocol {
    SLSI_PROTOCOL_1 = 1,
    SLSI_PROTOCOL_2 = 2
} SLSI_PROTOCOL;

#endif /* SLSI_IDS_H */
