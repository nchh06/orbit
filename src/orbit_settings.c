#include "orbit_settings.h"
#include "settings_font.h"
#include "settings_theme.h"

#include <errno.h>
#include <gtk/gtk.h>
#include <string.h>

enum { GROUP_COUNT = 9, THEME_GROUP = GROUP_COUNT, NAV_COUNT, NARROW_WIDTH = 760 };
enum { AUTO_LANG, VI_LANG, EN_LANG };
enum { NO_NOTICE, SAVED, SAVED_RELOADABLE, RELOADED, READ_ERROR, SAVE_ERROR, RELOAD_ERROR, EDIT_ERROR };
enum { CONFIRM_GROUP, CONFIRM_ALL, CONFIRM_DISCARD, CONFIRM_RELOAD, CONFIRM_CLOSE };

typedef struct Settings Settings;

typedef struct {
    Settings *ui;
    int index, group, min, max, kind;
    char *key, *haystack, *pending, *rejected[2];
    GtkWidget *layout, *control, *error;
    gboolean full_width;
    char **choices;
} Field;

struct Settings {
    void *ctx;
    int count, group, language, notice, confirm, problem;
    gboolean vi, system_vi, narrow, searching, confirming, changing_search, initial_layout;
    Field *fields;
    char *details[2];
    GtkWindow *window;
    GtkWidget *sidebar, *search_slot, *narrow_search, *categories, *category_menu, *search, *scroller, *page, *heading;
    GtkWidget *action_scroll, *category_scroll, *footer_actions, *theme_page;
    GtkWidget *nav[NAV_COUNT], *menu_nav[NAV_COUNT], *menu_check[NAV_COUNT];
    GtkWidget *language_menu, *language_title, *languages[3], *actions, *action_menu;
    GtkWidget *close, *footer, *status_icon, *status, *save, *reset_group, *reset_all, *discard, *reload;
    GtkWidget *banner, *banner_title, *banner_text, *banner_reload;
    double positions[NAV_COUNT];
};

static const struct {
    const char *en, *vi, *icon;
} groups[GROUP_COUNT] = {
    { "General", "Chung", "preferences-system-symbolic" },
    { "Bar appearance", "Giao diện thanh", "video-display-symbolic" },
    { "Motion", "Chuyển động", "input-touchpad-symbolic" },
    { "Media", "Nhạc", "audio-x-generic-symbolic" },
    { "Notifications", "Thông báo", "preferences-system-notifications-symbolic" },
    { "Calendar", "Lịch", "x-office-calendar-symbolic" },
    { "Shelf", "Khay tệp", "folder-symbolic" },
    { "Quick Tools", "Tiện ích nhanh", "applications-utilities-symbolic" },
    { "Advanced", "Nâng cao", "emblem-system-symbolic" },
};

static const char *tr(const Settings *ui, const char *en, const char *vi)
{
    return ui->vi ? vi : en;
}

