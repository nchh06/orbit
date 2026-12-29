#include "orbit_settings.h"
#include "orbit_settings_style.h"
#include "settings_font.h"
#include "settings_preview.h"
#include "settings_theme.h"

#include <errno.h>
#include <gtk/gtk.h>
#include <string.h>

enum { GROUP_COUNT = 9, TAB_COUNT = 5, NARROW_WIDTH = 780 };
enum { AUTO_LANG, VI_LANG, EN_LANG };
enum { NO_NOTICE, SAVED, SAVED_RELOADABLE, RELOADED, READ_ERROR, SAVE_ERROR, RELOAD_ERROR, EDIT_ERROR };
enum { CONFIRM_GROUP, CONFIRM_ALL, CONFIRM_DISCARD, CONFIRM_RELOAD, CONFIRM_CLOSE };

typedef struct Settings Settings;

typedef struct {
    Settings *ui;
    int index, group, min, max, kind;
    char *key, *haystack, *pending, *rejected[2];
    GtkWidget *layout, *control, *alternate, *error, *scenes[2];
    char **choices;
} Field;

struct Settings {
    void *ctx;
    int count, group, language, notice, confirm, problem;
    gboolean vi, system_vi, narrow, searching, confirming, changing_search, other_open;
    Field *fields;
    char *details[2];
    GtkWindow *window;
    GtkCssProvider *css;
    GdkDisplay *display;
    GtkWidget *title, *tabs, *tab_row, *categories, *category_menu, *search, *scroller, *page, *heading;
    GtkWidget *header, *header_start, *compact_toolbar, *action_scroll, *category_scroll, *more_scroll;
    GtkWidget *more, *more_label, *stage, *scene_rail, *scene_inline, *scene;
    GtkWidget *appearance_columns, *appearance_extra;
    GtkWidget *nav[GROUP_COUNT], *menu_nav[GROUP_COUNT], *nav_check[GROUP_COUNT], *menu_check[GROUP_COUNT];
    GtkWidget *language_menu, *language_title, *languages[3], *actions, *action_menu;
    GtkWidget *footer, *status_icon, *status, *save, *reset_group, *reset_all, *discard, *reload;
    GtkWidget *banner, *banner_title, *banner_text, *banner_reload;
    double positions[GROUP_COUNT];
};

static const struct {
    const char *en, *vi, *icon, *en_detail, *vi_detail;
} groups[GROUP_COUNT] = {
    { "General", "Chung", "preferences-system-symbolic",
      "Choose where Orbit appears and how its pages open.",
      "Chọn vị trí hiển thị của Orbit và cách mở các trang." },
    { "Appearance", "Giao diện", "applications-graphics-symbolic",
      "Adjust Orbit’s colors, text and shape.",
      "Chỉnh màu sắc, chữ và hình dáng của Orbit." },
    { "Motion", "Chuyển động", "input-touchpad-symbolic",
      "Choose how Orbit moves and responds to gestures.",
      "Chọn cách Orbit chuyển động và phản hồi cử chỉ." },
    { "Media", "Nhạc", "audio-x-generic-symbolic",
      "Set up playback controls and cover art.",
      "Chỉnh điều khiển phát nhạc và ảnh bìa." },
    { "Notifications", "Thông báo", "preferences-system-notifications-symbolic",
      "Choose where notifications come from and how Orbit shows them.",
      "Chọn nguồn thông báo và cách Orbit hiển thị." },
    { "Calendar", "Lịch", "x-office-calendar-symbolic",
      "Set up your calendar, holidays and time tools.",
      "Chỉnh lịch, ngày lễ và các công cụ thời gian." },
    { "Shelf", "Khay tệp", "folder-symbolic",
      "Choose how Orbit handles items on your shelf.",
      "Chọn cách Orbit xử lý các mục trong khay tệp." },
    { "Quick Tools", "Tiện ích nhanh", "applications-utilities-symbolic",
      "Choose which shortcuts and readings are available.",
      "Chọn các lối tắt và số liệu cần hiển thị." },
    { "Advanced", "Nâng cao", "emblem-system-symbolic",
      "Fine-tune how Orbit behaves in special situations.",
      "Tinh chỉnh cách Orbit hoạt động trong các tình huống đặc biệt." },
};

static const char *tr(const Settings *ui, const char *en, const char *vi)
{
    return ui->vi ? vi : en;
}

static const char *group_name(const Settings *ui, int group)
{
    return tr(ui, groups[group].en, groups[group].vi);
}

static gboolean writable(const Settings *ui)
{
    return orbit_settings_writable(ui->ctx) != 0;
}

static gboolean dirty(const Settings *ui)
{
    for (int i = 0; i < ui->count; i++)
        if (ui->fields[i].pending)
            return TRUE;
    return orbit_settings_dirty(ui->ctx) != 0;
}

static void style(GtkWidget *widget, const char *name)
{
    gtk_widget_add_css_class(widget, name);
}

static void margins(GtkWidget *widget, int horizontal, int vertical)
{
    gtk_widget_set_margin_start(widget, horizontal);
    gtk_widget_set_margin_end(widget, horizontal);
    gtk_widget_set_margin_top(widget, vertical);
    gtk_widget_set_margin_bottom(widget, vertical);
}

static GtkWidget *wrapped(const char *text, const char *css_class)
{
    GtkWidget *label = gtk_label_new(text);
    gtk_label_set_xalign(GTK_LABEL(label), 0.0f);
    gtk_label_set_wrap(GTK_LABEL(label), TRUE);
    gtk_label_set_wrap_mode(GTK_LABEL(label), PANGO_WRAP_WORD_CHAR);
    if (css_class)
        style(label, css_class);
    return label;
}

static void accessible_label(GtkWidget *widget, const char *label)
{
    gtk_accessible_update_property(GTK_ACCESSIBLE(widget),
                                   GTK_ACCESSIBLE_PROPERTY_LABEL, label, -1);
}

static void describe(GtkWidget *widget, const char *description)
{
    gtk_accessible_update_property(GTK_ACCESSIBLE(widget),
                                   GTK_ACCESSIBLE_PROPERTY_DESCRIPTION, description, -1);
}

static void announce(GtkWidget *widget, const char *message, gboolean urgent)
{
#if GTK_CHECK_VERSION(4, 14, 0)
    gtk_accessible_announce(GTK_ACCESSIBLE(widget), message,
        urgent ? GTK_ACCESSIBLE_ANNOUNCEMENT_PRIORITY_HIGH : GTK_ACCESSIBLE_ANNOUNCEMENT_PRIORITY_LOW);
#else
    (void)widget;
    (void)message;
    (void)urgent;
#endif
}

static GtkWidget *make_menu(GtkWidget **box_out, GtkWidget **scroll_out)
{
    GtkWidget *button = gtk_menu_button_new();
    GtkWidget *popover = gtk_popover_new();
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
    style(box, "orbit-menu");
    if (scroll_out) {
        GtkWidget *scroll = gtk_scrolled_window_new();
        gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
        gtk_scrolled_window_set_overlay_scrolling(GTK_SCROLLED_WINDOW(scroll), FALSE);
        gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(scroll), TRUE);
        gtk_scrolled_window_set_max_content_height(GTK_SCROLLED_WINDOW(scroll), 360);
        gtk_popover_set_child(GTK_POPOVER(popover), scroll);
        gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), box);
        *scroll_out = scroll;
    } else {
        gtk_popover_set_child(GTK_POPOVER(popover), box);
    }
    gtk_menu_button_set_popover(GTK_MENU_BUTTON(button), popover);
    *box_out = box;
    return button;
}

static GtkWidget *menu_action(GtkWidget *box, GCallback fn, Settings *ui)
{
    GtkWidget *button = gtk_button_new();
    style(button, "flat");
    gtk_box_append(GTK_BOX(box), button);
    g_signal_connect(button, "clicked", fn, ui);
    return button;
}

static void forget_pending(Field *field)
{
    g_clear_pointer(&field->pending, g_free);
    g_clear_pointer(&field->rejected[0], g_free);
    g_clear_pointer(&field->rejected[1], g_free);
}

static char *backend_error(Settings *ui, int vi)
{
    return g_strdup(orbit_settings_error(ui->ctx, vi));
}

static void notice(Settings *ui, int notice_id, gboolean copy_error)
{
    ui->notice = notice_id;
    ui->problem = copy_error ? orbit_settings_problem(ui->ctx) : SETTINGS_OTHER;
    for (int i = 0; i < 2; i++) {
        g_free(ui->details[i]);
        ui->details[i] = copy_error ? backend_error(ui, i) : NULL;
    }
}

static gboolean is_conflict(const Settings *ui)
{
    return ui->problem == SETTINGS_CONFLICT;
}

static gboolean notice_is_error(const Settings *ui)
{
    return !writable(ui) || ui->notice >= READ_ERROR;
}

static const char *problem_title(const Settings *ui)
{
    if (ui->problem == SETTINGS_COMMITTED)
        return tr(ui, "Saved with a warning", "Đã lưu nhưng có cảnh báo");
    if (is_conflict(ui))
        return tr(ui, "File changed elsewhere", "Tệp đã thay đổi");
    if (!writable(ui) || ui->notice == READ_ERROR)
        return tr(ui, "Can’t read settings", "Không đọc được cài đặt");
    if (ui->notice == RELOAD_ERROR)
        return tr(ui, "Couldn’t reload the file", "Không tải lại được tệp");
    if (ui->notice == EDIT_ERROR)
        return tr(ui, "Couldn’t update the draft", "Không cập nhật được bản nháp");
    return tr(ui, "Couldn’t save changes", "Không lưu được thay đổi");
}

