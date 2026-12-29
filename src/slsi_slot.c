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

#include "slsi_slot.h"
#include "slsi_ims.h"
#include "slsi_ims_sms.h"
#include "slsi_ims_call.h"

#include <binder_ext_call.h>
#include <binder_ext_ims.h>
#include <binder_ext_sms.h>
#include <binder_ext_slot_impl.h>

#include <ofono/dbus.h>
#include <ofono/gdbus.h>
#include <ofono/watch.h>

#include <gutil_log.h>

/* luneos-vowifi's; vowifi=off in the plugin's parameters leaves it alone */
#define SLSI_SLOT_VOWIFI_DIR "/run/luneos-vowifi"

#include <string.h>

typedef BinderExtSlotClass SlsiSlotClass;
typedef struct slsi_slot {
    BinderExtSlot parent;
    BinderExtIms* ims;
    BinderExtSms* sms;
    BinderExtCall* call;
    gulong calls_id;
    gboolean ims_calls;
    GHashTable* ofono_calls;    /* paths of oFono's calls on our modem */
    guint call_added_id;
    guint call_removed_id;
    struct ofono_watch* watch;
    gulong watch_id;
} SlsiSlot;

GType slsi_slot_get_type(void) G_GNUC_INTERNAL;
G_DEFINE_TYPE(SlsiSlot, slsi_slot, BINDER_EXT_TYPE_SLOT)

#define THIS_TYPE slsi_slot_get_type()
#define THIS(obj) G_TYPE_CHECK_INSTANCE_CAST(obj, THIS_TYPE, SlsiSlot)
#define PARENT_CLASS slsi_slot_parent_class

static
void
slsi_slot_terminate(
    SlsiSlot* self)
{
    if (self->watch) {
        ofono_watch_remove_handler(self->watch, self->watch_id);
        ofono_watch_unref(self->watch);
        self->watch = NULL;
        self->watch_id = 0;
    }
    if (self->call) {
        binder_ext_call_remove_handler(self->call, self->calls_id);
        self->calls_id = 0;
    }
    if (self->call_added_id || self->call_removed_id) {
        DBusConnection* dbus = ofono_dbus_get_connection();

        if (dbus) {
            g_dbus_remove_watch(dbus, self->call_added_id);
            g_dbus_remove_watch(dbus, self->call_removed_id);
        }
        self->call_added_id = self->call_removed_id = 0;
    }
    if (self->ofono_calls) {
        g_hash_table_destroy(self->ofono_calls);
        self->ofono_calls = NULL;
    }
    if (self->ims) {
        binder_ext_ims_unref(self->ims);
        self->ims = NULL;
    }
    if (self->call) {
        binder_ext_call_unref(self->call);
        self->call = NULL;
    }
    if (self->sms) {
        binder_ext_sms_unref(self->sms);
        self->sms = NULL;
    }
}

/* The modem's IMS stack starts once the SIM's been read */
static
void
slsi_slot_imsi_changed(
    struct ofono_watch* watch,
    void* user_data)
{
    SlsiSlot* self = THIS(user_data);

    if (self->ims) {
        slsi_ims_set_sim_ready(self->ims, watch->imsi != NULL);
    }
}

/*
 * The other slots have no radio while this one is in a call: an IMS call
 * of ours, or one that rild has on the circuit switched side, which only
 * oFono's own call list tells us of (a Lyca SIM on EDGE took a call, and
 * the LTE slot beside it started a handover to Wi-Fi, 29 Dec 2026).
 */
static
void
slsi_slot_update_in_call(
    SlsiSlot* self)
{
    if (self->ims) {
        slsi_ims_set_in_call(self->ims, self->ims_calls ||
            (self->ofono_calls && g_hash_table_size(self->ofono_calls)));
    }
}

static
void
slsi_slot_calls_changed(
    BinderExtCall* call,
    void* user_data)
{
    SlsiSlot* self = THIS(user_data);
    const BinderExtCallInfo* const* calls = binder_ext_call_get_calls(call);

    self->ims_calls = calls && calls[0];
    slsi_slot_update_in_call(self);
}

/* org.ofono.VoiceCallManager's CallAdded and CallRemoved, ofonod's own */
static
gboolean
slsi_slot_ofono_call(
    DBusConnection* dbus,
    DBusMessage* msg,
    void* user_data)
{
    SlsiSlot* self = THIS(user_data);
    DBusMessageIter it;

    if (self->ofono_calls && dbus_message_iter_init(msg, &it) &&
        dbus_message_iter_get_arg_type(&it) == DBUS_TYPE_OBJECT_PATH) {
        const char* path = NULL;

        dbus_message_iter_get_basic(&it, &path);
        if (path) {
            if (dbus_message_is_signal(msg, OFONO_VOICECALL_MANAGER_INTERFACE,
                "CallAdded")) {
                g_hash_table_add(self->ofono_calls, g_strdup(path));
            } else {
                g_hash_table_remove(self->ofono_calls, path);
            }
            slsi_slot_update_in_call(self);
        }
    }
    return TRUE;
}

static
gpointer
slsi_slot_get_interface(
    BinderExtSlot* slot,
    GType iface)
{
    SlsiSlot* self = THIS(slot);

    if (iface == BINDER_EXT_TYPE_IMS) {
        return self->ims;
    } else if (iface == BINDER_EXT_TYPE_SMS) {
        return self->sms;
    } else if (iface == BINDER_EXT_TYPE_CALL) {
        return self->call;
    } else {
        return BINDER_EXT_SLOT_CLASS(PARENT_CLASS)->get_interface(slot, iface);
    }
}

