#include "island_panel.h"
#include "island_font.h"
#include "island_holidays.h"
#include "island_theme.h"

const cairo_user_data_key_t island_font_key = {0};

enum {
    PANEL_WIDTH = 336, BODY_TOP = 40, SHELF_HEIGHT = 256,
    WIDE_THRESHOLD = 360, NOTCH_WIDTH = 520, SHELF_LABEL_X = 85,
    SHELF_ADD_X = 111, SHELF_ACTION_X = 198,
    CALENDAR_SPLIT_WIDTH = 500, CALENDAR_COLUMNS = 7, CALENDAR_ROWS = 6
};
enum { TEXT = 0xf2f5f4, MUTED = 0xa4adac, WEEKEND = 0xc8aeb5, DARK_INK = 0x101815 };

typedef struct {
    double x, y, w, h;
} Box;

static const Box TODAY = {176, 48, 70, 32};
static const Box PREVIOUS = {254, 48, 32, 32};
static const Box NEXT = {286, 48, 32, 32};

typedef struct {
    double offset, extra;
} PanelGeometry;

static PanelGeometry panel_geometry(double width)
{
    if (width <= WIDE_THRESHOLD)
        return (PanelGeometry){(width - PANEL_WIDTH) / 2, 0};

    /* Keep a small gutter around the centered capsule body at each width. */
    const double offset = (WIDE_THRESHOLD - PANEL_WIDTH) / 2.0 +
                          2 * (width - WIDE_THRESHOLD) / (NOTCH_WIDTH - WIDE_THRESHOLD);
    return (PanelGeometry){offset, width - PANEL_WIDTH - 2 * offset};
}

/* Expand the writing space between the left-side icons and right-side controls,
   but keep the controls and their targets at their original widths. */
static double projected_x(PanelGeometry geometry, double x)
{
    if (x <= SHELF_LABEL_X)
        return x;
    if (x >= SHELF_ADD_X)
        return x + geometry.extra;
    return x + geometry.extra * (x - SHELF_LABEL_X) / (SHELF_ADD_X - SHELF_LABEL_X);
}

static Box projected_box(PanelGeometry geometry, Box box)
{
    const double left = projected_x(geometry, box.x);
    box.w = projected_x(geometry, box.x + box.w) - left;
    box.x = left;
    return box;
}

double island_panel_local_x(double x, double width)
{
    const PanelGeometry geometry = panel_geometry(width);
    x -= geometry.offset;
    if (x <= SHELF_LABEL_X || geometry.extra == 0)
        return x;
    if (x >= projected_x(geometry, SHELF_ADD_X))
        return x - geometry.extra;
    return SHELF_LABEL_X + (x - SHELF_LABEL_X) * (SHELF_ADD_X - SHELF_LABEL_X) /
           (projected_x(geometry, SHELF_ADD_X) - SHELF_LABEL_X);
}

static gboolean contains(Box box, double x, double y)
{
    return x >= box.x && x < box.x + box.w && y >= box.y && y < box.y + box.h;
}

static Box row_box(guint row)
{
    return (Box){18, 83 + 41 * row, 300, 36};
}

typedef struct {
    IslandShelfAction action;
    Box box;
} ShelfButton;

static const ShelfButton SHELF_TOOLBAR[] = {
    {SHELF_ADD, {SHELF_ADD_X, 49, 28, 26}},
    {SHELF_PASTE, {142, 49, 30, 26}},
    {SHELF_CLEAR, {222, 49, 45, 26}},
    {SHELF_PREV, {270, 49, 24, 26}},
    {SHELF_NEXT, {294, 49, 24, 26}},
};

/* Row-independent x coordinates and y offsets, in draw order. */
static const ShelfButton SHELF_BUTTONS[] = {
    {SHELF_SELECT, {18, 0, 30, 36}},
    {SHELF_PIN, {SHELF_ACTION_X, 3, 28, 30}},
    {SHELF_OPEN, {226, 3, 28, 30}},
    {SHELF_FOLDER, {254, 3, 28, 30}},
    {SHELF_REMOVE, {282, 3, 36, 30}},
};

static guint shelf_capacity(const IslandPanel *panel)
{
    return panel->capacity ? MIN(panel->capacity, ISLAND_SHELF_MAX) : ISLAND_PANEL_FILE_LIMIT;
}

static guint shelf_last_offset(const IslandPanel *panel)
{
    return panel->count > ISLAND_SHELF_ROWS ? panel->count - ISLAND_SHELF_ROWS : 0;
}

static guint shelf_offset(const IslandPanel *panel)
{
    return MIN(panel->offset, shelf_last_offset(panel));
}

static gboolean shelf_toolbar_visible(const IslandPanel *panel, IslandShelfAction action)
{
    return !((action == SHELF_ADD && panel->no_shelf_add) ||
             (action == SHELF_PASTE && panel->no_shelf_paste));
}

static gboolean shelf_toolbar_enabled(const IslandPanel *panel, IslandShelfAction action)
{
    switch (action) {
    case SHELF_ADD: case SHELF_PASTE:
        return shelf_toolbar_visible(panel, action) && panel->count < shelf_capacity(panel);
    case SHELF_CLEAR: return panel->count != 0;
    case SHELF_PREV: return shelf_offset(panel) > 0;
    case SHELF_NEXT: return shelf_offset(panel) < shelf_last_offset(panel);
    default: return FALSE;
    }
}

static Box shelf_button_box(ShelfButton button, guint row)
{
    button.box.y += row_box(row).y;
    return button.box;
}

typedef struct {
    GFile *file;
    gboolean pinned, selected;
    char *detail;
    cairo_surface_t *thumbnail;
} ShelfEntry;

static ShelfEntry shelf_entry(const IslandPanel *panel, guint i)
{
    return (ShelfEntry){panel->files[i], panel->pinned[i], panel->selected[i],
                        panel->details[i], panel->thumbnails[i]};
}

static void shelf_set_entry(IslandPanel *panel, guint i, ShelfEntry entry)
{
    panel->files[i] = entry.file;
    panel->pinned[i] = entry.pinned;
    panel->selected[i] = entry.selected;
    panel->details[i] = entry.detail;
    panel->thumbnails[i] = entry.thumbnail;
}

static void shelf_release_entry(IslandPanel *panel, guint i)
{
    g_clear_object(&panel->files[i]);
    g_clear_pointer(&panel->details[i], g_free);
    g_clear_pointer(&panel->thumbnails[i], cairo_surface_destroy);
}

static void shelf_clear(IslandPanel *panel)
{
    for (guint i = 0; i < panel->count; ++i) {
        shelf_release_entry(panel, i);
        shelf_set_entry(panel, i, (ShelfEntry){0});
    }
    panel->count = 0;
    panel->offset = 0;
}

void island_panel_clear(IslandPanel *panel)
{
    shelf_clear(panel);
    *panel = (IslandPanel){0};
}

