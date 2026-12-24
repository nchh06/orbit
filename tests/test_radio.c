#include "island_radio.h"

#include <gio/gio.h>
#include <string.h>

#define NM "org.freedesktop.NetworkManager"
#define NM_PATH "/org/freedesktop/NetworkManager"
#define WIFI_PATH NM_PATH "/Devices/1"
#define WIRED_PATH NM_PATH "/Devices/2"
#define BLUEZ "org.bluez"
#define ADAPTER0 "/org/bluez/hci0"
#define ADAPTER1 "/org/bluez/hci1"
#define ADAPTER_IFACE BLUEZ ".Adapter1"
#define HEADSET "/org/bluez/hci0/dev_01"
#define MOUSE "/org/bluez/hci0/dev_02"
#define HEADSET2 "/org/bluez/hci1/dev_01"
#define PROPS "org.freedesktop.DBus.Properties"
#define OM "org.freedesktop.DBus.ObjectManager"

static const char mock_xml[] =
    "<node>"
    " <interface name='" NM "'>"
    "  <method name='GetDevices'><arg type='ao' direction='out'/></method>"
    " </interface>"
    " <interface name='" PROPS "'>"
    "  <method name='Get'><arg type='s' direction='in'/><arg type='s' direction='in'/>"
    "   <arg type='v' direction='out'/></method>"
    "  <method name='GetAll'><arg type='s' direction='in'/>"
    "   <arg type='a{sv}' direction='out'/></method>"
    " </interface>"
    " <interface name='" OM "'>"
    "  <method name='GetManagedObjects'><arg type='a{oa{sa{sv}}}' direction='out'/></method>"
    " </interface>"
    "</node>";

typedef struct {
    GDBusConnection *bus;
    gboolean no_devices;
    gboolean wifi_enabled;
    gboolean adapters_present[2];
    gboolean powered[2];
    guint wifi_state;
    gboolean wifi_present;
    gboolean headset_present;
    gboolean headset_connected;
    gboolean battery_present;
    guint8 battery;
    guint wifi_queries;
    guint power_queries;
    guint bluez_queries;
    gboolean defer_wifi_power;
    GDBusMethodInvocation *pending_wifi_power;
} Mock;

static GVariant *battery_properties(guint8 percent)
{
    GVariantBuilder properties;
    g_variant_builder_init(&properties, G_VARIANT_TYPE_VARDICT);
    g_variant_builder_add(&properties, "{sv}", "Percentage", g_variant_new_byte(percent));
    return g_variant_builder_end(&properties);
}

static GVariant *bluez_interfaces(const Mock *mock, gboolean headset)
{
    GVariantBuilder interfaces, properties;
    g_variant_builder_init(&interfaces, G_VARIANT_TYPE("a{sa{sv}}"));
    g_variant_builder_init(&properties, G_VARIANT_TYPE_VARDICT);
    g_variant_builder_add(&properties, "{sv}", "Connected",
                          g_variant_new_boolean(!headset || mock->headset_connected));
    const char *uuids[] = { "0000110b-0000-1000-8000-00805f9b34fb", NULL };
    if (headset) {
        g_variant_builder_add(&properties, "{sv}", "UUIDs", g_variant_new_strv(uuids, -1));
        g_variant_builder_add(&properties, "{sv}", "Alias", g_variant_new_string("Test Headset"));
        g_variant_builder_add(&properties, "{sv}", "Address", g_variant_new_string("02:00:00:00:00:01"));
    }
    g_variant_builder_add(&interfaces, "{s@a{sv}}", BLUEZ ".Device1",
                          g_variant_builder_end(&properties));
    if (!headset || mock->battery_present)
        g_variant_builder_add(&interfaces, "{s@a{sv}}", BLUEZ ".Battery1",
                              battery_properties(mock->battery));
    return g_variant_builder_end(&interfaces);
}

static GVariant *adapter_interfaces(gboolean powered)
{
    GVariantBuilder interfaces, properties;
    g_variant_builder_init(&interfaces, G_VARIANT_TYPE("a{sa{sv}}"));
    g_variant_builder_init(&properties, G_VARIANT_TYPE_VARDICT);
    g_variant_builder_add(&properties, "{sv}", "Powered", g_variant_new_boolean(powered));
    g_variant_builder_add(&interfaces, "{s@a{sv}}", ADAPTER_IFACE, g_variant_builder_end(&properties));
    return g_variant_builder_end(&interfaces);
}

