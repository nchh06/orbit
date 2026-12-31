#include "island_radio.h"

#include <gio/gio.h>

#define NM_NAME "org.freedesktop.NetworkManager"
#define NM_PATH "/org/freedesktop/NetworkManager"
#define NM_DEVICE NM_NAME ".Device"
#define PROPERTIES "org.freedesktop.DBus.Properties"
#define BLUEZ_NAME "org.bluez"
#define BLUEZ_ADAPTER BLUEZ_NAME ".Adapter1"
#define BLUEZ_DEVICE BLUEZ_NAME ".Device1"
#define BLUEZ_BATTERY BLUEZ_NAME ".Battery1"

enum {
    NM_WIFI = 2,
    NM_UNAVAILABLE = 20,
    NM_DISCONNECTED = 30,
    NM_ACTIVATED = 100,
    NM_FAILED = 120,
    NM_REASON_REMOVED = 36,
};

typedef struct {
    guint64 id;
    guint32 pending_state;
    gboolean saw_state;
    gboolean initialized;
    gboolean wifi;
    gboolean connected;
} WifiDevice;

typedef struct {
    guint64 source;
    int connected;
    int percent;
    gboolean waiting_for_battery;
    gboolean headset_notified;
} BluetoothDevice;

struct IslandRadio {
    guint refs;
    gboolean stopped;
    gboolean bluetooth;
    gboolean headset;
    void (*notify)(IslandRadioEvent kind, const char *label, guint64 source, gpointer data);
    gpointer data;
    guint nm_watch;
    GDBusConnection *nm_bus;
    guint nm_devices_sub;
    guint nm_state_sub;
    guint nm_power_sub;
    guint64 nm_generation;
    guint64 nm_power_revision;
    gboolean nm_power_known;
    gboolean nm_powered;
    guint64 next_wifi_id;
    GCancellable *nm_cancel;
    GHashTable *wifi_devices;
    GCancellable *bluez_cancel;
    GDBusObjectManager *bluez;
    GHashTable *bluetooth_adapters;
    GHashTable *bluetooth_devices;
    guint64 next_bluetooth_source;
};

typedef struct {
    IslandRadio *radio;
    guint64 generation;
    guint64 id;
    char *path;
} NmRequest;

static IslandRadio *radio_ref(IslandRadio *radio)
{
    radio->refs++;
    return radio;
}

static void radio_unref(gpointer data)
{
    IslandRadio *radio = data;
    if (--radio->refs != 0)
        return;
    g_clear_pointer(&radio->wifi_devices, g_hash_table_unref);
    g_clear_pointer(&radio->bluetooth_adapters, g_hash_table_unref);
    g_clear_pointer(&radio->bluetooth_devices, g_hash_table_unref);
    g_free(radio);
}

static void radio_notify(IslandRadio *radio, IslandRadioEvent kind, const char *label, guint64 source)
{
    if (!radio->stopped)
        radio->notify(kind, label, source, radio->data);
}

static NmRequest *nm_request_new(IslandRadio *radio, const char *path, guint64 id)
{
    NmRequest *request = g_new0(NmRequest, 1);
    request->radio = radio_ref(radio);
    request->generation = radio->nm_generation;
    request->id = id;
    request->path = g_strdup(path);
    return request;
}

static void nm_request_free(NmRequest *request)
{
    radio_unref(request->radio);
    g_free(request->path);
    g_free(request);
}

G_DEFINE_AUTOPTR_CLEANUP_FUNC(NmRequest, nm_request_free)

static gboolean nm_request_current(const NmRequest *request)
{
    return !request->radio->stopped && request->generation == request->radio->nm_generation;
}

static void nm_set_power(IslandRadio *radio, gboolean powered)
{
    const gboolean transition = radio->nm_power_known && powered != radio->nm_powered;
    radio->nm_power_known = TRUE;
    radio->nm_powered = powered;
    if (transition)
        radio_notify(radio, ISLAND_RADIO_WIFI_POWER, powered ? "Wi-Fi · Bật" : "Wi-Fi · Tắt", 0);
}

