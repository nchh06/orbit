#pragma once

/* The swatch tracks the field entry. The popover has a separate draft and only
 * writes to the field when the user confirms. */
typedef struct {
    GWeakRef entry;
    GtkWidget *menu, *swatch, *before, *after, *sv, *hue, *hex, *choose;
    GtkWidget *presets[8];
    const char *choose_label, *default_label, *invalid_label, *hex_hint;
    GdkRGBA current, original, seed, draft;
    double h, s, v;
    gboolean current_valid, original_valid, valid, syncing;
} ColorPicker;

static const char *const picker_colors[] = {
    "#F5F6FA", "#272933", "#5B8DEF", "#9B75F3",
    "#E971A2", "#F27067", "#F5B856", "#48BF9E"
};

static gboolean picker_parse(const char *text, GdkRGBA *color)
{
    if (*text == '#')
        text++;
    if (strlen(text) != 6)
        return FALSE;
    for (int i = 0; i < 6; i++)
        if (!g_ascii_isxdigit(text[i]))
            return FALSE;
    char hex[8];
    g_snprintf(hex, sizeof hex, "#%s", text);
    return gdk_rgba_parse(color, hex);
}

static void picker_format(const GdkRGBA *c, char hex[8])
{
    g_snprintf(hex, 8, "#%02X%02X%02X", (unsigned)(c->red * 255 + .5),
               (unsigned)(c->green * 255 + .5), (unsigned)(c->blue * 255 + .5));
}

static GdkRGBA picker_hsv(double h, double s, double v)
{
    float r, g, b;
    gtk_hsv_to_rgb(h == 1 ? 0 : h, s, v, &r, &g, &b);
    return (GdkRGBA){r, g, b, 1};
}

static void picker_round(cairo_t *cr, double x, double y, double w, double h, double r)
{
    cairo_new_sub_path(cr);
    cairo_arc(cr, x + w - r, y + r, r, -G_PI / 2, 0);
    cairo_arc(cr, x + w - r, y + h - r, r, 0, G_PI / 2);
    cairo_arc(cr, x + r, y + h - r, r, G_PI / 2, G_PI);
    cairo_arc(cr, x + r, y + r, r, G_PI, 3 * G_PI / 2);
    cairo_close_path(cr);
}

static void picker_marker(cairo_t *cr, double x, double y, const GdkRGBA *color)
{
    cairo_set_source_rgb(cr, .09, .10, .13);
    cairo_arc(cr, x, y, 7, 0, 2 * G_PI);
    cairo_fill(cr);
    cairo_set_source_rgb(cr, 1, 1, 1);
    cairo_arc(cr, x, y, 6, 0, 2 * G_PI);
    cairo_fill(cr);
    gdk_cairo_set_source_rgba(cr, color);
    cairo_arc(cr, x, y, 4, 0, 2 * G_PI);
    cairo_fill(cr);
}