gboolean island_panel_add(IslandPanel *panel, GFile *file)
{
    if (!file || !g_file_is_native(file) || panel->count >= shelf_capacity(panel))
        return FALSE;

    for (guint i = 0; i < panel->count; ++i)
        if (g_file_equal(panel->files[i], file))
            return FALSE;

    shelf_set_entry(panel, panel->count++, (ShelfEntry){.file = g_object_ref(file)});
    return TRUE;
}

static IslandShelfAction shelf_hit(const IslandPanel *panel, double x, double y,
                                   guint *index, Box *box)
{
    if (index)
        *index = G_MAXUINT;
    if (panel->drop_active)
        return SHELF_NONE;
    for (guint i = 0; i < G_N_ELEMENTS(SHELF_TOOLBAR); ++i) {
        const ShelfButton b = SHELF_TOOLBAR[i];
        if (contains(b.box, x, y) && shelf_toolbar_enabled(panel, b.action)) {
            if (box)
                *box = b.box;
            return b.action;
        }
    }
    const guint offset = shelf_offset(panel);
    for (guint row = 0; row < ISLAND_SHELF_ROWS && offset + row < panel->count; ++row) {
        if (!contains(row_box(row), x, y))
            continue;
        for (guint i = 0; i < G_N_ELEMENTS(SHELF_BUTTONS); ++i) {
            const ShelfButton button = SHELF_BUTTONS[i];
            const Box b = shelf_button_box(button, row);
            if (contains(b, x, y)) {
                if (index)
                    *index = offset + row;
                if (box)
                    *box = b;
                return button.action;
            }
        }
    }
    return SHELF_NONE;
}

IslandShelfAction island_panel_shelf_hit(const IslandPanel *panel, double x, double y, guint *index)
{
    return shelf_hit(panel, x, y, index, NULL);
}

void island_panel_shelf_action(IslandPanel *panel, IslandShelfAction action, guint index)
{
    switch (action) {
    case SHELF_SELECT:
        if (index < panel->count)
            panel->selected[index] = !panel->selected[index];
        break;
    case SHELF_PIN:
        if (index < panel->count) {
            /* Stable partition: keep the order within both groups. */
            const GFile *file = panel->files[index];
            panel->pinned[index] = !panel->pinned[index];
            ShelfEntry sorted[ISLAND_SHELF_MAX];
            guint n = 0, moved = index;
            for (int pinned = 1; pinned >= 0; --pinned)
                for (guint i = 0; i < panel->count; ++i)
                    if (!!panel->pinned[i] == pinned)
                        sorted[n++] = shelf_entry(panel, i);
            for (guint i = 0; i < n; ++i) {
                shelf_set_entry(panel, i, sorted[i]);
                if (sorted[i].file == file)
                    moved = i;
            }
            const guint offset = shelf_offset(panel);
            panel->offset = CLAMP(offset, moved < ISLAND_SHELF_ROWS ? 0 :
                                  moved + 1 - ISLAND_SHELF_ROWS, moved);
        }
        break;
    case SHELF_REMOVE:
        if (index < panel->count) {
            shelf_release_entry(panel, index);
            for (guint i = index + 1; i < panel->count; ++i)
                shelf_set_entry(panel, i - 1, shelf_entry(panel, i));
            shelf_set_entry(panel, --panel->count, (ShelfEntry){0});
            panel->offset = shelf_offset(panel);
        }
        break;
    case SHELF_CLEAR:
        shelf_clear(panel);
        break;
    case SHELF_PREV: {
        const guint offset = shelf_offset(panel);
        panel->offset = offset > 0 ? offset - 1 : 0;
        break;
    }
    case SHELF_NEXT:
        panel->offset = MIN(shelf_offset(panel) + 1, shelf_last_offset(panel));
        break;
    case SHELF_NONE: case SHELF_OPEN: case SHELF_FOLDER: case SHELF_ADD: case SHELF_PASTE:
        break;
    }
}

GFile *island_panel_file_at(const IslandPanel *panel, double x, double y)
{
    if (panel->drop_active)
        return NULL;
    /* Only the preview and label area start a drag, not the action gutter. */
    const guint offset = shelf_offset(panel);
    for (guint row = 0; row < ISLAND_SHELF_ROWS && offset + row < panel->count; ++row) {
        const Box b = row_box(row);
        if (contains((Box){48, b.y, SHELF_ACTION_X - 48, b.h}, x, y))
            return panel->files[offset + row];
    }
    return NULL;
}

static void shown_month(const IslandPanel *panel, GDateTime *now,
                         guint *year, guint *month)
{
    *year = panel->year ? panel->year : (guint)g_date_time_get_year(now);
    *month = panel->month ? panel->month : (guint)g_date_time_get_month(now);
}

typedef struct {
    Box grid, detail;
    double cell, row;
    gboolean wide;
} CalendarGeometry;

static CalendarGeometry calendar_geometry(PanelGeometry panel, double width)
{
    const double span = 300 + panel.extra;
    const gboolean wide = width >= CALENDAR_SPLIT_WIDTH;
    const double detail_w = wide ? CLAMP(span * .32, 156.0, 220.0) : span;
    const double grid_w = wide ? span - detail_w - 22 : span;
    const double grid_top = 102, row = wide ? 37 : 32;
    const double grid_height = row * CALENDAR_ROWS;
    return (CalendarGeometry){
        .grid = {18, grid_top, grid_w, grid_height},
        .detail = wide ? (Box){18 + grid_w + 22, 86, detail_w, grid_top + grid_height - 86} :
                         (Box){18, ISLAND_CALENDAR_HEIGHT - 39, detail_w, 28},
        .cell = grid_w / CALENDAR_COLUMNS, .row = row, .wide = wide,
    };
}

static guint month_start(guint year, guint month)
{
    GDate first = {0};
    g_date_set_dmy(&first, 1, month, year);
    return g_date_get_weekday(&first) - G_DATE_MONDAY;
}

static guint month_today(GDateTime *now, guint year, guint month)
{
    return year == (guint)g_date_time_get_year(now) && month == (guint)g_date_time_get_month(now)
        ? (guint)g_date_time_get_day_of_month(now) : 0;
}

/* Widths of travel remaining; hit testing uses the same transform as painting. */
static double slide_remaining(const IslandPanel *panel)
{
    if (!panel->slide_direction || !(panel->slide_progress >= 0 && panel->slide_progress < 1) ||
        panel->previous_year == 0 || panel->previous_year > 9999 ||
        panel->previous_month == 0 || panel->previous_month > 12)
        return 0;
    return (panel->slide_direction > 0 ? 1 : -1) * (1 - panel->slide_progress);
}

guint island_panel_day_at(const IslandPanel *panel, double x, double y, double width)
{
    if (!(x >= 0 && x < width))
        return 0;
    const PanelGeometry p = panel_geometry(width);
    const CalendarGeometry g = calendar_geometry(p, width);
    x -= p.offset;
    if (!contains(g.grid, x, y))
        return 0;
    x -= g.grid.w * slide_remaining(panel);
    if (!contains(g.grid, x, y))
        return 0;
    guint year, month;
    g_autoptr(GDateTime) now = g_date_time_new_now_local();
    shown_month(panel, now, &year, &month);
    const guint slot = (guint)((y - g.grid.y) / g.row) * CALENDAR_COLUMNS +
                       (guint)((x - g.grid.x) / g.cell);
    const guint start = month_start(year, month);
    const guint days = g_date_get_days_in_month(month, year);
    return slot >= start && slot < start + days ? slot - start + 1 : 0;
}