static void nm_power_ready(GObject *source, GAsyncResult *result, gpointer data)
{
    g_autoptr(NmRequest) request = data;
    IslandRadio *radio = request->radio;
    g_autoptr(GVariant) reply = g_dbus_connection_call_finish(G_DBUS_CONNECTION(source), result, NULL);
    if (!nm_request_current(request) || request->id != radio->nm_power_revision)
        return;
    g_autoptr(GVariant) boxed = reply ? g_variant_get_child_value(reply, 0) : NULL;
    g_autoptr(GVariant) value = boxed ? g_variant_get_variant(boxed) : NULL;
    if (value && g_variant_is_of_type(value, G_VARIANT_TYPE_BOOLEAN))
        nm_set_power(radio, g_variant_get_boolean(value));
    else
        radio->nm_power_known = FALSE;
}

static void nm_get_power(IslandRadio *radio, const char *owner)
{
    g_dbus_connection_call(radio->nm_bus, owner, NM_PATH, PROPERTIES, "Get",
                           g_variant_new("(ss)", NM_NAME, "WirelessEnabled"), G_VARIANT_TYPE("(v)"),
                           G_DBUS_CALL_FLAGS_NO_AUTO_START, -1, radio->nm_cancel,
                           nm_power_ready, nm_request_new(radio, NULL, ++radio->nm_power_revision));
}

static void nm_power_signal(GDBusConnection *bus, const gchar *sender, const gchar *path,
                            const gchar *interface, const gchar *signal, GVariant *args, gpointer data)
{
    (void)bus;
    (void)path;
    (void)interface;
    (void)signal;
    IslandRadio *radio = data;
    if (radio->stopped || !g_variant_is_of_type(args, G_VARIANT_TYPE("(sa{sv}as)")))
        return;

    g_autoptr(GVariant) changed = NULL;
    g_auto(GStrv) invalidated = NULL;
    g_variant_get(args, "(s@a{sv}^as)", NULL, &changed, &invalidated);
    gboolean powered;
    if (g_variant_lookup(changed, "WirelessEnabled", "b", &powered)) {
        /* A signal wins over any pending snapshot. */
        radio->nm_power_revision++;
        nm_set_power(radio, powered);
    } else if (g_strv_contains((const char *const *)invalidated, "WirelessEnabled")) {
        nm_get_power(radio, sender);
    }
}

static void wifi_properties_ready(GObject *source, GAsyncResult *result, gpointer data)
{
    g_autoptr(NmRequest) request = data;
    g_autoptr(GVariant) reply = g_dbus_connection_call_finish(G_DBUS_CONNECTION(source), result, NULL);
    if (!reply || !nm_request_current(request))
        return;

    WifiDevice *device = g_hash_table_lookup(request->radio->wifi_devices, request->path);
    if (!device || device->id != request->id)
        return;

    device->initialized = TRUE;
    g_autoptr(GVariant) properties = g_variant_get_child_value(reply, 0);
    guint32 type, state;
    if (g_variant_lookup(properties, "DeviceType", "u", &type) && type == NM_WIFI &&
        g_variant_lookup(properties, "State", "u", &state)) {
        device->wifi = TRUE;
        device->connected = (device->saw_state ? device->pending_state : state) == NM_ACTIVATED;
    }
}

static void wifi_add(IslandRadio *radio, const char *owner, const char *path)
{
    if (g_hash_table_contains(radio->wifi_devices, path))
        return;
    WifiDevice *device = g_new0(WifiDevice, 1);
    device->id = ++radio->next_wifi_id;
    g_hash_table_insert(radio->wifi_devices, g_strdup(path), device);
    g_dbus_connection_call(radio->nm_bus, owner, path, PROPERTIES, "GetAll",
                           g_variant_new("(s)", NM_DEVICE), G_VARIANT_TYPE("(a{sv})"),
                           G_DBUS_CALL_FLAGS_NO_AUTO_START, -1, radio->nm_cancel,
                           wifi_properties_ready, nm_request_new(radio, path, device->id));
}

static void wifi_list_ready(GObject *source, GAsyncResult *result, gpointer data)
{
    g_autoptr(NmRequest) request = data;
    g_autoptr(GVariant) reply = g_dbus_connection_call_finish(G_DBUS_CONNECTION(source), result, NULL);
    if (!reply || !nm_request_current(request))
        return;
    g_autoptr(GVariant) paths = g_variant_get_child_value(reply, 0);
    GVariantIter iter;
    const char *path;
    g_variant_iter_init(&iter, paths);
    while (g_variant_iter_next(&iter, "&o", &path))
        wifi_add(request->radio, request->path, path);
}