static void picker_canvas(GtkDrawingArea *area, cairo_t *cr, int w, int h, gpointer data)
{
    ColorPicker *p = data;
    gboolean sv = GTK_WIDGET(area) == p->sv;
    double x = sv ? 1 : 5, y = x, width = w - 2 * x, height = h - 2 * y;
    if (width < 2 || height < 2)
        return;
    double radius = sv ? MIN(10, MIN(width, height) / 2) : MIN(width, height) / 2;
    GdkRGBA pure = picker_hsv(p->h, 1, 1);
    cairo_save(cr);
    picker_round(cr, x, y, width, height, radius);
    cairo_clip(cr);
    cairo_pattern_t *gradient;
    if (sv) {
        gradient = cairo_pattern_create_linear(x, y, x + width, y);
        cairo_pattern_add_color_stop_rgb(gradient, 0, 1, 1, 1);
        cairo_pattern_add_color_stop_rgb(gradient, 1, pure.red, pure.green, pure.blue);
        cairo_set_source(cr, gradient);
        cairo_paint(cr);
        cairo_pattern_destroy(gradient);
        gradient = cairo_pattern_create_linear(x, y, x, y + height);
        cairo_pattern_add_color_stop_rgba(gradient, 0, 0, 0, 0, 0);
        cairo_pattern_add_color_stop_rgb(gradient, 1, 0, 0, 0);
    } else {
        gradient = cairo_pattern_create_linear(x, y, x, y + height);
        for (int i = 0; i <= 6; i++) {
            GdkRGBA c = picker_hsv(i / 6., 1, 1);
            cairo_pattern_add_color_stop_rgb(gradient, i / 6., c.red, c.green, c.blue);
        }
    }
    cairo_set_source(cr, gradient);
    cairo_paint(cr);
    cairo_pattern_destroy(gradient);
    cairo_restore(cr);
    picker_round(cr, x + .5, y + .5, width - 1, height - 1, radius - .5);
    cairo_set_source_rgba(cr, 1, 1, 1, .22);
    cairo_set_line_width(cr, 1);
    cairo_stroke(cr);
    if (sv)
        picker_marker(cr, CLAMP(x + p->s * width, 8, MAX(8, w - 8)),
                      CLAMP(y + (1 - p->v) * height, 8, MAX(8, h - 8)), &p->draft);
    else
        picker_marker(cr, w / 2., CLAMP(y + p->h * height, 7, MAX(7, h - 7)), &pure);
}

static void picker_well(GtkDrawingArea *area, cairo_t *cr, int w, int h, gpointer data)
{
    if (w < 3 || h < 3)
        return;
    ColorPicker *p = data;
    GtkWidget *widget = GTK_WIDGET(area);
    const char *preset = g_object_get_data(G_OBJECT(area), "orbit-picker-color");
    GdkRGBA color = p->draft;
    gboolean valid = p->valid;
    if (preset)
        valid = picker_parse(preset, &color);
    else if (widget == p->swatch) {
        color = p->current;
        valid = p->current_valid;
    } else if (widget == p->before) {
        color = p->original;
        valid = p->original_valid;
    }
    GdkRGBA ink;
    gtk_widget_get_color(widget, &ink);
    double radius = MIN(w, h) / 2. - 1;
    picker_round(cr, 1, 1, w - 2, h - 2, preset ? radius : MIN(radius, 8));
    if (valid)
        gdk_cairo_set_source_rgba(cr, &color);
    else
        cairo_set_source_rgba(cr, ink.red, ink.green, ink.blue, .065);
    cairo_fill_preserve(cr);
    cairo_set_source_rgba(cr, ink.red, ink.green, ink.blue, valid ? .30 : .32);
    cairo_set_line_width(cr, 1);
    cairo_stroke(cr);
    if (!valid) {
        cairo_move_to(cr, w / 2. - 3, h / 2. + 3);
        cairo_line_to(cr, w / 2. + 3, h / 2. - 3);
        cairo_stroke(cr);
    }
}

static GtkWidget *picker_well_new(ColorPicker *p, int w, int h, const char *preset)
{
    GtkWidget *area = gtk_drawing_area_new();
    gtk_drawing_area_set_content_width(GTK_DRAWING_AREA(area), w);
    gtk_drawing_area_set_content_height(GTK_DRAWING_AREA(area), h);
    gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(area), picker_well, p, NULL);
    if (preset)
        g_object_set_data(G_OBJECT(area), "orbit-picker-color", (gpointer)preset);
    return area;
}

