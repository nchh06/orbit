#pragma once
#include <gtk/gtk.h>
#include <math.h>

static void icon_line(cairo_t *cr, double x, double y, double x2, double y2)
{
    cairo_move_to(cr, x, y);
    cairo_line_to(cr, x2, y2);
}

static void icon_box(cairo_t *cr, double x, double y, double w, double h, double r)
{
    cairo_new_sub_path(cr);
    cairo_arc(cr, x + w - r, y + r, r, -G_PI_2, 0);
    cairo_arc(cr, x + w - r, y + h - r, r, 0, G_PI_2);
    cairo_arc(cr, x + r, y + h - r, r, G_PI_2, G_PI);
    cairo_arc(cr, x + r, y + r, r, G_PI, 3 * G_PI_2);
    cairo_close_path(cr);
}

typedef enum { H_SWITCH, H_SEGMENTS, H_SELECT, H_NUMBER, H_SCALE } HybridKind;
typedef struct {
    GtkWidget *native;
    HybridKind kind;
    double start, goal, pos;
    gint64 began;
    guint tick;
} Hybrid;

static gboolean hybrid_frame(GtkWidget *w, GdkFrameClock *clock, gpointer data)
{
    Hybrid *h = data;
    double t = CLAMP((gdk_frame_clock_get_frame_time(clock) - h->began) / 155000., 0., 1.);
    h->pos = h->goal + (h->start - h->goal) * (1 - t) * (1 - t) * (1 - t);
    gtk_widget_queue_draw(w);
    if (t < 1)
        return G_SOURCE_CONTINUE;
    h->tick = 0;
    return G_SOURCE_REMOVE;
}

static double hybrid_position(Hybrid *h)
{
    if (h->kind == H_SWITCH)
        return gtk_switch_get_active(GTK_SWITCH(h->native));
    if (h->kind == H_SEGMENTS) {
        int i = 0;
        for (GtkWidget *b = gtk_widget_get_first_child(h->native); b; b = gtk_widget_get_next_sibling(b), i++)
            if (GTK_IS_CHECK_BUTTON(b) ? gtk_check_button_get_active(GTK_CHECK_BUTTON(b))
                                       : gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(b)))
                return i;
    }
    return h->goal;
}

static void hybrid_refresh(GtkWidget *w)
{
    Hybrid *h = g_object_get_data(G_OBJECT(w), "hybrid");
    double target = hybrid_position(h);
    if (h->goal != target) {
        gboolean animate = FALSE;
        g_object_get(gtk_widget_get_settings(w), "gtk-enable-animations", &animate, NULL);
        h->goal = target;
        h->start = h->pos;
        h->began = g_get_monotonic_time();
        if (animate && gtk_widget_get_mapped(w)) {
            if (!h->tick)
                h->tick = gtk_widget_add_tick_callback(w, hybrid_frame, h, NULL);
        } else
            h->pos = target;
    }
    gtk_widget_queue_draw(w);
}

static void hybrid_state(GtkWidget *native, GtkStateFlags old, gpointer art)
{
    (void)native;
    (void)old;
    gtk_widget_queue_draw(GTK_WIDGET(art));
}

static void hybrid_switch(GtkSwitch *native, GParamSpec *spec, gpointer art)
{
    (void)native;
    (void)spec;
    hybrid_refresh(GTK_WIDGET(art));
}

static void hybrid_change(GtkWidget *native, gpointer art)
{
    (void)native;
    hybrid_refresh(GTK_WIDGET(art));
}

static void hybrid_rect(cairo_t *cr, double x, double y, double width, double height, double r, double gray,
                        double alpha)
{
    if (width <= 0 || height <= 0)
        return;
    icon_box(cr, x, y, width, height, MIN(r, MIN(width, height) * .5));
    cairo_set_source_rgba(cr, gray, gray, gray, alpha);
    cairo_fill(cr);
}

