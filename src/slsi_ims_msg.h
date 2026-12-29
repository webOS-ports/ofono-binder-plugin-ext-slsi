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

#ifndef SLSI_IMS_MSG_H
#define SLSI_IMS_MSG_H

/*
 * The registration messages. Layouts are those Shannon's IMS service
 * (ShannonIms.apk, its network/adaptor/data classes) puts on the wire;
 * every integer is little-endian.
 */

#include "slsi_ids.h"

#include <glib.h>

/* AIMS_ADD_PDN_INFO pdnType, AIMS_DEL_PDN_INFO pdnType */
#define SLSI_PDN_TYPE_IMS 2
/* imsNetType */
#define SLSI_IMS_NET_CELLULAR 1
#define SLSI_IMS_NET_WIFI 2
/* AIMS_ADD_PDN_INFO ipType */
#define SLSI_IP_V4 1
#define SLSI_IP_V6 2

/* Offering and feature bits (offeringType, registration indication) */
#define SLSI_FEATURE_VOLTE 0x01
#define SLSI_FEATURE_SMSIP 0x02
#define SLSI_FEATURE_MOBILE_DATA 0x20
#define SLSI_FEATURE_WIFI_DATA 0x40

/* At most this many P-CSCF servers per family, as Shannon's service */
#define SLSI_PCSCF_MAX 8

typedef struct slsi_pdn_info {
    guint ip_type;          /* SLSI_IP_V4 | SLSI_IP_V6 */
    guint8 addr4[4];
    guint8 addr6[16];
    guint n_pcscf4;
    guint8 pcscf4[SLSI_PCSCF_MAX][4];
    guint n_pcscf6;
    guint8 pcscf6[SLSI_PCSCF_MAX][16];
    guint8 dns4[2][4];      /* primary, secondary */
    guint8 dns6[2][16];
} SlsiPdnInfo;

/*
 * What AIMS_ADD_PDN_INFO says about the Wi-Fi under an ePDG tunnel.
 * Shannon's service sends 02:00:00:00:00:00 when it has no BSSID, and the
 * MTU of the tunnel (1280 with Android's IWLAN).
 */
typedef struct slsi_wifi_access {
    guint8 bssid[6];
    guint mtu;
    int ifindex;            /* of the tunnel, protocol 2; -1 unknown */
} SlsiWifiAccess;

/* AIMS_ADD_PDN_INFO's registration kind: regStyle, pdnNew, initType */
typedef enum slsi_add_pdn_kind {
    SLSI_ADD_PDN_INITIAL,       /* 0, 1, 0 */
    SLSI_ADD_PDN_PCSCF_CHANGED, /* 1, 0, 2 */
    SLSI_ADD_PDN_HANDOVER       /* 1, 0, 1: the same address, another RAT */
} SLSI_ADD_PDN_KIND;

/*
 * What goes in the hidden menu. NULL strings are left out.
 *
 * stock_menu: Shannon's service's first part as it sends it, with its SIP
 * ports, registration expiry and media ports. Otherwise only the SIP
 * timers and the identity, as omamobile sends them (registered on a
 * Pixel 7 Pro, T-Mobile US, Nov 2026), so that the modem keeps its own
 * settings for the rest.
 */
typedef struct slsi_ims_config {
    gboolean stock_menu;
    const char* manufacturer;
    const char* model;
    const char* build;
    const char* product;
    const char* os_version;
    const char* user_agent;
    /*
     * luneos-vowifi's run directory: its ims.env describes the ePDG
     * tunnel, and a hold file there with our PID keeps the tunnel down
     * while IMS goes over LTE. NULL: no VoWiFi.
     */
    const char* vowifi_dir;
    /* Our modem's path in oFono: luneos-vowifi's modem file there names
     * the one whose SIM the tunnel is for. NULL: the tunnel is ours. */
    const char* vowifi_modem;
    /* Hand IMS over to Wi-Fi whenever the tunnel can come up; otherwise
     * (the default, T-Mobile US's) Wi-Fi only without VoPS on LTE */
    gboolean vowifi_wifi_preferred;
} SlsiImsConfig;

/* AIMS_STACK_START/STOP_REQ, AIMS_XCAPM_START/STOP_REQ */
GBytes* slsi_ims_msg_stack(gboolean sim_present, int slot);

/* AIMS_HIDDEN_MENU: SIP settings and the identity */
GBytes* slsi_ims_msg_hidden_menu(const SlsiImsConfig* config);

/* AIMS_HIDDEN_MENU: the OMA-DM part, nothing provisioned */
GBytes* slsi_ims_msg_oma_dm(void);

GBytes* slsi_ims_msg_add_pdn_info(const SlsiPdnInfo* pdn,
    SLSI_ADD_PDN_KIND kind, guint offering);

/*
 * AIMS_ADD_PDN_INFO for the IMS PDN through an ePDG over Wi-Fi
 * (imsNetType 2), with the access network block and protocol's
 * additional fields. No last cellular access is reported.
 */
GBytes* slsi_ims_msg_add_pdn_info_wifi(const SlsiPdnInfo* pdn,
    SLSI_ADD_PDN_KIND kind, guint offering, const SlsiWifiAccess* wifi,
    SLSI_PROTOCOL protocol);

