#ifndef ISLAND_PANEL_H
#define ISLAND_PANEL_H

#include <cairo.h>
#include <gio/gio.h>

enum { ISLAND_PANEL_FILE_LIMIT = 4, ISLAND_SHELF_MAX = 16, ISLAND_SHELF_ROWS = 4 };
enum { ISLAND_CALENDAR_HEIGHT = 344 };

typedef enum {
    SHELF_NONE,
    SHELF_SELECT,
    SHELF_PIN,
    SHELF_OPEN,
    SHELF_FOLDER,
    SHELF_REMOVE,
    SHELF_CLEAR,
    SHELF_PREV,
    SHELF_NEXT,
    SHELF_ADD,
    SHELF_PASTE,
} IslandShelfAction;

/* Zero-initialize before first use. The shelf owns references, not files. */
typedef struct {
    guint count;
    guint capacity; /* Zero uses ISLAND_PANEL_FILE_LIMIT. */
    guint offset; /* First visible index in the pinned-first list. */
    gboolean drop_active; /* Set by the drop target while a drag is over the shelf. */
    gboolean no_shelf_add, no_shelf_paste; /* Hide the corresponding input actions. */
    GFile *files[ISLAND_SHELF_MAX];
    gboolean pinned[ISLAND_SHELF_MAX], selected[ISLAND_SHELF_MAX];
    char *details[ISLAND_SHELF_MAX]; /* Owned, optional UTF-8 display strings. */
    cairo_surface_t *thumbnails[ISLAND_SHELF_MAX]; /* Owned, optional image surfaces. */
    guint year, month; /* Both zero follows the current local month. */
    guint holiday_groups;
    guint selected_day; /* Zero selects today, or day 1 outside this month. */
    guint hover_day; /* Zero when the pointer is outside a day. */
    guint previous_year, previous_month;
    int slide_direction; /* +1 toward the next month, -1 toward the previous, 0 off. */
    double slide_progress; /* 0..1, from previous month to current month. */
    gboolean lunar_dates;
    const char *events[2]; /* Borrowed display strings for the selected day only. */
} IslandPanel;

void island_panel_clear(IslandPanel *panel);
/* TRUE if a new native file reference was added. */
gboolean island_panel_add(IslandPanel *panel, GFile *file);
/* Transfer none. Drag area only. Coordinates are for the 336 × 256 capsule. */
GFile *island_panel_file_at(const IslandPanel *panel, double x, double y);
/* Coordinates are for the 336 × 256 capsule; index is absolute, or G_MAXUINT
   when the hit does not belong to a file. Passing NULL for index is allowed. */
IslandShelfAction island_panel_shelf_hit(const IslandPanel *panel, double x, double y,
                                         guint *index);
/* Mutate the shelf only. The caller handles opening files/folders, adding via
   the picker, and pasting from the clipboard. */
void island_panel_shelf_action(IslandPanel *panel, IslandShelfAction action, guint index);
void island_panel_click(IslandPanel *panel, gboolean calendar, double x, double y);
/* Convert rendered local x to the standard 336px coordinate used for hits. Pass
   the current drawing width; y is unchanged. The result is not clamped. */
double island_panel_local_x(double x, double width);
/* Calendar day from actual rendered local x, without island_panel_local_x().
   Returns zero outside the visible days of the current grid. */
guint island_panel_day_at(const IslandPanel *panel, double x, double y, double width);
/* Highlight bounds in rendered panel coordinates, excluding the page offset. */
gboolean island_panel_button_at(const IslandPanel *panel, gboolean calendar,
                                double x, double y, double width, cairo_rectangle_t *bounds);
/* Body only (y >= 40). */
void island_panel_draw(cairo_t *cr, const IslandPanel *panel, gboolean calendar,
                       double width, guint32 accent);

#endif