static void nm_signal(GDBusConnection *bus, const gchar *sender, const gchar *path,
                      const gchar *interface, const gchar *signal, GVariant *args, gpointer data)
{
    (void)bus;
    IslandRadio *radio = data;
    if (radio->stopped)
        return;

    if (g_str_equal(interface, NM_NAME)) {
        const char *device_path;
        if (!g_variant_is_of_type(args, G_VARIANT_TYPE("(o)")))
            return;
        g_variant_get(args, "(&o)", &device_path);
        if (g_str_equal(signal, "DeviceAdded"))
            wifi_add(radio, sender, device_path);
        else if (g_str_equal(signal, "DeviceRemoved"))
            g_hash_table_remove(radio->wifi_devices, device_path);
        return;
    }

    WifiDevice *device = g_hash_table_lookup(radio->wifi_devices, path);
    if (!device || !g_variant_is_of_type(args, G_VARIANT_TYPE("(uuu)")))
        return;
    guint32 state, reason;
    g_variant_get_child(args, 0, "u", &state);
    if (!device->initialized) {
        /* A state signal may arrive before the asynchronous type/state snapshot. */
        device->pending_state = state;
        device->saw_state = TRUE;
        return;
    }
    if (!device->wifi)
        return;
    g_variant_get_child(args, 2, "u", &reason);
    if (reason == NM_REASON_REMOVED || state < NM_UNAVAILABLE) {
        device->connected = FALSE;
    } else if (state == NM_ACTIVATED && !device->connected) {
        device->connected = TRUE;
        radio_notify(radio, ISLAND_RADIO_WIFI, "Wi-Fi đã kết nối", 0);
    } else if (device->connected && (state <= NM_DISCONNECTED || state == NM_FAILED)) {
        device->connected = FALSE;
        radio_notify(radio, ISLAND_RADIO_WIFI, "Wi-Fi đã ngắt", 0);
    }
}

static void nm_clear(IslandRadio *radio)
{
    radio->nm_generation++;
    radio->nm_power_known = FALSE;
    if (radio->nm_cancel) {
        g_cancellable_cancel(radio->nm_cancel);
        g_clear_object(&radio->nm_cancel);
    }
    if (radio->nm_bus) {
        g_dbus_connection_signal_unsubscribe(radio->nm_bus, radio->nm_devices_sub);
        g_dbus_connection_signal_unsubscribe(radio->nm_bus, radio->nm_state_sub);
        g_dbus_connection_signal_unsubscribe(radio->nm_bus, radio->nm_power_sub);
        g_clear_object(&radio->nm_bus);
    }
    g_hash_table_remove_all(radio->wifi_devices);
}

static void nm_appeared(GDBusConnection *bus, const gchar *name, const gchar *owner, gpointer data)
{
    (void)name;
    IslandRadio *radio = data;
    if (radio->stopped)
        return;
    nm_clear(radio);
    radio->nm_bus = g_object_ref(bus);
    radio->nm_cancel = g_cancellable_new();
    radio->nm_devices_sub = g_dbus_connection_signal_subscribe(
        bus, owner, NM_NAME, NULL, NM_PATH, NULL, G_DBUS_SIGNAL_FLAGS_NONE,
        nm_signal, radio_ref(radio), radio_unref);
    radio->nm_state_sub = g_dbus_connection_signal_subscribe(
        bus, owner, NM_DEVICE, "StateChanged", NULL, NULL, G_DBUS_SIGNAL_FLAGS_NONE,
        nm_signal, radio_ref(radio), radio_unref);
    radio->nm_power_sub = g_dbus_connection_signal_subscribe(
        bus, owner, PROPERTIES, "PropertiesChanged", NM_PATH, NM_NAME, G_DBUS_SIGNAL_FLAGS_NONE,
        nm_power_signal, radio_ref(radio), radio_unref);
    nm_get_power(radio, owner);
    g_dbus_connection_call(bus, owner, NM_PATH, NM_NAME, "GetDevices", NULL, G_VARIANT_TYPE("(ao)"),
                           G_DBUS_CALL_FLAGS_NO_AUTO_START, -1, radio->nm_cancel,
                           wifi_list_ready, nm_request_new(radio, owner, 0));
}

