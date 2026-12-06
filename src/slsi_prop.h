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

#ifndef SLSI_PROP_H
#define SLSI_PROP_H

#include <glib.h>

/*
 * An Android system property, as the vendor's rild and Shannon's IMS
 * service see it. NULL when it is not set or empty; g_free() it.
 */
char* slsi_prop_get(const char* key);

#endif /* SLSI_PROP_H */
