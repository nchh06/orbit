#pragma once

#include "island_artwork.h"
#include "island_view.h"

typedef enum { IMAGE_COLORS_IDLE, IMAGE_COLORS_CHOOSING, IMAGE_COLORS_READING } ImageColorsActivity;

typedef struct {
    Field *background, *accent;
    GtkEditable *background_entry, *accent_entry; /* Siblings in the same Colors card. */
    GtkWidget *choose, *status, *result, *preview, *hex, *use;
    GCancellable *active;
    ImageColorsActivity activity;
    IslandImageColors colors;
    gboolean vi;
} ImageColorsPane;

/* Neither a dialog nor a worker keeps widgets or the stack-owned Settings alive.
 * The cancellable also serves as a unique identity across successive requests. */
typedef struct {
    GWeakRef row;
    GCancellable *cancel;
} ImageColorsRequest;

static const char *image_colors_text(const ImageColorsPane *pane, const char *en, const char *vi)
{
    return pane->vi ? vi : en;
}

static void image_colors_status(ImageColorsPane *pane, const char *message, gboolean error)
{
    if (error)
        style(pane->status, "error");
    else
        gtk_widget_remove_css_class(pane->status, "error");
    gtk_label_set_text(GTK_LABEL(pane->status), message ? message : "");
    gtk_widget_set_visible(pane->status, message != NULL);
    if (message)
        announce(pane->choose, message, error);
}

static void image_colors_activity(ImageColorsPane *pane, ImageColorsActivity activity)
{
    pane->activity = activity;
    gtk_button_set_label(GTK_BUTTON(pane->choose), activity == IMAGE_COLORS_READING
        ? image_colors_text(pane, "Cancel", "Hủy")
        : image_colors_text(pane, "Colors from an image…", "Lấy màu từ ảnh…"));
    gtk_widget_set_sensitive(pane->choose, activity != IMAGE_COLORS_CHOOSING);
}

static void image_colors_on_unmap(GtkWidget *row, gpointer data)
{
    (void)row;
    ImageColorsPane *pane = data;
    if (!pane->active)
        return;
    g_cancellable_cancel(pane->active);
    g_clear_object(&pane->active);
    image_colors_activity(pane, IMAGE_COLORS_IDLE);
    image_colors_status(pane, NULL, FALSE);
}

static void image_colors_pane_free(gpointer data)
{
    ImageColorsPane *pane = data;
    if (pane->active)
        g_cancellable_cancel(pane->active);
    g_clear_object(&pane->active);
    g_free(pane);
}

static void image_colors_request_free(ImageColorsRequest *request)
{
    g_weak_ref_clear(&request->row);
    g_object_unref(request->cancel);
    g_free(request);
}

static ImageColorsPane *image_colors_current(GtkWidget *row, const ImageColorsRequest *request)
{
    if (!row || !gtk_widget_get_mapped(row))
        return NULL;
    ImageColorsPane *pane = g_object_get_data(G_OBJECT(row), "orbit-image-colors");
    return pane && pane->active == request->cancel ? pane : NULL;
}

static void image_colors_finish(ImageColorsPane *pane)
{
    g_clear_object(&pane->active);
    image_colors_activity(pane, IMAGE_COLORS_IDLE);
}

static void image_colors_failed(ImageColorsPane *pane)
{
    gtk_widget_set_visible(pane->result, FALSE);
    image_colors_status(pane, image_colors_text(pane,
        "Couldn’t read colors from this image. Try a different PNG or JPEG.",
        "Không lấy được màu từ ảnh này. Hãy thử một ảnh PNG hoặc JPEG khác."), TRUE);
}