static void update_state(Settings *ui)
{
    const gboolean editable = writable(ui);
    const gboolean changed = dirty(ui);
    const gboolean problem = notice_is_error(ui);
    const char *text, *icon;
    if (problem) {
        text = editable ? problem_title(ui) : tr(ui, "Read-only", "Chỉ đọc");
        icon = "dialog-warning-symbolic";
    } else if (changed) {
        text = tr(ui, "Unsaved changes · The bar hasn’t changed",
                  "Chưa lưu · Thanh Orbit chưa thay đổi");
        icon = "document-edit-symbolic";
    } else if (ui->notice == SAVED_RELOADABLE) {
        text = tr(ui, "Saved · Run “orbit reload” to update the running bar",
                  "Đã lưu · Chạy “orbit reload” để cập nhật thanh Orbit đang chạy");
        icon = "emblem-ok-symbolic";
    } else if (ui->notice == SAVED) {
        text = tr(ui, "Saved · Takes effect next time Orbit starts",
                  "Đã lưu · Có hiệu lực khi mở lại Orbit");
        icon = "emblem-ok-symbolic";
    } else if (ui->notice == RELOADED) {
        text = tr(ui, "File reloaded", "Đã tải lại tệp");
        icon = "emblem-ok-symbolic";
    } else {
        text = tr(ui, "No changes", "Không có thay đổi");
        icon = "dialog-information-symbolic";
    }
    gtk_image_set_from_icon_name(GTK_IMAGE(ui->status_icon), icon);
    gtk_label_set_text(GTK_LABEL(ui->status), text);
    if (problem)
        style(ui->footer, "error");
    else
        gtk_widget_remove_css_class(ui->footer, "error");
    gtk_widget_set_sensitive(ui->save, editable && changed);
    gtk_widget_set_sensitive(ui->discard, changed);
    gtk_widget_set_sensitive(ui->reset_group, editable && !ui->searching);
    gtk_widget_set_sensitive(ui->reset_all, editable);
    gtk_widget_set_visible(ui->banner, problem);
    if (problem) {
        const char *detail = ui->details[ui->vi];
        const char *hint = ui->problem == SETTINGS_COMMITTED
            ? tr(ui, "Check the saved file before editing again.", "Hãy kiểm tra tệp đã lưu trước khi chỉnh sửa tiếp.")
            : !editable
            ? tr(ui, "Fix the configuration file outside Settings, then reload it. Nothing will be overwritten.",
                     "Sửa tệp cấu hình bên ngoài cửa sổ này, rồi tải lại. Orbit sẽ không ghi đè lên tệp.")
            : is_conflict(ui)
                ? tr(ui, "Your draft is still here. Reload the file to use its latest contents.",
                         "Bản nháp vẫn còn. Hãy tải lại để dùng nội dung mới nhất của tệp.")
                : tr(ui, "Review the details and try again.", "Xem lý do bên dưới rồi thử lại.");
        g_autofree char *body = detail && *detail ? g_strdup_printf("%s\n\n%s", detail, hint) : g_strdup(hint);
        gtk_label_set_text(GTK_LABEL(ui->banner_title), problem_title(ui));
        gtk_label_set_text(GTK_LABEL(ui->banner_text), body);
        gtk_widget_set_visible(ui->banner_reload, !editable || is_conflict(ui) || ui->notice == RELOAD_ERROR);
    }
}

static char *normalized(const char *text)
{
    g_autofree char *folded = g_utf8_casefold(text ? text : "", -1);
    g_autofree char *decomposed = g_utf8_normalize(folded, -1, G_NORMALIZE_NFKD);
    GString *str = g_string_new(NULL);
    for (const char *p = decomposed; p && *p; p = g_utf8_next_char(p)) {
        gunichar c = g_utf8_get_char(p);
        if (!g_unichar_ismark(c))
            g_string_append_unichar(str, c == 0x111 ? 'd' :
                (g_unichar_isspace(c) || c == '-' || c == '_') ? ' ' : c);
    }
    return g_string_free(str, FALSE);
}

static gboolean matches(const Field *field, char **terms)
{
    for (int i = 0; terms[i]; i++)
        if (*terms[i] && !strstr(field->haystack, terms[i]))
            return FALSE;
    return TRUE;
}

static const char *choice_label(const Field *field, const char *value)
{
    const Settings *ui = field->ui;
    static const struct { const char *value, *en, *vi; } choices[] = {
        { "auto", "Automatic", "Tự động" }, { "fixed", "Fixed", "Cố định" },
        { "pointer", "Follow pointer", "Theo con trỏ" }, { "all", "All monitors", "Mọi màn hình" },
        { "home", "Home", "Trang chủ" }, { "shelf", "Shelf", "Khay tệp" },
        { "calendar", "Calendar", "Lịch" }, { "notifications", "Notifications", "Thông báo" },
        { "time", "Time", "Thời gian" }, { "default", "Default", "Mặc định" },
        { "normal", "Normal", "Thường" }, { "medium", "Medium", "Vừa" },
        { "bold", "Bold", "Đậm" }, { "smooth", "Smooth", "Mượt" },
        { "dynamic", "Dynamic", "Linh hoạt" }, { "off", "Off", "Tắt" },
        { "low", "Low", "Thấp" }, { "high", "High", "Cao" },
        { "square", "Square", "Vuông" }, { "rounded", "Rounded", "Bo góc" },
        { "circle", "Circle", "Tròn" }, { "native", "Receive directly", "Nhận trực tiếp" },
        { "mirror", "Read from existing service", "Đọc từ dịch vụ hiện có" },
    };
    if (!*value)
        return tr(ui, "Not set", "Chưa đặt");
    if (strcmp(value, "quick") == 0)
        return field->group == 1 || field->group == 2
            ? tr(ui, "Quick", "Nhanh") : tr(ui, "Quick Tools", "Tiện ích nhanh");
    for (gsize i = 0; i < G_N_ELEMENTS(choices); i++)
        if (strcmp(value, choices[i].value) == 0)
            return tr(ui, choices[i].en, choices[i].vi);
    return value;
}

static void field_error(Field *field)
{
    const gboolean bad = field->pending != NULL;
    const Settings *ui = field->ui;
    g_autofree char *range = NULL;
    const char *message = bad ? field->rejected[ui->vi] : NULL;
    if (bad && !message) {
        range = g_strdup_printf(tr(ui, "Enter a whole number from %d to %d.",
                                       "Nhập số nguyên từ %d đến %d."), field->min, field->max);
        message = range;
    }
    gtk_label_set_text(GTK_LABEL(field->error), message ? message : "");
    gtk_widget_set_visible(field->error, bad);
    if (bad) {
        style(field->control, "error");
        gtk_accessible_update_relation(GTK_ACCESSIBLE(field->control),
            GTK_ACCESSIBLE_RELATION_ERROR_MESSAGE, field->error, NULL, -1);
    } else {
        gtk_widget_remove_css_class(field->control, "error");
        gtk_accessible_reset_relation(GTK_ACCESSIBLE(field->control), GTK_ACCESSIBLE_RELATION_ERROR_MESSAGE);
    }
    gtk_accessible_update_state(GTK_ACCESSIBLE(field->control), GTK_ACCESSIBLE_STATE_INVALID,
        bad ? GTK_ACCESSIBLE_INVALID_TRUE : GTK_ACCESSIBLE_INVALID_FALSE, -1);
}

static void set_field(Field *field, const char *raw)
{
    Settings *ui = field->ui;
    if (!writable(ui))
        return;
    forget_pending(field);
    if (ui->notice < READ_ERROR || (ui->notice == SAVE_ERROR && !is_conflict(ui)))
        notice(ui, NO_NOTICE, FALSE);
    g_autofree char *number = NULL;
    const char *value = raw;
    if (field->kind == 1) {
        char *end;
        errno = 0;
        gint64 n = g_ascii_strtoll(raw, &end, 10);
        if (raw == end || *end || errno || n < field->min || n > field->max) {
            field->pending = g_strdup(raw);
            field_error(field);
            update_state(ui);
            return;
        }
        number = g_strdup_printf("%d", (int)n);
        value = number;
    }
    OrbitSettingRow row = {0};
    if (orbit_settings_row(ui->ctx, field->index, ui->vi, &row) &&
        g_strcmp0(row.value, value) != 0) {
        int action = (!*value && (field->kind == 2 || field->kind == 3)) ? SETTINGS_RESET : SETTINGS_SET;
        if (!orbit_settings_action(ui->ctx, action, field->index,
                                   action == SETTINGS_SET ? value : NULL)) {
            field->pending = g_strdup(raw);
            for (int i = 0; i < 2; i++) {
                field->rejected[i] = backend_error(ui, i);
                if (!field->rejected[i] || !*field->rejected[i]) {
                    g_free(field->rejected[i]);
                    field->rejected[i] = g_strdup(i ? "Giá trị này không hợp lệ." : "This value isn’t valid.");
                }
            }
        }
    }
    field_error(field);
    update_state(ui);
}

static void entry_changed(GtkEditable *editable, gpointer data)
{
    set_field(data, gtk_editable_get_text(editable));
}

static void switch_changed(GObject *widget, GParamSpec *property, gpointer data)
{
    (void)property;
    set_field(data, gtk_switch_get_active(GTK_SWITCH(widget)) ? "true" : "false");
}

static void choice_changed(GObject *widget, GParamSpec *property, gpointer data)
{
    (void)property;
    Field *field = data;
    guint selected = gtk_drop_down_get_selected(GTK_DROP_DOWN(widget));
    if (selected != GTK_INVALID_LIST_POSITION)
        set_field(field, field->choices[selected]);
}

static GtkWidget *make_choice(Field *field, const OrbitSettingRow *row, const char *value)
{
    g_auto(GStrv) choices = g_strsplit(row->choices ? row->choices : "", ",", -1);
    GPtrArray *tokens = g_ptr_array_new();
    GtkStringList *labels = gtk_string_list_new(NULL);
    guint selected = GTK_INVALID_LIST_POSITION;
    if (!*value) {
        g_ptr_array_add(tokens, g_strdup(""));
        gtk_string_list_append(labels, choice_label(field, ""));
        selected = 0;
    }
    for (int i = 0; choices[i]; i++) {
        if (!*choices[i])
            continue;
        if (strcmp(value, choices[i]) == 0)
            selected = tokens->len;
        g_ptr_array_add(tokens, g_strdup(choices[i]));
        gtk_string_list_append(labels, choice_label(field, choices[i]));
    }
    if (selected == GTK_INVALID_LIST_POSITION) {
        selected = tokens->len;
        g_ptr_array_add(tokens, g_strdup(value));
        gtk_string_list_append(labels, value);
    }
    g_ptr_array_add(tokens, NULL);
    field->choices = (char **)g_ptr_array_free(tokens, FALSE);
    GtkWidget *control = gtk_drop_down_new(G_LIST_MODEL(labels), NULL);
    gtk_drop_down_set_selected(GTK_DROP_DOWN(control), selected);
    g_signal_connect(control, "notify::selected", G_CALLBACK(choice_changed), field);
    return control;
}

static void scene_color(cairo_t *cr, unsigned rgb, double alpha)
{
    cairo_set_source_rgba(cr, ((rgb >> 16) & 255) / 255.0,
                         ((rgb >> 8) & 255) / 255.0, (rgb & 255) / 255.0, alpha);
}

static void scene_stop(cairo_pattern_t *gradient, double at, unsigned rgb, double alpha)
{
    cairo_pattern_add_color_stop_rgba(gradient, at, ((rgb >> 16) & 255) / 255.0,
        ((rgb >> 8) & 255) / 255.0, (rgb & 255) / 255.0, alpha);
}