/* AIMS_DEL_PDN_INFO: by_network is the reason (0 local, 1 network) */
GBytes* slsi_ims_msg_del_pdn_info(gboolean by_network);
GBytes* slsi_ims_msg_del_pdn_info_net(guint ims_net_type,
    gboolean by_network);

/*
 * AIMS_COMMON_IMS_SVC_INFO: u8 type, u8 length, the value. Shannon's
 * service sends type 0 (registration over another SIM's data) as 0 before
 * every registration over Wi-Fi, and in protocol 2 type 5 (Wi-Fi calling
 * on) as well.
 */
/*
 * AIMS_HO_TO_WIFI_READY: u8 apnType (2, IMS), u8 status: 0 when the
 * tunnel for a handover from LTE starts, 255 when it failed.
 */
#define SLSI_HO_TO_WIFI_STARTED 0
#define SLSI_HO_TO_WIFI_FAILED 255
GBytes* slsi_ims_msg_ho_to_wifi_ready(guint status);

#define SLSI_COMMON_SVC_VOMOBILE 0
#define SLSI_COMMON_SVC_WFC_ENABLE 5
GBytes* slsi_ims_msg_common_svc_info(guint type, guint value);

/* AIMS_DEREGISTRATION */
GBytes* slsi_ims_msg_deregistration(void);

/* SET_IMS_REGISTRATION_STATE */
GBytes* slsi_ims_msg_registration_state(gboolean registered);
/* The same, registered over imsNetType ims_net_type */
GBytes* slsi_ims_msg_registration_state_net(gboolean registered,
    guint ims_net_type);

/*
 * Parses "address", "address/prefix" and the like into SlsiPdnInfo.
 * Unknown or bad strings are skipped. FALSE if there was no address at all.
 */
gboolean slsi_ims_pdn_info_parse(SlsiPdnInfo* pdn,
    const char* const* addresses, const char* const* dnses,
    const char* const* pcscf);

gboolean slsi_ims_pdn_info_equal_pcscf(const SlsiPdnInfo* a,
    const SlsiPdnInfo* b);
gboolean slsi_ims_pdn_info_equal_addr(const SlsiPdnInfo* a,
    const SlsiPdnInfo* b);

/* IMS_SUPPORT_SERVICE indication (bytes) and its request's answer (i32s) */
typedef struct slsi_support_service {
    guint vops;
    guint emc;
    guint rat;
    guint reg_state;
} SlsiSupportService;

/* IMS_THROTTLED_TIME: how long the network keeps a data call from coming
 * up again; SLSI_APN_TYPE_IMS in apn_types for the IMS one */
#define SLSI_APN_TYPE_IMS 0x40
gboolean slsi_ims_msg_parse_throttled_ind(const guint8* data, gsize len,
    guint64* ms, guint* apn_types, guint* cid);
gboolean slsi_ims_msg_parse_support_service_ind(const guint8* data,
    gsize len, SlsiSupportService* out);
gboolean slsi_ims_msg_parse_support_service_resp(SLSI_PROTOCOL protocol,
    const guint8* data, gsize len, SlsiSupportService* out);

/* AIMS_REGISTRATION indication */
typedef enum slsi_reg_state {
    SLSI_REG_VOLTE_NOT_REGISTERED = 1,
    SLSI_REG_VOLTE_REGISTERED = 2,
    SLSI_REG_VOLTE_LIMITED_REGISTERED = 3
} SLSI_REG_STATE;

/* Its statusCode, Shannon's RegistrationReason CP codes */
typedef enum slsi_reg_status {
    SLSI_REG_STATUS_SUCCESS = 0,
    SLSI_REG_STATUS_FEATURE_MISMATCH = 1,
    SLSI_REG_STATUS_NETWORK_TRIGGERED = 2,
    SLSI_REG_STATUS_NO_RESP_FROM_NETWORK = 3,
    SLSI_REG_STATUS_INTERNAL = 4,
    SLSI_REG_STATUS_FAIL = 5,
    SLSI_REG_STATUS_FAIL_500 = 6,
    SLSI_REG_STATUS_FAIL_403 = 7,
    SLSI_REG_STATUS_FAIL_RETRY = 8,
    SLSI_REG_STATUS_LIMITED = 9,
    SLSI_REG_STATUS_FAIL_DO_NOT_RETRY = 10,
    SLSI_REG_STATUS_FAIL_PLMN_BARR = 11,
    SLSI_REG_STATUS_FAIL_PCSCF_EXHAUSTED = 12,
    SLSI_REG_STATUS_FAIL_ONGOING_CALL = 13,
    SLSI_REG_STATUS_FAIL_START_TIMER = 14
} SLSI_REG_STATUS;

typedef struct slsi_registration {
    guint state;    /* SLSI_REG_STATE or anything else */
    guint features; /* SLSI_FEATURE_* */
    guint status;   /* SLSI_REG_STATUS */
    char* text;     /* URIs or reason, may be NULL */
} SlsiRegistration;

gboolean slsi_ims_msg_parse_registration(const guint8* data, gsize len,
    SlsiRegistration* out);
void slsi_ims_registration_clear(SlsiRegistration* reg);

#endif /* SLSI_IMS_MSG_H */