static void image_colors_draw(GtkDrawingArea *area, cairo_t *cr, int width, int height, gpointer data)
{
    (void)data;
    const IslandImageColors *colors = g_object_get_data(G_OBJECT(area), "orbit-preview-colors");
    if (!colors || width < 3 || height < 3)
        return;
    GdkRGBA ink;
    gtk_widget_get_color(GTK_WIDGET(area), &ink);
    picker_round(cr, .5, .5, width - 1, height - 1, 10);
    cairo_set_source_rgba(cr, ink.red, ink.green, ink.blue, .09);
    cairo_stroke_preserve(cr);
    cairo_clip(cr);
    cairo_set_source_rgba(cr, ink.red, ink.green, ink.blue, .045);
    cairo_paint(cr);
    cairo_set_source_rgba(cr, ink.red, ink.green, ink.blue, .14);
    for (int y = 8; y < height; y += 12)
        for (int x = width % 12 / 2 + 6; x < width; x += 12)
            cairo_rectangle(cr, x, y, 1, 1);
    cairo_fill(cr);

    /* A compact volume sample makes both roles visible without real device data.
     * Feed raw colors into the same normalizing renderer as the live bar. */
    const double bar_width = 232, bar_height = 46;
    const double scale = CLAMP((width - 24) / bar_width, 0., 1.);
    if (scale <= 0)
        return;
    IslandScene scene = {
        .width = bar_width, .height = bar_height, .radius = 21, .round_top = TRUE,
        .shadow = TRUE, .page = PAGE_HOME, .audio_feedback = ISLAND_AUDIO_FEEDBACK_OUTPUT,
        .audio = { .has_output = TRUE, .output_volume = .65 },
        .background_rgb = 0x01000000u | colors->background,
        .accent_rgb = 0x01000000u | colors->accent,
    };
    cairo_translate(cr, (width - bar_width * scale) / 2, (height - bar_height * scale) / 2);
    cairo_scale(cr, scale, scale);
    island_view_draw(cr, &scene);
}

static void image_colors_show(ImageColorsPane *pane, const IslandImageColors *colors)
{
    pane->colors = *colors;
    g_object_set_data_full(G_OBJECT(pane->preview), "orbit-preview-colors",
                           g_memdup2(colors, sizeof *colors), g_free);
    g_autofree char *hex = g_strdup_printf(image_colors_text(pane,
        "Background  #%06X   ·   Accent  #%06X", "Màu nền  #%06X   ·   Màu nhấn  #%06X"),
        (unsigned)colors->background, (unsigned)colors->accent);
    gtk_label_set_text(GTK_LABEL(pane->hex), hex);
    gtk_widget_queue_draw(pane->preview);
    gtk_widget_set_visible(pane->result, TRUE);
    image_colors_status(pane, image_colors_text(pane, "Preview ready.", "Đã có bản xem trước."), FALSE);
}

/* This is the only function run off the GTK thread. The artwork helper bounds
 * the local PNG/JPEG read and decode. The task owns its path until completion. */
static void image_colors_worker(GTask *task, gpointer source, gpointer data, GCancellable *cancel)
{
    (void)source;
    IslandImageColors colors;
    if (g_task_return_error_if_cancelled(task))
        return;
    if (island_artwork_image_colors(data, cancel, &colors))
        g_task_return_pointer(task, g_memdup2(&colors, sizeof colors), g_free);
    else if (!g_task_return_error_if_cancelled(task))
        g_task_return_new_error(task, G_IO_ERROR, G_IO_ERROR_INVALID_DATA, "No image colors");
}

static void image_colors_done(GObject *source, GAsyncResult *result, gpointer data)
{
    (void)source;
    ImageColorsRequest *request = data;
    g_autoptr(GError) error = NULL;
    g_autofree IslandImageColors *colors = g_task_propagate_pointer(G_TASK(result), &error);
    g_autoptr(GtkWidget) row = g_weak_ref_get(&request->row);
    ImageColorsPane *pane = image_colors_current(row, request);
    if (pane) {
        image_colors_finish(pane);
        if (g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
            image_colors_status(pane, image_colors_text(pane, "Reading canceled.", "Đã hủy đọc ảnh."), FALSE);
        else if (colors)
            image_colors_show(pane, colors);
        else
            image_colors_failed(pane);
    }
    image_colors_request_free(request);
}

static void image_colors_selected(GObject *source, GAsyncResult *result, gpointer data)
{
    ImageColorsRequest *request = data;
    g_autoptr(GError) error = NULL;
    g_autoptr(GFile) file = gtk_file_dialog_open_finish(GTK_FILE_DIALOG(source), result, &error);
    g_autoptr(GtkWidget) row = g_weak_ref_get(&request->row);
    ImageColorsPane *pane = image_colors_current(row, request);
    if (pane && file) {
        g_autofree char *path = g_file_is_native(file) ? g_file_get_path(file) : NULL;
        if (path) {
            image_colors_activity(pane, IMAGE_COLORS_READING);
            gtk_widget_set_visible(pane->result, FALSE);
            image_colors_status(pane, image_colors_text(pane,
                "Reading image colors…", "Đang lấy màu từ ảnh…"), FALSE);
            if (!gtk_window_get_focus(GTK_WINDOW(gtk_widget_get_root(row))))
                gtk_widget_grab_focus(pane->choose);
            g_autoptr(GTask) task = g_task_new(NULL, request->cancel, image_colors_done, request);
            g_task_set_task_data(task, g_steal_pointer(&path), g_free);
            g_task_run_in_thread(task, image_colors_worker);
            return;
        }
    }
    if (pane) {
        image_colors_finish(pane);
        if (file || !(g_error_matches(error, GTK_DIALOG_ERROR, GTK_DIALOG_ERROR_DISMISSED) ||
                      g_error_matches(error, GTK_DIALOG_ERROR, GTK_DIALOG_ERROR_CANCELLED) ||
                      g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED)))
            image_colors_failed(pane);
        if (!gtk_window_get_focus(GTK_WINDOW(gtk_widget_get_root(row))))
            gtk_widget_grab_focus(pane->choose);
    }
    image_colors_request_free(request);
}