static void scene_polygon(cairo_t *cr, const double *points, size_t count, unsigned rgb)
{
    cairo_move_to(cr, points[0], points[1]);
    for (size_t i = 2; i < count; i += 2)
        cairo_line_to(cr, points[i], points[i + 1]);
    cairo_close_path(cr);
    scene_color(cr, rgb, 1);
    cairo_fill(cr);
}

static unsigned scene_random(guint32 *seed, unsigned limit)
{
    *seed = *seed * 1664525u + 1013904223u;
    return (*seed >> 12) % limit;
}

/* Illustrate just the two border values; never read the live overlay or draft colors. */
static void border_scene(GtkDrawingArea *area, cairo_t *cr, int width, int height, gpointer data)
{
    GtkRoot *root = gtk_widget_get_root(GTK_WIDGET(area));
    const gboolean dark = root && gtk_widget_has_css_class(GTK_WIDGET(root), "orbit-dark");
    const double scale = MAX(width / 360.0, height / 150.0);
    if (scale <= 0)
        return;
    const double radius = 6;
    cairo_new_sub_path(cr);
    cairo_arc(cr, width - radius, radius, radius, -G_PI_2, 0);
    cairo_arc(cr, width - radius, height - radius, radius, 0, G_PI_2);
    cairo_arc(cr, radius, height - radius, radius, G_PI_2, G_PI);
    cairo_arc(cr, radius, radius, radius, G_PI, 3 * G_PI_2);
    cairo_close_path(cr);
    cairo_clip(cr);
    cairo_translate(cr, (width - 360 * scale) / 2.0, 0);
    cairo_scale(cr, scale, scale);

    cairo_pattern_t *gradient = cairo_pattern_create_linear(0, 0, 0, 110);
    scene_stop(gradient, 0, dark ? 0x11172f : 0x8a8ea6, 1);
    scene_stop(gradient, .48, dark ? 0x2c2951 : 0xd3a5a7, 1);
    scene_stop(gradient, 1, dark ? 0x705b82 : 0xf7d2aa, 1);
    cairo_set_source(cr, gradient);
    cairo_paint(cr);
    cairo_pattern_destroy(gradient);

    guint32 seed = 173;
    if (dark) {
        for (int i = 0; i < 92; i++) {
            const double x = scene_random(&seed, 360), y = scene_random(&seed, 86);
            scene_color(cr, 0xe5ddff, .3 + scene_random(&seed, 6) / 10.0);
            cairo_arc(cr, x, y, .25 + scene_random(&seed, 4) * .11, 0, 2 * G_PI);
            cairo_fill(cr);
        }
        gradient = cairo_pattern_create_linear(0, 24, 0, 80);
        scene_stop(gradient, 0, 0x9d88fb, 0);
        scene_stop(gradient, .65, 0xadc0fa, .44);
        scene_stop(gradient, 1, 0x86dcca, 0);
        cairo_move_to(cr, 0, 34);
        cairo_curve_to(cr, 83, 22, 75, 64, 166, 45);
        cairo_curve_to(cr, 235, 31, 242, 21, 360, 33);
        cairo_line_to(cr, 360, 53);
        cairo_curve_to(cr, 253, 42, 234, 50, 166, 70);
        cairo_curve_to(cr, 77, 92, 76, 49, 0, 62);
        cairo_close_path(cr);
        cairo_set_source(cr, gradient);
        cairo_fill(cr);
        cairo_pattern_destroy(gradient);
        cairo_arc(cr, 270, 58, 15, 1.6, 4.7);
        cairo_curve_to(cr, 263, 54, 268, 64, 270, 73);
        scene_color(cr, 0xf5e1ea, 1);
    } else {
        cairo_arc(cr, 243, 65, 24, 0, 2 * G_PI);
        scene_color(cr, 0xffdfab, 1);
    }
    cairo_fill(cr);
    if (!dark) {
        scene_color(cr, 0xffe3c6, .48);
        cairo_set_line_width(cr, 1.7);
        cairo_move_to(cr, 9, 54); cairo_curve_to(cr, 54, 51, 85, 48, 130, 52);
        cairo_move_to(cr, 268, 46); cairo_curve_to(cr, 296, 43, 330, 44, 360, 43);
        cairo_stroke(cr);
    }

    const double distant[] = {0,90,49,76,74,80,109,67,161,90,196,82,223,89,
                              274,70,294,73,327,61,360,74,360,118,0,118};
    const double range[] = {0,88,29,68,61,47,69,51,86,65,100,70,128,91,148,88,
                            178,100,212,97,239,100,286,87,310,92,340,76,360,70,360,118,0,118};
    const double snow[] = {29,68,61,47,69,51,86,65,100,70,79,64,63,55,55,61,46,61};
    scene_polygon(cr, distant, G_N_ELEMENTS(distant), dark ? 0x615273 : 0xb68998);
    scene_polygon(cr, range, G_N_ELEMENTS(range), dark ? 0x383850 : 0x8d7f95);
    scene_polygon(cr, snow, G_N_ELEMENTS(snow), dark ? 0x97849e : 0xe5bcb7);

    cairo_move_to(cr, 0, 101);
    cairo_curve_to(cr, 90, 91, 139, 114, 222, 109);
    cairo_curve_to(cr, 283, 106, 320, 98, 360, 98);
    cairo_line_to(cr, 360, 150);
    cairo_line_to(cr, 0, 150);
    cairo_close_path(cr);
    gradient = cairo_pattern_create_linear(0, 100, 0, 150);
    scene_stop(gradient, 0, dark ? 0x605b7d : 0xcaa7a4, 1);
    scene_stop(gradient, 1, dark ? 0x242e4a : 0x667e85, 1);
    cairo_set_source(cr, gradient);
    cairo_fill(cr);
    cairo_pattern_destroy(gradient);
    for (int i = 0; i < 65; i++) {
        const double x = scene_random(&seed, 350), y = 111 + scene_random(&seed, 39);
        scene_color(cr, dark ? 0xd3c5ed : 0xffe0b1, .1 + scene_random(&seed, 25) / 100.0);
        cairo_set_line_width(cr, .56);
        cairo_move_to(cr, x, y);
        cairo_rel_line_to(cr, 3 + scene_random(&seed, 23), 0);
        cairo_stroke(cr);
    }
    const double shore_l[] = {0,121,19,119,43,128,61,129,79,137,116,144,129,150,0,150};
    const double shore_r[] = {360,112,338,118,321,125,307,126,284,138,260,142,249,150,360,150};
    scene_polygon(cr, shore_l, G_N_ELEMENTS(shore_l), dark ? 0x182235 : 0x405c5e);
    scene_polygon(cr, shore_r, G_N_ELEMENTS(shore_r), dark ? 0x182235 : 0x405c5e);
    for (int i = 0; i < 14; i++) {
        const int x = i < 7 ? 7 + i * 10 : 293 + (i - 7) * 10;
        const int y = 146 - (i < 7 ? 6 - i : i - 7);
        const int h = 17 + scene_random(&seed, 26);
        const double trunk[] = {x - .6,y,x + .6,y,x + .25,y-h,x - .25,y-h};
        const unsigned pine = dark ? (i % 2 ? 0x10192a : 0x253044) : (i % 2 ? 0x2d4d4e : 0x486864);
        scene_polygon(cr, trunk, G_N_ELEMENTS(trunk), pine);
        for (int j = 2; j < 9; j++) {
            const double top = y - h + j * h / 10.0, spread = h * (.026 + .011 * j);
            const double branches[] = {x,top-h*.12,x+spread,top+h*.13,x,top+h*.085,x-spread,top+h*.13};
            scene_polygon(cr, branches, G_N_ELEMENTS(branches), pine);
        }
    }
    /* Keep the same notch above both scenes, changing only its inner stroke. */
    cairo_move_to(cr, 114, 0);
    cairo_line_to(cr, 246, 0);
    cairo_curve_to(cr, 237, 0, 238, 13, 236, 18);
    cairo_curve_to(cr, 234, 27, 229, 30, 219, 30);
    cairo_line_to(cr, 141, 30);
    cairo_curve_to(cr, 131, 30, 126, 27, 124, 18);
    cairo_curve_to(cr, 122, 13, 123, 0, 114, 0);
    cairo_close_path(cr);
    cairo_clip_preserve(cr);
    scene_color(cr, 0x080b0e, .94);
    cairo_fill_preserve(cr);
    if (GPOINTER_TO_INT(data)) {
        scene_color(cr, 0xffffff, dark ? .48 : .34);
        cairo_set_line_width(cr, 3.5);
        cairo_stroke(cr);
    } else {
        cairo_new_path(cr);
    }
    g_autoptr(PangoLayout) clock = gtk_widget_create_pango_layout(GTK_WIDGET(area), "09:41");
    g_autoptr(PangoAttrList) attrs = pango_attr_list_new();
    pango_attr_list_insert(attrs, pango_attr_size_new_absolute(12 * PANGO_SCALE));
    pango_attr_list_insert(attrs, pango_attr_weight_new(PANGO_WEIGHT_SEMIBOLD));
    pango_layout_set_attributes(clock, attrs);
    scene_color(cr, 0xfaf8ff, 1);
    cairo_move_to(cr, 145, 7);
    pango_cairo_show_layout(cr, clock);
    scene_color(cr, 0x9de4c7, 1);
    cairo_set_line_width(cr, 1.1);
    cairo_new_path(cr);
    cairo_arc(cr, 213, 14, 4.3, 0, 2 * G_PI);
    cairo_move_to(cr, 213, 11.5);
    cairo_line_to(cr, 213, 14);
    cairo_line_to(cr, 215, 15);
    cairo_stroke(cr);
}

static void border_theme_changed(GObject *window, GParamSpec *property, GtkWidget *art)
{
    (void)window;
    (void)property;
    gtk_widget_queue_draw(art);
}

static void select_border_scene(GtkGestureClick *click, int presses, double x, double y, GtkCheckButton *option)
{
    (void)click;
    (void)presses;
    (void)x;
    (void)y;
    gtk_widget_grab_focus(GTK_WIDGET(option));
    gtk_check_button_set_active(option, TRUE);
}

static void border_changed(GtkCheckButton *button, gpointer data)
{
    Field *field = data;
    GtkWidget *widget = GTK_WIDGET(button), *card = gtk_widget_get_parent(widget);
    if (gtk_check_button_get_active(button)) {
        style(card, "orbit-selected");
        set_field(field, widget == field->alternate ? "true" : "false");
    } else {
        gtk_widget_remove_css_class(card, "orbit-selected");
    }
}

