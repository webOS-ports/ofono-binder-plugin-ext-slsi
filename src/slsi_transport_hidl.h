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

#ifndef SLSI_TRANSPORT_HIDL_H
#define SLSI_TRANSPORT_HIDL_H

#include "slsi_transport.h"

/* NULL dev means /dev/hwbinder. NULL if there is no binder at all. */
SlsiTransport* slsi_transport_hidl_new(const char* dev);

#endif /* SLSI_TRANSPORT_HIDL_H */