static void nm_vanished(GDBusConnection *bus, const gchar *name, gpointer data)
{
    (void)bus;
    (void)name;
    IslandRadio *radio = data;
    if (!radio->stopped)
        nm_clear(radio);
}

static GVariant *bluez_property(GDBusInterface *interface, const char *name)
{
    return interface ? g_dbus_proxy_get_cached_property(G_DBUS_PROXY(interface), name) : NULL;
}

enum { ADAPTER_UNKNOWN, ADAPTER_OFF, ADAPTER_ON };

static gboolean bluez_powered(IslandRadio *radio)
{
    GHashTableIter iter;
    gpointer value;
    g_hash_table_iter_init(&iter, radio->bluetooth_adapters);
    while (g_hash_table_iter_next(&iter, NULL, &value))
        if (GPOINTER_TO_INT(value) == ADAPTER_ON)
            return TRUE;
    return FALSE;
}

static void bluez_sync_adapter(IslandRadio *radio, GDBusObject *object, gboolean power_changed)
{
    if (!radio->bluetooth)
        return;
    const char *path = g_dbus_object_get_object_path(object);
    g_autoptr(GDBusInterface) adapter = g_dbus_object_get_interface(object, BLUEZ_ADAPTER);
    g_autoptr(GVariant) value = bluez_property(adapter, "Powered");
    int state = value && g_variant_is_of_type(value, G_VARIANT_TYPE_BOOLEAN)
                    ? (g_variant_get_boolean(value) ? ADAPTER_ON : ADAPTER_OFF) : ADAPTER_UNKNOWN;
    int old = GPOINTER_TO_INT(g_hash_table_lookup(radio->bluetooth_adapters, path));
    if (state == old)
        return;

    /* Only explicit transitions count; startup and hotplug establish baselines. */
    const gboolean transition = power_changed && old != ADAPTER_UNKNOWN && state != ADAPTER_UNKNOWN;
    const gboolean was_powered = transition && bluez_powered(radio);
    if (state == ADAPTER_UNKNOWN)
        g_hash_table_remove(radio->bluetooth_adapters, path);
    else
        g_hash_table_insert(radio->bluetooth_adapters, g_strdup(path), GINT_TO_POINTER(state));
    if (transition && was_powered != bluez_powered(radio))
        radio_notify(radio, ISLAND_RADIO_BLUETOOTH_POWER, was_powered ? "Bluetooth · Tắt" : "Bluetooth · Bật", 0);
}

static gboolean bluez_is_audio(GDBusInterface *device)
{
    g_autoptr(GVariant) klass = bluez_property(device, "Class");
    if (klass && g_variant_is_of_type(klass, G_VARIANT_TYPE_UINT32)) {
        guint32 cod = g_variant_get_uint32(klass);
        if ((cod & 0x1f00) == 0x0400) { /* Audio/Video major class */
            switch (cod & 0xfc) {
            case 0x04: /* Wearable headset */
            case 0x08: /* Hands-free */
            case 0x14: /* Loudspeaker */
            case 0x18: /* Headphones */
            case 0x1c: /* Portable audio */
            case 0x20: /* Car audio */
            case 0x28: /* HiFi audio */
                return TRUE;
            }
        }
    }

    static const char *const audio_uuids[] = {
        "00001108-0000-1000-8000-00805f9b34fb", /* Headset */
        "0000110b-0000-1000-8000-00805f9b34fb", /* Audio Sink */
        "0000111e-0000-1000-8000-00805f9b34fb", /* Hands-Free */
        "00001131-0000-1000-8000-00805f9b34fb", /* Headset HS */
        "0000184e-0000-1000-8000-00805f9b34fb", /* Audio Stream Control */
        "0000fdf0-0000-1000-8000-00805f9b34fb", /* ASHA */
    };
    g_autoptr(GVariant) uuids = bluez_property(device, "UUIDs");
    if (!uuids || !g_variant_is_of_type(uuids, G_VARIANT_TYPE_STRING_ARRAY))
        return FALSE;
    GVariantIter iter;
    const char *uuid;
    g_variant_iter_init(&iter, uuids);
    while (g_variant_iter_next(&iter, "&s", &uuid))
        for (guint i = 0; i < G_N_ELEMENTS(audio_uuids); i++)
            if (g_ascii_strcasecmp(uuid, audio_uuids[i]) == 0)
                return TRUE;
    return FALSE;
}

