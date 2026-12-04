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

#include "slsi_ext.h"

#include <ofono/log.h>
#include <ofono/plugin.h>

static
int
slsi_plugin_init(
    void)
{
    BinderExtPlugin* ext;

    DBG("");
    ext = slsi_ext_new();
    binder_ext_plugin_register(ext);
    binder_ext_plugin_unref(ext); /* libofonobinderpluginext keeps a ref */
    return 0;
}

static
void
slsi_plugin_exit(
    void)
{
    DBG("");
    binder_ext_plugin_unregister(slsi_plugin_name);
}

OFONO_PLUGIN_DEFINE(slsi, "Samsung SLSI binder plugin extension",
    OFONO_VERSION, OFONO_PLUGIN_PRIORITY_DEFAULT, slsi_plugin_init,
    slsi_plugin_exit)