static
void
slsi_slot_shutdown(
    BinderExtSlot* slot)
{
    slsi_slot_terminate(THIS(slot));
    BINDER_EXT_SLOT_CLASS(PARENT_CLASS)->shutdown(slot);
}

static
const char*
slsi_slot_param(
    GHashTable* params,
    const char* key)
{
    const char* value = params ? g_hash_table_lookup(params, key) : NULL;

    return (value && value[0]) ? value : NULL;
}

BinderExtSlot*
slsi_slot_new(
    SlsiRadioExt* ext,
    RadioInstance* radio,
    GHashTable* params)
{
    SlsiSlot* self = g_object_new(THIS_TYPE, NULL);
    const char* menu = slsi_slot_param(params, "hiddenMenu");
    const char* proto = slsi_slot_param(params, "protocol");
    char* prefix = g_strdup_printf("slsi%d", radio->slot_index);
    char* ua = NULL;
    const char* vowifi;
    SlsiImsConfig config;

    memset(&config, 0, sizeof(config));
    /* Only the oldest firmware (Android 12) wants protocol 1 */
    if (proto && !strcmp(proto, "1")) {
        slsi_radio_ext_set_protocol(ext, SLSI_PROTOCOL_1);
    } else {
        if (proto && strcmp(proto, "2")) {
            GWARN("%s: unknown protocol %s, using 2", prefix, proto);
        }
        slsi_radio_ext_set_protocol(ext, SLSI_PROTOCOL_2);
    }
    if (menu && !g_ascii_strcasecmp(menu, "stock")) {
        config.stock_menu = TRUE;
    } else if (menu && g_ascii_strcasecmp(menu, "minimal")) {
        GWARN("%s: unknown hiddenMenu %s", prefix, menu);
    }
    config.manufacturer = slsi_slot_param(params, "manufacturer");
    config.model = slsi_slot_param(params, "model");
    config.build = slsi_slot_param(params, "build");
    config.product = slsi_slot_param(params, "product");
    config.os_version = slsi_slot_param(params, "os");
    config.user_agent = slsi_slot_param(params, "userAgent");
    vowifi = slsi_slot_param(params, "vowifi");
    if (!vowifi || g_ascii_strcasecmp(vowifi, "off")) {
        config.vowifi_dir = SLSI_SLOT_VOWIFI_DIR;
        config.vowifi_modem = radio->modem;
        config.vowifi_wifi_preferred = vowifi &&
            !g_ascii_strcasecmp(vowifi, "preferred");
    }
    if (!config.product) {
        config.product = "LuneOS";
    }
    if (!config.os_version) {
        config.os_version = "Linux";
    }
    if (!config.user_agent) {
        /* As omamobile's: "Google Pixel 7 Pro / Omarchy Mobile" */
        config.user_agent = ua = (config.manufacturer && config.model) ?
            g_strdup_printf("%s %s / LuneOS", config.manufacturer,
                config.model) : g_strdup("LuneOS");
    }

    self->ims = slsi_ims_new(ext, radio->slot_index, &config, prefix);
    self->sms = slsi_ims_sms_new(ext, radio->slot_index, prefix);
    self->call = slsi_ims_call_new(ext, radio->slot_index, prefix);
    self->calls_id = binder_ext_call_add_calls_changed_handler(self->call,
        slsi_slot_calls_changed, self);
    if (radio->modem) {
        DBusConnection* dbus = ofono_dbus_get_connection();

        if (dbus) {
            self->ofono_calls = g_hash_table_new_full(g_str_hash,
                g_str_equal, g_free, NULL);
            self->call_added_id = g_dbus_add_signal_watch(dbus,
                OFONO_SERVICE, radio->modem,
                OFONO_VOICECALL_MANAGER_INTERFACE, "CallAdded",
                slsi_slot_ofono_call, self, NULL);
            self->call_removed_id = g_dbus_add_signal_watch(dbus,
                OFONO_SERVICE, radio->modem,
                OFONO_VOICECALL_MANAGER_INTERFACE, "CallRemoved",
                slsi_slot_ofono_call, self, NULL);
        }
        self->watch = ofono_watch_new(radio->modem);
        self->watch_id = ofono_watch_add_imsi_changed_handler(self->watch,
            slsi_slot_imsi_changed, self);
        slsi_slot_imsi_changed(self->watch, self);
    } else {
        /* Nothing to tell when the SIM is ready: assume it is */
        GWARN("%s: no modem path, not waiting for the SIM", prefix);
        slsi_ims_set_sim_ready(self->ims, TRUE);
    }
    g_free(ua);
    g_free(prefix);
    return &self->parent;
}

static
void
slsi_slot_finalize(
    GObject* object)
{
    slsi_slot_terminate(THIS(object));
    G_OBJECT_CLASS(PARENT_CLASS)->finalize(object);
}

static
void
slsi_slot_init(
    SlsiSlot* self)
{
}

static
void
slsi_slot_class_init(
    SlsiSlotClass* klass)
{
    klass->get_interface = slsi_slot_get_interface;
    klass->shutdown = slsi_slot_shutdown;
    G_OBJECT_CLASS(klass)->finalize = slsi_slot_finalize;
}
