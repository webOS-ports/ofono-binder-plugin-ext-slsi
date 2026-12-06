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

#include "slsi_wifi.h"

#include <stdlib.h>
#include <string.h>

/* "aa:bb:cc:dd:ee:ff" */
static
gboolean
slsi_wifi_parse_bssid(
    const char* str,
    guint8 out[6])
{
    guint8 b[6];
    int i;

    for (i = 0; i < 6; i++) {
        const int hi = g_ascii_xdigit_value(str[0]);
        const int lo = hi < 0 ? -1 : g_ascii_xdigit_value(str[1]);

        if (lo < 0 || str[2] != (i < 5 ? ':' : '\0')) {
            return FALSE;
        }
        b[i] = (guint8)((hi << 4) | lo);
        str += 3;
    }
    memcpy(out, b, 6);
    return TRUE;
}

/* A decimal number from min to max, or def */
static
long
slsi_wifi_parse_num(
    const char* str,
    long min,
    long max,
    long def)
{
    char* end = NULL;
    long v;

    if (!str[0]) {
        return def;
    }
    v = strtol(str, &end, 10);
    return (*end || v < min || v > max) ? def : v;
}

gboolean
slsi_wifi_tunnel_parse(
    SlsiWifiTunnel* tunnel,
    const char* text)
{
    static const guint8 no_bssid[6] = { 0x02, 0, 0, 0, 0, 0 };
    GPtrArray* addrs = g_ptr_array_new();
    GPtrArray* dnses = g_ptr_array_new();
    GPtrArray* pcscf = g_ptr_array_new();
    char** lines = g_strsplit(text ? text : "", "\n", -1);
    gboolean ok;
    char** l;

    memset(tunnel, 0, sizeof(*tunnel));
    memcpy(tunnel->access.bssid, no_bssid, 6);
    tunnel->access.mtu = SLSI_WIFI_MTU_DEFAULT;
    tunnel->access.ifindex = -1;
    for (l = lines; *l; l++) {
        char* eq = strchr(*l, '=');
        const char* key = *l;
        const char* value;

        if (!eq) {
            continue;
        }
        *eq = 0;
        value = g_strstrip(eq + 1);
        if (!value[0]) {
            continue;
        }
        if (g_str_has_prefix(key, "VOWIFI_VIP4_") ||
            g_str_has_prefix(key, "VOWIFI_VIP6_")) {
            g_ptr_array_add(addrs, (gpointer)value);
        } else if (g_str_has_prefix(key, "VOWIFI_PCSCF4_") ||
            g_str_has_prefix(key, "VOWIFI_PCSCF6_")) {
            g_ptr_array_add(pcscf, (gpointer)value);
        } else if (g_str_has_prefix(key, "VOWIFI_DNS4_") ||
            g_str_has_prefix(key, "VOWIFI_DNS6_")) {
            g_ptr_array_add(dnses, (gpointer)value);
        } else if (!strcmp(key, "VOWIFI_BSSID")) {
            slsi_wifi_parse_bssid(value, tunnel->access.bssid);
        } else if (!strcmp(key, "VOWIFI_MTU")) {
            tunnel->access.mtu = (guint)slsi_wifi_parse_num(value, 576,
                65535, SLSI_WIFI_MTU_DEFAULT);
        } else if (!strcmp(key, "VOWIFI_IFINDEX")) {
            tunnel->access.ifindex = (int)slsi_wifi_parse_num(value, 1,
                G_MAXINT32, -1);
        }
    }
    /* Shannon's service uses Google's DNS when the network gives none */
    if (!dnses->len) {
        g_ptr_array_add(dnses, (gpointer)"8.8.8.8");
    }
    g_ptr_array_add(addrs, NULL);
    g_ptr_array_add(dnses, NULL);
    g_ptr_array_add(pcscf, NULL);
    ok = slsi_ims_pdn_info_parse(&tunnel->pdn,
        (const char* const*)addrs->pdata, (const char* const*)dnses->pdata,
        (const char* const*)pcscf->pdata);
    g_ptr_array_free(addrs, TRUE);
    g_ptr_array_free(dnses, TRUE);
    g_ptr_array_free(pcscf, TRUE);
    g_strfreev(lines);
    return ok;
}