gboolean island_panel_button_at(const IslandPanel *panel, gboolean calendar,
                                double x, double y, double width, cairo_rectangle_t *bounds)
{
    const PanelGeometry geometry = panel_geometry(width);
    if (!calendar) {
        Box b;
        if (shelf_hit(panel, island_panel_local_x(x, width), y, NULL, &b) == SHELF_NONE)
            return FALSE;
        b = projected_box(geometry, b);
        *bounds = (cairo_rectangle_t){b.x + geometry.offset + 2, b.y + 2, b.w - 4, b.h - 4};
        return TRUE;
    }
    const Box toolbar[] = {TODAY, PREVIOUS, NEXT};
    for (guint i = 0; i < G_N_ELEMENTS(toolbar); ++i) {
        Box b = projected_box(geometry, toolbar[i]);
        b.x += geometry.offset;
        if (contains(b, x, y)) {
            *bounds = (cairo_rectangle_t){b.x + 2, b.y + 2, b.w - 4, b.h - 4};
            return TRUE;
        }
    }
    if (y < 100 || !island_panel_day_at(panel, x, y, width))
        return FALSE;
    const CalendarGeometry g = calendar_geometry(geometry, width);
    const double start = geometry.offset + g.grid.x + g.grid.w * slide_remaining(panel);
    const int column = (int)((x - start) / g.cell);
    const int row = (int)((y - g.grid.y) / g.row);
    *bounds = (cairo_rectangle_t){start + (column + .5) * g.cell - 14,
        g.grid.y + row * g.row + 1, 28, g.row - 2};
    return TRUE;
}

void island_panel_click(IslandPanel *panel, gboolean calendar, double x, double y)
{
    if (!calendar) {
        guint index;
        IslandShelfAction action = island_panel_shelf_hit(panel, x, y, &index);
        island_panel_shelf_action(panel, action, index);
        return;
    }

    if (contains(TODAY, x, y)) {
        panel->month = panel->year = 0;
        return;
    }
    int step = contains(PREVIOUS, x, y) ? -1 : contains(NEXT, x, y) ? 1 : 0;
    if (!step)
        return;

    guint year, month;
    g_autoptr(GDateTime) now = g_date_time_new_now_local();
    shown_month(panel, now, &year, &month);
    int index = ((int)year - 1) * 12 + ((int)month - 1) + step;
    if (index >= 0 && index < 9999 * 12) {
        panel->year = index / 12 + 1;
        panel->month = index % 12 + 1;
    }
}

static void ink(cairo_t *cr, guint32 rgb, double alpha)
{
    cairo_set_source_rgba(cr, ((rgb >> 16) & 255) / 255.0,
                         ((rgb >> 8) & 255) / 255.0, (rgb & 255) / 255.0, alpha);
}

/* Lift dark theme colors towards white so accents read against the dark capsule. */
static guint32 bright_accent(guint32 rgb)
{
    rgb &= 0xffffff;
    if (!rgb)
        return ISLAND_DEFAULT_ACCENT;
    double light = .2126 * ((rgb >> 16) & 255) +
                   .7152 * ((rgb >> 8) & 255) + .0722 * (rgb & 255);
    if (light >= 166)
        return rgb;
    double lift = (166 - light) / (255 - light);
    guint32 result = 0;
    for (guint shift = 0; shift <= 16; shift += 8) {
        guint channel = (rgb >> shift) & 255;
        result |= (guint32)(channel + (255 - channel) * lift + .5) << shift;
    }
    return result;
}

static void rounded(cairo_t *cr, Box b, double radius)
{
    cairo_new_sub_path(cr);
    cairo_arc(cr, b.x + b.w - radius, b.y + radius, radius, -G_PI / 2, 0);
    cairo_arc(cr, b.x + b.w - radius, b.y + b.h - radius, radius, 0, G_PI / 2);
    cairo_arc(cr, b.x + radius, b.y + b.h - radius, radius, G_PI / 2, G_PI);
    cairo_arc(cr, b.x + radius, b.y + radius, radius, G_PI, 3 * G_PI / 2);
    cairo_close_path(cr);
}

static void chip(cairo_t *cr, Box box, double radius,
                 guint32 rgb, double fill, double border)
{
    rounded(cr, box, radius);
    ink(cr, rgb, fill);
    cairo_fill_preserve(cr);
    ink(cr, rgb, border);
    cairo_set_line_width(cr, 1);
    cairo_stroke(cr);
}

static void text_rows(PangoLayout *layout, cairo_t *cr, const char *value,
                      Box box, double size, PangoWeight weight, PangoAlignment align,
                      PangoEllipsizeMode truncate, guint32 rgb, int rows)
{
    if (box.w <= 0 || box.h <= 0)
        return;
    const gboolean customized = island_font_apply(layout, cr, ISLAND_LABEL_FAMILY,
                                                   FALSE, size, weight);
    pango_layout_set_text(layout, value, -1);
    pango_layout_set_width(layout, (int)(box.w * PANGO_SCALE));
    pango_layout_set_height(layout, -rows);
    pango_layout_set_alignment(layout, align);
    pango_layout_set_ellipsize(layout, truncate);
    PangoRectangle logical;
    pango_layout_get_pixel_extents(layout, NULL, &logical);
    if (customized) {
        for (int lines = rows - 1; lines > 0 && logical.height > box.h; --lines) {
            pango_layout_set_height(layout, -lines);
            pango_layout_get_pixel_extents(layout, NULL, &logical);
        }
        cairo_save(cr);
        cairo_new_path(cr);
        cairo_rectangle(cr, box.x, box.y, box.w, box.h);
        cairo_clip(cr);
    }
    ink(cr, rgb, 1);
    const double inset = rows > 1 ? 0 : (box.h - logical.height) / 2.0;
    cairo_move_to(cr, box.x, box.y + inset - logical.y);
    pango_cairo_show_layout(cr, layout);
    if (customized)
        cairo_restore(cr);
}

static void text(PangoLayout *layout, cairo_t *cr, const char *value,
                 Box box, double size, PangoWeight weight, PangoAlignment align,
                 PangoEllipsizeMode truncate, guint32 rgb)
{
    text_rows(layout, cr, value, box, size, weight, align, truncate, rgb, 1);
}

static void chevron(cairo_t *cr, Box b, int direction)
{
    const double x = b.x + b.w / 2, y = b.y + b.h / 2;
    cairo_move_to(cr, x - direction * 2.5, y - 4.5);
    cairo_line_to(cr, x + direction * 2, y);
    cairo_line_to(cr, x - direction * 2.5, y + 4.5);
    ink(cr, TEXT, .90);
    cairo_set_line_width(cr, 1.6);
    cairo_stroke(cr);
}