static void method(GDBusConnection *bus, const gchar *sender, const gchar *path,
                   const gchar *interface, const gchar *name, GVariant *parameters,
                   GDBusMethodInvocation *call, gpointer data)
{
    (void)bus;
    (void)sender;
    (void)interface;
    Mock *mock = data;
    if (g_str_equal(name, "GetDevices")) {
        const char *paths[] = {
            mock->no_devices ? NULL : WIRED_PATH, mock->wifi_present ? WIFI_PATH : NULL, NULL,
        };
        g_dbus_method_invocation_return_value(call, g_variant_new("(^ao)", paths));
    } else if (g_str_equal(name, "Get")) {
        const char *target, *property;
        g_variant_get(parameters, "(&s&s)", &target, &property);
        g_assert_cmpstr(path, ==, NM_PATH);
        g_assert_cmpstr(target, ==, NM);
        g_assert_cmpstr(property, ==, "WirelessEnabled");
        mock->power_queries++;
        if (mock->defer_wifi_power) {
            g_assert_null(mock->pending_wifi_power);
            mock->pending_wifi_power = call;
        } else {
            g_dbus_method_invocation_return_value(call,
                g_variant_new("(v)", g_variant_new_boolean(mock->wifi_enabled)));
        }
    } else if (g_str_equal(name, "GetAll")) {
        const gboolean wifi = g_str_equal(path, WIFI_PATH);
        GVariantBuilder props;
        g_variant_builder_init(&props, G_VARIANT_TYPE_VARDICT);
        g_variant_builder_add(&props, "{sv}", "DeviceType", g_variant_new_uint32(wifi ? 2 : 1));
        g_variant_builder_add(&props, "{sv}", "State",
                              g_variant_new_uint32(wifi ? mock->wifi_state : 100));
        mock->wifi_queries += wifi;
        g_dbus_method_invocation_return_value(call, g_variant_new("(a{sv})", &props));
    } else {
        GVariantBuilder objects;
        g_variant_builder_init(&objects, G_VARIANT_TYPE("a{oa{sa{sv}}}"));
        if (mock->adapters_present[0])
            g_variant_builder_add(&objects, "{o@a{sa{sv}}}", ADAPTER0, adapter_interfaces(mock->powered[0]));
        if (mock->adapters_present[1])
            g_variant_builder_add(&objects, "{o@a{sa{sv}}}", ADAPTER1, adapter_interfaces(mock->powered[1]));
        if (mock->headset_present)
            g_variant_builder_add(&objects, "{o@a{sa{sv}}}", HEADSET, bluez_interfaces(mock, TRUE));
        if (!mock->no_devices)
            g_variant_builder_add(&objects, "{o@a{sa{sv}}}", MOUSE, bluez_interfaces(mock, FALSE));
        mock->bluez_queries++;
        g_dbus_method_invocation_return_value(call, g_variant_new("(a{oa{sa{sv}}})", &objects));
    }
}

static const GDBusInterfaceVTable mock_vtable = { .method_call = method };

static void own_name(const Mock *mock, const char *name, gboolean own)
{
    g_autoptr(GError) error = NULL;
    g_autoptr(GVariant) reply = g_dbus_connection_call_sync(
        mock->bus, "org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus",
        own ? "RequestName" : "ReleaseName",
        own ? g_variant_new("(su)", name, 0u) : g_variant_new("(s)", name),
        G_VARIANT_TYPE("(u)"), G_DBUS_CALL_FLAGS_NONE, 3000, NULL, &error);
    g_assert_no_error(error);
    guint32 status;
    g_variant_get(reply, "(u)", &status);
    g_assert_cmpuint(status, ==, 1u);
}

static void signal_on(const Mock *mock, const char *path, const char *interface,
                      const char *name, GVariant *parameters)
{
    g_autoptr(GError) error = NULL;
    g_assert_true(g_dbus_connection_emit_signal(mock->bus, NULL, path, interface, name,
                                                parameters, &error));
    g_assert_no_error(error);
}

