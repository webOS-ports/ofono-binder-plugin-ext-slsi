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

#ifndef SLSI_WIFI_H
#define SLSI_WIFI_H

/*
 * The ePDG tunnel luneos-vowifi keeps up over Wi-Fi, as its updown hook
 * describes it in ims.env: KEY=value lines, of which these count:
 *
 *   VOWIFI_VIP4_<n>, VOWIFI_VIP6_<n>      the inner addresses
 *   VOWIFI_PCSCF4_<n>, VOWIFI_PCSCF6_<n>  the P-CSCFs the ePDG gave
 *   VOWIFI_DNS4_<n>, VOWIFI_DNS6_<n>      its DNS servers
 *   VOWIFI_BSSID                          the access point, aa:bb:cc:dd:ee:ff
 *   VOWIFI_MTU                            the tunnel's
 *   VOWIFI_IFINDEX                        the tunnel interface's
 */

#include "slsi_ims_msg.h"

/* What Shannon's IMS service sends without a BSSID or an MTU */
#define SLSI_WIFI_MTU_DEFAULT 1280

typedef struct slsi_wifi_tunnel {
    SlsiPdnInfo pdn;
    SlsiWifiAccess access;
} SlsiWifiTunnel;

/* FALSE if it has no inner address */
gboolean slsi_wifi_tunnel_parse(SlsiWifiTunnel* tunnel, const char* text);

#endif /* SLSI_WIFI_H */