static void add_border(Settings *ui, Field *field)
{
    OrbitSettingRow row = {0};
    if (!orbit_settings_row(ui->ctx, field->index, ui->vi, &row))
        return;
    const gboolean bordered = g_strcmp0(field->pending ? field->pending : row.value, "true") == 0;
    GtkWidget *card = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    style(card, "orbit-card");
    style(card, "orbit-compare");
    gtk_box_append(GTK_BOX(ui->page), card);
    GtkWidget *head = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_box_append(GTK_BOX(card), head);
    GtkWidget *title = wrapped(row.label, "orbit-section-title");
    gtk_widget_set_hexpand(title, TRUE);
    gtk_box_append(GTK_BOX(head), title);
    GtkWidget *legend = wrapped(tr(ui, "Illustration only", "Chỉ minh họa"), "orbit-choice-legend");
    style(legend, "dim-label");
    gtk_box_append(GTK_BOX(head), legend);
    GtkWidget *options = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_box_set_homogeneous(GTK_BOX(options), TRUE);
    gtk_box_append(GTK_BOX(card), options);
    gtk_accessible_update_relation(GTK_ACCESSIBLE(options), GTK_ACCESSIBLE_RELATION_LABELLED_BY, title, NULL, -1);
    for (int i = 0; i < 2; i++) {
        const char *name = i ? tr(ui, "With border", "Có viền") : tr(ui, "No border", "Không viền");
        GtkWidget *item = gtk_box_new(GTK_ORIENTATION_VERTICAL, 1);
        style(item, "orbit-choice");
        gtk_box_append(GTK_BOX(options), item);
        GtkWidget *art = gtk_drawing_area_new();
        field->scenes[i] = art;
        gtk_drawing_area_set_content_height(GTK_DRAWING_AREA(art), ui->narrow ? 78 : 119);
        gtk_accessible_update_state(GTK_ACCESSIBLE(art), GTK_ACCESSIBLE_STATE_HIDDEN, TRUE, -1);
        gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(art), border_scene, GINT_TO_POINTER(i), NULL);
        g_signal_connect_object(ui->window, "notify::css-classes", G_CALLBACK(border_theme_changed), art, 0);
        gtk_box_append(GTK_BOX(item), art);
        GtkWidget *choice = gtk_check_button_new();
        gtk_check_button_set_child(GTK_CHECK_BUTTON(choice), wrapped(name, NULL));
        gtk_box_append(GTK_BOX(item), choice);
        accessible_label(choice, name);
        describe(choice, row.label);
        if (i) {
            field->alternate = choice;
            gtk_check_button_set_group(GTK_CHECK_BUTTON(choice), GTK_CHECK_BUTTON(field->control));
        } else {
            field->control = choice;
        }
        gboolean enabled = writable(ui);
        gtk_widget_set_sensitive(choice, enabled);
        if (enabled) {
            GtkGesture *gesture = gtk_gesture_click_new();
            gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(gesture), GDK_BUTTON_PRIMARY);
            g_signal_connect_object(gesture, "released", G_CALLBACK(select_border_scene), choice, 0);
            gtk_widget_add_controller(art, GTK_EVENT_CONTROLLER(gesture));
            gtk_widget_set_cursor_from_name(art, "pointer");
        }
        if (i == bordered) {
            gtk_check_button_set_active(GTK_CHECK_BUTTON(choice), TRUE);
            style(item, "orbit-selected");
        }
    }
    field->error = wrapped(NULL, "error");
    gtk_box_append(GTK_BOX(card), field->error);
    g_signal_connect(field->control, "toggled", G_CALLBACK(border_changed), field);
    g_signal_connect(field->alternate, "toggled", G_CALLBACK(border_changed), field);
    field_error(field);
}

static void layout_field(Field *field)
{
    for (int i = 0; i < 2; i++)
        if (field->scenes[i])
            gtk_drawing_area_set_content_height(GTK_DRAWING_AREA(field->scenes[i]),
                                               field->ui->narrow ? 78 : 119);
    if (!field->layout)
        return;
    const gboolean stacked = field->ui->narrow && field->kind != 0;
    gtk_orientable_set_orientation(GTK_ORIENTABLE(field->layout),
                                   stacked ? GTK_ORIENTATION_VERTICAL : GTK_ORIENTATION_HORIZONTAL);
    gtk_widget_set_halign(field->control, stacked ? GTK_ALIGN_FILL : GTK_ALIGN_END);
}

static gboolean key_is(const Field *field, const char *key);

static void add_field(Settings *ui, Field *field, GtkWidget *card, gboolean compact)
{
    OrbitSettingRow row = {0};
    if (!orbit_settings_row(ui->ctx, field->index, ui->vi, &row))
        return;
    const char *value = field->pending ? field->pending : row.value ? row.value : "";
    field->kind = row.kind;
    field->min = row.min;
    field->max = row.max;
    field->layout = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
    style(field->layout, "orbit-row");
    if (compact)
        style(field->layout, "orbit-compact-row");
    GtkWidget *labels = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    gtk_widget_set_hexpand(labels, TRUE);
    gtk_box_append(GTK_BOX(field->layout), labels);
    const char *name = row.label;
    if (compact && key_is(field, "background-opacity"))
        name = tr(ui, "Background opacity", "Độ mờ nền");
    else if (compact && key_is(field, "corner-radius"))
        name = tr(ui, "Corner radius", "Độ bo góc");
    GtkWidget *label = wrapped(name, "orbit-row-title");
    gtk_box_append(GTK_BOX(labels), label);
    if (compact)
        gtk_widget_set_tooltip_text(field->layout, row.description);
    else
        gtk_box_append(GTK_BOX(labels), wrapped(row.description, "dim-label"));
    field->error = wrapped(NULL, "error");
    gtk_box_append(GTK_BOX(labels), field->error);

    if (row.kind == 0) {
        field->control = gtk_switch_new();
        gtk_switch_set_active(GTK_SWITCH(field->control), strcmp(value, "true") == 0);
        g_signal_connect(field->control, "notify::active", G_CALLBACK(switch_changed), field);
    } else if (row.kind == 2) {
        field->control = make_choice(field, &row, value);
    } else {
        field->control = gtk_entry_new();
        gtk_editable_set_width_chars(GTK_EDITABLE(field->control), compact ? (row.kind == 1 ? 4 : 8) :
                                     (row.kind == 1 ? 7 : 17));
        gtk_editable_set_max_width_chars(GTK_EDITABLE(field->control), compact ? (row.kind == 1 ? 5 : 9) :
                                         (row.kind == 1 ? 10 : 24));
        gtk_entry_set_activates_default(GTK_ENTRY(field->control), FALSE);
        if (row.kind == 1)
            gtk_entry_set_input_purpose(GTK_ENTRY(field->control), GTK_INPUT_PURPOSE_NUMBER);
        else if (compact)
            gtk_entry_set_placeholder_text(GTK_ENTRY(field->control), tr(ui, "Default", "Mặc định"));
        gtk_editable_set_text(GTK_EDITABLE(field->control), value);
        g_signal_connect(field->control, "changed", G_CALLBACK(entry_changed), field);
    }
    gtk_widget_set_valign(field->control, GTK_ALIGN_CENTER);
    gtk_widget_set_sensitive(field->control, writable(ui));
    gtk_label_set_mnemonic_widget(GTK_LABEL(label), field->control);
    accessible_label(field->control, name);
    describe(field->control, row.description);
    gtk_box_append(GTK_BOX(field->layout), field->control);
    layout_field(field);
    field_error(field);
    if (gtk_widget_get_first_child(card))
        gtk_box_append(GTK_BOX(card), gtk_separator_new(GTK_ORIENTATION_HORIZONTAL));
    gtk_box_append(GTK_BOX(card), field->layout);
}

static GtkAdjustment *scroll_adjustment(Settings *ui)
{
    return gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(ui->scroller));
}

static void update_navigation(Settings *ui)
{
    for (int i = 0; i < GROUP_COUNT; i++) {
        GtkWidget *buttons[] = {ui->nav[i], ui->menu_nav[i]};
        GtkWidget *checks[] = {ui->nav_check[i], ui->menu_check[i]};
        for (gsize j = 0; j < G_N_ELEMENTS(buttons); j++) {
            gboolean selected = !ui->searching && i == ui->group;
            if (checks[j])
                gtk_widget_set_opacity(checks[j], selected ? 1 : 0);
            if (selected)
                style(buttons[j], "orbit-selected");
            else
                gtk_widget_remove_css_class(buttons[j], "orbit-selected");
            gtk_accessible_update_state(GTK_ACCESSIBLE(buttons[j]), GTK_ACCESSIBLE_STATE_SELECTED,
                                        selected, -1);
        }
    }
    gboolean more_current = !ui->searching && ui->group >= TAB_COUNT;
    g_autofree char *more_name = more_current
        ? g_strdup_printf("%s / %s", tr(ui, "More", "Thêm"), group_name(ui, ui->group)) : NULL;
    gtk_label_set_text(GTK_LABEL(ui->more_label), more_name ? more_name : tr(ui, "More", "Thêm"));
    accessible_label(ui->more, more_name ? more_name : tr(ui, "More categories", "Thêm danh mục"));
    if (more_current)
        style(ui->more, "orbit-selected");
    else
        gtk_widget_remove_css_class(ui->more, "orbit-selected");
    gtk_menu_button_set_label(GTK_MENU_BUTTON(ui->categories),
        ui->searching ? tr(ui, "Categories", "Danh mục") : group_name(ui, ui->group));
    describe(ui->categories, tr(ui, "Choose a settings category", "Chọn danh mục cài đặt"));
}

static gboolean key_is(const Field *field, const char *key)
{
    if (!field->key)
        return FALSE;
    const char *actual = field->key;
    while (*actual && *key && (*actual == *key || (*actual == '_' && *key == '-'))) {
        actual++;
        key++;
    }
    return !*actual && !*key;
}

static GtkWidget *section_card(GtkWidget *parent, const char *heading)
{
    GtkWidget *section = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_widget_set_hexpand(section, TRUE);
    gtk_widget_set_valign(section, GTK_ALIGN_START);
    gtk_box_append(GTK_BOX(parent), section);
    gtk_box_append(GTK_BOX(section), wrapped(heading, "orbit-section-title"));
    GtkWidget *card = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    style(card, "orbit-card");
    gtk_box_append(GTK_BOX(section), card);
    return card;
}