static const char *group_name(const Settings *ui, int group)
{
    if (group == THEME_GROUP)
        return tr(ui, "Settings appearance", "Giao diện cài đặt");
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
    gtk_widget_set_sensitive(ui->reset_group, editable && !ui->searching && ui->group != THEME_GROUP);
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

/* Search must still surface the connector even outside Fixed mode. */
static void update_connector(Settings *ui)
{
    gboolean fixed = FALSE;
    Field *connector = NULL;
    for (int i = 0; i < ui->count; i++) {
        Field *field = &ui->fields[i];
        if (!field->layout)
            continue;
        if (g_str_equal(field->key, "monitor_mode")) {
            OrbitSettingRow row = {0};
            fixed = orbit_settings_row(ui->ctx, i, ui->vi, &row) && g_strcmp0(row.value, "fixed") == 0;
        } else if (g_str_equal(field->key, "monitor_connector")) {
            connector = field;
        }
    }
    if (connector) {
        gboolean show = fixed || ui->searching || connector->pending;
        GtkWidget *divider = gtk_widget_get_prev_sibling(connector->layout);
        if (GTK_IS_SEPARATOR(divider))
            gtk_widget_set_visible(divider, show);
        gtk_widget_set_visible(connector->layout, show);
    }
}

static void choice_changed(GObject *widget, GParamSpec *property, gpointer data)
{
    (void)property;
    Field *field = data;
    guint selected = gtk_drop_down_get_selected(GTK_DROP_DOWN(widget));
    if (selected != GTK_INVALID_LIST_POSITION) {
        set_field(field, field->choices[selected]);
        if (g_str_equal(field->key, "monitor_mode"))
            update_connector(field->ui);
    }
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

static void layout_field(Field *field)
{
    if (!field->layout)
        return;
    const gboolean stacked = field->full_width || (field->ui->narrow && field->kind != 0);
    gtk_orientable_set_orientation(GTK_ORIENTABLE(field->layout),
                                   stacked ? GTK_ORIENTATION_VERTICAL : GTK_ORIENTATION_HORIZONTAL);
    gtk_widget_set_halign(field->control, stacked ? GTK_ALIGN_FILL : GTK_ALIGN_END);
}

static gboolean key_is(const Field *field, const char *key);
#include "settings_controls.h"

static void add_field(Settings *ui, Field *field, GtkWidget *card)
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
    GtkWidget *labels = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
    gtk_widget_set_hexpand(labels, TRUE);
    gtk_box_append(GTK_BOX(field->layout), labels);
    const char *name = row.label;
    GtkWidget *label = wrapped(name, "orbit-row-title");
    gtk_box_append(GTK_BOX(labels), label);
    gtk_box_append(GTK_BOX(labels), wrapped(row.description, "dim-label"));
    field->error = wrapped(NULL, "error");
    gtk_box_append(GTK_BOX(labels), field->error);

    if (row.kind == 0) {
        field->control = gtk_switch_new();
        gtk_switch_set_active(GTK_SWITCH(field->control), strcmp(value, "true") == 0);
        g_signal_connect(field->control, "notify::active", G_CALLBACK(switch_changed), field);
    } else if (row.kind == 2) {
        field->control = make_choice(field, &row, value);
    } else if (!custom_control(field, &row, value)) {
        field->control = gtk_entry_new();
        gtk_editable_set_width_chars(GTK_EDITABLE(field->control), 17);
        gtk_editable_set_max_width_chars(GTK_EDITABLE(field->control), 24);
        gtk_entry_set_activates_default(GTK_ENTRY(field->control), FALSE);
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
    for (int i = 0; i < NAV_COUNT; i++) {
        GtkWidget *buttons[] = {ui->nav[i], ui->menu_nav[i]};
        GtkWidget *checks[] = {NULL, ui->menu_check[i]};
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
    accessible_label(ui->categories, tr(ui, "Categories", "Danh mục"));
    gtk_widget_set_tooltip_text(ui->categories, tr(ui, "Choose a settings category", "Chọn danh mục cài đặt"));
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
    GtkWidget *section = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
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
        {"reserve-space", "Screen position", "Vị trí trên màn hình"},
        {"resume-page", "Navigation", "Điều hướng"},
        {"notch-border", "Shape", "Hình dáng"},
        {"background-color", "Colors", "Màu sắc"},
        {"expanded-clock", "Clock and battery", "Đồng hồ và pin"},
        {"font-family", "Fonts", "Phông chữ"},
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
    GtkWidget *child;
    while ((child = gtk_widget_get_first_child(ui->page)) != NULL)
        gtk_box_remove(GTK_BOX(ui->page), child);
    for (int i = 0; i < ui->count; i++) {
        Field *field = &ui->fields[i];
        field->layout = field->control = field->error = NULL;
        field->full_width = FALSE;
        g_clear_pointer(&field->choices, g_strfreev);
    }

    g_autofree char *query = normalized(gtk_editable_get_text(GTK_EDITABLE(ui->search)));
    g_strstrip(query);
    ui->searching = *query != '\0';
    gtk_label_set_text(GTK_LABEL(ui->heading), ui->searching ? tr(ui, "Search results", "Kết quả tìm kiếm")
                                                            : group_name(ui, ui->group));
    const gboolean show_theme = !ui->searching && ui->group == THEME_GROUP;
    gtk_widget_set_visible(ui->page, !show_theme);
    gtk_widget_set_visible(ui->theme_page, show_theme);
    g_auto(GStrv) terms = g_strsplit(query, " ", -1);
    int found = 0;
    if (ui->searching)
        for (int i = 0; i < ui->count; i++)
            found += matches(&ui->fields[i], terms);

    g_autofree char *result_count = ui->searching
        ? g_strdup_printf(tr(ui, found == 1 ? "%d setting found" : "%d settings found",
                                  "Tìm thấy %d tùy chọn"), found) : NULL;
    if (result_count)
        gtk_box_append(GTK_BOX(ui->page), wrapped(result_count, "dim-label"));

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
    for (int group = 0; group < GROUP_COUNT; group++) {
        if (!ui->searching && group != ui->group)
            continue;
        GtkWidget *card = NULL;
        /* Keep presentation order separate from the native option table. */
        static const char *const appearance[] = {
            "notch-border", "corner-radius", "shadow", "ui-scale", "background-color",
            "background-opacity", "accent-color", "expanded-clock", "battery", "font-family",
            "clock-font", "font-scale", "font-weight"
        };
        if (group == 1 && !ui->searching) {
            for (guint k = 0; k < G_N_ELEMENTS(appearance); k++) {
                for (int i = 0; i < ui->count; i++) {
                    Field *field = &ui->fields[i];
                    if (field->group != group || !key_is(field, appearance[k]))
                        continue;
                    const char *heading = catalog_heading(ui, field);
                    if (!card || heading)
                        card = section_card(ui->page, heading ? heading : group_name(ui, group));
                    add_field(ui, field, card);
                    break;
                }
            }
        }
        Field *order = NULL;
        for (int i = 0; i < ui->count; i++) {
            Field *field = &ui->fields[i];
            if (field->layout || field->group != group || (ui->searching && !matches(field, terms)))
                continue;
            if (!ui->searching && key_is(field, "page-order")) {
                order = field;
                continue;
            }
            const char *heading = ui->searching ? NULL : catalog_heading(ui, field);
            if (heading || !card)
                card = section_card(ui->page, heading ? heading : group_name(ui, group));
            add_field(ui, field, card);
        }
        if (order && card)
            add_field(ui, order, card);
    }
    update_connector(ui);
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
    gtk_widget_set_tooltip_text(ui->close, tr(ui, "Close", "Đóng"));
    accessible_label(ui->close, tr(ui, "Close", "Đóng"));
    gtk_label_set_text(GTK_LABEL(ui->language_title), language);
    gtk_menu_button_set_label(GTK_MENU_BUTTON(ui->language_menu), tr(ui, "EN", "VI"));
    accessible_label(ui->language_menu, language);
    gtk_widget_set_tooltip_text(ui->language_menu, language);
    gtk_check_button_set_label(GTK_CHECK_BUTTON(ui->languages[AUTO_LANG]), tr(ui, "System default", "Theo hệ thống"));
    gtk_search_entry_set_placeholder_text(GTK_SEARCH_ENTRY(ui->search),
        tr(ui, "Search settings", "Tìm trong cài đặt"));
    accessible_label(ui->search, tr(ui, "Search settings", "Tìm trong cài đặt"));
    accessible_label(ui->actions, tr(ui, "Actions", "Thao tác"));
    gtk_widget_set_tooltip_text(ui->actions, tr(ui, "Actions", "Thao tác"));
    gtk_button_set_label(GTK_BUTTON(ui->save), tr(ui, "Save", "Lưu"));
    accessible_label(ui->save, tr(ui, "Save changes", "Lưu thay đổi"));
    gtk_button_set_label(GTK_BUTTON(ui->reset_group), tr(ui, "Reset this category…", "Đặt lại danh mục này…"));
    gtk_button_set_label(GTK_BUTTON(ui->reset_all), tr(ui, "Reset all settings…", "Đặt lại toàn bộ…"));
    gtk_button_set_label(GTK_BUTTON(ui->discard), tr(ui, "Discard changes", "Bỏ thay đổi"));
    gtk_button_set_label(GTK_BUTTON(ui->reload), tr(ui, "Reload file", "Tải lại tệp"));
    gtk_button_set_label(GTK_BUTTON(ui->banner_reload), tr(ui, "Reload file", "Tải lại tệp"));
    for (int i = 0; i < NAV_COUNT; i++) {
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
    if (field->layout && !gtk_widget_get_visible(field->layout)) {
        gtk_widget_set_visible(field->layout, TRUE);
        gtk_widget_set_visible(gtk_widget_get_prev_sibling(field->layout), TRUE);
    }
    if (field->control && GTK_IS_BOX(field->control)) {
        for (GtkWidget *child = gtk_widget_get_first_child(field->control); child;
             child = gtk_widget_get_next_sibling(child)) {
            if (GTK_IS_ENTRY(child)) {
                gtk_widget_grab_focus(child);
                return;
            }
        }
    }
    if (field->control && !gtk_widget_grab_focus(field->control))
        gtk_widget_child_focus(field->control, GTK_DIR_TAB_FORWARD);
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

static void close_clicked(GtkButton *button, gpointer data)
{
    (void)button;
    gtk_window_close(((Settings *)data)->window);
}

static GtkWidget *nav_button(Settings *ui, int group, GtkWidget **check)
{
    GtkWidget *button = gtk_button_new();
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    /* Only popover rows may wrap. */
    GtkWidget *label = check ? wrapped(NULL, NULL) : gtk_label_new(NULL);
    GtkWidget *image = gtk_image_new_from_icon_name(group == THEME_GROUP ? "applications-graphics-symbolic" : groups[group].icon);
    gtk_image_set_pixel_size(GTK_IMAGE(image), 16);
    style(image, "orbit-nav-icon");
    static const char *const tones[] = {
        "orbit-ico-general", "orbit-ico-appearance", "orbit-ico-motion", "orbit-ico-media",
        "orbit-ico-notifications", "orbit-ico-calendar", "orbit-ico-shelf", "orbit-ico-tools",
        "orbit-ico-advanced", "orbit-ico-appearance"
    };
    style(image, tones[group]);
    gtk_box_append(GTK_BOX(box), image);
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
    if (group == THEME_GROUP && !check)
        style(button, "orbit-theme-nav");
    g_object_set_data(G_OBJECT(button), "orbit-label", label);
    g_object_set_data(G_OBJECT(button), "orbit-group", GINT_TO_POINTER(group));
    g_signal_connect(button, "clicked", G_CALLBACK(navigate), ui);
    return button;
}

static GtkWidget *brand_image(void)
{
    /* Resolve symlinks the same way as the private Settings font. */
    g_autofree char *exe = g_file_read_link("/proc/self/exe", NULL);
    g_autofree char *dir = exe ? g_path_get_dirname(exe) : NULL;
    g_autofree char *path = dir ? g_build_filename(dir, "orbit.svg", NULL) : NULL;
    GtkWidget *image = path && g_file_test(path, G_FILE_TEST_IS_REGULAR)
        ? gtk_image_new_from_file(path) : gtk_image_new_from_icon_name("preferences-system-symbolic");
    gtk_image_set_pixel_size(GTK_IMAGE(image), 32);
    gtk_widget_set_valign(image, GTK_ALIGN_CENTER);
    gtk_accessible_update_state(GTK_ACCESSIBLE(image), GTK_ACCESSIBLE_STATE_HIDDEN, TRUE, -1);
    return image;
}

static void layout_for_width(Settings *ui, int width)
{
    gboolean narrow = width <= NARROW_WIDTH;
    if (narrow == ui->narrow)
        return;
    ui->narrow = narrow;
    gtk_widget_set_visible(ui->sidebar, !narrow);
    gtk_widget_set_visible(ui->categories, narrow);
    gtk_widget_set_visible(ui->narrow_search, narrow);
    if (narrow)
        style(GTK_WIDGET(ui->window), "orbit-narrow");
    else
        gtk_widget_remove_css_class(GTK_WIDGET(ui->window), "orbit-narrow");
    gtk_orientable_set_orientation(GTK_ORIENTABLE(ui->footer),
                                   narrow ? GTK_ORIENTATION_VERTICAL : GTK_ORIENTATION_HORIZONTAL);
    GtkWidget *container = narrow ? ui->narrow_search : ui->search_slot;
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
                                               CLAMP(height - 125, 110, 460));
    layout_for_width(ui, width);
    if (!ui->initial_layout && width > 0) {
        ui->initial_layout = TRUE;
        gtk_widget_grab_focus(ui->narrow ? ui->categories : ui->nav[0]);
    }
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
    gtk_window_set_icon_name(ui->window, "org.nchh06.Orbit.Settings");
    gtk_window_set_default_size(ui->window, 1090, 760);
    gtk_widget_set_size_request(GTK_WIDGET(ui->window), 290, 260);
    g_signal_connect(ui->window, "close-request", G_CALLBACK(close_requested), ui);
    g_signal_connect(ui->window, "realize", G_CALLBACK(window_realize), ui);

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

    GtkWidget *decoration = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_window_set_titlebar(ui->window, decoration);
    gtk_widget_set_visible(decoration, FALSE);
    GtkWidget *root = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_window_set_child(ui->window, root);
    ui->sidebar = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_set_size_request(ui->sidebar, 258, -1);
    gtk_widget_set_hexpand(ui->sidebar, FALSE);
    style(ui->sidebar, "orbit-sidebar");
    gtk_box_append(GTK_BOX(root), ui->sidebar);
    GtkWidget *brand_handle = gtk_window_handle_new();
    GtkWidget *brand_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    style(brand_row, "orbit-brand-row");
    gtk_window_handle_set_child(GTK_WINDOW_HANDLE(brand_handle), brand_row);
    gtk_box_append(GTK_BOX(ui->sidebar), brand_handle);
    gtk_box_append(GTK_BOX(brand_row), brand_image());
    gtk_box_append(GTK_BOX(brand_row), wrapped("Orbit", "orbit-brand"));
    ui->search_slot = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    style(ui->search_slot, "orbit-search-slot");
    gtk_box_append(GTK_BOX(ui->sidebar), ui->search_slot);
    GtkWidget *nav_scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(nav_scroll), GTK_POLICY_EXTERNAL, GTK_POLICY_AUTOMATIC);
    gtk_widget_set_vexpand(nav_scroll, TRUE);
    gtk_box_append(GTK_BOX(ui->sidebar), nav_scroll);
    GtkWidget *nav = gtk_box_new(GTK_ORIENTATION_VERTICAL, 3);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(nav_scroll), nav);
    GtkWidget *content = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_set_hexpand(content, TRUE);
    gtk_box_append(GTK_BOX(root), content);
    GtkWidget *handle = gtk_window_handle_new();
    GtkWidget *header = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 7);
    style(header, "orbit-header");
    gtk_window_handle_set_child(GTK_WINDOW_HANDLE(handle), header);
    gtk_box_append(GTK_BOX(content), handle);
    ui->categories = make_menu(&ui->category_menu, &ui->category_scroll);
    gtk_widget_set_size_request(ui->category_menu, 230, -1);
    gtk_menu_button_set_icon_name(GTK_MENU_BUTTON(ui->categories), "open-menu-symbolic");
    gtk_box_append(GTK_BOX(header), ui->categories);
    ui->heading = wrapped(NULL, "orbit-title");
    gtk_widget_set_hexpand(ui->heading, TRUE);
    gtk_widget_set_focusable(ui->heading, TRUE);
    gtk_box_append(GTK_BOX(header), ui->heading);
    gtk_box_append(GTK_BOX(header), ui->language_menu);
    for (int i = 0; i < NAV_COUNT; i++) {
        ui->nav[i] = nav_button(ui, i, NULL);
        ui->menu_nav[i] = nav_button(ui, i, &ui->menu_check[i]);
        gtk_box_append(GTK_BOX(i == THEME_GROUP ? ui->sidebar : nav), ui->nav[i]);
        if (i == THEME_GROUP)
            gtk_box_append(GTK_BOX(ui->category_menu), gtk_separator_new(GTK_ORIENTATION_HORIZONTAL));
        gtk_box_append(GTK_BOX(ui->category_menu), ui->menu_nav[i]);
    }
    ui->search = gtk_search_entry_new();
    gtk_editable_set_width_chars(GTK_EDITABLE(ui->search), 0);
    gtk_editable_set_max_width_chars(GTK_EDITABLE(ui->search), 18);
    gtk_search_entry_set_search_delay(GTK_SEARCH_ENTRY(ui->search), 120);
    gtk_box_append(GTK_BOX(ui->search_slot), ui->search);
    g_signal_connect(ui->search, "search-changed", G_CALLBACK(search_changed), ui);

    ui->narrow_search = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    style(ui->narrow_search, "orbit-narrow-search");
    gtk_box_append(GTK_BOX(content), ui->narrow_search);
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
    ui->page = gtk_box_new(GTK_ORIENTATION_VERTICAL, 22);
    style(ui->page, "orbit-page");
    gtk_box_append(GTK_BOX(sheet), ui->page);
    settings_theme_init(ui->window);
    ui->theme_page = settings_theme_page(ui->window);
    style(ui->theme_page, "orbit-page");
    gtk_box_append(GTK_BOX(sheet), ui->theme_page);

    ui->footer = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    style(ui->footer, "orbit-status");
    gtk_box_append(GTK_BOX(content), ui->footer);
    GtkWidget *status_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    gtk_widget_set_hexpand(status_row, TRUE);
    gtk_box_append(GTK_BOX(ui->footer), status_row);
    ui->status_icon = gtk_image_new();
    ui->status = wrapped(NULL, "dim-label");
    gtk_widget_set_hexpand(ui->status, TRUE);
    gtk_box_append(GTK_BOX(status_row), ui->status_icon);
    gtk_box_append(GTK_BOX(status_row), ui->status);
    ui->footer_actions = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 7);
    gtk_widget_set_halign(ui->footer_actions, GTK_ALIGN_END);
    gtk_box_append(GTK_BOX(ui->footer), ui->footer_actions);
    ui->actions = make_menu(&ui->action_menu, &ui->action_scroll);
    gtk_menu_button_set_icon_name(GTK_MENU_BUTTON(ui->actions), "view-more-symbolic");
    style(ui->actions, "orbit-actions");
    gtk_box_append(GTK_BOX(header), ui->actions);
    ui->close = gtk_button_new_from_icon_name("window-close-symbolic");
    gtk_box_append(GTK_BOX(header), ui->close);
    g_signal_connect(ui->close, "clicked", G_CALLBACK(close_clicked), ui);
    ui->save = gtk_button_new();
    style(ui->save, "orbit-save");
    style(ui->save, "suggested-action");
    g_signal_connect(ui->save, "clicked", G_CALLBACK(save_clicked), ui);

    ui->reset_group = menu_action(ui->action_menu, G_CALLBACK(action_clicked), ui);
    ui->reset_all = menu_action(ui->action_menu, G_CALLBACK(action_clicked), ui);
    gtk_box_append(GTK_BOX(ui->action_menu), gtk_separator_new(GTK_ORIENTATION_HORIZONTAL));
    ui->discard = gtk_button_new();
    gtk_box_append(GTK_BOX(ui->footer_actions), ui->discard);
    gtk_box_append(GTK_BOX(ui->footer_actions), ui->save);
    g_signal_connect(ui->discard, "clicked", G_CALLBACK(action_clicked), ui);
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