static void bluez_remove_device(IslandRadio *radio, const char *path)
{
    BluetoothDevice *device = g_hash_table_lookup(radio->bluetooth_devices, path);
    if (!device)
        return;
    const guint64 source = device->source;
    const gboolean invalidate = device->headset_notified;
    g_hash_table_remove(radio->bluetooth_devices, path);
    if (invalidate)
        radio_notify(radio, ISLAND_RADIO_HEADSET, NULL, source);
}

static void bluez_sync(IslandRadio *radio, GDBusObject *object,
                       gboolean connection_changed, gboolean percentage_changed,
                       gboolean allow_pending)
{
    const char *path = g_dbus_object_get_object_path(object);
    g_autoptr(GDBusInterface) device = g_dbus_object_get_interface(object, BLUEZ_DEVICE);
    if (!device) {
        bluez_remove_device(radio, path);
        return;
    }

    BluetoothDevice *old = g_hash_table_lookup(radio->bluetooth_devices, path);
    if (!old) {
        old = g_new0(BluetoothDevice, 1);
        if (++radio->next_bluetooth_source == 0)
            ++radio->next_bluetooth_source;
        old->source = radio->next_bluetooth_source;
        old->connected = -1;
        old->percent = -1;
        g_hash_table_insert(radio->bluetooth_devices, g_strdup(path), old);
    }

    g_autoptr(GVariant) connected_value = bluez_property(device, "Connected");
    const int connected = connected_value && g_variant_is_of_type(connected_value, G_VARIANT_TYPE_BOOLEAN)
                              ? g_variant_get_boolean(connected_value) : -1;
    const gboolean transition = connection_changed && connected >= 0 && old->connected >= 0 &&
                                connected != old->connected;
    const gboolean invalidate = connected != TRUE && old->headset_notified;
    if (invalidate)
        old->headset_notified = FALSE;
    gboolean battery_notice = FALSE;
    if (radio->headset) {
        g_autoptr(GDBusInterface) battery = g_dbus_object_get_interface(object, BLUEZ_BATTERY);
        g_autoptr(GVariant) value = bluez_property(battery, "Percentage");
        int percent = value && g_variant_is_of_type(value, G_VARIANT_TYPE_BYTE)
                          ? g_variant_get_byte(value) : -1;
        if (percent > 100)
            percent = -1;
        if (connected != TRUE)
            old->waiting_for_battery = FALSE;
        else if (transition)
            old->waiting_for_battery = TRUE;
        battery_notice = connected == TRUE && percent >= 0 &&
                         ((allow_pending && old->waiting_for_battery) ||
                          (percentage_changed && old->percent >= 0 && old->percent != percent)) &&
                         bluez_is_audio(device);
        if (battery_notice) {
            old->waiting_for_battery = FALSE;
            old->headset_notified = TRUE;
        }
        old->percent = percent;
    }
    old->connected = connected;

    if ((transition && radio->bluetooth) || battery_notice || invalidate) {
        const guint64 source = old->source;
        char label[32];
        if (battery_notice)
            g_snprintf(label, sizeof label, "Pin tai nghe %d%%", old->percent);
        radio_ref(radio); /* The callback may free the monitor. */
        if (invalidate)
            radio_notify(radio, ISLAND_RADIO_HEADSET, NULL, source);
        if (transition && radio->bluetooth)
            radio_notify(radio, ISLAND_RADIO_BLUETOOTH,
                         connected ? "Bluetooth đã kết nối" : "Bluetooth đã ngắt", source);
        if (battery_notice)
            radio_notify(radio, ISLAND_RADIO_HEADSET, label, source);
        radio_unref(radio);
    }
}

static void bluez_object_added(GDBusObjectManager *manager, GDBusObject *object, gpointer data)
{
    (void)manager;
    bluez_sync_adapter(data, object, FALSE);
    bluez_sync(data, object, FALSE, FALSE, FALSE);
}