/* Section starts follow catalog order; all controls still come from the catalog. */
static const char *catalog_heading(const Settings *ui, const Field *field)
{
    static const struct { const char *key, *en, *vi; } sections[] = {
        {"reserve-space", "Screen and position", "Màn hình và vị trí"},
        {"resume-page", "Navigation", "Điều hướng"},
        {"motion", "Motion and gestures", "Chuyển động và cử chỉ"},
        {"auto-open", "Expand and collapse", "Mở rộng và thu gọn"},
        {"page-transition", "Page and control effects", "Hiệu ứng trang và điều khiển"},
        {"media-alerts", "Playback and volume", "Phát nhạc và âm lượng"},
        {"artwork", "Cover art", "Ảnh bìa"},
        {"player-switcher", "Player controls", "Điều khiển trình phát"},
        {"app-notifications", "Delivery", "Nhận thông báo"},
        {"banner-seconds", "Banners and history", "Biểu ngữ và lịch sử"},
        {"app-dnd", "Quiet mode and app filters", "Không làm phiền và lọc ứng dụng"},
        {"power-alerts", "System alerts", "Cảnh báo hệ thống"},
        {"calendar", "Calendar and events", "Lịch và sự kiện"},
        {"holiday-vietnam", "Holidays", "Ngày lễ"},
        {"time-tools", "Timers", "Hẹn giờ"},
        {"file-shelf", "Shelf and shortcuts", "Khay tệp và lối tắt"},
        {"persist-shelf", "Storage", "Lưu trữ"},
        {"brightness-control", "Brightness and microphone", "Độ sáng và micrô"},
        {"quick-tools", "Quick controls", "Điều khiển nhanh"},
        {"system-metrics", "Performance readings", "Số liệu hiệu năng"},
        {"webcam", "Camera and capture", "Camera và ghi hình"},
        {"clipboard-history", "More tools", "Tiện ích khác"},
        {"hide-fullscreen", "Fullscreen and games", "Toàn màn hình và trò chơi"},
        {"auto-restart", "Recovery", "Khôi phục khi gặp lỗi"},
    };
    for (gsize i = 0; i < G_N_ELEMENTS(sections); i++)
        if (key_is(field, sections[i].key))
            return tr(ui, sections[i].en, sections[i].vi);
    return NULL;
}

static void other_expanded(GObject *widget, GParamSpec *property, gpointer data)
{
    (void)property;
    Settings *ui = data;
    ui->other_open = gtk_expander_get_expanded(GTK_EXPANDER(widget));
}

static void add_appearance(Settings *ui)
{
    for (int i = 0; i < ui->count; i++)
        if (ui->fields[i].group == 1 && key_is(&ui->fields[i], "notch-border"))
            add_border(ui, &ui->fields[i]);

    ui->appearance_columns = gtk_box_new(ui->narrow ? GTK_ORIENTATION_VERTICAL : GTK_ORIENTATION_HORIZONTAL, 12);
    gtk_box_set_homogeneous(GTK_BOX(ui->appearance_columns), !ui->narrow);
    gtk_box_append(GTK_BOX(ui->page), ui->appearance_columns);
    GtkWidget *colors = section_card(ui->appearance_columns, tr(ui, "Colors", "Màu sắc"));
    GtkWidget *shape = section_card(ui->appearance_columns, tr(ui, "Shape", "Hình dáng"));
    ui->appearance_extra = gtk_expander_new(NULL);
    style(ui->appearance_extra, "orbit-extra");
    gtk_expander_set_label_widget(GTK_EXPANDER(ui->appearance_extra),
                                  wrapped(tr(ui, "Other options", "Tùy chọn khác"), NULL));
    GtkWidget *extra = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_set_margin_top(extra, 6);
    style(extra, "orbit-card");
    gtk_expander_set_child(GTK_EXPANDER(ui->appearance_extra), extra);
    gtk_expander_set_expanded(GTK_EXPANDER(ui->appearance_extra), ui->other_open);
    g_signal_connect(ui->appearance_extra, "notify::expanded", G_CALLBACK(other_expanded), ui);
    gtk_box_append(GTK_BOX(ui->page), ui->appearance_extra);

    const char *const color_keys[] = {"background-color", "accent-color", "background-opacity"};
    const char *const shape_keys[] = {"corner-radius", "shadow"};
    for (gsize key = 0; key < G_N_ELEMENTS(color_keys); key++)
        for (int i = 0; i < ui->count; i++)
            if (ui->fields[i].group == 1 && key_is(&ui->fields[i], color_keys[key]))
                add_field(ui, &ui->fields[i], colors, TRUE);
    for (gsize key = 0; key < G_N_ELEMENTS(shape_keys); key++)
        for (int i = 0; i < ui->count; i++)
            if (ui->fields[i].group == 1 && key_is(&ui->fields[i], shape_keys[key]))
                add_field(ui, &ui->fields[i], shape, TRUE);
    for (int i = 0; i < ui->count; i++) {
        Field *field = &ui->fields[i];
        if (field->group == 1 && !field->control && !key_is(field, "notch-border"))
            add_field(ui, field, extra, FALSE);
    }
}

static void place_scene(Settings *ui)
{
    gtk_widget_set_visible(ui->scene_rail, ui->scene && !ui->narrow);
    gtk_widget_set_visible(ui->scene_inline, ui->scene && ui->narrow);
    if (!ui->scene)
        return;
    GtkWidget *parent = gtk_widget_get_parent(ui->scene);
    GtkWidget *target = ui->narrow ? ui->scene_inline : ui->scene_rail;
    if (parent == target)
        return;
    if (parent) {
        g_object_ref(ui->scene);
        gtk_box_remove(GTK_BOX(parent), ui->scene);
    }
    gtk_box_append(GTK_BOX(target), ui->scene);
    if (parent)
        g_object_unref(ui->scene);
}

static void clear_search(Settings *ui);
static void render_page(Settings *ui, gboolean from_top);

static void clear_search_clicked(GtkButton *button, gpointer data)
{
    (void)button;
    Settings *ui = data;
    clear_search(ui);
    render_page(ui, TRUE);
    gtk_widget_grab_focus(ui->search);
}

static void render_page(Settings *ui, gboolean from_top)
{
    ui->appearance_columns = ui->appearance_extra = NULL;
    GtkWidget *child;
    while ((child = gtk_widget_get_first_child(ui->page)) != NULL)
        gtk_box_remove(GTK_BOX(ui->page), child);
    for (int i = 0; i < ui->count; i++) {
        Field *field = &ui->fields[i];
        field->layout = field->control = field->alternate = field->error = NULL;
        field->scenes[0] = field->scenes[1] = NULL;
        g_clear_pointer(&field->choices, g_strfreev);
    }

    g_autofree char *query = normalized(gtk_editable_get_text(GTK_EDITABLE(ui->search)));
    g_strstrip(query);
    ui->searching = *query != '\0';
    if (ui->scene) {
        gtk_box_remove(GTK_BOX(gtk_widget_get_parent(ui->scene)), ui->scene);
        ui->scene = NULL;
    }
    if (!ui->searching && ui->group != 1)
        ui->scene = settings_preview_new(ui->window, ui->group, ui->vi);
    place_scene(ui);
    if (!ui->searching && ui->group == 1)
        style(ui->page, "orbit-bar-page");
    else
        gtk_widget_remove_css_class(ui->page, "orbit-bar-page");
    g_auto(GStrv) terms = g_strsplit(query, " ", -1);
    int found = 0;
    if (ui->searching)
        for (int i = 0; i < ui->count; i++)
            found += matches(&ui->fields[i], terms);

    GtkWidget *intro = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    style(intro, "orbit-intro");
    gtk_widget_set_hexpand(intro, TRUE);
    gtk_box_append(GTK_BOX(ui->page), intro);
    ui->heading = wrapped(ui->searching ? tr(ui, "Search results", "Kết quả tìm kiếm")
                                       : group_name(ui, ui->group), "orbit-title");
    gtk_widget_set_focusable(ui->heading, TRUE);
    gtk_box_append(GTK_BOX(intro), ui->heading);
    g_autofree char *result_count = ui->searching
        ? g_strdup_printf(tr(ui, found == 1 ? "%d setting found" : "%d settings found",
                                  "Tìm thấy %d tùy chọn"), found) : NULL;
    gtk_box_append(GTK_BOX(intro), wrapped(ui->searching ? result_count
        : tr(ui, groups[ui->group].en_detail, groups[ui->group].vi_detail), "dim-label"));

    if (ui->searching && found == 0) {
        GtkWidget *empty = wrapped(tr(ui, "No matches. Try a different word or a config key.",
                                         "Không tìm thấy tùy chọn phù hợp. Hãy thử từ khác hoặc tên khóa cấu hình."), NULL);
        margins(empty, 12, 12);
        gtk_box_append(GTK_BOX(ui->page), empty);
        GtkWidget *clear = gtk_button_new_with_label(tr(ui, "Clear search", "Xóa tìm kiếm"));
        gtk_widget_set_halign(clear, GTK_ALIGN_START);
        g_signal_connect(clear, "clicked", G_CALLBACK(clear_search_clicked), ui);
        gtk_box_append(GTK_BOX(ui->page), clear);
    }
    if (!ui->searching && ui->group == 1)
        add_appearance(ui);
    for (int group = 0; group < GROUP_COUNT; group++) {
        if (!ui->searching && group != ui->group)
            continue;
        if (!ui->searching && group == 1)
            continue;
        GtkWidget *card = NULL;
        for (int i = 0; i < ui->count; i++) {
            Field *field = &ui->fields[i];
            if (field->group != group || (ui->searching && !matches(field, terms)))
                continue;
            const char *heading = ui->searching ? NULL : catalog_heading(ui, field);
            if (heading || !card) {
                card = section_card(ui->page, heading ? heading : group_name(ui, group));
                style(card, "orbit-flat-card");
            }
            add_field(ui, field, card, FALSE);
        }
    }
    update_navigation(ui);
    update_state(ui);
    if (from_top)
        gtk_adjustment_set_value(scroll_adjustment(ui), 0);
}

static void clear_search(Settings *ui)
{
    ui->changing_search = TRUE;
    gtk_editable_set_text(GTK_EDITABLE(ui->search), "");
    ui->changing_search = FALSE;
}

static void search_changed(GtkSearchEntry *entry, gpointer data)
{
    (void)entry;
    Settings *ui = data;
    if (ui->changing_search)
        return;
    if (!ui->searching && !*gtk_editable_get_text(GTK_EDITABLE(ui->search)))
        return;
    if (!ui->searching)
        ui->positions[ui->group] = gtk_adjustment_get_value(scroll_adjustment(ui));
    render_page(ui, TRUE);
}

static void navigate(GtkButton *button, gpointer data)
{
    Settings *ui = data;
    const int group = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(button), "orbit-group"));
    gtk_menu_button_popdown(GTK_MENU_BUTTON(ui->categories));
    gtk_menu_button_popdown(GTK_MENU_BUTTON(ui->more));
    if (!ui->searching)
        ui->positions[ui->group] = gtk_adjustment_get_value(scroll_adjustment(ui));
    ui->group = group;
    clear_search(ui);
    render_page(ui, FALSE);
    gtk_adjustment_set_value(scroll_adjustment(ui), ui->positions[group]);
    if (ui->positions[group] == 0)
        gtk_widget_grab_focus(ui->heading);
}

