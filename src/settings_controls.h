/* Composite controls use the same draft/validation callbacks as plain entries.
 * They own their display values: the Rust row strings expire on the next edit. */
static GtkWidget *control_button(const char *icon, const char *name)
{
    GtkWidget *button = gtk_button_new_from_icon_name(icon);
    accessible_label(button, name);
    gtk_widget_set_tooltip_text(button, name);
    return button;
}

static void step_number(GtkButton *button, gpointer data)
{
    Field *field = data;
    GtkWidget *first = gtk_widget_get_first_child(field->control);
    GtkEditable *entry = GTK_EDITABLE(gtk_widget_get_next_sibling(first));
    char *end = NULL;
    const char *text = gtk_editable_get_text(entry);
    errno = 0;
    gint64 n = g_ascii_strtoll(text, &end, 10);
    if (errno || end == text || *end || n < field->min || n > field->max) {
        gtk_widget_grab_focus(GTK_WIDGET(entry));
        gtk_editable_select_region(entry, 0, -1);
        return;
    }
    n += GTK_WIDGET(button) == first ? -1 : 1;
    if (n >= field->min && n <= field->max) {
        g_autofree char *next = g_strdup_printf("%d", (int)n);
        gtk_editable_set_text(entry, next);
    }
}

static void scale_changed(GtkRange *range, gpointer data)
{
    g_autofree char *raw = g_strdup_printf("%d", (int)gtk_range_get_value(range));
    set_field(data, raw);
}

static const char *slider_unit(const Field *field)
{
    if (key_is(field, "corner-radius") || key_is(field, "hover-growth"))
        return " px";
    if (key_is(field, "ui-scale") || key_is(field, "font-scale") || key_is(field, "background-opacity") ||
        key_is(field, "cover-scale") || key_is(field, "cover-radius") || key_is(field, "low-battery-threshold"))
        return "%";
    return NULL;
}

static char *scale_value(GtkScale *scale, double value, gpointer data)
{
    (void)scale;
    return g_strdup_printf("%.0f%s", value, slider_unit(data));
}

static void update_page_buttons(GtkWidget *list)
{
    for (GtkWidget *row = gtk_widget_get_first_child(list); row; row = gtk_widget_get_next_sibling(row)) {
        GtkWidget *down = gtk_widget_get_last_child(row);
        gtk_widget_set_sensitive(gtk_widget_get_prev_sibling(down), gtk_widget_get_prev_sibling(row) != NULL);
        gtk_widget_set_sensitive(down, gtk_widget_get_next_sibling(row) != NULL);
    }
}

static void move_page(GtkButton *button, gpointer data)
{
    Field *field = data;
    GtkWidget *row = gtk_widget_get_parent(GTK_WIDGET(button));
    gboolean down = GTK_WIDGET(button) == gtk_widget_get_last_child(row);
    GtkWidget *other = down ? gtk_widget_get_next_sibling(row) : gtk_widget_get_prev_sibling(row);
    if (!other)
        return;
    gtk_box_reorder_child_after(GTK_BOX(field->control), row, down ? other : gtk_widget_get_prev_sibling(other));
    update_page_buttons(field->control);
    g_autoptr(GString) order = g_string_new(NULL);
    for (GtkWidget *item = gtk_widget_get_first_child(field->control); item; item = gtk_widget_get_next_sibling(item)) {
        if (order->len)
            g_string_append_c(order, ',');
        g_string_append(order, g_object_get_data(G_OBJECT(item), "orbit-page"));
    }
    set_field(field, order->str);
}

static gboolean page_order_control(Field *field, const char *value)
{
    g_auto(GStrv) pages = g_strsplit(value, ",", -1);
    guint count = g_strv_length(pages);
    if (count != 5 && count != 6)
        return FALSE;
    field->full_width = TRUE;
    field->control = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    for (guint i = 0; i < 6; i++) {
        /* Native parsing appends Time for legacy five-page orders. */
        const char *id = i < count ? pages[i] : "time";
        const char *name = choice_label(field, id);
        GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
        g_object_set_data_full(G_OBJECT(row), "orbit-page", g_strdup(id), g_free);
        GtkWidget *label = wrapped(name, "orbit-row-title");
        gtk_widget_set_hexpand(label, TRUE);
        gtk_box_append(GTK_BOX(row), label);
        for (int down = 0; down <= 1; down++) {
            const char *action = down ? tr(field->ui, "Move down", "Chuyển xuống")
                                      : tr(field->ui, "Move up", "Chuyển lên");
            g_autofree char *description = g_strdup_printf("%s: %s", action, name);
            GtkWidget *button = control_button(down ? "pan-down-symbolic" : "pan-up-symbolic", description);
            g_signal_connect(button, "clicked", G_CALLBACK(move_page), field);
            gtk_box_append(GTK_BOX(row), button);
        }
        gtk_box_append(GTK_BOX(field->control), row);
    }
    update_page_buttons(field->control);
    return TRUE;
}

