#include "island_power.h"

static char *read_attribute(const char *supply, const char *name, GError **error)
{
    g_autofree char *path = g_build_filename(supply, name, NULL);
    char *contents = NULL;

    if (!g_file_get_contents(path, &contents, NULL, error))
        return NULL;

    return g_strstrip(contents);
}

static gboolean is_external_power(const char *type)
{
    return g_strcmp0(type, "Mains") == 0 || g_strcmp0(type, "USB") == 0 ||
           g_strcmp0(type, "USB_C") == 0 || g_strcmp0(type, "USB_PD") == 0;
}

gboolean island_power_poll(IslandPower *power, const char *root)
{
    g_return_val_if_fail(power != NULL, FALSE);

    power->percent = -1;
    if (!root)
        root = "/sys/class/power_supply";
    g_autoptr(GDir) supplies = g_dir_open(root, 0, NULL);
    if (!supplies)
        return FALSE;

    gboolean online = FALSE;
    gboolean saw_offline = FALSE;
    gboolean uncertain = FALSE;
    g_autofree char *battery_name = NULL;
    const char *name;

    while ((name = g_dir_read_name(supplies))) {
        g_autofree char *supply = g_build_filename(root, name, NULL);
        g_autofree char *type = read_attribute(supply, "type", NULL);
        gboolean external = is_external_power(type);
        gboolean battery = g_strcmp0(type, "Battery") == 0;
        if (!external && !battery)
            continue;

        g_autoptr(GError) scope_error = NULL;
        g_autofree char *scope = read_attribute(supply, "scope", &scope_error);
        if (g_strcmp0(scope, "Device") == 0)
            continue;
        if ((scope && !g_str_equal(scope, "System") && !g_str_equal(scope, "Unknown")) ||
            (scope_error && !g_error_matches(scope_error, G_FILE_ERROR, G_FILE_ERROR_NOENT))) {
            uncertain |= external;
            continue;
        }

        if (external) {
            g_autofree char *state = read_attribute(supply, "online", NULL);
            if (g_strcmp0(state, "1") == 0)
                online = TRUE;
            else if (g_strcmp0(state, "0") == 0)
                saw_offline = TRUE;
            else
                uncertain = TRUE;
        } else if (!battery_name || g_strcmp0(name, battery_name) < 0) {
            g_autofree char *present = read_attribute(supply, "present", NULL);
            if (present && !g_str_equal(present, "1"))
                continue;
            g_autofree char *capacity = read_attribute(supply, "capacity", NULL);
            guint64 percent;
            if (capacity && g_ascii_string_to_unsigned(capacity, 10, 0, 100, &percent, NULL)) {
                /* Use the first readable battery by name, independent of directory order. */
                g_free(battery_name);
                battery_name = g_strdup(name);
                power->percent = (int)percent;
            }
        }
    }

    /* Any online supply confirms connection; an unreadable candidate can
     * hide a connection, so it prevents an otherwise offline reading. */
    if (!online && (!saw_offline || uncertain))
        return FALSE;

    gboolean changed = power->have_online && power->online != online;
    power->have_online = TRUE;
    power->online = online;
    return changed;
}