static void bluez_object_removed(GDBusObjectManager *manager, GDBusObject *object, gpointer data)
{
    (void)manager;
    IslandRadio *radio = data;
    if (radio->bluetooth)
        g_hash_table_remove(radio->bluetooth_adapters, g_dbus_object_get_object_path(object));
    bluez_remove_device(radio, g_dbus_object_get_object_path(object));
}

static void bluez_interface_added(GDBusObjectManager *manager, GDBusObject *object,
                                  GDBusInterface *interface, gpointer data)
{
    (void)manager;
    if (g_str_equal(g_dbus_proxy_get_interface_name(G_DBUS_PROXY(interface)), BLUEZ_ADAPTER))
        bluez_sync_adapter(data, object, FALSE);
    bluez_sync(data, object, FALSE, FALSE, TRUE);
}

static void bluez_interface_removed(GDBusObjectManager *manager, GDBusObject *object,
                                    GDBusInterface *interface, gpointer data)
{
    (void)manager;
    if (g_str_equal(g_dbus_proxy_get_interface_name(G_DBUS_PROXY(interface)), BLUEZ_ADAPTER))
        bluez_sync_adapter(data, object, FALSE);
    bluez_sync(data, object, FALSE, FALSE, FALSE);
}

static void bluez_properties(GDBusObjectManagerClient *manager, GDBusObjectProxy *object,
                              GDBusProxy *interface, GVariant *changed,
                              const gchar *const *invalidated, gpointer data)
{
    (void)manager;
    IslandRadio *radio = data;
    const char *name = g_dbus_proxy_get_interface_name(interface);
    if (g_str_equal(name, BLUEZ_ADAPTER)) {
        gboolean powered;
        if (radio->bluetooth &&
            (g_variant_lookup(changed, "Powered", "b", &powered) ||
             (invalidated && g_strv_contains(invalidated, "Powered"))))
            bluez_sync_adapter(radio, G_DBUS_OBJECT(object), TRUE);
        return;
    }
    const gboolean device = g_str_equal(name, BLUEZ_DEVICE);
    const gboolean battery = radio->headset && g_str_equal(name, BLUEZ_BATTERY);
    if (!device && !battery)
        return;

    /* Ignore unrelated traffic such as RSSI updates during discovery. */
    gboolean connected;
    guint8 percent;
    const gboolean connection_changed = device && g_variant_lookup(changed, "Connected", "b", &connected);
    const gboolean percentage_changed = battery && g_variant_lookup(changed, "Percentage", "y", &percent);
    g_autoptr(GVariant) klass = device && radio->headset ? g_variant_lookup_value(changed, "Class", NULL) : NULL;
    g_autoptr(GVariant) uuids = device && radio->headset ? g_variant_lookup_value(changed, "UUIDs", NULL) : NULL;
    if (connection_changed || percentage_changed || klass || uuids ||
        (invalidated && g_strv_contains(invalidated, device ? "Connected" : "Percentage")))
        bluez_sync(radio, G_DBUS_OBJECT(object), connection_changed, percentage_changed, TRUE);
}

typedef struct {
    IslandRadio *radio;
    GCancellable *cancel;
} BluezRequest;

static void bluez_ready(GObject *source, GAsyncResult *result, gpointer data)
{
    (void)source;
    g_autofree BluezRequest *request = data;
    IslandRadio *radio = request->radio;
    g_autoptr(GDBusObjectManager) manager = g_dbus_object_manager_client_new_for_bus_finish(result, NULL);
    const gboolean current = !radio->stopped && request->cancel == radio->bluez_cancel;
    g_object_unref(request->cancel);
    if (current)
        g_clear_object(&radio->bluez_cancel);
    if (manager && current) {
        radio->bluez = g_steal_pointer(&manager);
        g_signal_connect(radio->bluez, "object-added", G_CALLBACK(bluez_object_added), radio);
        g_signal_connect(radio->bluez, "object-removed", G_CALLBACK(bluez_object_removed), radio);
        g_signal_connect(radio->bluez, "interface-added", G_CALLBACK(bluez_interface_added), radio);
        g_signal_connect(radio->bluez, "interface-removed", G_CALLBACK(bluez_interface_removed), radio);
        g_signal_connect(radio->bluez, "interface-proxy-properties-changed", G_CALLBACK(bluez_properties), radio);
        GList *objects = g_dbus_object_manager_get_objects(radio->bluez);
        for (GList *item = objects; item; item = item->next)
            bluez_object_added(radio->bluez, item->data, radio);
        g_list_free_full(objects, g_object_unref);
    }
    radio_unref(radio);
}

