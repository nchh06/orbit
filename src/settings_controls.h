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
    if (key_is(field, "compact-hold-seconds"))
        return tr(field->ui, " s", " giây");
    if (key_is(field, "corner-radius") || key_is(field, "hover-growth"))
        return " px";
    if (key_is(field, "ui-scale") || key_is(field, "font-scale") || key_is(field, "background-opacity") ||
        key_is(field, "cover-scale") || key_is(field, "cover-radius") || key_is(field, "low-battery-threshold"))
        return "%";
    return NULL;
}

static void scale_readout(GtkRange *range, GtkLabel *label)
{
    const char *unit = g_object_get_data(G_OBJECT(label), "orbit-unit");
    g_autofree char *text = g_strdup_printf("%.0f%s", gtk_range_get_value(range), unit);
    gtk_label_set_text(label, text);
}

#include "settings_order.h"
#include "settings_color.h"

static gboolean custom_control(Field *field, const OrbitSettingRow *row, const char *value)
{
    if (key_is(field, "page-order"))
        return page_order_control(field, value);
    gboolean number = row->kind == 1;
    if (number && slider_unit(field) && !field->pending) {
        GtkWidget *scale = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, row->min, row->max, 1);
        gtk_scale_set_digits(GTK_SCALE(scale), 0);
        gtk_scale_set_draw_value(GTK_SCALE(scale), FALSE);
        gtk_range_set_value(GTK_RANGE(scale), g_ascii_strtod(value, NULL));
        g_signal_connect(scale, "value-changed", G_CALLBACK(scale_changed), field);
        field->control = scale;
        return TRUE;
    }
    if (!number && !key_is(field, "background-color") && !key_is(field, "accent-color"))
        return FALSE;
    field->control = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
    GtkWidget *entry = gtk_entry_new();
    gtk_editable_set_width_chars(GTK_EDITABLE(entry), number ? 4 : 9);
    gtk_editable_set_max_width_chars(GTK_EDITABLE(entry), number ? 5 : 9);
    gtk_editable_set_text(GTK_EDITABLE(entry), value);
    gtk_entry_set_activates_default(GTK_ENTRY(entry), FALSE);
    accessible_label(entry, row->label);
    g_signal_connect(entry, "changed", G_CALLBACK(entry_changed), field);
    if (number) {
        style(field->control, "orbit-stepper");
        gtk_widget_set_hexpand(entry, TRUE);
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
        gtk_box_append(GTK_BOX(field->control), entry);
        gtk_box_prepend(GTK_BOX(field->control), color_picker(field, entry));
    }
    return TRUE;
}

/* The slider is a convenient range, not a limit on the numeric entry. */
static void offset_input(GtkEditable *entry, GtkRange *range)
{
    const char *text = gtk_editable_get_text(entry);
    char *end = NULL;
    gint64 value = g_ascii_strtoll(text, &end, 10);
    if (end == text || *end || value < 0 || value > G_MAXINT)
        return;
    g_signal_handlers_block_matched(range, G_SIGNAL_MATCH_DATA, 0, 0, NULL, NULL, entry);
    gtk_range_set_range(range, 0, MAX(120, value));
    gtk_range_set_value(range, value);
    g_signal_handlers_unblock_matched(range, G_SIGNAL_MATCH_DATA, 0, 0, NULL, NULL, entry);
}

static void offset_scale(GtkRange *range, GtkEditable *entry)
{
    char s[24];
    g_snprintf(s, sizeof s, "%.0f", gtk_range_get_value(range));
    g_signal_handlers_block_matched(entry, G_SIGNAL_MATCH_DATA, 0, 0, NULL, NULL, range);
    gtk_editable_set_text(entry, s);
    g_signal_handlers_unblock_matched(entry, G_SIGNAL_MATCH_DATA, 0, 0, NULL, NULL, range);
}

static GtkWidget *hybrid_control(Field *field)
{
    GtkWidget *control = field->control;
    if (GTK_IS_SCALE(control)) {
        GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
        GtkWidget *label = gtk_label_new(NULL);
        style(label, "orbit-readout");
        gtk_label_set_width_chars(GTK_LABEL(label),
            field->ui->vi && key_is(field, "compact-hold-seconds") ? 8 : 6);
        gtk_label_set_xalign(GTK_LABEL(label), 1);
        g_object_set_data(G_OBJECT(label), "orbit-unit", (gpointer)slider_unit(field));
        scale_readout(GTK_RANGE(control), GTK_LABEL(label));
        g_signal_connect_object(control, "value-changed", G_CALLBACK(scale_readout), label, 0);
        GtkWidget *slider = hybrid_wrap(control, H_SCALE);
        gtk_widget_set_hexpand(slider, TRUE);
        gtk_box_append(GTK_BOX(row), slider);
        gtk_box_append(GTK_BOX(row), label);
        return row;
    }
    if (GTK_IS_SWITCH(control))
        return hybrid_wrap(control, H_SWITCH);
    if (GTK_IS_DROP_DOWN(control))
        return hybrid_wrap(control, H_SELECT);
    if (gtk_widget_has_css_class(control, "orbit-segments"))
        return hybrid_wrap(control, H_SEGMENTS);
    if (!gtk_widget_has_css_class(control, "orbit-stepper"))
        return control;
    if (!key_is(field, "offset-y"))
        return hybrid_wrap(control, H_NUMBER);
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 9);
    GtkWidget *range = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, 0, 120, 1);
    GtkWidget *entry = gtk_widget_get_next_sibling(gtk_widget_get_first_child(control));
    gtk_scale_set_draw_value(GTK_SCALE(range), FALSE);
    accessible_label(range, tr(field->ui, "Top offset in pixels", "Khoảng cách từ mép trên theo pixel"));
    offset_input(GTK_EDITABLE(entry), GTK_RANGE(range));
    g_signal_connect_object(entry, "changed", G_CALLBACK(offset_input), range, 0);
    g_signal_connect_object(range, "value-changed", G_CALLBACK(offset_scale), entry, 0);
    GtkWidget *slider = hybrid_wrap(range, H_SCALE);
    gtk_widget_set_hexpand(slider, TRUE);
    gtk_box_append(GTK_BOX(box), slider);
    gtk_box_append(GTK_BOX(box), hybrid_wrap(control, H_NUMBER));
    return box;
}