static void rule(cairo_t *cr, double x, double y, double end_x, double end_y, double alpha)
{
    cairo_move_to(cr, x, y);
    cairo_line_to(cr, end_x, end_y);
    ink(cr, TEXT, alpha);
    cairo_set_line_width(cr, 1);
    cairo_stroke(cr);
}

static void calendar_toolbar(cairo_t *cr, PangoLayout *layout, PanelGeometry geometry,
                             guint year, guint month, gboolean on_today, guint32 accent)
{
    char heading[32];
    g_snprintf(heading, sizeof heading, "Tháng %u, %u", month, year);
    const Box today_button = projected_box(geometry, TODAY);
    const Box previous = projected_box(geometry, PREVIOUS);
    const Box next = projected_box(geometry, NEXT);
    text(layout, cr, heading, (Box){18, 48, today_button.x - 26, 32}, 18, PANGO_WEIGHT_BOLD,
         PANGO_ALIGN_LEFT, PANGO_ELLIPSIZE_END, TEXT);

    chip(cr, today_button, 10, accent, on_today ? .05 : .12, on_today ? .10 : .27);
    text(layout, cr, "Hôm nay", today_button, 11, PANGO_WEIGHT_SEMIBOLD,
         PANGO_ALIGN_CENTER, PANGO_ELLIPSIZE_END, on_today ? MUTED : accent);
    chip(cr, (Box){previous.x, previous.y, previous.w + next.w, previous.h},
         10, TEXT, .06, .09);
    rule(cr, next.x + .5, 57, next.x + .5, 71, .14);
    chevron(cr, previous, -1);
    chevron(cr, next, 1);
}

static const char *const short_weekdays[] = {"T2", "T3", "T4", "T5", "T6", "T7", "CN"};
static const char *const full_weekdays[] = {
    "Thứ Hai", "Thứ Ba", "Thứ Tư", "Thứ Năm", "Thứ Sáu", "Thứ Bảy", "Chủ Nhật",
};

static guint32 holiday_color(guint group)
{
    switch (group) {
    case ISLAND_HOLIDAY_VN: return 0xffab9d;
    case ISLAND_HOLIDAY_WORLD: return 0x9bbfff;
    default: return 0xf1ce8e;
    }
}

static const char *holiday_group_label(guint group)
{
    switch (group) {
    case ISLAND_HOLIDAY_VN: return "Ngày lễ Việt Nam";
    case ISLAND_HOLIDAY_WORLD: return "Ngày lễ quốc tế";
    default: return "Ngày lễ âm lịch";
    }
}

static void calendar_days(cairo_t *cr, PangoLayout *layout, const IslandPanel *panel,
                          CalendarGeometry g, guint year, guint month,
                          guint today, guint selected, guint hover, guint32 accent)
{
    const guint start = month_start(year, month);
    const guint days = g_date_get_days_in_month(month, year);
    for (guint d = 1; d <= days; ++d) {
        const guint at = start + d - 1, col = at % CALENDAR_COLUMNS;
        const double x = g.grid.x + g.cell * col, y = g.grid.y + g.row * (at / CALENDAR_COLUMNS);
        const double cx = x + g.cell / 2;
        int lunar_month, lunar_day;
        const gboolean lunar = panel->lunar_dates &&
            island_lunar_date(year, month, d, &lunar_month, &lunar_day, NULL);
        const double middle = y + g.row / 2;
        const double cy = middle - (lunar ? 7 : 0);
        const guint group = d != today && panel->holiday_groups
            ? island_holiday_group(panel->holiday_groups, year, month, d) : 0;
        if (d == today || d == selected || d == hover || group) {
            const double height = lunar ? (g.wide ? 32 : 30) : 22;
            rounded(cr, (Box){cx - 13, middle - height / 2, 26, height}, 7);
            if (group && d != selected)
                ink(cr, holiday_color(group), d == hover ? .20 : .12);
            else
                ink(cr, accent, d == today ? 1 : d == selected ? .22 : .10);
            cairo_fill(cr);
        }
        char number[4];
        g_snprintf(number, sizeof number, "%u", d);
        const double solar_size = (g.wide ? 14 : 13) + (lunar ? 0 : 1);
        const guint32 solar_ink = d == today ? DARK_INK :
                                  group ? holiday_color(group) :
                                  col == 6 ? 0xe6c8d0 : col == 5 ? 0xe0e5e3 : 0xf9fbfa;
        text(layout, cr, number, (Box){x, cy - 9, g.cell, 18}, solar_size,
             PANGO_WEIGHT_SEMIBOLD, PANGO_ALIGN_CENTER, PANGO_ELLIPSIZE_END, solar_ink);
        if (lunar) {
            char label[12];
            if (lunar_day == 1)
                g_snprintf(label, sizeof label, "%d/%d", lunar_day, lunar_month);
            else
                g_snprintf(label, sizeof label, "%d", lunar_day);
            text(layout, cr, label, (Box){x, middle + 7 - 4.5, g.cell, 9}, g.wide ? 8 : 7,
                 PANGO_WEIGHT_MEDIUM, PANGO_ALIGN_CENTER, PANGO_ELLIPSIZE_END,
                 d == today ? DARK_INK : d == selected ? 0xb2bdb8 : 0x89938f);
        }
    }
}

typedef struct {
    const char *events[2], *holiday;
    guint group, days, month, day;
} DayDetail;

static DayDetail calendar_selection(const IslandPanel *panel, guint year, guint month, guint day)
{
    DayDetail detail = {0};
    guint found = 0;
    for (guint i = 0; i < G_N_ELEMENTS(panel->events); ++i)
        if (panel->events[i] && *panel->events[i])
            detail.events[found++] = panel->events[i];
    if (found || !panel->holiday_groups)
        return detail;

    GDate date = {0};
    g_date_set_dmy(&date, day, month, year);
    for (guint offset = 0; offset <= 366; ++offset) {
        year = g_date_get_year(&date);
        month = g_date_get_month(&date);
        day = g_date_get_day(&date);
        const char *name = island_holiday_name(panel->holiday_groups, year, month, day);
        if (name) {
            detail.holiday = name;
            detail.days = offset;
            detail.group = island_holiday_group(panel->holiday_groups, year, month, day);
            detail.day = day;
            detail.month = month;
            break;
        }
        if (year == 9999 && month == 12 && day == 31)
            break;
        g_date_add_days(&date, 1);
    }
    return detail;
}