static void picker_refresh(ColorPicker *p, gboolean write_hex)
{
    char hex[8];
    picker_format(&p->draft, hex);
    if (write_hex) {
        p->syncing = TRUE;
        gtk_editable_set_text(GTK_EDITABLE(p->hex), hex);
        p->syncing = FALSE;
    }
    gtk_widget_set_sensitive(p->choose, p->valid);
    if (p->valid) {
        gtk_widget_remove_css_class(p->hex, "error");
        gtk_entry_set_icon_from_icon_name(GTK_ENTRY(p->hex), GTK_ENTRY_ICON_SECONDARY, NULL);
    } else {
        style(p->hex, "error");
        gtk_entry_set_icon_from_icon_name(GTK_ENTRY(p->hex), GTK_ENTRY_ICON_SECONDARY,
                                         "dialog-warning-symbolic");
        gtk_entry_set_icon_activatable(GTK_ENTRY(p->hex), GTK_ENTRY_ICON_SECONDARY, FALSE);
        gtk_entry_set_icon_tooltip_text(GTK_ENTRY(p->hex), GTK_ENTRY_ICON_SECONDARY, p->hex_hint);
    }
    gtk_widget_queue_draw(p->sv);
    gtk_widget_queue_draw(p->hue);
    gtk_widget_queue_draw(p->after);
    for (guint i = 0; i < G_N_ELEMENTS(p->presets); i++) {
        if (p->valid && g_str_equal(hex, picker_colors[i]))
            style(p->presets[i], "orbit-picker-active");
        else
            gtk_widget_remove_css_class(p->presets[i], "orbit-picker-active");
    }
}

static void picker_from_rgb(ColorPicker *p, GdkRGBA c, gboolean write_hex, gboolean keep_hue)
{
    float hue, sat, val;
    gtk_rgb_to_hsv(c.red, c.green, c.blue, &hue, &sat, &val);
    p->s = sat;
    p->v = val;
    if (!keep_hue || sat > 0)
        p->h = hue;
    p->draft = c;
    p->valid = TRUE;
    picker_refresh(p, write_hex);
}

static void picker_from_hsv(ColorPicker *p)
{
    p->draft = picker_hsv(p->h, p->s, p->v);
    p->valid = TRUE;
    picker_refresh(p, TRUE);
}

static void picker_point(ColorPicker *p, GtkWidget *area, double x, double y)
{
    int w = gtk_widget_get_width(area), h = gtk_widget_get_height(area);
    if (area == p->sv) {
        p->s = CLAMP((x - 1) / MAX(w - 2, 1), 0., 1.);
        p->v = 1 - CLAMP((y - 1) / MAX(h - 2, 1), 0., 1.);
    } else
        p->h = CLAMP((y - 5) / MAX(h - 10, 1), 0., 1.);
    picker_from_hsv(p);
}

static void picker_drag_start(GtkGestureDrag *gesture, double x, double y, gpointer data)
{
    GtkWidget *area = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(gesture));
    gtk_widget_grab_focus(area);
    picker_point(data, area, x, y);
    gtk_gesture_set_state(GTK_GESTURE(gesture), GTK_EVENT_SEQUENCE_CLAIMED);
}

static void picker_drag_update(GtkGestureDrag *gesture, double dx, double dy, gpointer data)
{
    double x, y;
    if (gtk_gesture_drag_get_start_point(gesture, &x, &y))
        picker_point(data, gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(gesture)),
                     x + dx, y + dy);
}

static gboolean picker_keys(GtkEventControllerKey *keys, guint key, guint code,
                            GdkModifierType modifiers, gpointer data)
{
    (void)code;
    ColorPicker *p = data;
    double step = modifiers & GDK_SHIFT_MASK ? .10 : .0125;
    double dx = key == GDK_KEY_Left ? -step : key == GDK_KEY_Right ? step : 0;
    double dy = key == GDK_KEY_Up ? -step : key == GDK_KEY_Down ? step : 0;
    if (!dx && !dy)
        return GDK_EVENT_PROPAGATE;
    if (gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(keys)) == p->sv) {
        p->s = CLAMP(p->s + dx, 0., 1.);
        p->v = CLAMP(p->v - dy, 0., 1.);
    } else
        p->h = CLAMP(p->h + (dx ? dx : dy), 0., 1.);
    picker_from_hsv(p);
    return GDK_EVENT_STOP;
}