static void image_colors_choose(GtkButton *button, GtkWidget *row)
{
    (void)button;
    ImageColorsPane *pane = g_object_get_data(G_OBJECT(row), "orbit-image-colors");
    GtkRoot *root = gtk_widget_get_root(row);
    if (!GTK_IS_WINDOW(root))
        return;
    if (pane->activity == IMAGE_COLORS_READING) {
        g_cancellable_cancel(pane->active);
        image_colors_status(pane, image_colors_text(pane, "Canceling…", "Đang hủy…"), FALSE);
        return;
    }
    if (pane->activity != IMAGE_COLORS_IDLE)
        return;

    ImageColorsRequest *request = g_new0(ImageColorsRequest, 1);
    g_weak_ref_init(&request->row, G_OBJECT(row));
    pane->active = g_cancellable_new();
    request->cancel = g_object_ref(pane->active);
    image_colors_activity(pane, IMAGE_COLORS_CHOOSING);
    g_autoptr(GtkFileDialog) dialog = gtk_file_dialog_new();
    gtk_file_dialog_set_title(dialog, image_colors_text(pane, "Choose a local image", "Chọn ảnh trên máy"));
    gtk_file_dialog_set_accept_label(dialog, image_colors_text(pane, "Open", "Mở"));
    g_autoptr(GtkFileFilter) filter = gtk_file_filter_new();
    gtk_file_filter_set_name(filter, "PNG / JPEG");
    gtk_file_filter_add_mime_type(filter, "image/png");
    gtk_file_filter_add_mime_type(filter, "image/jpeg");
    g_autoptr(GListStore) filters = g_list_store_new(GTK_TYPE_FILE_FILTER);
    g_list_store_append(filters, filter);
    gtk_file_dialog_set_filters(dialog, G_LIST_MODEL(filters));
    gtk_file_dialog_open(dialog, GTK_WINDOW(root), request->cancel, image_colors_selected, request);
}

static void image_colors_use(GtkButton *button, GtkWidget *row)
{
    (void)button;
    ImageColorsPane *pane = g_object_get_data(G_OBJECT(row), "orbit-image-colors");
    if (!gtk_widget_get_mapped(row) || !gtk_widget_get_visible(pane->result) ||
        pane->activity != IMAGE_COLORS_IDLE || !writable(pane->background->ui))
        return;
    Field *const fields[] = {pane->background, pane->accent};
    GtkEditable *const entries[] = {pane->background_entry, pane->accent_entry};
    const guint32 rgb[] = {pane->colors.background, pane->colors.accent};
    for (guint i = 0; i < G_N_ELEMENTS(fields); i++) {
        char hex[8];
        g_snprintf(hex, sizeof hex, "#%06X", (unsigned)rgb[i]);
        GtkEditable *entry = entries[i];
        /* Refresh the manual entry and its swatch, but avoid mutating the draft
         * for a transient empty string while GTK replaces the entry's text. */
        g_signal_handlers_block_matched(entry, G_SIGNAL_MATCH_DATA, 0, 0, NULL, NULL, fields[i]);
        gtk_editable_set_text(entry, hex);
        g_signal_handlers_unblock_matched(entry, G_SIGNAL_MATCH_DATA, 0, 0, NULL, NULL, fields[i]);
        set_field(fields[i], hex);
    }
    gtk_widget_grab_focus(pane->choose);
    gtk_widget_set_visible(pane->result, FALSE);
    image_colors_status(pane, image_colors_text(pane,
        "Colors added to the draft. Select Save to keep them.",
        "Đã thêm màu vào bản nháp. Chọn Lưu để giữ lại."), FALSE);
}

static void image_colors_dismiss(GtkButton *button, GtkWidget *row)
{
    (void)button;
    ImageColorsPane *pane = g_object_get_data(G_OBJECT(row), "orbit-image-colors");
    if (pane->activity != IMAGE_COLORS_IDLE)
        return;
    gtk_widget_grab_focus(pane->choose);
    gtk_widget_set_visible(pane->result, FALSE);
    image_colors_status(pane, NULL, FALSE);
}