/* A ribbon and spark for holidays; a clock for personal events. */
static void calendar_detail_mark(cairo_t *cr, double x, double y, gboolean holiday,
                                 gboolean wide, guint32 rgb)
{
    const double side = wide ? 26 : 19;
    rounded(cr, (Box){x - side / 2, y - side / 2, side, side}, wide ? 8 : 6);
    ink(cr, rgb, .11);
    cairo_fill(cr);
    cairo_save(cr);
    cairo_translate(cr, x, y);
    if (!wide)
        cairo_scale(cr, .78, .78);
    ink(cr, rgb, 1);
    cairo_set_line_width(cr, 1.1);
    cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
    if (holiday) {
        cairo_move_to(cr, -4, 5.5);
        cairo_line_to(cr, -4, -4.5);
        cairo_curve_to(cr, 0, -7, 1, -1, 4, -3.5);
        cairo_line_to(cr, 4, 1);
        cairo_curve_to(cr, 1, 3, 0, -2, -4, .5);
        cairo_move_to(cr, 6.5, -6.5);
        cairo_line_to(cr, 6.5, -4);
        cairo_move_to(cr, 5.25, -5.25);
        cairo_line_to(cr, 7.75, -5.25);
    } else {
        cairo_arc(cr, 0, 0, 5.8, 0, 2 * G_PI);
        cairo_move_to(cr, 0, -3.1);
        cairo_line_to(cr, 0, .1);
        cairo_line_to(cr, 2.3, 1.7);
    }
    cairo_stroke(cr);
    cairo_restore(cr);
}

static void calendar_detail(cairo_t *cr, PangoLayout *layout, const IslandPanel *panel,
                            CalendarGeometry g, guint year, guint month, guint selected,
                            guint today, guint32 accent)
{
    const Box b = g.detail;
    const guint weekday = (month_start(year, month) + selected - 1) % CALENDAR_COLUMNS;
    const DayDetail detail = calendar_selection(panel, year, month, selected);
    const guint32 highlight = detail.holiday ? holiday_color(detail.group) : accent;
    int lunar_month, lunar_day;
    gboolean leap;
    const gboolean lunar = panel->lunar_dates &&
        island_lunar_date(year, month, selected, &lunar_month, &lunar_day, &leap);
    char date[72], caption[48], number[4];
    const char *label = detail.holiday ? holiday_group_label(detail.group) : "Lịch hẹn";
    if (detail.days) {
        g_snprintf(caption, sizeof caption, "Còn %u ngày · %02u/%02u",
                   detail.days, detail.day, detail.month);
        label = caption;
    }
    const char *empty = "Không có lịch hẹn";
    if (!g.wide) {
        rule(cr, b.x, b.y - 1.5, b.x + b.w, b.y - 1.5, .12);
        const double split = b.x + (lunar ? 112 : 87);
        rule(cr, split, b.y + 5, split, b.y + b.h - 2, .1);
        text(layout, cr, full_weekdays[weekday], (Box){b.x + 2, b.y + 2, split - b.x - 7, 13},
             11, PANGO_WEIGHT_BOLD, PANGO_ALIGN_LEFT, PANGO_ELLIPSIZE_END,
             selected == today ? accent : TEXT);
        if (lunar)
            g_snprintf(date, sizeof date, "%02u/%02u · ÂL %d/%d%s", selected, month,
                       lunar_day, lunar_month, leap ? " nhuận" : "");
        else
            g_snprintf(date, sizeof date, "%02u/%02u", selected, month);
        text(layout, cr, date, (Box){b.x + 2, b.y + 15, split - b.x - 7, 12}, 9,
             PANGO_WEIGHT_MEDIUM, PANGO_ALIGN_LEFT, PANGO_ELLIPSIZE_END, MUTED);
        const gboolean has_detail = detail.holiday || detail.events[0];
        if (has_detail)
            calendar_detail_mark(cr, split + 17, b.y + 14, detail.holiday != NULL, FALSE, highlight);
        const double tx = split + (has_detail ? 32 : 10), tw = b.x + b.w - tx;
        const char *title = detail.holiday ? detail.holiday : detail.events[0];
        const char *sub = detail.holiday ? label : detail.events[1];
        text(layout, cr, title ? title : empty,
             (Box){tx, b.y + (sub ? 1 : 7), tw, 14}, 10.5,
             PANGO_WEIGHT_SEMIBOLD, PANGO_ALIGN_LEFT, PANGO_ELLIPSIZE_END, title ? TEXT : MUTED);
        if (sub)
            text(layout, cr, sub, (Box){tx, b.y + 15, tw, 12}, detail.holiday ? 9 : 10.5,
                 PANGO_WEIGHT_MEDIUM, PANGO_ALIGN_LEFT, PANGO_ELLIPSIZE_END,
                 detail.holiday ? highlight : TEXT);
        return;
    }

    rule(cr, b.x - 11, b.y + 5, b.x - 11, b.y + b.h - 6, .10);
    chip(cr, b, 13, TEXT, .023, .08);
    cairo_save(cr);
    rounded(cr, b, 13);
    cairo_clip(cr);
    const double rx = b.x + b.w - 12, ry = b.y + 11;
    cairo_pattern_t *wash = cairo_pattern_create_radial(rx, ry, 0, rx, ry, b.w * .78);
    cairo_pattern_add_color_stop_rgba(wash, 0, ((accent >> 16) & 255) / 255.0,
                                     ((accent >> 8) & 255) / 255.0, (accent & 255) / 255.0, .14);
    cairo_pattern_add_color_stop_rgba(wash, 1, 0, 0, 0, 0);
    cairo_set_source(cr, wash);
    cairo_paint(cr);
    cairo_pattern_destroy(wash);
    for (guint i = 0; i < 3; ++i) {
        cairo_new_sub_path(cr);
        cairo_arc(cr, b.x + b.w + 4, b.y - 9, 25 + 10 * i, 0, 2 * G_PI);
        ink(cr, accent, .075);
        cairo_set_line_width(cr, .7);
        cairo_stroke(cr);
    }
    cairo_restore(cr);

    /* Keep the existing detail stack centered in the taller card. */
    const double content_y = b.y + (b.h - 156) / 2;
    g_snprintf(number, sizeof number, "%02u", selected);
    text(layout, cr, number, (Box){b.x + 11, content_y + 8, 61, 60}, 42, PANGO_WEIGHT_BOLD,
         PANGO_ALIGN_LEFT, PANGO_ELLIPSIZE_END, selected == today ? accent : TEXT);
    const double tx = b.x + 74, tw = b.w - 84;
    text(layout, cr, full_weekdays[weekday], (Box){tx, content_y + 17, tw, 17}, 12,
         PANGO_WEIGHT_BOLD, PANGO_ALIGN_LEFT, PANGO_ELLIPSIZE_END, TEXT);
    g_snprintf(date, sizeof date, "Tháng %u · %u", month, year);
    text(layout, cr, date, (Box){tx, content_y + 35, tw, 13}, 9.5,
         PANGO_WEIGHT_MEDIUM, PANGO_ALIGN_LEFT, PANGO_ELLIPSIZE_END, MUTED);
    if (lunar) {
        g_snprintf(date, sizeof date, "Âm lịch · %d/%d%s", lunar_day, lunar_month, leap ? " nhuận" : "");
        text(layout, cr, date, (Box){b.x + 14, content_y + 62, b.w - 28, 16}, 10.5,
             PANGO_WEIGHT_MEDIUM, PANGO_ALIGN_LEFT, PANGO_ELLIPSIZE_END, accent);
    }
    const double line_y = content_y + (lunar ? 83 : 70);
    rule(cr, b.x + 13, line_y + .5, b.x + b.w - 13, line_y + .5, .12);
    if (!detail.holiday && !detail.events[0]) {
        text(layout, cr, empty, (Box){b.x + 14, line_y + 13, b.w - 28, 18}, 11,
             PANGO_WEIGHT_MEDIUM, PANGO_ALIGN_LEFT, PANGO_ELLIPSIZE_END, MUTED);
        return;
    }
    calendar_detail_mark(cr, b.x + 27, line_y + 23, detail.holiday != NULL, TRUE, highlight);
    const double content_x = b.x + 49, content_w = b.w - 60;
    text(layout, cr, label, (Box){content_x, line_y + 9, content_w, 13}, 9.5,
         PANGO_WEIGHT_SEMIBOLD, PANGO_ALIGN_LEFT, PANGO_ELLIPSIZE_END, highlight);
    if (detail.holiday) {
        /* Let a long holiday name use two lines without wrapping into the gutter. */
        text_rows(layout, cr, detail.holiday, (Box){content_x, line_y + 25, content_w, 29},
                  11.5, PANGO_WEIGHT_SEMIBOLD, PANGO_ALIGN_LEFT, PANGO_ELLIPSIZE_END, TEXT, 2);
    } else {
        for (guint i = 0; i < G_N_ELEMENTS(detail.events) && detail.events[i]; ++i)
            text(layout, cr, detail.events[i],
                 (Box){content_x, line_y + 23 + 15 * i, content_w, 15}, 11.5,
                 PANGO_WEIGHT_SEMIBOLD, PANGO_ALIGN_LEFT, PANGO_ELLIPSIZE_END, TEXT);
    }
}

