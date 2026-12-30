#pragma once

/* Reorder the visible rows during a drag. Only the completed gesture changes
 * the Rust draft. Positions refer to swipe order, not fixed keyboard shortcuts. */
typedef struct {
    Field *field;
    GtkWidget *list, *moving;
    int origin;
    gboolean syncing, claimed;
    double pointer, start, scroll_start;
    guint tick;
} PageOrder;

static int page_position(GtkWidget *row)
{
    int n = 0;
    while ((row = gtk_widget_get_prev_sibling(row)))
        n++;
    return n;
}

static void page_place(PageOrder *order, GtkWidget *row, int position)
{
    GtkWidget *after = NULL;
    for (GtkWidget *it = gtk_widget_get_first_child(order->list); it;
         it = gtk_widget_get_next_sibling(it)) {
        if (it == row)
            continue;
        if (position-- <= 0)
            break;
        after = it;
    }
    if (gtk_widget_get_prev_sibling(row) == after)
        return;
    gtk_box_reorder_child_after(GTK_BOX(order->list), row, after);
    order->syncing = TRUE;
    guint i = 0;
    for (GtkWidget *it = gtk_widget_get_first_child(order->list); it;
         it = gtk_widget_get_next_sibling(it)) {
        GtkWidget *number = g_object_get_data(G_OBJECT(it), "orbit-number");
        gtk_drop_down_set_selected(GTK_DROP_DOWN(number), i++);
    }
    order->syncing = FALSE;
}

static void page_commit(PageOrder *order)
{
    g_autoptr(GString) value = g_string_new(NULL);
    for (GtkWidget *it = gtk_widget_get_first_child(order->list); it;
         it = gtk_widget_get_next_sibling(it)) {
        if (value->len)
            g_string_append_c(value, ',');
        g_string_append(value, g_object_get_data(G_OBJECT(it), "orbit-page"));
    }
    set_field(order->field, value->str);
}

static void page_number_changed(GtkDropDown *number, GParamSpec *spec, gpointer data)
{
    (void)spec;
    PageOrder *order = data;
    guint target = gtk_drop_down_get_selected(number);
    if (order->syncing || order->moving || target == GTK_INVALID_LIST_POSITION)
        return;
    GtkWidget *row = g_object_get_data(G_OBJECT(number), "orbit-row");
    page_place(order, row, (int)target);
    page_commit(order);
}

static GtkAdjustment *page_scroll(PageOrder *order)
{
    return gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(order->field->ui->scroller));
}

static void page_drag_finish(PageOrder *order, gboolean cancel)
{
    GtkWidget *row = order->moving;
    if (!row)
        return;
    if (order->tick) {
        gtk_widget_remove_tick_callback(order->list, order->tick);
        order->tick = 0;
    }
    order->moving = NULL;
    gtk_widget_remove_css_class(row, "orbit-dragging");
    if (cancel)
        page_place(order, row, order->origin);
    else if (page_position(row) != order->origin)
        page_commit(order);
}

static gboolean page_key(GtkEventControllerKey *controller, guint key, guint code,
                         GdkModifierType state, gpointer data)
{
    (void)code;
    PageOrder *order = data;
    if (order->moving && key == GDK_KEY_Escape) {
        page_drag_finish(order, TRUE);
        return TRUE;
    }
    if (order->moving || (state & gtk_accelerator_get_default_mod_mask()) != GDK_ALT_MASK ||
        (key != GDK_KEY_Up && key != GDK_KEY_Down))
        return FALSE;
    GtkWidget *grip = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(controller));
    GtkWidget *row = gtk_widget_get_parent(grip);
    int before = page_position(row);
    page_place(order, row, before + (key == GDK_KEY_Up ? -1 : 1));
    if (page_position(row) != before)
        page_commit(order);
    return TRUE;
}

static void page_drag_begin(GtkGestureDrag *gesture, double x, double y, gpointer data)
{
    PageOrder *order = data;
    GtkWidget *target = gtk_widget_pick(order->list, x, y, GTK_PICK_DEFAULT);
    while (target && target != order->list && !gtk_widget_has_css_class(target, "orbit-grip"))
        target = gtk_widget_get_parent(target);
    if (!target || target == order->list) {
        gtk_gesture_set_state(GTK_GESTURE(gesture), GTK_EVENT_SEQUENCE_DENIED);
        return;
    }
    gtk_widget_grab_focus(target);
    order->moving = gtk_widget_get_parent(target);
    order->origin = page_position(order->moving);
    order->start = y;
    order->scroll_start = gtk_adjustment_get_value(page_scroll(order));
    order->claimed = FALSE;
}

static void page_drag_position(PageOrder *order)
{
    double y = order->pointer + gtk_adjustment_get_value(page_scroll(order)) - order->scroll_start;
    int index = 0;
    for (GtkWidget *row = gtk_widget_get_first_child(order->list); row;
         row = gtk_widget_get_next_sibling(row)) {
        graphene_rect_t bounds;
        if (!gtk_widget_compute_bounds(row, order->list, &bounds))
            return;
        if (y < bounds.origin.y + bounds.size.height)
            break;
        index++;
    }
    page_place(order, order->moving, index);
}

/* Only installed for the lifetime of an active drag. Use viewport coordinates
 * so a stationary pointer at the edge can reach off-screen destinations. */