static void hybrid_paint(GtkDrawingArea *area, cairo_t *cr, int width, int height, gpointer data)
{
    Hybrid *h = data;
    GtkWidget *w = h->native;
    GtkWidget *win = GTK_WIDGET(gtk_widget_get_root(w));
    gboolean dark = gtk_widget_has_css_class(win, "orbit-dark");
    double ink = dark ? 1. : 0., y = height * .5;
    GtkStateFlags flags = gtk_widget_get_state_flags(w);
    gboolean hover = (flags & GTK_STATE_FLAG_PRELIGHT) != 0;
    gboolean pressed = (flags & GTK_STATE_FLAG_ACTIVE) != 0;
    double base = (dark ? .112 : .08) + (hover ? .036 : 0.);
    GdkRGBA accent;
    gtk_widget_get_color(GTK_WIDGET(area), &accent);
    cairo_set_line_width(cr, 1.35);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    if (h->kind == H_SWITCH) {
        /* Keep the native hit area larger than the 32 x 18 track. */
        double t = h->pos, left = width - 34.;
        double cx = left + 9 + 14 * t, r = pressed ? 6.6 : 6.;
        hybrid_rect(cr, left, y - 9, 32, 18, 9, ink, .15 + .71 * t + (hover ? .055 : 0));
        hybrid_rect(cr, cx - r, y - r, 2 * r, 2 * r, r, dark ? .82 - .70 * t : .99 - .01 * t, 1);
    } else if (h->kind == H_SEGMENTS) {
        hybrid_rect(cr, 0, 1, width, height - 2, 6, ink, base - .02);
        double x = 0, sz = 0;
        int i = 0;
        for (GtkWidget *b = gtk_widget_get_first_child(w); b; b = gtk_widget_get_next_sibling(b), i++) {
            graphene_rect_t r;
            if (!gtk_widget_compute_bounds(b, GTK_WIDGET(area), &r))
                continue;
            double k = MAX(0., 1. - fabs(h->pos - i));
            x += k * r.origin.x;
            sz += k * r.size.width;
            if (i && fabs(h->pos - i + .5) > .51)
                hybrid_rect(cr, r.origin.x, y - 6, 1, 12, 0, ink, .22);
            if (gtk_widget_get_state_flags(b) & GTK_STATE_FLAG_PRELIGHT)
                hybrid_rect(cr, r.origin.x, 3, r.size.width, height - 6, 4, ink, .045);
        }
        hybrid_rect(cr, x, 3, sz, height - 6, 4, 1, dark ? .17 : .92);
    } else if (h->kind == H_SCALE) {
        GtkAdjustment *a = gtk_range_get_adjustment(GTK_RANGE(w));
        double span = gtk_adjustment_get_upper(a) - gtk_adjustment_get_lower(a);
        double t = span > 0 ? (gtk_adjustment_get_value(a) - gtk_adjustment_get_lower(a)) / span : 0;
        double x = 9 + t * (width - 18);
        hybrid_rect(cr, 9, y - 2, width - 18, 4, 2, ink, .16);
        icon_box(cr, 9, y - 2, MAX(x - 9, 1.), 4, MIN(2., MAX(x - 9, 1.) / 2));
        gdk_cairo_set_source_rgba(cr, &accent);
        cairo_fill(cr);
        hybrid_rect(cr, x - 9, y - 8, 18, 19, 9, 0, .18);
        double r = hover || pressed ? 9 : 8;
        hybrid_rect(cr, x - r, y - r, 2 * r, 2 * r, r, 1, 1);
    } else {
        hybrid_rect(cr, 0, 1, width, height - 2, 6, ink, h->kind == H_NUMBER ? base * .63 : base + .035);
        cairo_set_source_rgba(cr, ink, ink, ink, .88);
        if (h->kind == H_SELECT) {
            for (int i = -1; i <= 1; i += 2) {
                cairo_move_to(cr, width - 17, y + i * 2);
                cairo_line_to(cr, width - 14, y + i * 5);
                cairo_line_to(cr, width - 11, y + i * 2);
            }
        } else {
            icon_line(cr, 8, y, 15, y);
            icon_line(cr, width - 15, y, width - 8, y);
            icon_line(cr, width - 11.5, y - 3.5, width - 11.5, y + 3.5);
        }
        cairo_stroke(cr);
    }
}

/* Wrapping labels must use the actual banner allocation, not the height
 * requested at the label's minimum width. */
static gboolean hybrid_bounds(GtkOverlay *overlay, GtkWidget *child, GdkRectangle *bounds, gpointer data)
{
    (void)child;
    (void)data;
    *bounds = (GdkRectangle){0, 0, gtk_widget_get_width(GTK_WIDGET(overlay)),
                                  gtk_widget_get_height(GTK_WIDGET(overlay))};
    return TRUE;
}

/* Native controls receive all input, expose accessibility and draw text. The
 * non-targetable underlay paints only the chrome behind the controls. */
static GtkWidget *hybrid_wrap(GtkWidget *native, HybridKind kind)
{
    GtkWidget *overlay = gtk_overlay_new(), *art = gtk_drawing_area_new();
    Hybrid *h = g_new0(Hybrid, 1);
    h->native = native;
    h->kind = kind;
    h->goal = h->pos = hybrid_position(h);
    g_object_set_data_full(G_OBJECT(art), "hybrid", h, g_free);
    gtk_widget_add_css_class(art, "hybrid-chrome");
    gtk_widget_add_css_class(native, "hybrid-native");
    gtk_widget_set_can_target(art, FALSE);
    gtk_accessible_update_state(GTK_ACCESSIBLE(art), GTK_ACCESSIBLE_STATE_HIDDEN, TRUE, -1);
    gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(art), hybrid_paint, h, NULL);
    gtk_overlay_set_child(GTK_OVERLAY(overlay), art);
    g_signal_connect(overlay, "get-child-position", G_CALLBACK(hybrid_bounds), NULL);
    gtk_overlay_add_overlay(GTK_OVERLAY(overlay), native);
    gtk_overlay_set_measure_overlay(GTK_OVERLAY(overlay), native, TRUE);
    gtk_widget_set_valign(overlay, GTK_ALIGN_CENTER);
    if (kind == H_SWITCH)
        gtk_widget_set_size_request(native, 42, 26);
    if (kind == H_SCALE)
        gtk_widget_set_size_request(native, 116, 26);
    if (kind == H_SELECT)
        gtk_widget_set_size_request(native, gtk_widget_has_css_class(native, "orbit-position") ? 52 : 109,
                                    26);
    g_signal_connect_object(native, "state-flags-changed", G_CALLBACK(hybrid_state), art, 0);
    if (kind == H_SWITCH)
        g_signal_connect_object(native, "notify::active", G_CALLBACK(hybrid_switch), art, 0);
    if (kind == H_SCALE)
        g_signal_connect_object(native, "value-changed", G_CALLBACK(hybrid_change), art, 0);
    if (kind == H_SEGMENTS)
        for (GtkWidget *b = gtk_widget_get_first_child(native); b; b = gtk_widget_get_next_sibling(b)) {
            g_signal_connect_object(b, "state-flags-changed", G_CALLBACK(hybrid_state), art, 0);
            g_signal_connect_object(b, "toggled", G_CALLBACK(hybrid_change), art, 0);
        }
    return overlay;
}