static void refresh_language(Settings *ui)
{
    const char *title = tr(ui, "Orbit Settings", "Cài đặt Orbit");
    const char *language = tr(ui, "Window language", "Ngôn ngữ cửa sổ");
    settings_theme_translate(ui->window, ui->vi);
    gtk_window_set_title(ui->window, title);
    gtk_label_set_text(GTK_LABEL(ui->language_title), language);
    gtk_menu_button_set_label(GTK_MENU_BUTTON(ui->language_menu),
                             ui->narrow ? tr(ui, "EN", "VI") : tr(ui, "English", "Tiếng Việt"));
    accessible_label(ui->language_menu, language);
    gtk_widget_set_tooltip_text(ui->language_menu, language);
    gtk_check_button_set_label(GTK_CHECK_BUTTON(ui->languages[AUTO_LANG]), tr(ui, "System default", "Theo hệ thống"));
    gtk_search_entry_set_placeholder_text(GTK_SEARCH_ENTRY(ui->search),
        tr(ui, "Search settings", "Tìm trong cài đặt"));
    accessible_label(ui->search, tr(ui, "Search settings", "Tìm trong cài đặt"));
    accessible_label(ui->actions, tr(ui, "Actions", "Thao tác"));
    gtk_widget_set_tooltip_text(ui->actions, tr(ui, "Actions", "Thao tác"));
    gtk_button_set_label(GTK_BUTTON(ui->save), ui->narrow ? tr(ui, "Save", "Lưu")
                                                          : tr(ui, "Save changes", "Lưu thay đổi"));
    accessible_label(ui->save, tr(ui, "Save changes", "Lưu thay đổi"));
    gtk_button_set_label(GTK_BUTTON(ui->reset_group), tr(ui, "Reset this category…", "Đặt lại danh mục này…"));
    gtk_button_set_label(GTK_BUTTON(ui->reset_all), tr(ui, "Reset all settings…", "Đặt lại toàn bộ…"));
    gtk_button_set_label(GTK_BUTTON(ui->discard), tr(ui, "Discard changes…", "Bỏ thay đổi…"));
    gtk_button_set_label(GTK_BUTTON(ui->reload), tr(ui, "Reload file", "Tải lại tệp"));
    gtk_button_set_label(GTK_BUTTON(ui->banner_reload), tr(ui, "Reload file", "Tải lại tệp"));
    for (int i = 0; i < GROUP_COUNT; i++) {
        GtkWidget *buttons[] = {ui->nav[i], ui->menu_nav[i]};
        for (gsize j = 0; j < G_N_ELEMENTS(buttons); j++) {
            GtkWidget *label = g_object_get_data(G_OBJECT(buttons[j]), "orbit-label");
            gtk_label_set_text(GTK_LABEL(label), group_name(ui, i));
        }
    }
    render_page(ui, FALSE);
}

static void language_changed(GtkCheckButton *button, gpointer data)
{
    Settings *ui = data;
    if (!gtk_check_button_get_active(button))
        return;
    ui->language = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(button), "orbit-language"));
    ui->vi = ui->language == VI_LANG || (ui->language == AUTO_LANG && ui->system_vi);
    gtk_menu_button_popdown(GTK_MENU_BUTTON(ui->language_menu));
    refresh_language(ui);
}

static void focus_field(Settings *ui, Field *field)
{
    if (!field->control) {
        ui->group = field->group;
        clear_search(ui);
        render_page(ui, TRUE);
    }
    if (field->control) {
        if (ui->appearance_extra && gtk_widget_is_ancestor(field->control, ui->appearance_extra))
            gtk_expander_set_expanded(GTK_EXPANDER(ui->appearance_extra), TRUE);
        GtkWidget *focus = field->alternate && gtk_check_button_get_active(GTK_CHECK_BUTTON(field->alternate))
            ? field->alternate : field->control;
        gtk_widget_grab_focus(focus);
    }
}

static Field *error_field(Settings *ui)
{
    const char *message = ui->details[0];
    if (!message)
        return NULL;
    for (int i = 0; i < ui->count; i++) {
        Field *field = &ui->fields[i];
        if (!field->key || !*field->key)
            continue;
        g_autofree char *dash = g_strdup(field->key);
        g_autofree char *underscore = g_strdup(field->key);
        g_strdelimit(dash, "_", '-');
        g_strdelimit(underscore, "-", '_');
        if (strstr(message, dash) || strstr(message, underscore))
            return field;
    }
    return NULL;
}

static gboolean save_draft(Settings *ui)
{
    if (!writable(ui))
        return FALSE;
    for (int i = 0; i < ui->count; i++) {
        Field *field = &ui->fields[i];
        if (field->pending) {
            focus_field(ui, field);
            if (field->error)
                announce(field->error, gtk_label_get_text(GTK_LABEL(field->error)), TRUE);
            return FALSE;
        }
    }
    if (!orbit_settings_dirty(ui->ctx))
        return TRUE;
    const gboolean reloadable = orbit_settings_only_reloadable(ui->ctx);
    if (!orbit_settings_action(ui->ctx, SETTINGS_SAVE, 0, NULL)) {
        notice(ui, SAVE_ERROR, TRUE);
        update_state(ui);
        Field *field = is_conflict(ui) ? NULL : error_field(ui);
        if (field)
            focus_field(ui, field);
        else if (is_conflict(ui))
            gtk_widget_grab_focus(ui->banner_reload);
        announce(ui->banner_title, gtk_label_get_text(GTK_LABEL(ui->banner_title)), TRUE);
        return FALSE;
    }
    notice(ui, reloadable ? SAVED_RELOADABLE : SAVED, FALSE);
    render_page(ui, FALSE);
    announce(ui->status, gtk_label_get_text(GTK_LABEL(ui->status)), FALSE);
    return TRUE;
}

static void save_clicked(GtkButton *button, gpointer data)
{
    (void)button;
    save_draft(data);
}

static void run_action(Settings *ui, int action)
{
    if (!orbit_settings_action(ui->ctx, action, ui->group, NULL)) {
        notice(ui, action == SETTINGS_RELOAD ? RELOAD_ERROR : EDIT_ERROR, TRUE);
        update_state(ui);
        announce(ui->banner_title, gtk_label_get_text(GTK_LABEL(ui->banner_title)), TRUE);
        return;
    }
    for (int i = 0; i < ui->count; i++)
        if (action != SETTINGS_RESET_GROUP || ui->fields[i].group == ui->group)
            forget_pending(&ui->fields[i]);
    if (!writable(ui))
        notice(ui, READ_ERROR, TRUE);
    else
        notice(ui, action == SETTINGS_RELOAD ? RELOADED : NO_NOTICE, FALSE);
    render_page(ui, FALSE);
    announce(ui->status, gtk_label_get_text(GTK_LABEL(ui->status)), FALSE);
}

static void confirmed(GObject *object, GAsyncResult *result, gpointer data)
{
    Settings *ui = data;
    int selection = gtk_alert_dialog_choose_finish(GTK_ALERT_DIALOG(object), result, NULL);
    ui->confirming = FALSE;
    if (!ui->window || selection < 1)
        return;
    switch (ui->confirm) {
    case CONFIRM_GROUP:   run_action(ui, SETTINGS_RESET_GROUP); break;
    case CONFIRM_ALL:     run_action(ui, SETTINGS_RESET_ALL);   break;
    case CONFIRM_DISCARD: run_action(ui, SETTINGS_DISCARD);     break;
    case CONFIRM_RELOAD:  run_action(ui, SETTINGS_RELOAD);      break;
    case CONFIRM_CLOSE:
        if (selection == 1 || save_draft(ui))
            gtk_window_destroy(ui->window);
        break;
    }
}

static void confirm(Settings *ui, int operation)
{
    if (ui->confirming)
        return;
    const char *question, *detail, *accept, *extra = NULL;
    switch (operation) {
    case CONFIRM_GROUP:
        question = tr(ui, "Reset this category?", "Đặt lại danh mục này?");
        detail = tr(ui, "The settings in this category will use their defaults. The file won’t change until you save.",
                        "Các tùy chọn trong danh mục này sẽ về mặc định. Tệp chỉ thay đổi khi bạn lưu.");
        accept = tr(ui, "Reset category", "Đặt lại danh mục");
        break;
    case CONFIRM_ALL:
        question = tr(ui, "Reset all settings?", "Đặt lại mọi cài đặt?");
        detail = tr(ui, "All categories will use their defaults. The file won’t change until you save.",
                        "Tất cả danh mục sẽ về mặc định. Tệp chỉ thay đổi khi bạn lưu.");
        accept = tr(ui, "Reset all", "Đặt lại toàn bộ");
        break;
    case CONFIRM_DISCARD:
        question = tr(ui, "Discard unsaved changes?", "Bỏ thay đổi chưa lưu?");
        detail = tr(ui, "The draft will return to your last saved settings.",
                        "Bản nháp sẽ trở về cài đặt đã lưu gần nhất.");
        accept = tr(ui, "Discard", "Bỏ thay đổi");
        break;
    case CONFIRM_RELOAD:
        question = tr(ui, "Reload the settings file?", "Tải lại tệp cấu hình?");
        detail = tr(ui, "Reloading a valid file replaces your unsaved draft with the settings on disk.",
                        "Nếu tệp hợp lệ, bản nháp chưa lưu sẽ được thay bằng cài đặt trong tệp.");
        accept = tr(ui, "Reload file", "Tải lại tệp");
        break;
    default:
        question = tr(ui, "Save changes before closing?", "Lưu thay đổi trước khi đóng?");
        detail = tr(ui, "You have settings that haven’t been saved.",
                        "Có tùy chọn bạn chưa lưu.");
        accept = tr(ui, "Discard", "Bỏ thay đổi");
        extra = tr(ui, "Save", "Lưu");
        break;
    }
    const char *buttons[] = {tr(ui, operation == CONFIRM_CLOSE ? "Keep editing" : "Cancel",
                                   operation == CONFIRM_CLOSE ? "Tiếp tục chỉnh" : "Hủy"),
                             accept, extra, NULL};
    g_autoptr(GtkAlertDialog) dialog = gtk_alert_dialog_new("%s", question);
    gtk_alert_dialog_set_detail(dialog, detail);
    gtk_alert_dialog_set_modal(dialog, TRUE);
    gtk_alert_dialog_set_buttons(dialog, buttons);
    gtk_alert_dialog_set_cancel_button(dialog, 0);
    gtk_alert_dialog_set_default_button(dialog, 0);
    ui->confirm = operation;
    ui->confirming = TRUE;
    gtk_alert_dialog_choose(dialog, ui->window, NULL, confirmed, ui);
}