static gboolean page_drag_tick(GtkWidget *list, GdkFrameClock *clock, gpointer data)
{
    (void)clock;
    PageOrder *order = data;
    GtkWidget *scroller = order->field->ui->scroller;
    graphene_point_t origin = {0}, offset;
    if (!gtk_widget_compute_point(list, scroller, &origin, &offset))
        return G_SOURCE_CONTINUE;
    GtkAdjustment *scroll = page_scroll(order);
    double was = gtk_adjustment_get_value(scroll);
    double y = offset.y + order->pointer + was - order->scroll_start;
    double bottom = gtk_widget_get_height(scroller) - 24;
    double step = y < 24 ? y - 24 : y > bottom ? y - bottom : 0;
    if (step) {
        gtk_adjustment_set_value(scroll, was + CLAMP(step * .3, -9., 9.));
        if (gtk_adjustment_get_value(scroll) != was)
            page_drag_position(order);
    }
    return G_SOURCE_CONTINUE;
}

static void page_drag_update(GtkGestureDrag *gesture, double dx, double dy, gpointer data)
{
    (void)dx;
    PageOrder *order = data;
    if (!order->moving)
        return;
    if (!order->claimed) {
        if (dy > -4 && dy < 4)
            return;
        gtk_gesture_set_state(GTK_GESTURE(gesture), GTK_EVENT_SEQUENCE_CLAIMED);
        order->claimed = TRUE;
        style(order->moving, "orbit-dragging");
        order->tick = gtk_widget_add_tick_callback(order->list, page_drag_tick, order, NULL);
    }
    order->pointer = order->start + dy;
    page_drag_position(order);
}

static void page_drag_end(GtkGestureDrag *gesture, double dx, double dy, gpointer data)
{
    (void)gesture; (void)dx; (void)dy;
    page_drag_finish(data, FALSE);
}

static void page_drag_cancel(GtkGesture *gesture, GdkEventSequence *sequence, gpointer data)
{
    (void)gesture; (void)sequence;
    page_drag_finish(data, TRUE);
}

static gboolean page_order_control(Field *field, const char *value)
{
    g_auto(GStrv) pages = g_strsplit(value, ",", -1);
    guint count = g_strv_length(pages);
    if (count != 5 && count != 6)
        return FALSE;
    static const char *const ids[] = {"home", "shelf", "calendar", "notifications", "quick", "time"};
    static const char *const icons[] = {"go-home-symbolic", "folder-symbolic", "x-office-calendar-symbolic",
        "preferences-system-notifications-symbolic", "applications-utilities-symbolic", "alarm-symbolic"};
    const char *numbers[] = {"1", "2", "3", "4", "5", "6", NULL};
    field->full_width = TRUE;
    field->control = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    PageOrder *order = g_new0(PageOrder, 1);
    order->field = field;
    order->list = field->control;
    g_object_set_data_full(G_OBJECT(order->list), "orbit-order", order, g_free);
    for (guint i = 0; i < G_N_ELEMENTS(ids); i++) {
        /* Native parsing appends Time for legacy five-page orders. */
        const char *id = i < count ? pages[i] : "time";
        const char *name = choice_label(field, id);
        GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
        style(row, "orbit-order-row");
        g_object_set_data_full(G_OBJECT(row), "orbit-page", g_strdup(id), g_free);
        GtkWidget *grip = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
        style(grip, "orbit-grip");
        gtk_widget_set_focusable(grip, TRUE);
        gtk_widget_set_cursor_from_name(grip, "grab");
        gtk_widget_set_hexpand(grip, TRUE);
        accessible_label(grip, name);
        gtk_box_append(GTK_BOX(grip), gtk_image_new_from_icon_name("list-drag-handle-symbolic"));
        for (guint j = 0; j < G_N_ELEMENTS(ids); j++)
            if (g_str_equal(ids[j], id))
                gtk_box_append(GTK_BOX(grip), gtk_image_new_from_icon_name(icons[j]));
        gtk_box_append(GTK_BOX(grip), wrapped(name, NULL));
        gtk_box_append(GTK_BOX(row), grip);
        GtkEventController *keys = gtk_event_controller_key_new();
        g_signal_connect(keys, "key-pressed", G_CALLBACK(page_key), order);
        gtk_widget_add_controller(grip, keys);
        GtkWidget *number = gtk_drop_down_new_from_strings(numbers);
        gtk_drop_down_set_selected(GTK_DROP_DOWN(number), i);
        g_autofree char *text = g_strdup_printf(tr(field->ui, "Position: %s", "Vị trí: %s"), name);
        accessible_label(number, text);
        gtk_widget_set_valign(number, GTK_ALIGN_CENTER);
        g_signal_connect(number, "notify::selected", G_CALLBACK(page_number_changed), order);
        style(number, "orbit-position");
        g_object_set_data(G_OBJECT(row), "orbit-number", number);
        g_object_set_data(G_OBJECT(number), "orbit-row", row);
        gtk_box_append(GTK_BOX(row), hybrid_wrap(number, H_SELECT));
        gtk_box_append(GTK_BOX(order->list), row);
    }
    GtkGesture *drag = gtk_gesture_drag_new();
    gtk_event_controller_set_propagation_phase(GTK_EVENT_CONTROLLER(drag), GTK_PHASE_CAPTURE);
    g_signal_connect(drag, "drag-begin", G_CALLBACK(page_drag_begin), order);
    g_signal_connect(drag, "drag-update", G_CALLBACK(page_drag_update), order);
    g_signal_connect(drag, "drag-end", G_CALLBACK(page_drag_end), order);
    g_signal_connect(drag, "cancel", G_CALLBACK(page_drag_cancel), order);
    gtk_widget_add_controller(order->list, GTK_EVENT_CONTROLLER(drag));
    return TRUE;
}