static void nm_state(Mock *mock, const char *path, guint state, guint reason)
{
    guint old = 100;
    if (g_str_equal(path, WIFI_PATH)) {
        old = mock->wifi_state;
        mock->wifi_state = state;
    }
    signal_on(mock, path, NM ".Device", "StateChanged", g_variant_new("(uuu)", state, old, reason));
}

static void property_change(const Mock *mock, const char *path, const char *interface,
                            const char *name, GVariant *value)
{
    GVariantBuilder properties;
    g_variant_builder_init(&properties, G_VARIANT_TYPE_VARDICT);
    g_variant_builder_add(&properties, "{sv}", name, value);
    signal_on(mock, path, PROPS, "PropertiesChanged",
              g_variant_new("(sa{sv}^as)", interface, &properties, (const char *[]) { NULL }));
}

static void nm_enabled(Mock *mock, gboolean enabled)
{
    mock->wifi_enabled = enabled;
    property_change(mock, NM_PATH, NM, "WirelessEnabled", g_variant_new_boolean(enabled));
}

static void nm_invalidate_enabled(const Mock *mock)
{
    GVariantBuilder properties;
    g_variant_builder_init(&properties, G_VARIANT_TYPE_VARDICT);
    signal_on(mock, NM_PATH, PROPS, "PropertiesChanged", g_variant_new(
        "(sa{sv}^as)", NM, &properties, (const char *[]) { "WirelessEnabled", NULL }));
}

static void bluez_powered(Mock *mock, guint adapter, gboolean powered)
{
    mock->powered[adapter] = powered;
    property_change(mock, adapter == 0 ? ADAPTER0 : ADAPTER1, ADAPTER_IFACE,
                    "Powered", g_variant_new_boolean(powered));
}

static void bluez_connected(Mock *mock, gboolean connected)
{
    mock->headset_connected = connected;
    property_change(mock, HEADSET, BLUEZ ".Device1", "Connected", g_variant_new_boolean(connected));
}

static gboolean end_wait(gpointer data)
{
    g_main_loop_quit(data);
    return G_SOURCE_REMOVE;
}

static void drain_for(guint ms)
{
    g_autoptr(GMainLoop) loop = g_main_loop_new(NULL, FALSE);
    g_timeout_add(ms, end_wait, loop);
    g_main_loop_run(loop);
}

static void wait_queries(const Mock *mock, guint wifi, guint bluez, guint power)
{
    const gint64 deadline = g_get_monotonic_time() + 3 * G_TIME_SPAN_SECOND;
    while ((mock->wifi_queries < wifi || mock->bluez_queries < bluez || mock->power_queries < power) &&
           g_get_monotonic_time() < deadline)
        drain_for(5);
    g_assert_cmpuint(mock->wifi_queries, ==, wifi);
    g_assert_cmpuint(mock->bluez_queries, ==, bluez);
    g_assert_cmpuint(mock->power_queries, ==, power);
    drain_for(20); /* Let the client finish caching the replies. */
}

typedef struct {
    IslandRadioEvent kind;
    guint64 source;
    const char *label;
} RadioNotice;

static void save_label(IslandRadioEvent kind, const char *label, guint64 source, gpointer data)
{
    const gsize length = label ? strlen(label) + 1 : 0;
    RadioNotice *notice = g_malloc(sizeof *notice + length);
    notice->kind = kind;
    notice->source = source;
    notice->label = length ? memcpy(notice + 1, label, length) : NULL;
    if (kind == ISLAND_RADIO_BLUETOOTH || kind == ISLAND_RADIO_HEADSET)
        g_assert_cmpuint(source, !=, 0);
    else
        g_assert_cmpuint(source, ==, 0);
    g_ptr_array_add(data, notice);
}

typedef struct {
    GPtrArray *labels;
    IslandRadio *radio;
} FreeOnNotify;

static void free_on_notify(IslandRadioEvent kind, const char *label, guint64 source, gpointer data)
{
    FreeOnNotify *fixture = data;
    save_label(kind, label, source, fixture->labels);
    g_clear_pointer(&fixture->radio, island_radio_free);
}

static void expect_notice_count(GPtrArray *labels, guint count)
{
    const gint64 deadline = g_get_monotonic_time() + 3 * G_TIME_SPAN_SECOND;
    while (labels->len < count && g_get_monotonic_time() < deadline)
        drain_for(5);
    drain_for(20);
    g_assert_cmpuint(labels->len, ==, count);
}