static void draw_calendar(cairo_t *cr, PangoLayout *layout, const IslandPanel *panel,
                          PanelGeometry geometry, double width, guint32 accent)
{
    g_autoptr(GDateTime) now = g_date_time_new_now_local();
    guint year, month;
    shown_month(panel, now, &year, &month);
    const guint today = month_today(now, year, month);
    const guint days = g_date_get_days_in_month(month, year);
    const guint selected = panel->selected_day && panel->selected_day <= days
                           ? panel->selected_day : today ? today : 1;
    const CalendarGeometry g = calendar_geometry(geometry, width);
    const Box grid = g.grid;
    calendar_toolbar(cr, layout, geometry, year, month, selected == today, accent);
    rounded(cr, (Box){grid.x + 5 * g.cell, 85, 2 * g.cell, grid.y + grid.h - 85}, 8);
    ink(cr, TEXT, .028);
    cairo_fill(cr);
    for (guint i = 0; i < G_N_ELEMENTS(short_weekdays); ++i)
        text(layout, cr, short_weekdays[i], (Box){grid.x + g.cell * i, 84, g.cell, 16},
             10, PANGO_WEIGHT_SEMIBOLD, PANGO_ALIGN_CENTER, PANGO_ELLIPSIZE_END,
             i == 6 ? WEEKEND : MUTED);
    rule(cr, grid.x, 100.5, grid.x + grid.w, 100.5, .12);

    g_autoptr(PangoAttrList) digits = pango_attr_list_new();
    pango_attr_list_insert(digits, pango_attr_font_features_new("tnum"));
    pango_layout_set_attributes(layout, digits);
    cairo_save(cr);
    cairo_rectangle(cr, grid.x, grid.y - 1, grid.w, grid.h + 1);
    cairo_clip(cr);
    const double remaining = slide_remaining(panel);
    if (remaining != 0) {
        const guint old_year = panel->previous_year, old_month = panel->previous_month;
        const double direction = remaining > 0 ? 1 : -1;
        cairo_save(cr);
        cairo_translate(cr, grid.w * (remaining - direction), 0);
        calendar_days(cr, layout, panel, g, old_year, old_month,
                      month_today(now, old_year, old_month), 0, 0, accent);
        cairo_restore(cr);
        cairo_translate(cr, grid.w * remaining, 0);
    }
    calendar_days(cr, layout, panel, g, year, month, today, selected, panel->hover_day, accent);
    cairo_restore(cr);
    calendar_detail(cr, layout, panel, g, year, month, selected, today, accent);
    pango_layout_set_attributes(layout, NULL);
}

static void file_icon(cairo_t *cr, double x, double y, guint32 accent)
{
    ink(cr, accent, .95);
    cairo_set_line_width(cr, 1.3);
    cairo_move_to(cr, x + 3, y - 8);
    cairo_line_to(cr, x - 5, y - 8);
    cairo_line_to(cr, x - 5, y + 8);
    cairo_line_to(cr, x + 7, y + 8);
    cairo_line_to(cr, x + 7, y - 4);
    cairo_close_path(cr);
    cairo_move_to(cr, x + 3, y - 8);
    cairo_line_to(cr, x + 3, y - 4);
    cairo_line_to(cr, x + 7, y - 4);
    cairo_stroke(cr);
}

static void draw_empty(cairo_t *cr, PangoLayout *layout, PanelGeometry geometry,
                       guint capacity, gboolean show_paste_hint, guint32 accent)
{
    const Box area = projected_box(geometry, (Box){18.5, 83.5, 299, 158});
    const double cx = area.x + area.w / 2;
    const double dashes[] = {2, 4};
    rounded(cr, area, 17);
    ink(cr, TEXT, .035);
    cairo_fill_preserve(cr);
    ink(cr, accent, .30);
    cairo_set_line_width(cr, 1);
    cairo_set_dash(cr, dashes, G_N_ELEMENTS(dashes), 0);
    cairo_stroke(cr);
    cairo_set_dash(cr, NULL, 0, 0);

    chip(cr, (Box){cx - 21, 104, 42, 42}, 14, accent, .13, .19);
    /* An incoming file over the receiving tray. */
    file_icon(cr, cx - 1, 122, accent);
    ink(cr, accent, .85);
    cairo_move_to(cr, cx - 11, 130);
    cairo_line_to(cr, cx - 11, 135);
    cairo_line_to(cr, cx + 11, 135);
    cairo_line_to(cr, cx + 11, 130);
    cairo_stroke(cr);
    text(layout, cr, "Kéo thả tệp vào đây",
         projected_box(geometry, (Box){30, 156, 276, 23}), 15,
         PANGO_WEIGHT_BOLD, PANGO_ALIGN_CENTER, PANGO_ELLIPSIZE_END, TEXT);
    char note[64];
    g_snprintf(note, sizeof note, "Giữ tối đa %u tệp · Không di chuyển tệp gốc", capacity);
    text(layout, cr, note,
         projected_box(geometry, (Box){30, 183, 276, 19}),
         11, PANGO_WEIGHT_NORMAL, PANGO_ALIGN_CENTER, PANGO_ELLIPSIZE_END, MUTED);
    if (show_paste_hint)
        text(layout, cr, "Hoặc nhấn Ctrl+V để dán",
             projected_box(geometry, (Box){30, 205, 276, 18}),
             11, PANGO_WEIGHT_SEMIBOLD, PANGO_ALIGN_CENTER, PANGO_ELLIPSIZE_END, accent);
}

