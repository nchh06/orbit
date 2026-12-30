#pragma once

/* Minimal navigation glyphs share a 20-unit grid and inherit the GTK state color. */
static void icon_circle(cairo_t *cr, double x, double y, double r)
{
    cairo_new_sub_path(cr);
    cairo_arc(cr, x, y, r, 0, 2 * G_PI);
}

static void draw_nav_icon(GtkDrawingArea *area, cairo_t *cr, int width, int height, gpointer data)
{
    GtkWidget *widget = GTK_WIDGET(area);
    GtkWidget *button = gtk_widget_get_ancestor(widget, GTK_TYPE_BUTTON);
    GdkRGBA color;
    gtk_widget_get_color(widget, &color);
    gdk_cairo_set_source_rgba(cr, &color);
    cairo_translate(cr, width / 2., height / 2.);
    double scale = MIN(width, height) / 20.;
    cairo_scale(cr, scale, scale);
    cairo_translate(cr, -10, -10);
    cairo_set_line_width(cr, button && gtk_widget_has_css_class(button, "orbit-selected") ? 1.8 : 1.55);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
    switch (GPOINTER_TO_INT(data)) {
    case 0: /* General */
        icon_line(cr, 2, 5.5, 5, 5.5);
        icon_circle(cr, 7, 5.5, 2);
        icon_line(cr, 9, 5.5, 18, 5.5);
        icon_line(cr, 2, 14.5, 11, 14.5);
        icon_circle(cr, 13, 14.5, 2);
        icon_line(cr, 15, 14.5, 18, 14.5);
        break;
    case 1: /* Bar appearance */
        icon_box(cr, 2, 3, 16, 14, 3);
        icon_line(cr, 2, 7.5, 18, 7.5);
        icon_line(cr, 8, 5.2, 12, 5.2);
        break;
    case 2: /* Motion */
        icon_line(cr, 2, 6, 5, 6);
        icon_line(cr, 1, 10, 6, 10);
        icon_line(cr, 2, 14, 5, 14);
        for (int x = 8; x <= 14; x += 6) {
            icon_line(cr, x, 5, x+5, 10);
            cairo_line_to(cr, x, 15);
        }
        break;
    case 3: /* Music */
        icon_line(cr, 6.5, 15, 6.5, 5);
        cairo_line_to(cr, 16.5, 3);
        cairo_line_to(cr, 16.5, 13);
        icon_line(cr, 6.5, 8, 16.5, 6);
        icon_circle(cr, 4.4, 15, 2.1);
        icon_circle(cr, 14.4, 13, 2.1);
        break;
    case 4: /* Notifications */
        cairo_arc(cr, 10, 8, 5.5, G_PI, 2*G_PI);
        cairo_curve_to(cr, 15.5, 13, 17.5, 12.5, 17.5, 14.5);
        cairo_line_to(cr, 2.5, 14.5);
        cairo_curve_to(cr, 2.5, 12.5, 4.5, 13, 4.5, 8);
        cairo_move_to(cr, 8, 17);
        cairo_curve_to(cr, 9, 18.5, 11, 18.5, 12, 17);
        break;
    case 5: /* Calendar */
        icon_box(cr, 2.5, 4, 15, 14, 2.7);
        icon_line(cr, 6, 2, 6, 6);
        icon_line(cr, 14, 2, 14, 6);
        icon_line(cr, 3, 8.5, 17, 8.5);
        icon_line(cr, 6, 12, 8, 12);
        icon_line(cr, 11, 12, 13, 12);
        icon_line(cr, 6, 15, 8, 15);
        break;
    case 6: /* Shelf */
        icon_box(cr, 2, 6, 16, 10.5, 2);
        icon_line(cr, 2, 9, 2, 6);
        cairo_curve_to(cr, 2, 4, 3, 4, 4, 4);
        cairo_line_to(cr, 8, 4);
        cairo_line_to(cr, 10, 6);
        icon_line(cr, 2, 9, 18, 9);
        break;
    case 7: /* Quick tools */
        icon_box(cr, 2.5, 2.5, 5.5, 5.5, 1.4);
        icon_box(cr, 2.5, 12, 5.5, 5.5, 1.4);
        icon_box(cr, 12, 12, 5.5, 5.5, 1.4);
        icon_line(cr, 12, 5.25, 17.5, 5.25);
        icon_line(cr, 14.75, 2.5, 14.75, 8);
        break;
    case 8: /* Advanced */
        icon_circle(cr, 10, 10, 3);
        cairo_translate(cr, 10, 10);
        cairo_move_to(cr, -2, -8);
        for (int i = 0; i < 6; i++) {
            cairo_line_to(cr, 2, -8);
            cairo_line_to(cr, 2.6, -6);
            cairo_line_to(cr, 4, -5.1);
            cairo_rotate(cr, G_PI / 3);
            cairo_line_to(cr, -2, -8);
        }
        cairo_close_path(cr);
        break;
    case THEME_GROUP:
        cairo_arc(cr, 10, 10, 5.8, -G_PI_2, G_PI_2);
        cairo_fill(cr);
        icon_circle(cr, 10, 10, 7.7);
        break;
    }
    cairo_stroke(cr);
}
