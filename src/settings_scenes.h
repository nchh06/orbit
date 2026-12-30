#pragma once

/* Images live beside the executable, like the private font. Decode only when
 * mapped. Keep one full banner and small previews, not five full-size images. */
static cairo_surface_t *scene_image(GtkWidget *widget, int palette, gboolean thumbnail)
{
    cairo_surface_t *surface = g_object_get_data(G_OBJECT(widget), "orbit-picture");
    if (surface || gtk_widget_has_css_class(widget, "orbit-missing-picture"))
        return surface;
    g_autofree char *exe = g_file_read_link("/proc/self/exe", NULL);
    g_autofree char *dir = exe ? g_path_get_dirname(exe) : NULL;
    g_autofree char *name = g_strconcat(palettes[palette], ".jpg", NULL);
    g_autofree char *file = dir ? g_build_filename(dir, "settings", name, NULL) : NULL;
    g_autoptr(GFile) source = file ? g_file_new_for_path(file) : NULL;
    g_autoptr(GdkTexture) texture = source ? gdk_texture_new_from_file(source, NULL) : NULL;
    if (texture) {
        int w = gdk_texture_get_width(texture), h = gdk_texture_get_height(texture);
        surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);
        if (cairo_surface_status(surface) != CAIRO_STATUS_SUCCESS) {
            cairo_surface_destroy(surface);
            gtk_widget_add_css_class(widget, "orbit-missing-picture");
            return NULL;
        }
        gdk_texture_download(texture, cairo_image_surface_get_data(surface),
                             cairo_image_surface_get_stride(surface));
        cairo_surface_mark_dirty(surface);
        if (thumbnail) {
            cairo_surface_t *small = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 800, 160);
            cairo_t *cr = cairo_create(small);
            cairo_scale(cr, 800. / w, 160. / h);
            cairo_set_source_surface(cr, surface, 0, 0);
            cairo_paint(cr);
            cairo_destroy(cr);
            cairo_surface_destroy(surface);
            surface = small;
        }
        g_object_set_data_full(G_OBJECT(widget), "orbit-picture", surface,
                               (GDestroyNotify)cairo_surface_destroy);
    } else
        gtk_widget_add_css_class(widget, "orbit-missing-picture");
    return surface;
}

static void draw_scene(GtkDrawingArea *area, cairo_t *cr, int width, int height, gpointer data)
{
    GtkWidget *widget = GTK_WIDGET(area);
    gboolean small = gtk_widget_has_css_class(widget, "orbit-thumbnail");
    int palette = GPOINTER_TO_INT(data);
    cairo_surface_t *image = scene_image(widget, palette, small);
    cairo_set_source_rgb(cr, .025, .03, .06);
    cairo_paint(cr);
    if (image && !small && palette == OBSIDIAN) {
        cairo_set_source_rgb(cr, .012, .013, .018);
        cairo_paint(cr);
        cairo_pattern_t *glow =
            cairo_pattern_create_radial(width * .88, -height * .2, 0, width * .88, -height * .2, width * .58);
        cairo_pattern_add_color_stop_rgb(glow, 0, .205, .21, .225);
        cairo_pattern_add_color_stop_rgba(glow, 1, .025, .025, .03, 0);
        cairo_set_source(cr, glow);
        cairo_paint(cr);
        cairo_pattern_destroy(glow);
        for (int j = 1; j < 66; j++) {
            double x = ((j * j * 2377 + 111 * j) % 1009) / 1009. * width,
                   y = ((j * j * 139 + 679 * j) % 991) / 991. * height;
            cairo_arc(cr, x, y, j % 13 ? .72 : 1.55, 0, G_PI * 2);
            cairo_set_source_rgba(cr, 1, 1, 1, j % 13 ? .13 : .38);
            cairo_fill(cr);
        }
        double size = height * .68;
        double x = width - size * .78, y = height - size * .52;
        cairo_save(cr);
        cairo_translate(cr, x, y);
        cairo_scale(cr, size / 400., size / 400.);
        cairo_set_operator(cr, CAIRO_OPERATOR_SCREEN);
        cairo_set_source_surface(cr, image, -1572, -206);
        cairo_pattern_t *mask = cairo_pattern_create_radial(0, 0, 0, 0, 0, 199);
        cairo_pattern_add_color_stop_rgba(mask, 0, 0, 0, 0, 0);
        cairo_pattern_add_color_stop_rgba(mask, .64, 0, 0, 0, .84);
        cairo_pattern_add_color_stop_rgba(mask, 1, 0, 0, 0, 0);
        cairo_mask(cr, mask);
        cairo_pattern_destroy(mask);
        cairo_restore(cr);
        return;
    } else if (image) {
        double w = cairo_image_surface_get_width(image), h = cairo_image_surface_get_height(image);
        double scale = MAX(width / w, height / h);
        cairo_save(cr);
        cairo_translate(cr, (width - scale * w) * (small ? .93 : .79), (height - scale * h) / 2);
        cairo_scale(cr, scale, scale);
        cairo_set_source_surface(cr, image, 0, 0);
        cairo_pattern_set_extend(cairo_get_source(cr), CAIRO_EXTEND_PAD);
        cairo_paint(cr);
        cairo_restore(cr);
    } else {
        GdkRGBA accent;
        gdk_rgba_parse(&accent, colors[palette][1].accent);
        gdk_cairo_set_source_rgba(cr, &accent);
        cairo_paint_with_alpha(cr, small ? .6 : .25);
    }
    if (!small) {
        cairo_pattern_t *shade = cairo_pattern_create_linear(0, 0, width, 0);
        cairo_pattern_add_color_stop_rgba(shade, 0, .01, .01, .015, .95);
        cairo_pattern_add_color_stop_rgba(shade, .47, .01, .01, .015, width < 640 ? .85 : .72);
        cairo_pattern_add_color_stop_rgba(shade, .92, .01, .01, .015, .31);
        cairo_set_source(cr, shade);
        cairo_paint(cr);
        cairo_pattern_destroy(shade);
    }
}