static void draw_active_drop(cairo_t *cr, PangoLayout *layout, PanelGeometry geometry,
                             gboolean full, guint32 color)
{
    const Box area = projected_box(geometry, (Box){19, 83.5, 298, 158});
    const double cx = area.x + area.w / 2;
    const double dashes[] = {5, 5};
    const double r = ((color >> 16) & 255) / 255.0;
    const double g = ((color >> 8) & 255) / 255.0;
    const double b = (color & 255) / 255.0;

    rounded(cr, area, 17);
    cairo_pattern_t *wash = cairo_pattern_create_linear(0, area.y, 0, area.y + area.h);
    cairo_pattern_add_color_stop_rgba(wash, 0, r, g, b, .19);
    cairo_pattern_add_color_stop_rgba(wash, 1, r, g, b, .06);
    cairo_set_source(cr, wash);
    cairo_fill_preserve(cr);
    cairo_pattern_destroy(wash);
    ink(cr, color, .82);
    cairo_set_line_width(cr, 1.5);
    if (!full)
        cairo_set_dash(cr, dashes, G_N_ELEMENTS(dashes), 0);
    cairo_stroke(cr);
    cairo_set_dash(cr, NULL, 0, 0);

    const double cy = 133;
    chip(cr, (Box){cx - 23, cy - 23, 46, 46}, 15, color, 1, 0);
    ink(cr, DARK_INK, 1);
    cairo_set_line_width(cr, 2);
    if (full) {
        cairo_move_to(cr, cx, cy - 9);
        cairo_line_to(cr, cx, cy + 2);
        cairo_stroke(cr);
        cairo_arc(cr, cx, cy + 8, 1.4, 0, 2 * G_PI);
        cairo_fill(cr);
    } else {
        cairo_move_to(cr, cx, cy - 10);
        cairo_line_to(cr, cx, cy + 3);
        cairo_move_to(cr, cx - 4.5, cy - 1.5);
        cairo_line_to(cr, cx, cy + 3);
        cairo_line_to(cr, cx + 4.5, cy - 1.5);
        cairo_move_to(cr, cx - 10, cy + 3);
        cairo_line_to(cr, cx - 10, cy + 9);
        cairo_line_to(cr, cx + 10, cy + 9);
        cairo_line_to(cr, cx + 10, cy + 3);
        cairo_stroke(cr);
    }

    text(layout, cr, full ? "Khay đã đầy" : "Thả tệp vào đây",
         (Box){area.x + 12, 163, area.w - 24, 26}, 19, PANGO_WEIGHT_BOLD,
         PANGO_ALIGN_CENTER, PANGO_ELLIPSIZE_END, TEXT);
    text(layout, cr, full ? "Bỏ bớt tệp trong khay rồi thử lại" : "Tệp gốc vẫn ở vị trí cũ",
         (Box){area.x + 12, 193, area.w - 24, 18}, 11.5, PANGO_WEIGHT_MEDIUM,
         PANGO_ALIGN_CENTER, PANGO_ELLIPSIZE_END, full ? color : MUTED);
}

static void shelf_thumbnail(cairo_t *cr, cairo_surface_t *image, Box box, guint32 accent)
{
    double w = 0, h = 0;
    if (image && cairo_surface_status(image) == CAIRO_STATUS_SUCCESS &&
        cairo_surface_get_type(image) == CAIRO_SURFACE_TYPE_IMAGE) {
        w = cairo_image_surface_get_width(image);
        h = cairo_image_surface_get_height(image);
    }
    chip(cr, box, 6, accent, .10, .17);
    if (w <= 0 || h <= 0) {
        file_icon(cr, box.x + box.w / 2 - 1, box.y + box.h / 2, accent);
        return;
    }
    const double scale = MAX(box.w / w, box.h / h);
    cairo_save(cr);
    rounded(cr, box, 6);
    cairo_clip(cr);
    cairo_translate(cr, box.x + (box.w - w * scale) / 2,
                    box.y + (box.h - h * scale) / 2);
    cairo_scale(cr, scale, scale);
    cairo_set_source_surface(cr, image, 0, 0);
    cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BILINEAR);
    cairo_paint(cr);
    cairo_restore(cr);
}

static void shelf_row_button(cairo_t *cr, Box box, IslandShelfAction action,
                             gboolean active, guint32 accent)
{
    cairo_save(cr);
    cairo_translate(cr, box.x + box.w / 2, box.y + box.h / 2);
    if (action == SHELF_SELECT)
        chip(cr, (Box){-7, -7, 14, 14}, 4, active ? accent : TEXT,
             active ? 1 : .03, active ? .95 : .44);
    else if (active)
        chip(cr, (Box){-10, -10, 20, 20}, 6, accent, .12, .24);
    ink(cr, active ? (action == SHELF_SELECT ? DARK_INK : accent) :
            (action == SHELF_REMOVE ? MUTED : TEXT), active ? 1 : .83);
    cairo_set_line_width(cr, 1.3);
    switch (action) {
    case SHELF_SELECT:
        if (active) {
            cairo_move_to(cr, -3.5, 0);
            cairo_line_to(cr, -1, 2.5);
            cairo_line_to(cr, 3.5, -2.5);
        }
        break;
    case SHELF_PIN:
        cairo_rotate(cr, G_PI / 4);
        cairo_move_to(cr, -3, -5);
        cairo_line_to(cr, 3, -5);
        cairo_line_to(cr, 2, 0);
        cairo_line_to(cr, 4, 2);
        cairo_line_to(cr, -4, 2);
        cairo_line_to(cr, -2, 0);
        cairo_close_path(cr);
        cairo_move_to(cr, 0, 2);
        cairo_line_to(cr, 0, 6);
        break;
    case SHELF_OPEN:
        cairo_move_to(cr, 0, -4);
        cairo_line_to(cr, -5, -4);
        cairo_line_to(cr, -5, 5);
        cairo_line_to(cr, 4, 5);
        cairo_line_to(cr, 4, 0);
        cairo_move_to(cr, -.5, .5);
        cairo_line_to(cr, 5, -5);
        cairo_move_to(cr, 1, -5);
        cairo_line_to(cr, 5, -5);
        cairo_line_to(cr, 5, -1);
        break;
    case SHELF_FOLDER:
        cairo_move_to(cr, -6, -4);
        cairo_line_to(cr, -2, -4);
        cairo_line_to(cr, 0, -2);
        cairo_line_to(cr, 6, -2);
        cairo_line_to(cr, 6, 5);
        cairo_line_to(cr, -6, 5);
        cairo_close_path(cr);
        break;
    case SHELF_REMOVE:
        cairo_move_to(cr, -3.5, -3.5);
        cairo_line_to(cr, 3.5, 3.5);
        cairo_move_to(cr, 3.5, -3.5);
        cairo_line_to(cr, -3.5, 3.5);
        break;
    default:
        break;
    }
    cairo_stroke(cr);
    cairo_restore(cr);
}