static GtkEditable *image_colors_entry(GtkWidget *control)
{
    if (GTK_IS_EDITABLE(control))
        return GTK_EDITABLE(control);
    if (GTK_IS_BOX(control))
        for (GtkWidget *child = gtk_widget_get_first_child(control); child;
             child = gtk_widget_get_next_sibling(child))
            if (GTK_IS_EDITABLE(child))
                return GTK_EDITABLE(child);
    return NULL;
}

static void add_image_colors(Settings *ui, GtkWidget *card, Field *background, Field *accent)
{
    GtkEditable *background_entry = image_colors_entry(background->control);
    GtkEditable *accent_entry = image_colors_entry(accent->control);
    if (!background_entry || !accent_entry)
        return;
    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    style(row, "orbit-row");
    ImageColorsPane *pane = g_new0(ImageColorsPane, 1);
    pane->vi = ui->vi;
    pane->background = background;
    pane->accent = accent;
    pane->background_entry = background_entry;
    pane->accent_entry = accent_entry;
    g_object_set_data_full(G_OBJECT(row), "orbit-image-colors", pane, image_colors_pane_free);
    g_signal_connect(row, "unmap", G_CALLBACK(image_colors_on_unmap), pane);

    GtkWidget *intro = wrapped(tr(ui, "Preview a background and accent from a local PNG or JPEG.",
                                     "Xem trước màu nền và màu nhấn từ ảnh PNG hoặc JPEG trên máy."), "dim-label");
    gtk_box_append(GTK_BOX(row), intro);
    pane->choose = gtk_button_new();
    image_colors_activity(pane, IMAGE_COLORS_IDLE);
    gtk_widget_set_halign(pane->choose, GTK_ALIGN_START);
    gtk_widget_set_sensitive(pane->choose, writable(ui));
    gtk_box_append(GTK_BOX(row), pane->choose);
    g_signal_connect_object(pane->choose, "clicked", G_CALLBACK(image_colors_choose), row, 0);
    pane->status = wrapped(NULL, "dim-label");
    gtk_widget_set_visible(pane->status, FALSE);
    gtk_box_append(GTK_BOX(row), pane->status);
    gtk_accessible_update_relation(GTK_ACCESSIBLE(pane->choose), GTK_ACCESSIBLE_RELATION_DESCRIBED_BY,
                                   intro, pane->status, NULL, -1);

    pane->result = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_box_append(GTK_BOX(pane->result), wrapped(tr(ui, "Bar preview", "Xem trước thanh Orbit"), "orbit-row-title"));
    pane->preview = gtk_drawing_area_new();
    gtk_drawing_area_set_content_height(GTK_DRAWING_AREA(pane->preview), 78);
    gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(pane->preview), image_colors_draw, NULL, NULL);
    /* The textual palette is the accessible equivalent of the decorative sample. */
    gtk_accessible_update_state(GTK_ACCESSIBLE(pane->preview), GTK_ACCESSIBLE_STATE_HIDDEN, TRUE, -1);
    gtk_box_append(GTK_BOX(pane->result), pane->preview);
    pane->hex = wrapped(NULL, "dim-label");
    gtk_box_append(GTK_BOX(pane->result), pane->hex);
    GtkWidget *actions = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    gtk_widget_set_halign(actions, GTK_ALIGN_START);
    pane->use = gtk_button_new_with_label(tr(ui, "Use these colors", "Dùng màu này"));
    GtkWidget *cancel = gtk_button_new_with_label(tr(ui, "Cancel", "Hủy"));
    style(pane->use, "suggested-action");
    gtk_box_append(GTK_BOX(actions), pane->use);
    gtk_box_append(GTK_BOX(actions), cancel);
    gtk_box_append(GTK_BOX(pane->result), actions);
    g_signal_connect_object(pane->use, "clicked", G_CALLBACK(image_colors_use), row, 0);
    g_signal_connect_object(cancel, "clicked", G_CALLBACK(image_colors_dismiss), row, 0);
    gtk_accessible_update_relation(GTK_ACCESSIBLE(pane->use), GTK_ACCESSIBLE_RELATION_DESCRIBED_BY,
                                   pane->hex, NULL, -1);
    gtk_widget_set_visible(pane->result, FALSE);
    gtk_box_append(GTK_BOX(row), pane->result);
    gtk_box_append(GTK_BOX(card), gtk_separator_new(GTK_ORIENTATION_HORIZONTAL));
    gtk_box_append(GTK_BOX(card), row);
}