static void stop_bluez(IslandRadio *radio)
{
    if (radio->bluez_cancel) {
        g_cancellable_cancel(radio->bluez_cancel);
        g_clear_object(&radio->bluez_cancel);
    }
    if (radio->bluez) {
        g_signal_handlers_disconnect_by_data(radio->bluez, radio);
        g_clear_object(&radio->bluez);
    }
    g_clear_pointer(&radio->bluetooth_devices, g_hash_table_unref);
}

void island_radio_configure(IslandRadio *radio, gboolean wifi, gboolean bluetooth,
                            gboolean headset)
{
    if (wifi && !radio->nm_watch) {
        radio->wifi_devices = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
        radio->nm_watch = g_bus_watch_name(G_BUS_TYPE_SYSTEM, NM_NAME, G_BUS_NAME_WATCHER_FLAGS_NONE,
                                           nm_appeared, nm_vanished, radio_ref(radio), radio_unref);
    } else if (!wifi && radio->nm_watch) {
        g_clear_handle_id(&radio->nm_watch, g_bus_unwatch_name);
        nm_clear(radio);
        g_clear_pointer(&radio->wifi_devices, g_hash_table_unref);
    }

    const gboolean bt_changed = radio->bluetooth != bluetooth;
    const gboolean headset_changed = radio->headset != headset;
    radio->bluetooth = bluetooth;
    radio->headset = headset;
    if (bt_changed) {
        if (bluetooth)
            radio->bluetooth_adapters = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
        else
            g_clear_pointer(&radio->bluetooth_adapters, g_hash_table_unref);
    }
    if (!bluetooth && !headset) {
        stop_bluez(radio);
        return;
    }
    if (!radio->bluetooth_devices) {
        radio->bluetooth_devices = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
        radio->bluez_cancel = g_cancellable_new();
        BluezRequest *request = g_new(BluezRequest, 1);
        *request = (BluezRequest){radio_ref(radio), g_object_ref(radio->bluez_cancel)};
        g_dbus_object_manager_client_new_for_bus(
            G_BUS_TYPE_SYSTEM, G_DBUS_OBJECT_MANAGER_CLIENT_FLAGS_DO_NOT_AUTO_START,
            BLUEZ_NAME, "/", NULL, NULL, NULL, radio->bluez_cancel, bluez_ready, request);
    } else if (radio->bluez && (bt_changed || headset_changed)) {
        if (headset_changed) {
            GHashTableIter iter;
            gpointer value;
            g_hash_table_iter_init(&iter, radio->bluetooth_devices);
            while (g_hash_table_iter_next(&iter, NULL, &value)) {
                BluetoothDevice *device = value;
                device->waiting_for_battery = device->headset_notified = FALSE;
                device->percent = -1;
            }
        }
        if ((bt_changed && bluetooth) || (headset_changed && headset)) {
            GList *objects = g_dbus_object_manager_get_objects(radio->bluez);
            for (GList *item = objects; item; item = item->next) {
                if (bt_changed && bluetooth)
                    bluez_sync_adapter(radio, item->data, FALSE);
                if (headset_changed && headset)
                    bluez_sync(radio, item->data, FALSE, FALSE, FALSE);
            }
            g_list_free_full(objects, g_object_unref);
        }
    }
}

IslandRadio *island_radio_new(gboolean wifi, gboolean bluetooth, gboolean headset,
                             void (*notify)(IslandRadioEvent kind, const char *label,
                                            guint64 source, gpointer data),
                             gpointer data)
{
    if ((!wifi && !bluetooth && !headset) || !notify)
        return NULL;

    IslandRadio *radio = g_new0(IslandRadio, 1);
    radio->refs = 1;
    radio->notify = notify;
    radio->data = data;
    island_radio_configure(radio, wifi, bluetooth, headset);
    return radio;
}

void island_radio_free(IslandRadio *radio)
{
    if (!radio || radio->stopped)
        return;
    radio->stopped = TRUE;
    island_radio_configure(radio, FALSE, FALSE, FALSE);
    radio_unref(radio);
}