static void draw_shelf(cairo_t *cr, PangoLayout *layout, const IslandPanel *panel,
                       PanelGeometry geometry, guint32 accent)
{
    const gboolean show_inputs = !panel->drop_active && (!panel->no_shelf_add || !panel->no_shelf_paste);
    const double title_end = show_inputs ? SHELF_ADD_X - 6 : 169;
    const Box heading = projected_box(geometry, (Box){18, 48, title_end - 18, 28});
    text(layout, cr, heading.w < 140 ? "Tệp" : "Tệp trong khay", heading,
         17, PANGO_WEIGHT_BOLD,
         PANGO_ALIGN_LEFT, PANGO_ELLIPSIZE_END, TEXT);
    const guint capacity = shelf_capacity(panel);
    const gboolean full = panel->count >= capacity;
    const guint32 drop_color = panel->drop_active && full ? 0xffab9d : accent;
    const double count_x = panel->drop_active ? 275 : 176;
    const Box count = projected_box(geometry, (Box){count_x, 49, 43, 26});
    chip(cr, count, 8, drop_color, .12, .19);
    char usage[16];
    g_snprintf(usage, sizeof usage, "%u / %u", panel->count, capacity);
    text(layout, cr, usage, count, 10.5, PANGO_WEIGHT_SEMIBOLD, PANGO_ALIGN_CENTER,
         PANGO_ELLIPSIZE_END, drop_color);
    if (panel->drop_active) {
        draw_active_drop(cr, layout, geometry, full, drop_color);
        return;
    }
    for (guint i = 0; i < G_N_ELEMENTS(SHELF_TOOLBAR); ++i) {
        const ShelfButton button = SHELF_TOOLBAR[i];
        if (!shelf_toolbar_visible(panel, button.action))
            continue;
        const Box b = projected_box(geometry, button.box);
        const gboolean enabled = shelf_toolbar_enabled(panel, button.action);
        cairo_push_group(cr);
        const gboolean input = button.action == SHELF_ADD || button.action == SHELF_PASTE;
        chip(cr, (Box){b.x + 1, b.y, b.w - 2, b.h}, 8, input ? accent : TEXT,
             input ? .08 : .055, input ? .22 : .10);
        if (button.action == SHELF_ADD) {
            const double cx = b.x + b.w / 2, cy = b.y + b.h / 2;
            cairo_move_to(cr, cx - 4.5, cy);
            cairo_line_to(cr, cx + 4.5, cy);
            cairo_move_to(cr, cx, cy - 4.5);
            cairo_line_to(cr, cx, cy + 4.5);
            ink(cr, accent, 1);
            cairo_set_line_width(cr, 1.5);
            cairo_stroke(cr);
        } else if (button.action == SHELF_PASTE)
            text(layout, cr, "Dán", b, 10.5, PANGO_WEIGHT_SEMIBOLD, PANGO_ALIGN_CENTER,
                 PANGO_ELLIPSIZE_END, accent);
        else if (button.action == SHELF_CLEAR)
            text(layout, cr, "Bỏ hết", b, 10, PANGO_WEIGHT_SEMIBOLD, PANGO_ALIGN_CENTER,
                 PANGO_ELLIPSIZE_END, TEXT);
        else
            chevron(cr, b, button.action == SHELF_PREV ? -1 : 1);
        cairo_pop_group_to_source(cr);
        cairo_paint_with_alpha(cr, enabled ? 1 : .35);
    }

    if (!panel->count) {
        draw_empty(cr, layout, geometry, capacity, !panel->no_shelf_paste, accent);
        return;
    }

    const guint offset = shelf_offset(panel);
    for (guint slot = 0; slot < ISLAND_SHELF_ROWS && offset + slot < panel->count; ++slot) {
        const guint i = offset + slot;
        const Box row = projected_box(geometry, row_box(slot));
        const gboolean selected = panel->selected[i];
        chip(cr, row, 9, selected ? accent : TEXT,
             selected ? .105 : .048, selected ? .34 : .09);
        shelf_thumbnail(cr, panel->thumbnails[i], (Box){49, row.y + 4, 28, 28}, accent);
        g_autofree char *base = g_file_get_basename(panel->files[i]);
        g_autofree char *label = base ? g_filename_display_name(base) : NULL;
        const Box labels = projected_box(geometry,
                                        (Box){SHELF_LABEL_X, row.y, SHELF_ACTION_X - SHELF_LABEL_X - 7, row.h});
        text(layout, cr, label ? label : "Tệp", (Box){labels.x, labels.y + 3, labels.w, 16},
             12, PANGO_WEIGHT_SEMIBOLD, PANGO_ALIGN_LEFT, PANGO_ELLIPSIZE_MIDDLE, TEXT);
        text(layout, cr, panel->details[i] ? panel->details[i] : "Tệp",
             (Box){labels.x, labels.y + 19, labels.w, 13},
             9.5, PANGO_WEIGHT_MEDIUM, PANGO_ALIGN_LEFT, PANGO_ELLIPSIZE_END, MUTED);
        const double split = projected_x(geometry, SHELF_ACTION_X - 4) + .5;
        rule(cr, split, row.y + 9, split, row.y + row.h - 9, .12);
        for (guint j = 0; j < G_N_ELEMENTS(SHELF_BUTTONS); ++j) {
            const ShelfButton button = SHELF_BUTTONS[j];
            shelf_row_button(cr, projected_box(geometry, shelf_button_box(button, slot)),
                             button.action, button.action == SHELF_PIN ? panel->pinned[i] :
                             button.action == SHELF_SELECT && selected, accent);
        }
    }
}

void island_panel_draw(cairo_t *cr, const IslandPanel *panel, gboolean calendar,
                       double width, guint32 accent)
{
    if (width <= 0)
        return;

    cairo_save(cr);
    /* Keep the caller's capsule clip, and never paint its header. */
    cairo_new_path(cr);
    cairo_rectangle(cr, 0, BODY_TOP, width, (calendar ? ISLAND_CALENDAR_HEIGHT : SHELF_HEIGHT) - BODY_TOP);
    cairo_clip(cr);
    const PanelGeometry geometry = panel_geometry(width);
    cairo_translate(cr, geometry.offset, 0);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
    cairo_set_dash(cr, NULL, 0, 0);
    g_autoptr(PangoLayout) layout = pango_cairo_create_layout(cr);
    pango_layout_set_single_paragraph_mode(layout, TRUE);
    pango_layout_set_auto_dir(layout, FALSE);
    accent = bright_accent(accent);
    if (calendar)
        draw_calendar(cr, layout, panel, geometry, width, accent);
    else
        draw_shelf(cr, layout, panel, geometry, accent);
    cairo_restore(cr);
}
