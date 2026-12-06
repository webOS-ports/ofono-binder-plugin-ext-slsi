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

#include "fake_prop.h"
#include "slsi_prop.h"

static GHashTable* fake_props;

void
fake_prop_set(
    const char* key,
    const char* value)
{
    if (!fake_props) {
        fake_props = g_hash_table_new_full(g_str_hash, g_str_equal,
            g_free, g_free);
    }
    if (value) {
        g_hash_table_replace(fake_props, g_strdup(key), g_strdup(value));
    } else {
        g_hash_table_remove(fake_props, key);
    }
}

void
fake_prop_clear(
    void)
{
    if (fake_props) {
        g_hash_table_destroy(fake_props);
        fake_props = NULL;
    }
}

char*
slsi_prop_get(
    const char* key)
{
    const char* value = fake_props ? g_hash_table_lookup(fake_props, key) :
        NULL;

    /* As property_get(): an empty value is none */
    return (value && value[0]) ? g_strdup(value) : NULL;
}