static GtkWidget *picker_gradient(ColorPicker *p, const Settings *ui, int width, const char *name)
{
    GtkWidget *area = gtk_drawing_area_new();
    gtk_drawing_area_set_content_width(GTK_DRAWING_AREA(area), width);
    gtk_drawing_area_set_content_height(GTK_DRAWING_AREA(area), 142);
    gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(area), picker_canvas, p, NULL);
    style(area, "orbit-picker-gradient");
    gtk_widget_set_focusable(area, TRUE);
    gtk_widget_set_cursor_from_name(area, "crosshair");
    accessible_label(area, name);
    gtk_accessible_update_property(GTK_ACCESSIBLE(area), GTK_ACCESSIBLE_PROPERTY_DESCRIPTION,
        tr(ui, "Use the arrow keys to adjust the color.", "Dùng các phím mũi tên để chỉnh màu."), -1);
    GtkGesture *drag = gtk_gesture_drag_new();
    g_signal_connect(drag, "drag-begin", G_CALLBACK(picker_drag_start), p);
    g_signal_connect(drag, "drag-update", G_CALLBACK(picker_drag_update), p);
    gtk_widget_add_controller(area, GTK_EVENT_CONTROLLER(drag));
    GtkEventController *keys = gtk_event_controller_key_new();
    g_signal_connect(keys, "key-pressed", G_CALLBACK(picker_keys), p);
    gtk_widget_add_controller(area, keys);
    return area;
}

static void picker_preset(GtkButton *button, gpointer data)
{
    GdkRGBA color;
    if (picker_parse(g_object_get_data(G_OBJECT(button), "orbit-picker-color"), &color))
        picker_from_rgb(data, color, TRUE, TRUE);
}

static void picker_hex_edit(GtkEditable *editable, gpointer data)
{
    ColorPicker *p = data;
    if (p->syncing)
        return;
    GdkRGBA color;
    if (picker_parse(gtk_editable_get_text(editable), &color))
        picker_from_rgb(p, color, FALSE, TRUE);
    else {
        p->valid = FALSE;
        picker_refresh(p, FALSE);
    }
}

/* GtkButton::clicked and GtkEntry::activate share the same confirmation path. */
static void picker_confirm(GtkWidget *widget, gpointer data)
{
    (void)widget;
    ColorPicker *p = data;
    if (!p->valid)
        return;
    g_autoptr(GObject) object = g_weak_ref_get(&p->entry);
    if (!object)
        return;
    GtkEditable *entry = GTK_EDITABLE(object);
    char hex[8], current_hex[8];
    picker_format(&p->draft, hex);
    GdkRGBA current;
    gboolean unchanged = picker_parse(gtk_editable_get_text(entry), &current);
    if (unchanged) {
        picker_format(&current, current_hex);
        unchanged = g_str_equal(hex, current_hex);
    }
    gtk_menu_button_popdown(GTK_MENU_BUTTON(p->menu));
    if (!unchanged)
        gtk_editable_set_text(entry, hex);
}

static void picker_cancel(GtkButton *button, gpointer data)
{
    (void)button;
    gtk_menu_button_popdown(GTK_MENU_BUTTON(data));
}

static void picker_source_changed(GtkEditable *entry, GtkWidget *menu)
{
    ColorPicker *p = g_object_get_data(G_OBJECT(menu), "orbit-picker");
    const char *text = gtk_editable_get_text(entry);
    p->current_valid = picker_parse(text, &p->current);
    const char *caption = !*text ? p->default_label : p->current_valid ? text : p->invalid_label;
    g_autofree char *tooltip = g_strdup_printf("%s · %s", p->choose_label, caption);
    gtk_widget_set_tooltip_text(menu, tooltip);
    gtk_widget_queue_draw(p->swatch);
}