static void action_clicked(GtkButton *button, gpointer data)
{
    Settings *ui = data;
    int operation = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(button), "orbit-action"));
    gtk_menu_button_popdown(GTK_MENU_BUTTON(ui->actions));
    if (operation == CONFIRM_RELOAD && !dirty(ui))
        run_action(ui, SETTINGS_RELOAD);
    else
        confirm(ui, operation);
}

static gboolean close_requested(GtkWindow *window, gpointer data)
{
    (void)window;
    Settings *ui = data;
    if (!dirty(ui))
        return FALSE;
    confirm(ui, CONFIRM_CLOSE);
    return TRUE;
}

static GtkWidget *nav_button(Settings *ui, int group, GtkWidget **check)
{
    GtkWidget *button = gtk_button_new();
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    GtkWidget *label = wrapped(NULL, NULL);
    gtk_box_append(GTK_BOX(box), gtk_image_new_from_icon_name(groups[group].icon));
    gtk_box_append(GTK_BOX(box), label);
    if (check) {
        gtk_widget_set_hexpand(label, TRUE);
        *check = gtk_image_new_from_icon_name("object-select-symbolic");
        gtk_widget_set_opacity(*check, 0);
        gtk_box_append(GTK_BOX(box), *check);
    }
    gtk_button_set_child(GTK_BUTTON(button), box);
    style(button, "flat");
    style(button, "orbit-nav");
    g_object_set_data(G_OBJECT(button), "orbit-label", label);
    g_object_set_data(G_OBJECT(button), "orbit-group", GINT_TO_POINTER(group));
    g_signal_connect(button, "clicked", G_CALLBACK(navigate), ui);
    return button;
}

static void draw_brand(GtkDrawingArea *area, cairo_t *cr, int width, int height, gpointer data)
{
    (void)data;
    GdkRGBA ink;
    gtk_widget_get_color(GTK_WIDGET(area), &ink);
    cairo_save(cr);
    gdk_cairo_set_source_rgba(cr, &ink);
    cairo_translate(cr, width / 2.0, height / 2.0);
    cairo_set_line_width(cr, 1.15);
    cairo_arc(cr, 0, 0, 4.6, 0, 2 * G_PI);
    cairo_stroke(cr);
    cairo_rotate(cr, -.57);
    cairo_scale(cr, 1, .37);
    cairo_arc(cr, 0, 0, 8.4, 0, 2 * G_PI);
    cairo_restore(cr);
    gdk_cairo_set_source_rgba(cr, &ink);
    cairo_set_line_width(cr, 1.15);
    cairo_stroke(cr);
}

static void layout_for_width(Settings *ui, int width)
{
    int tabs_min = 0;
    gtk_widget_measure(ui->tab_row, GTK_ORIENTATION_HORIZONTAL, -1, &tabs_min, NULL, NULL, NULL);
    gboolean narrow = width < MAX(NARROW_WIDTH, tabs_min + 34);
    if (narrow == ui->narrow)
        return;
    ui->narrow = narrow;
    gtk_widget_set_visible(ui->tabs, !narrow);
    gtk_widget_set_visible(ui->title, !narrow);
    gtk_widget_set_visible(ui->compact_toolbar, narrow);
    if (narrow)
        style(GTK_WIDGET(ui->window), "orbit-narrow");
    else
        gtk_widget_remove_css_class(GTK_WIDGET(ui->window), "orbit-narrow");
    gtk_box_set_spacing(GTK_BOX(ui->stage), narrow ? 0 : 18);
    place_scene(ui);
    gtk_button_set_label(GTK_BUTTON(ui->save), narrow ? tr(ui, "Save", "Lưu")
                                                      : tr(ui, "Save changes", "Lưu thay đổi"));
    gtk_menu_button_set_label(GTK_MENU_BUTTON(ui->language_menu),
                             narrow ? tr(ui, "EN", "VI") : tr(ui, "English", "Tiếng Việt"));
    GtkWidget *container = narrow ? ui->compact_toolbar : ui->header_start;
    GtkWidget *old = gtk_widget_get_parent(ui->search);
    if (old != container) {
        gboolean focused = gtk_widget_has_focus(ui->search) ||
            (gtk_window_get_focus(ui->window) &&
             gtk_widget_is_ancestor(gtk_window_get_focus(ui->window), ui->search));
        g_object_ref(ui->search);
        gtk_box_remove(GTK_BOX(old), ui->search);
        gtk_box_append(GTK_BOX(container), ui->search);
        g_object_unref(ui->search);
        if (focused)
            gtk_widget_grab_focus(ui->search);
    }
    margins(ui->page, narrow ? 13 : 24, narrow ? 13 : 20);
    if (ui->appearance_columns) {
        gtk_box_set_homogeneous(GTK_BOX(ui->appearance_columns), !narrow);
        gtk_orientable_set_orientation(GTK_ORIENTABLE(ui->appearance_columns),
                                       narrow ? GTK_ORIENTATION_VERTICAL : GTK_ORIENTATION_HORIZONTAL);
    }
    for (int i = 0; i < ui->count; i++)
        layout_field(&ui->fields[i]);
}

static void surface_size(GdkSurface *surface, int width, int height, gpointer data)
{
    (void)surface;
    Settings *ui = data;
    gtk_scrolled_window_set_max_content_height(GTK_SCROLLED_WINDOW(ui->action_scroll),
                                               CLAMP(height - 105, 100, 410));
    gtk_scrolled_window_set_max_content_height(GTK_SCROLLED_WINDOW(ui->category_scroll),
                                               CLAMP(height - 125, 110, 375));
    gtk_scrolled_window_set_max_content_height(GTK_SCROLLED_WINDOW(ui->more_scroll),
                                               CLAMP(height - 145, 96, 280));
    if (width >= NARROW_WIDTH)
        gtk_widget_set_size_request(ui->scene_rail, CLAMP(width * 48 / 100, 305, 480), -1);
    layout_for_width(ui, width);
}

static void window_realize(GtkWidget *widget, gpointer data)
{
    GdkSurface *surface = gtk_native_get_surface(GTK_NATIVE(widget));
    g_signal_connect(surface, "layout", G_CALLBACK(surface_size), data);
}

static void load_catalog(Settings *ui)
{
    ui->count = orbit_settings_count(ui->ctx);
    ui->fields = g_new0(Field, ui->count);
    for (int i = 0; i < ui->count; i++) {
        Field *field = &ui->fields[i];
        field->ui = ui;
        field->index = i;
        field->group = -1;
        OrbitSettingRow en = {0}, vi = {0};
        if (!orbit_settings_row(ui->ctx, i, 0, &en) || en.group < 0 || en.group >= GROUP_COUNT)
            continue;
        field->group = en.group;
        field->key = g_strdup(en.key);
        g_autofree char *english = g_strdup_printf("%s %s %s", en.label, en.description,
                                                   en.choices ? en.choices : "");
        orbit_settings_row(ui->ctx, i, 1, &vi);
        g_autofree char *combined = g_strdup_printf("%s %s %s %s %s %s", field->key, english,
            vi.label ? vi.label : "", vi.description ? vi.description : "",
            groups[field->group].en, groups[field->group].vi);
        field->haystack = normalized(combined);
    }
}