#if GTK_CHECK_VERSION(4, 10, 0)
static void picked_color(GtkColorDialogButton *picker, GParamSpec *pspec, GtkEditable *entry)
{
    (void)pspec;
    const GdkRGBA *c = gtk_color_dialog_button_get_rgba(picker);
    g_autofree char *hex = g_strdup_printf("#%02x%02x%02x", (unsigned)(c->red * 255 + .5),
        (unsigned)(c->green * 255 + .5), (unsigned)(c->blue * 255 + .5));
    if (g_ascii_strcasecmp(gtk_editable_get_text(entry), hex) != 0)
        gtk_editable_set_text(entry, hex);
}

static void color_text(GtkEditable *entry, gpointer data)
{
    GtkColorDialogButton *picker = data;
    const char *text = gtk_editable_get_text(entry);
    g_autofree char *hex = g_strconcat(*text == '#' ? "" : "#", text, NULL);
    GdkRGBA c;
    if (!*text)
        c = (GdkRGBA){0, 0, 0, 1};
    else if (strlen(hex) != 7 || !gdk_rgba_parse(&c, hex))
        return;
    g_signal_handlers_block_matched(picker, G_SIGNAL_MATCH_DATA, 0, 0, NULL, NULL, entry);
    gtk_color_dialog_button_set_rgba(picker, &c);
    g_signal_handlers_unblock_matched(picker, G_SIGNAL_MATCH_DATA, 0, 0, NULL, NULL, entry);
}
#endif

static gboolean custom_control(Field *field, const OrbitSettingRow *row, const char *value)
{
    if (key_is(field, "page-order"))
        return page_order_control(field, value);
    gboolean number = row->kind == 1;
    if (number && slider_unit(field) && !field->pending) {
        GtkWidget *scale = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, row->min, row->max, 1);
        gtk_widget_set_size_request(scale, 180, -1);
        gtk_scale_set_digits(GTK_SCALE(scale), 0);
        gtk_scale_set_format_value_func(GTK_SCALE(scale), scale_value, field, NULL);
        gtk_scale_set_value_pos(GTK_SCALE(scale), GTK_POS_RIGHT);
        gtk_scale_set_draw_value(GTK_SCALE(scale), TRUE);
        gtk_range_set_value(GTK_RANGE(scale), g_ascii_strtod(value, NULL));
        g_signal_connect(scale, "value-changed", G_CALLBACK(scale_changed), field);
        field->control = scale;
        return TRUE;
    }
    if (!number && !key_is(field, "background-color") && !key_is(field, "accent-color"))
        return FALSE;
    field->control = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
    GtkWidget *entry = gtk_entry_new();
    gtk_editable_set_width_chars(GTK_EDITABLE(entry), number ? 5 : 9);
    gtk_editable_set_max_width_chars(GTK_EDITABLE(entry), number ? 10 : 9);
    gtk_editable_set_text(GTK_EDITABLE(entry), value);
    gtk_entry_set_activates_default(GTK_ENTRY(entry), FALSE);
    accessible_label(entry, row->label);
    g_signal_connect(entry, "changed", G_CALLBACK(entry_changed), field);
    if (number) {
        gtk_entry_set_input_purpose(GTK_ENTRY(entry), GTK_INPUT_PURPOSE_NUMBER);
        gtk_entry_set_alignment(GTK_ENTRY(entry), .5);
        GtkWidget *minus = control_button("list-remove-symbolic", tr(field->ui, "Decrease", "Giảm"));
        GtkWidget *plus = control_button("list-add-symbolic", tr(field->ui, "Increase", "Tăng"));
        g_signal_connect(minus, "clicked", G_CALLBACK(step_number), field);
        g_signal_connect(plus, "clicked", G_CALLBACK(step_number), field);
        gtk_box_append(GTK_BOX(field->control), minus);
        gtk_box_append(GTK_BOX(field->control), entry);
        gtk_box_append(GTK_BOX(field->control), plus);
    } else {
        gtk_entry_set_placeholder_text(GTK_ENTRY(entry), tr(field->ui, "Default", "Mặc định"));
#if GTK_CHECK_VERSION(4, 10, 0)
        GtkColorDialog *dialog = gtk_color_dialog_new();
        gtk_color_dialog_set_with_alpha(dialog, FALSE);
        GtkWidget *picker = gtk_color_dialog_button_new(dialog);
        accessible_label(picker, row->label);
        color_text(GTK_EDITABLE(entry), picker);
        g_signal_connect_object(picker, "notify::rgba", G_CALLBACK(picked_color), entry, 0);
        g_signal_connect_object(entry, "changed", G_CALLBACK(color_text), picker, 0);
        gtk_box_append(GTK_BOX(field->control), picker);
#endif
        gtk_box_append(GTK_BOX(field->control), entry);
    }
    return TRUE;
}