static void picker_open(GtkWidget *popover, gpointer data)
{
    (void)popover;
    ColorPicker *p = data;
    p->original = p->current;
    p->original_valid = p->current_valid;
    picker_from_rgb(p, p->original_valid ? p->original : p->seed, TRUE, FALSE);
    gtk_widget_queue_draw(p->before);
}

static GtkWidget *picker_label(const char *text, const char *role)
{
    GtkWidget *label = gtk_label_new(text);
    gtk_label_set_xalign(GTK_LABEL(label), 0);
    style(label, role);
    return label;
}

static GtkWidget *picker_comparison(ColorPicker *p, const Settings *ui)
{
    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    const char *const names[] = {tr(ui, "Current", "Hiện tại"), tr(ui, "New", "Mới")};
    for (int i = 0; i < 2; i++) {
        GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
        GtkWidget *color = picker_well_new(p, 38, 24, NULL);
        style(box, "orbit-picker-well");
        gtk_widget_set_hexpand(box, TRUE);
        gtk_box_append(GTK_BOX(box), picker_label(names[i], "dim-label"));
        gtk_box_append(GTK_BOX(box), color);
        gtk_widget_set_tooltip_text(color, names[i]);
        if (i == 0)
            p->before = color;
        else
            p->after = color;
        gtk_box_append(GTK_BOX(row), box);
    }
    return row;
}

static GtkWidget *picker_palette(ColorPicker *p)
{
    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
    gtk_box_set_homogeneous(GTK_BOX(row), TRUE);
    for (guint i = 0; i < G_N_ELEMENTS(picker_colors); i++) {
        const char *hex = picker_colors[i];
        GtkWidget *button = gtk_button_new();
        GtkWidget *dot = picker_well_new(p, 23, 23, hex);
        gtk_widget_set_halign(dot, GTK_ALIGN_CENTER);
        gtk_widget_set_valign(dot, GTK_ALIGN_CENTER);
        style(button, "orbit-picker-preset");
        gtk_widget_set_tooltip_text(button, hex);
        accessible_label(button, hex);
        gtk_button_set_child(GTK_BUTTON(button), dot);
        g_object_set_data(G_OBJECT(button), "orbit-picker-color", (gpointer)hex);
        g_signal_connect(button, "clicked", G_CALLBACK(picker_preset), p);
        p->presets[i] = button;
        gtk_box_append(GTK_BOX(row), button);
    }
    return row;
}