static void activate(GtkApplication *app, gpointer data)
{
    Settings *ui = data;
    if (ui->window) {
        gtk_window_present(ui->window);
        return;
    }
    load_catalog(ui);
    ui->window = GTK_WINDOW(gtk_application_window_new(app));
    settings_font_init(ui->window);
    g_object_add_weak_pointer(G_OBJECT(ui->window), (gpointer *)&ui->window);
    style(GTK_WIDGET(ui->window), "orbit-window");
    gtk_window_set_default_size(ui->window, 1000, 690);
    gtk_widget_set_size_request(GTK_WIDGET(ui->window), 290, 260);
    g_signal_connect(ui->window, "close-request", G_CALLBACK(close_requested), ui);
    g_signal_connect(ui->window, "realize", G_CALLBACK(window_realize), ui);

    ui->css = gtk_css_provider_new();
    g_autoptr(GString) stylesheet = g_string_new(NULL);
    for (const char *const *rule = css_rules; *rule; rule++)
        g_string_append(stylesheet, *rule);
    gtk_css_provider_load_from_string(ui->css, stylesheet->str);
    ui->display = g_object_ref(gtk_widget_get_display(GTK_WIDGET(ui->window)));
    gtk_style_context_add_provider_for_display(ui->display, GTK_STYLE_PROVIDER(ui->css),
                                               GTK_STYLE_PROVIDER_PRIORITY_USER + 1);

    ui->header = gtk_header_bar_new();
    gtk_header_bar_set_show_title_buttons(GTK_HEADER_BAR(ui->header), TRUE);
    /* Do not inherit the desktop's decoration button list for this window. */
    gtk_header_bar_set_decoration_layout(GTK_HEADER_BAR(ui->header), ":close");
    GtkWidget *empty_title = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    /* An invisible center slot lets GtkHeaderBar use the space between unequal sides. */
    gtk_widget_set_visible(empty_title, FALSE);
    gtk_header_bar_set_title_widget(GTK_HEADER_BAR(ui->header), empty_title);
    ui->header_start = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
    gtk_header_bar_pack_start(GTK_HEADER_BAR(ui->header), ui->header_start);
    ui->title = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 7);
    GtkWidget *brand_icon = gtk_drawing_area_new();
    gtk_drawing_area_set_content_width(GTK_DRAWING_AREA(brand_icon), 25);
    gtk_drawing_area_set_content_height(GTK_DRAWING_AREA(brand_icon), 25);
    gtk_widget_set_valign(brand_icon, GTK_ALIGN_CENTER);
    gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(brand_icon), draw_brand, NULL, NULL);
    gtk_accessible_update_state(GTK_ACCESSIBLE(brand_icon), GTK_ACCESSIBLE_STATE_HIDDEN, TRUE, -1);
    style(brand_icon, "orbit-brand-icon");
    gtk_box_append(GTK_BOX(ui->title), brand_icon);
    GtkWidget *brand = gtk_label_new("Orbit");
    style(brand, "orbit-brand");
    gtk_box_append(GTK_BOX(ui->title), brand);
    gtk_box_append(GTK_BOX(ui->header_start), ui->title);
    gtk_window_set_titlebar(ui->window, ui->header);
    GtkWidget *language_box;
    ui->language_menu = make_menu(&language_box, NULL);
    ui->language_title = wrapped(NULL, "orbit-row-title");
    margins(ui->language_title, 8, 6);
    gtk_box_append(GTK_BOX(language_box), ui->language_title);
    for (int i = 0; i < 3; i++) {
        ui->languages[i] = gtk_check_button_new_with_label(i == VI_LANG ? "Tiếng Việt" : i == EN_LANG ? "English" : "");
        if (i)
            gtk_check_button_set_group(GTK_CHECK_BUTTON(ui->languages[i]), GTK_CHECK_BUTTON(ui->languages[0]));
        margins(ui->languages[i], 5, 3);
        gtk_box_append(GTK_BOX(language_box), ui->languages[i]);
        g_object_set_data(G_OBJECT(ui->languages[i]), "orbit-language", GINT_TO_POINTER(i));
    }
    gtk_check_button_set_active(GTK_CHECK_BUTTON(ui->languages[ui->language]), TRUE);
    for (int i = 0; i < 3; i++)
        g_signal_connect(ui->languages[i], "toggled", G_CALLBACK(language_changed), ui);

    GtkWidget *root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_window_set_child(ui->window, root);
    ui->tabs = gtk_scrolled_window_new();
    /* The wide navigation must not set a minimum that prevents switching to compact. */
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(ui->tabs), GTK_POLICY_EXTERNAL, GTK_POLICY_NEVER);
    gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(ui->tabs), TRUE);
    gtk_box_append(GTK_BOX(root), ui->tabs);
    GtkWidget *tabs_inner = gtk_center_box_new();
    style(tabs_inner, "orbit-tabs");
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(ui->tabs), tabs_inner);
    ui->tab_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_center_box_set_center_widget(GTK_CENTER_BOX(tabs_inner), ui->tab_row);
    ui->compact_toolbar = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    style(ui->compact_toolbar, "orbit-compact-toolbar");
    gtk_box_append(GTK_BOX(root), ui->compact_toolbar);
    ui->categories = make_menu(&ui->category_menu, &ui->category_scroll);
    gtk_widget_set_size_request(ui->category_menu, 230, -1);
    gtk_widget_set_halign(ui->categories, GTK_ALIGN_START);
    gtk_box_append(GTK_BOX(ui->compact_toolbar), ui->categories);
    ui->stage = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 18);
    gtk_widget_set_vexpand(ui->stage, TRUE);
    gtk_box_append(GTK_BOX(root), ui->stage);
    ui->scene_rail = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    style(ui->scene_rail, "orbit-scene-rail");
    gtk_widget_set_size_request(ui->scene_rail, 380, -1);
    gtk_box_append(GTK_BOX(ui->stage), ui->scene_rail);
    GtkWidget *content = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_set_hexpand(content, TRUE);
    gtk_box_append(GTK_BOX(ui->stage), content);
    GtkWidget *more_box;
    ui->more = make_menu(&more_box, &ui->more_scroll);
    gtk_widget_set_size_request(more_box, 230, -1);
    GtkWidget *more_face = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 7);
    gtk_box_append(GTK_BOX(more_face), gtk_image_new_from_icon_name("view-list-symbolic"));
    ui->more_label = gtk_label_new(NULL);
    gtk_label_set_ellipsize(GTK_LABEL(ui->more_label), PANGO_ELLIPSIZE_END);
    gtk_label_set_max_width_chars(GTK_LABEL(ui->more_label), 23);
    gtk_box_append(GTK_BOX(more_face), ui->more_label);
    gtk_box_append(GTK_BOX(more_face), gtk_image_new_from_icon_name("pan-down-symbolic"));
    gtk_menu_button_set_child(GTK_MENU_BUTTON(ui->more), more_face);
    style(ui->more, "orbit-more");
    for (int i = 0; i < GROUP_COUNT; i++) {
        ui->nav[i] = nav_button(ui, i, i < TAB_COUNT ? NULL : &ui->nav_check[i]);
        ui->menu_nav[i] = nav_button(ui, i, &ui->menu_check[i]);
        gtk_box_append(GTK_BOX(i < TAB_COUNT ? ui->tab_row : more_box), ui->nav[i]);
        gtk_box_append(GTK_BOX(ui->category_menu), ui->menu_nav[i]);
    }
    gtk_box_append(GTK_BOX(ui->tab_row), ui->more);
    ui->search = gtk_search_entry_new();
    gtk_editable_set_width_chars(GTK_EDITABLE(ui->search), 0);
    gtk_editable_set_max_width_chars(GTK_EDITABLE(ui->search), 26);
    gtk_search_entry_set_search_delay(GTK_SEARCH_ENTRY(ui->search), 120);
    gtk_box_append(GTK_BOX(ui->header_start), ui->search);
    g_signal_connect(ui->search, "search-changed", G_CALLBACK(search_changed), ui);

    ui->scroller = gtk_scrolled_window_new();
    /* Let the current allocation drive wrapping and responsive layout, not a wide page's requisition. */
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(ui->scroller), GTK_POLICY_EXTERNAL, GTK_POLICY_AUTOMATIC);
    gtk_widget_set_vexpand(ui->scroller, TRUE);
    gtk_box_append(GTK_BOX(content), ui->scroller);
    GtkWidget *sheet = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    style(sheet, "orbit-sheet");
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(ui->scroller), sheet);
    ui->banner = gtk_box_new(GTK_ORIENTATION_VERTICAL, 7);
    style(ui->banner, "orbit-banner");
    margins(ui->banner, 12, 4);
    gtk_box_append(GTK_BOX(sheet), ui->banner);
    GtkWidget *banner_header = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_box_append(GTK_BOX(banner_header), gtk_image_new_from_icon_name("dialog-warning-symbolic"));
    ui->banner_title = wrapped(NULL, "orbit-row-title");
    gtk_box_append(GTK_BOX(banner_header), ui->banner_title);
    gtk_box_append(GTK_BOX(ui->banner), banner_header);
    ui->banner_text = wrapped(NULL, NULL);
    gtk_label_set_selectable(GTK_LABEL(ui->banner_text), TRUE);
    gtk_box_append(GTK_BOX(ui->banner), ui->banner_text);
    ui->banner_reload = gtk_button_new();
    gtk_widget_set_halign(ui->banner_reload, GTK_ALIGN_START);
    gtk_box_append(GTK_BOX(ui->banner), ui->banner_reload);
    ui->page = gtk_box_new(GTK_ORIENTATION_VERTICAL, 14);
    style(ui->page, "orbit-page");
    ui->scene_inline = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    style(ui->scene_inline, "orbit-scene-inline");
    gtk_box_append(GTK_BOX(sheet), ui->scene_inline);
    gtk_box_append(GTK_BOX(sheet), ui->page);

    ui->footer = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    style(ui->footer, "orbit-status");
    gtk_box_append(GTK_BOX(content), ui->footer);
    ui->status_icon = gtk_image_new();
    ui->status = wrapped(NULL, "dim-label");
    gtk_box_append(GTK_BOX(ui->footer), ui->status_icon);
    gtk_box_append(GTK_BOX(ui->footer), ui->status);
    ui->actions = make_menu(&ui->action_menu, &ui->action_scroll);
    gtk_menu_button_set_child(GTK_MENU_BUTTON(ui->actions), gtk_label_new("⋯"));
    style(ui->actions, "orbit-actions");
    ui->save = gtk_button_new();
    style(ui->save, "orbit-save");
    style(ui->save, "suggested-action");
    gtk_header_bar_pack_end(GTK_HEADER_BAR(ui->header), ui->save);
    gtk_header_bar_pack_end(GTK_HEADER_BAR(ui->header), ui->actions);
    gtk_header_bar_pack_end(GTK_HEADER_BAR(ui->header), ui->language_menu);
    g_signal_connect(ui->save, "clicked", G_CALLBACK(save_clicked), ui);

    settings_theme_init(ui->window, GTK_BOX(ui->action_menu));
    gtk_box_append(GTK_BOX(ui->action_menu), gtk_separator_new(GTK_ORIENTATION_HORIZONTAL));
    ui->reset_group = menu_action(ui->action_menu, G_CALLBACK(action_clicked), ui);
    ui->reset_all = menu_action(ui->action_menu, G_CALLBACK(action_clicked), ui);
    gtk_box_append(GTK_BOX(ui->action_menu), gtk_separator_new(GTK_ORIENTATION_HORIZONTAL));
    ui->discard = menu_action(ui->action_menu, G_CALLBACK(action_clicked), ui);
    ui->reload = menu_action(ui->action_menu, G_CALLBACK(action_clicked), ui);
    g_object_set_data(G_OBJECT(ui->reset_group), "orbit-action", GINT_TO_POINTER(CONFIRM_GROUP));
    g_object_set_data(G_OBJECT(ui->reset_all), "orbit-action", GINT_TO_POINTER(CONFIRM_ALL));
    g_object_set_data(G_OBJECT(ui->discard), "orbit-action", GINT_TO_POINTER(CONFIRM_DISCARD));
    g_object_set_data(G_OBJECT(ui->reload), "orbit-action", GINT_TO_POINTER(CONFIRM_RELOAD));
    g_object_set_data(G_OBJECT(ui->banner_reload), "orbit-action", GINT_TO_POINTER(CONFIRM_RELOAD));
    g_signal_connect(ui->banner_reload, "clicked", G_CALLBACK(action_clicked), ui);
    /* Map with small minimums; expand after the compositor reports the actual width. */
    layout_for_width(ui, 0);
    if (!writable(ui))
        notice(ui, READ_ERROR, TRUE);
    refresh_language(ui);
    gtk_window_present(ui->window);
    gtk_widget_grab_focus(ui->heading);
}

int orbit_settings_run(void *ctx)
{
    Settings ui = { .ctx = ctx };
    const char *const *languages = g_get_language_names();
    ui.system_vi = languages[0] && (strcmp(languages[0], "vi") == 0 ||
        g_str_has_prefix(languages[0], "vi_") || g_str_has_prefix(languages[0], "vi."));
    ui.vi = ui.system_vi;
    GtkApplication *app = gtk_application_new("org.nchh06.Orbit.Settings", G_APPLICATION_DEFAULT_FLAGS);
    g_signal_connect(app, "activate", G_CALLBACK(activate), &ui);
    int status = g_application_run(G_APPLICATION(app), 0, NULL);
    g_object_unref(app);
    if (ui.css)
        gtk_style_context_remove_provider_for_display(ui.display, GTK_STYLE_PROVIDER(ui.css));
    g_clear_object(&ui.css);
    g_clear_object(&ui.display);
    for (int i = 0; i < ui.count; i++) {
        Field *field = &ui.fields[i];
        forget_pending(field);
        g_strfreev(field->choices);
        g_free(field->key);
        g_free(field->haystack);
    }
    g_free(ui.fields);
    g_free(ui.details[0]);
    g_free(ui.details[1]);
    return status;
}
