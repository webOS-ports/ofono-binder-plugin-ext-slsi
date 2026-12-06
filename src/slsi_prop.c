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

#include "slsi_prop.h"

#include <hybris/properties/properties.h>

char*
slsi_prop_get(
    const char* key)
{
    char value[PROP_VALUE_MAX];
    const int len = property_get(key, value, "");

    return (len > 0) ? g_strndup(value, len) : NULL;
}
