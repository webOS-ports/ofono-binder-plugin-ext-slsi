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
#include "slsi_slot.h"
#include "slsi_transport_aidl.h"
#include "slsi_transport_hidl.h"

#include <binder_ext_plugin_impl.h>

#include <gutil_log.h>

/*
 * One radioExternal client per binder device: rild serves every slot
 * through the one rilExternal instance, and says which slot a message is
 * for in the message itself.
 */
typedef BinderExtPluginClass SlsiExtClass;
typedef struct slsi_ext {
    BinderExtPlugin parent;
    GHashTable* radio_ext;  /* dev => SlsiRadioExt */
} SlsiExt;

GType slsi_ext_get_type(void) G_GNUC_INTERNAL;
G_DEFINE_TYPE(SlsiExt, slsi_ext, BINDER_EXT_TYPE_PLUGIN)

#define THIS_TYPE slsi_ext_get_type()
#define THIS(obj) G_TYPE_CHECK_INSTANCE_CAST(obj, THIS_TYPE, SlsiExt)
#define PARENT_CLASS slsi_ext_parent_class

const char slsi_plugin_name[] = "slsi";

static
BinderExtSlot*
slsi_ext_new_slot(
    BinderExtPlugin* plugin,
    RadioInstance* radio,
    GHashTable* params)
{
    SlsiExt* self = THIS(plugin);
    /*
     * radioExternal is HIDL up to Pixel 9 and AIDL from Pixel 10 on,
     * whatever IRadio is
     */
    const char* type = params ? g_hash_table_lookup(params,
        "radioExternal") : NULL;
    const char* param = params ? g_hash_table_lookup(params,
        "radioExternalDevice") : NULL;
    const gboolean aidl = type && !g_ascii_strcasecmp(type, "aidl");
    const char* dev = (param && param[0]) ? param :
        aidl ? "/dev/binder" : "/dev/hwbinder";
    SlsiRadioExt* ext;

    if (type && !aidl && g_ascii_strcasecmp(type, "hidl")) {
        GWARN("unknown radioExternal %s, using HIDL", type);
    }
    ext = g_hash_table_lookup(self->radio_ext, dev);
    if (!ext) {
        SlsiTransport* transport = aidl ? slsi_transport_aidl_new(dev) :
            slsi_transport_hidl_new(dev);

        if (!transport) {
            GWARN("No radioExternal transport on %s", dev);
            return NULL;
        }
        ext = slsi_radio_ext_new(transport);
        g_hash_table_insert(self->radio_ext, g_strdup(dev), ext);
    }
    return slsi_slot_new(ext, radio, params);
}

BinderExtPlugin*
slsi_ext_new(
    void)
{
    return g_object_new(THIS_TYPE, NULL);
}

static
void
slsi_ext_init(
    SlsiExt* self)
{
    self->radio_ext = g_hash_table_new_full(g_str_hash, g_str_equal, g_free,
        (GDestroyNotify) slsi_radio_ext_unref);
}

static
void
slsi_ext_finalize(
    GObject* object)
{
    g_hash_table_destroy(THIS(object)->radio_ext);
    G_OBJECT_CLASS(PARENT_CLASS)->finalize(object);
}

static
void
slsi_ext_class_init(
    SlsiExtClass* klass)
{
    G_OBJECT_CLASS(klass)->finalize = slsi_ext_finalize;
    klass->plugin_name = slsi_plugin_name;
    klass->new_slot = slsi_ext_new_slot;
}