static guint64 assert_notice(GPtrArray *labels, guint index, IslandRadioEvent kind, const char *label)
{
    const RadioNotice *notice = g_ptr_array_index(labels, index);
    g_assert_cmpint(notice->kind, ==, kind);
    g_assert_cmpstr(notice->label, ==, label);
    return notice->source;
}

static void expect_labels(GPtrArray *labels, const char *const *expected)
{
    guint count = 0;
    while (expected[count])
        count++;
    expect_notice_count(labels, count);
    for (guint i = 0; i < count; i++) {
        const RadioNotice *notice = g_ptr_array_index(labels, i);
        g_assert_cmpstr(notice->label, ==, expected[i]);
    }
    g_ptr_array_set_size(labels, 0);
}

static void expect_event(GPtrArray *labels, IslandRadioEvent kind, const char *label)
{
    expect_notice_count(labels, 1);
    assert_notice(labels, 0, kind, label);
    g_ptr_array_set_size(labels, 0);
}

static void private_bus(void)
{
    g_autoptr(GTestDBus) test_bus = g_test_dbus_new(G_TEST_DBUS_NONE);
    g_test_dbus_up(test_bus);
    const char *address = g_test_dbus_get_bus_address(test_bus);
    g_assert_true(g_setenv("DBUS_SYSTEM_BUS_ADDRESS", address, TRUE));
    g_autoptr(GError) error = NULL;
    g_autoptr(GDBusConnection) bus = g_dbus_connection_new_for_address_sync(
        address, G_DBUS_CONNECTION_FLAGS_AUTHENTICATION_CLIENT |
                 G_DBUS_CONNECTION_FLAGS_MESSAGE_BUS_CONNECTION, NULL, NULL, &error);
    g_assert_no_error(error);
    g_autoptr(GDBusNodeInfo) node = g_dbus_node_info_new_for_xml(mock_xml, &error);
    g_assert_no_error(error);
    Mock mock = {
        .bus = bus, .wifi_state = 100, .wifi_present = TRUE, .headset_present = TRUE,
        .headset_connected = TRUE, .battery_present = TRUE, .battery = 80,
        .wifi_enabled = TRUE, .adapters_present = { TRUE, TRUE }, .powered = { TRUE, FALSE },
    };
    const char *paths[] = { NM_PATH, WIFI_PATH, WIRED_PATH, "/", NM_PATH };
    const guint iface_indices[] = { 0, 1, 1, 2, 1 };
    guint registrations[G_N_ELEMENTS(paths)];
    for (guint i = 0; i < G_N_ELEMENTS(paths); i++) {
        registrations[i] = g_dbus_connection_register_object(
            bus, paths[i], node->interfaces[iface_indices[i]], &mock_vtable, &mock, NULL, &error);
        g_assert_no_error(error);
        g_assert_cmpuint(registrations[i], !=, 0);
    }

    g_autoptr(GPtrArray) all = g_ptr_array_new_with_free_func(g_free);
    g_autoptr(GPtrArray) bt = g_ptr_array_new_with_free_func(g_free);
    g_autoptr(GPtrArray) battery = g_ptr_array_new_with_free_func(g_free);
    g_autoptr(GPtrArray) wifi = g_ptr_array_new_with_free_func(g_free);
    IslandRadio *monitors[] = {
        island_radio_new(TRUE, TRUE, TRUE, save_label, all),
        island_radio_new(FALSE, TRUE, FALSE, save_label, bt),
        island_radio_new(FALSE, FALSE, TRUE, save_label, battery),
        island_radio_new(TRUE, FALSE, FALSE, save_label, wifi),
    };
    const char *const empty[] = { NULL };
    expect_labels(all, empty); /* Nothing owns the names yet. */
    own_name(&mock, NM, TRUE);
    own_name(&mock, BLUEZ, TRUE);
    wait_queries(&mock, 2, 3, 2);
    expect_labels(all, empty); /* Initial connected states and battery are silent. */

    nm_state(&mock, WIRED_PATH, 30, 0);
    nm_state(&mock, WIFI_PATH, 110, 0);
    nm_state(&mock, WIFI_PATH, 30, 0);
    nm_state(&mock, WIFI_PATH, 100, 0);
    expect_labels(all, (const char *[]) { "Wi-Fi đã ngắt", "Wi-Fi đã kết nối", NULL });
    expect_labels(wifi, (const char *[]) { "Wi-Fi đã ngắt", "Wi-Fi đã kết nối", NULL });

    bluez_connected(&mock, FALSE);
    bluez_connected(&mock, TRUE);
    property_change(&mock, MOUSE, BLUEZ ".Battery1", "Percentage", g_variant_new_byte(66));
    property_change(&mock, HEADSET, BLUEZ ".Battery1", "Percentage", g_variant_new_byte(80));
    property_change(&mock, HEADSET, BLUEZ ".Battery1", "Percentage", g_variant_new_byte(79));
    expect_notice_count(all, 4);
    const guint64 source = assert_notice(all, 0, ISLAND_RADIO_BLUETOOTH, "Bluetooth đã ngắt");
    g_assert_cmpuint(assert_notice(all, 1, ISLAND_RADIO_BLUETOOTH, "Bluetooth đã kết nối"), ==, source);
    g_assert_cmpuint(assert_notice(all, 2, ISLAND_RADIO_HEADSET, "Pin tai nghe 80%"), ==, source);
    g_assert_cmpuint(assert_notice(all, 3, ISLAND_RADIO_HEADSET, "Pin tai nghe 79%"), ==, source);
    g_ptr_array_set_size(all, 0);
    expect_labels(bt, (const char *[]) { "Bluetooth đã ngắt", "Bluetooth đã kết nối", NULL });
    expect_labels(battery, (const char *[]) { "Pin tai nghe 80%", "Pin tai nghe 79%", NULL });
    expect_labels(wifi, empty);

    /* Each adapter can report the same alias, address and battery label. */
    signal_on(&mock, "/", OM, "InterfacesAdded",
              g_variant_new("(o@a{sa{sv}})", HEADSET2, bluez_interfaces(&mock, TRUE)));
    property_change(&mock, HEADSET2, BLUEZ ".Battery1", "Percentage", g_variant_new_byte(79));
    expect_notice_count(all, 1);
    const guint64 source2 = assert_notice(all, 0, ISLAND_RADIO_HEADSET, "Pin tai nghe 79%");
    g_assert_cmpuint(source2, !=, source);
    g_ptr_array_set_size(all, 0);

    mock.battery_present = FALSE;
    signal_on(&mock, "/", OM, "InterfacesRemoved",
              g_variant_new("(o^as)", HEADSET, (const char *[]) { BLUEZ ".Battery1", NULL }));
    bluez_connected(&mock, FALSE);
    bluez_connected(&mock, TRUE);
    mock.battery_present = TRUE;
    GVariantBuilder interfaces;
    g_variant_builder_init(&interfaces, G_VARIANT_TYPE("a{sa{sv}}"));
    g_variant_builder_add(&interfaces, "{s@a{sv}}", BLUEZ ".Battery1", battery_properties(78));
    signal_on(&mock, "/", OM, "InterfacesAdded", g_variant_new("(oa{sa{sv}})", HEADSET, &interfaces));
    expect_notice_count(all, 4);
    g_assert_cmpuint(assert_notice(all, 0, ISLAND_RADIO_HEADSET, NULL), ==, source);
    g_assert_cmpuint(assert_notice(all, 1, ISLAND_RADIO_BLUETOOTH, "Bluetooth đã ngắt"), ==, source);
    g_assert_cmpuint(assert_notice(all, 2, ISLAND_RADIO_BLUETOOTH, "Bluetooth đã kết nối"), ==, source);
    g_assert_cmpuint(assert_notice(all, 3, ISLAND_RADIO_HEADSET, "Pin tai nghe 78%"), ==, source);
    g_ptr_array_set_size(all, 0);
    property_change(&mock, HEADSET2, BLUEZ ".Battery1", "Percentage", g_variant_new_byte(78));
    expect_notice_count(all, 1);
    g_assert_cmpuint(assert_notice(all, 0, ISLAND_RADIO_HEADSET, "Pin tai nghe 78%"), ==, source2);
    g_ptr_array_set_size(all, 0);
    signal_on(&mock, "/", OM, "InterfacesRemoved",
              g_variant_new("(o^as)", HEADSET2, (const char *[]) { BLUEZ ".Device1", NULL }));
    expect_notice_count(all, 1);
    g_assert_cmpuint(assert_notice(all, 0, ISLAND_RADIO_HEADSET, NULL), ==, source2);
    g_ptr_array_set_size(all, 0);

    nm_state(&mock, WIFI_PATH, 30, 36); /* NM reports removal, not a user-visible disconnect. */
    signal_on(&mock, NM_PATH, NM, "DeviceRemoved", g_variant_new("(o)", WIFI_PATH));
    mock.wifi_state = 100;
    signal_on(&mock, NM_PATH, NM, "DeviceAdded", g_variant_new("(o)", WIFI_PATH));
    signal_on(&mock, "/", OM, "InterfacesRemoved",
              g_variant_new("(o^as)", HEADSET,
                            (const char *[]) { BLUEZ ".Device1", BLUEZ ".Battery1", NULL }));
    signal_on(&mock, "/", OM, "InterfacesAdded",
              g_variant_new("(o@a{sa{sv}})", HEADSET, bluez_interfaces(&mock, TRUE)));
    wait_queries(&mock, 4, 3, 2);
    expect_notice_count(all, 1);
    g_assert_cmpuint(assert_notice(all, 0, ISLAND_RADIO_HEADSET, NULL), ==, source);
    g_ptr_array_set_size(all, 0);

    property_change(&mock, HEADSET, BLUEZ ".Battery1", "Percentage", g_variant_new_byte(79));
    expect_notice_count(all, 1);
    const guint64 readded = assert_notice(all, 0, ISLAND_RADIO_HEADSET, "Pin tai nghe 79%");
    g_assert_cmpuint(readded, !=, source);
    g_assert_cmpuint(readded, !=, source2);
    g_ptr_array_set_size(all, 0);

    own_name(&mock, NM, FALSE);
    own_name(&mock, BLUEZ, FALSE);
    expect_notice_count(all, 1);
    g_assert_cmpuint(assert_notice(all, 0, ISLAND_RADIO_HEADSET, NULL), ==, readded);
    g_ptr_array_set_size(all, 0);
    mock.wifi_state = 30;
    mock.headset_connected = FALSE;
    own_name(&mock, NM, TRUE);
    own_name(&mock, BLUEZ, TRUE);
    wait_queries(&mock, 6, 6, 4);
    expect_labels(all, empty);
    nm_state(&mock, WIFI_PATH, 100, 0);
    expect_event(all, ISLAND_RADIO_WIFI, "Wi-Fi đã kết nối");
    bluez_connected(&mock, TRUE);
    expect_notice_count(all, 2);
    const guint64 restarted = assert_notice(all, 0, ISLAND_RADIO_BLUETOOTH, "Bluetooth đã kết nối");
    g_assert_cmpuint(restarted, !=, readded);
    g_assert_cmpuint(assert_notice(all, 1, ISLAND_RADIO_HEADSET, "Pin tai nghe 80%"), ==, restarted);
    g_ptr_array_set_size(all, 0);

    for (guint i = 0; i < G_N_ELEMENTS(monitors); i++)
        island_radio_free(monitors[i]);
    island_radio_free(island_radio_new(TRUE, TRUE, TRUE, save_label, all));
    nm_state(&mock, WIFI_PATH, 30, 0);
    bluez_connected(&mock, FALSE);
    expect_labels(all, empty);
    FreeOnNotify fixture = { .labels = all };
    fixture.radio = island_radio_new(FALSE, TRUE, TRUE, free_on_notify, &fixture);
    wait_queries(&mock, 6, 7, 4);
    bluez_connected(&mock, TRUE);
    expect_labels(all, (const char *[]) { "Bluetooth đã kết nối", NULL });
    g_assert_null(fixture.radio);
    island_radio_free(NULL);

    /* Power is meaningful without a Wi-Fi device or a paired BlueZ device. */
    own_name(&mock, NM, FALSE);
    own_name(&mock, BLUEZ, FALSE);
    mock.no_devices = TRUE;
    mock.wifi_present = FALSE;
    mock.headset_present = FALSE;
    mock.wifi_enabled = FALSE;
    mock.powered[0] = FALSE;
    IslandRadio *power = island_radio_new(TRUE, TRUE, FALSE, save_label, all);
    IslandRadio *headset_only = island_radio_new(FALSE, FALSE, TRUE, save_label, battery);
    g_assert_null(island_radio_new(FALSE, FALSE, FALSE, save_label, all));
    g_ptr_array_set_size(battery, 0);
    own_name(&mock, NM, TRUE);
    own_name(&mock, BLUEZ, TRUE);
    wait_queries(&mock, 6, 9, 5);
    expect_labels(all, empty);

    nm_enabled(&mock, TRUE);
    nm_enabled(&mock, TRUE);
    expect_event(all, ISLAND_RADIO_WIFI_POWER, "Wi-Fi · Bật");
    nm_enabled(&mock, FALSE);
    expect_event(all, ISLAND_RADIO_WIFI_POWER, "Wi-Fi · Tắt");
    bluez_powered(&mock, 1, TRUE);
    bluez_powered(&mock, 1, TRUE);
    expect_event(all, ISLAND_RADIO_BLUETOOTH_POWER, "Bluetooth · Bật");
    bluez_powered(&mock, 0, TRUE);
    bluez_powered(&mock, 1, FALSE);
    expect_labels(all, empty); /* Another adapter remains powered. */
    bluez_powered(&mock, 0, FALSE);
    expect_event(all, ISLAND_RADIO_BLUETOOTH_POWER, "Bluetooth · Tắt");
    expect_labels(battery, empty); /* Headset-only mode ignores both radios' power. */

    own_name(&mock, NM, FALSE);
    own_name(&mock, BLUEZ, FALSE);
    expect_labels(all, empty);
    mock.wifi_enabled = TRUE;
    mock.powered[1] = TRUE;
    own_name(&mock, NM, TRUE);
    own_name(&mock, BLUEZ, TRUE);
    wait_queries(&mock, 6, 11, 6);
    expect_labels(all, empty); /* Different power states after restart are silent. */
    nm_enabled(&mock, FALSE);
    expect_event(all, ISLAND_RADIO_WIFI_POWER, "Wi-Fi · Tắt");
    bluez_powered(&mock, 1, FALSE);
    expect_event(all, ISLAND_RADIO_BLUETOOTH_POWER, "Bluetooth · Tắt");

    signal_on(&mock, "/", OM, "InterfacesRemoved",
              g_variant_new("(o^as)", ADAPTER1, (const char *[]) { ADAPTER_IFACE, NULL }));
    signal_on(&mock, "/", OM, "InterfacesAdded",
              g_variant_new("(o@a{sa{sv}})", ADAPTER1, adapter_interfaces(TRUE)));
    expect_labels(all, empty);
    bluez_powered(&mock, 1, FALSE);
    expect_event(all, ISLAND_RADIO_BLUETOOTH_POWER, "Bluetooth · Tắt");

    mock.wifi_enabled = TRUE;
    nm_invalidate_enabled(&mock);
    expect_event(all, ISLAND_RADIO_WIFI_POWER, "Wi-Fi · Bật");
    mock.defer_wifi_power = TRUE;
    nm_invalidate_enabled(&mock);
    wait_queries(&mock, 6, 11, 8);
    g_assert_nonnull(mock.pending_wifi_power);
    nm_enabled(&mock, FALSE);
    g_dbus_method_invocation_return_value(g_steal_pointer(&mock.pending_wifi_power),
                                          g_variant_new("(v)", g_variant_new_boolean(TRUE)));
    expect_event(all, ISLAND_RADIO_WIFI_POWER, "Wi-Fi · Tắt"); /* Ignore a stale read. */

    nm_invalidate_enabled(&mock);
    wait_queries(&mock, 6, 11, 9);
    g_assert_nonnull(mock.pending_wifi_power);
    island_radio_free(power);
    island_radio_free(headset_only);
    g_dbus_method_invocation_return_value(g_steal_pointer(&mock.pending_wifi_power),
                                          g_variant_new("(v)", g_variant_new_boolean(TRUE)));
    bluez_powered(&mock, 1, TRUE);
    expect_labels(all, empty);
    expect_labels(battery, empty);

    for (guint i = 0; i < G_N_ELEMENTS(paths); i++)
        g_assert_true(g_dbus_connection_unregister_object(bus, registrations[i]));
    g_assert_true(g_dbus_connection_close_sync(bus, NULL, &error));
    g_assert_no_error(error);
    g_test_dbus_down(test_bus);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/radio/private-system-bus", private_bus);
    return g_test_run();
}