static GtkWidget *picker_layout(ColorPicker *p, const Settings *ui, gboolean background)
{
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    GtkWidget *header = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
    const char *subject = background ? tr(ui, "Background color", "Màu nền") :
                                       tr(ui, "Accent color", "Màu nhấn");
    gtk_box_append(GTK_BOX(header), picker_label(tr(ui, "Color picker", "Bảng chọn màu"),
                                                "orbit-picker-title"));
    gtk_box_append(GTK_BOX(header), picker_label(subject, "dim-label"));
    gtk_box_append(GTK_BOX(box), header);

    GtkWidget *visual = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
    p->sv = picker_gradient(p, ui, 252, tr(ui, "Saturation and brightness", "Độ bão hòa và độ sáng"));
    p->hue = picker_gradient(p, ui, 24, tr(ui, "Hue", "Sắc độ"));
    gtk_widget_set_hexpand(p->sv, TRUE);
    gtk_box_append(GTK_BOX(visual), p->sv);
    gtk_box_append(GTK_BOX(visual), p->hue);
    gtk_box_append(GTK_BOX(box), visual);
    gtk_box_append(GTK_BOX(box), picker_comparison(p, ui));

    GtkWidget *hex_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 5);
    p->hex = gtk_entry_new();
    gtk_editable_set_width_chars(GTK_EDITABLE(p->hex), 8);
    gtk_editable_set_max_width_chars(GTK_EDITABLE(p->hex), 8);
    gtk_widget_set_hexpand(p->hex, TRUE);
    style(p->hex, "orbit-picker-hex");
    accessible_label(p->hex, tr(ui, "Hex color", "Mã màu HEX"));
    gtk_widget_set_tooltip_text(p->hex, p->hex_hint);
    g_signal_connect(p->hex, "changed", G_CALLBACK(picker_hex_edit), p);
    g_signal_connect(p->hex, "activate", G_CALLBACK(picker_confirm), p);
    gtk_box_append(GTK_BOX(hex_row), picker_label("HEX", "orbit-picker-meta"));
    gtk_box_append(GTK_BOX(hex_row), p->hex);
    gtk_box_append(GTK_BOX(box), hex_row);
    gtk_box_append(GTK_BOX(box), picker_palette(p));

    GtkWidget *footer = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    GtkWidget *cancel = gtk_button_new_with_label(tr(ui, "Cancel", "Hủy"));
    p->choose = gtk_button_new_with_label(tr(ui, "Choose", "Chọn"));
    gtk_widget_set_halign(footer, GTK_ALIGN_END);
    style(cancel, "orbit-picker-cancel");
    style(p->choose, "orbit-picker-choose");
    g_signal_connect_object(cancel, "clicked", G_CALLBACK(picker_cancel), p->menu, 0);
    g_signal_connect(p->choose, "clicked", G_CALLBACK(picker_confirm), p);
    gtk_box_append(GTK_BOX(footer), cancel);
    gtk_box_append(GTK_BOX(footer), p->choose);
    gtk_box_append(GTK_BOX(box), footer);
    return box;
}

static void picker_free(gpointer data)
{
    ColorPicker *p = data;
    g_weak_ref_clear(&p->entry);
    g_free(p);
}

static GtkWidget *color_picker(Field *field, GtkWidget *entry)
{
    const Settings *ui = field->ui;
    gboolean background = key_is(field, "background-color");
    ColorPicker *p = g_new0(ColorPicker, 1);
    p->choose_label = tr(ui, "Choose color", "Chọn màu");
    p->default_label = tr(ui, "Default", "Mặc định");
    p->invalid_label = tr(ui, "Invalid color", "Màu không hợp lệ");
    p->hex_hint = tr(ui, "Enter six hex digits, for example #5B8DEF.",
                     "Nhập sáu ký tự HEX, ví dụ #5B8DEF.");
    g_weak_ref_init(&p->entry, G_OBJECT(entry));
    picker_parse(background ? "#353B51" : "#5B8DEF", &p->seed);
    p->menu = gtk_menu_button_new();
    g_object_set_data_full(G_OBJECT(p->menu), "orbit-picker", p, picker_free);
    style(p->menu, "orbit-swatch");
    gtk_menu_button_set_direction(GTK_MENU_BUTTON(p->menu), GTK_ARROW_LEFT);
    gtk_menu_button_set_always_show_arrow(GTK_MENU_BUTTON(p->menu), FALSE);
    p->swatch = picker_well_new(p, 22, 17, NULL);
    gtk_widget_set_valign(p->swatch, GTK_ALIGN_CENTER);
    gtk_menu_button_set_child(GTK_MENU_BUTTON(p->menu), p->swatch);
    accessible_label(p->menu, p->choose_label);

    GtkWidget *popover = gtk_popover_new();
    style(popover, "orbit-picker");
    gtk_popover_set_position(GTK_POPOVER(popover), GTK_POS_LEFT);
    gtk_popover_set_child(GTK_POPOVER(popover), picker_layout(p, ui, background));
    gtk_menu_button_set_popover(GTK_MENU_BUTTON(p->menu), popover);
    g_signal_connect(popover, "map", G_CALLBACK(picker_open), p);
    g_signal_connect_object(entry, "changed", G_CALLBACK(picker_source_changed), p->menu, 0);
    picker_source_changed(GTK_EDITABLE(entry), p->menu);
    return p->menu;
}
