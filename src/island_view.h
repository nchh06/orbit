#ifndef ISLAND_VIEW_H
#define ISLAND_VIEW_H

#include <cairo.h>
#include <glib.h>

#include "island_audio.h"
#include "island_media.h"
#include "island_panel.h"
#include "island_quick.h"

typedef enum { PAGE_HOME, PAGE_CALENDAR, PAGE_SHELF, PAGE_NOTIFICATIONS, PAGE_QUICK, PAGE_TIME } IslandPage;

enum { ISLAND_NOTICE_ROWS = 3, ISLAND_NOTICE_ACTIONS = 8 };

typedef struct {
    const char *app, *title, *body, *time;
    const char *actions[ISLAND_NOTICE_ACTIONS]; /* In backend order; never infer from body. */
    cairo_surface_t *icon;
    guint action_count;
    gboolean action, unread, pending;
} IslandNoticeRow;

typedef enum {
    ISLAND_NOTICE_LIST,
    ISLAND_NOTICE_MORE,
    ISLAND_NOTICE_DETAILS,
    ISLAND_NOTICE_PENDING,
    ISLAND_NOTICE_FOCUSED,
    ISLAND_NOTICE_LAUNCH_REQUESTED,
    ISLAND_NOTICE_UNCONFIRMED,
    ISLAND_NOTICE_UNAVAILABLE
} IslandNoticeMode;

enum {
    NOTICE_BELL = 1, NOTICE_CLEAR, NOTICE_PREV, NOTICE_NEXT,
    NOTICE_BODY = 10, NOTICE_DELETE = 20, NOTICE_MORE = 30,
    NOTICE_ACTION = 40, NOTICE_BACK = NOTICE_ACTION + ISLAND_NOTICE_ROWS * ISLAND_NOTICE_ACTIONS
};

#define ISLAND_SOURCE_ROWS 3

typedef struct {
    const char *label, *detail;
    gboolean active, playing;
} IslandSourceRow;

typedef enum {
    ISLAND_AUDIO_FEEDBACK_NONE,
    ISLAND_AUDIO_FEEDBACK_OUTPUT,
    ISLAND_AUDIO_FEEDBACK_INPUT,
} IslandAudioFeedback;

typedef enum {
    ISLAND_PERFORMANCE_GAUGES,
    ISLAND_PERFORMANCE_MINIMAL,
} IslandPerformanceStyle;

enum { ISLAND_PERFORMANCE_METRIC_COUNT = 4 };

typedef struct {
    /* An explicit empty CSV disables the card; zero-init inherits the default. */
    gboolean specified;
    guint count;
    IslandMetric items[ISLAND_PERFORMANCE_METRIC_COUNT];
} IslandPerformanceOrder;
/* Zero keeps each style's palette; explicit RGB uses the theme parser's tag. */
typedef struct {
    guint32 cpu, ram, cpu_temp, gpu;
} IslandPerformanceColors;

typedef struct {
    double x, y, width, height;
    double radius;
    double expansion;    /* 0.0 collapsed, 1.0 expanded. */
    double elapsed;      /* Monotonic animation time, in seconds. */
    gboolean demo_media;
    const char *date_time;
    const char *expanded_clock; /* HH:mm, or NULL for the original header. */
    IslandMediaSnapshot media;
    IslandAudioSnapshot audio;
    IslandAudioFeedback audio_feedback;
    guint32 accent;
    /* 0 keeps the default; encode explicit colors as 0x01000000 | RGB.
     * accent_rgb takes precedence over accent, including cover-derived colors. */
    guint32 background_rgb, accent_rgb;
    const char *font_family, *clock_font, *font_weight;
    int font_scale;
    const char *cover_shape;
    int cover_scale, cover_radius;
    double cover_hover, cover_angle;
    gboolean cover_vinyl;
    cairo_surface_t *cover_blur; /* Borrowed from the current local artwork. */
    cairo_surface_t *cover;
    cairo_surface_t *player_icon;
    double surface_opacity; /* 0 means the default (opaque) for standalone scene fixtures. */
    gboolean hide_border;
    gboolean elastic_motion;
    gboolean dynamic_motion;
    double music_progress; /* Dynamic compact content: 0.0 idle, 1.0 music. */
    int display_kind, display_mode; /* Orbit display enums; zero preserves automatic rendering. */
    gboolean pin_store_failed;
    guint display_available; /* (1u << kind), including Auto; zero hides the Home row. */
    int display_selected, display_intent_mode; /* Raw Orbit display selection and mode. */
    int display_cpu, display_ram, display_temp, display_gpu; /* Percentages, except temp in °C; < 0 unavailable. */
    IslandPerformanceStyle compact_performance_style;
    IslandPerformanceOrder compact_performance_order;
    IslandPerformanceColors performance_colors;
    gboolean display_gauges_animated;
    double display_cpu_gauge, display_ram_gauge; /* Interpolated percentages, not the numerical labels. */
    gboolean round_top; /* Floating when away from the top edge. */
    gboolean shadow, no_calendar, no_file_shelf;
    gboolean show_battery, on_ac;
    int battery_percent; /* -1 if unavailable */
    IslandPage previous_page;
    double page_progress; /* Linear: 0 outgoing, 1 settled. */
    gboolean page_transition; /* An expanded page switch is in progress. */
    IslandPage page;
    IslandPage page_order[6]; /* Complete permutation, or all zero for the default. */
    const IslandPanel *panel;
    /* Banner replaces all other content; NULL title and body show only identity. */
    const char *app_name, *app_title, *app_body;
    cairo_surface_t *app_icon; /* Optional borrowed Cairo image surface. */
    gboolean app_action, banner_close;
    const char *system_notice;
    const char *expanded_notice; /* Borrowed transient status; only drawn fully expanded. */
    gboolean brightness_notice; /* Only used when system_notice is set. */
    int brightness_percent;
    gboolean has_brightness;
    int screen_percent; /* Expanded Home; independent of the compact HUD. */
    gboolean auto_sliders; /* Expanded Home: sliders reveal on hover. */
    int slider_kind; /* 0 none, 1 volume, 2 brightness. */
    double slider_progress; /* 0 hidden, 1 fully revealed. */
    cairo_rectangle_t hover_button; /* Scene-local bounds; width 0 disables. */
    double button_press; /* 0 resting, 1 pressed. */
    const char *lyric;
    cairo_surface_t *previous_cover;
    double cover_progress; /* 1 settled; ignored without previous_cover. */
    gboolean tab_sources, sources_open, sources_loading;
    const IslandSourceRow *sources;
    int source_count, source_offset; /* Offset is the absolute index of the first row. */
    gboolean time_tools, agenda_enabled;
    gboolean timer_active, timer_running, timer_done, timer_break;
    int time_mode; /* 0 countdown, 1 stopwatch, 2 Pomodoro, 3 agenda. */
    int timer_mode, timer_seconds; /* Active timer mode, or selected timer if idle. */
    double timer_progress;
    const char *agenda_status, *agenda_next, *agenda_lines[3];
    const char *agenda_heading;
    gboolean agenda_holidays;
    gboolean notification_center;
    const IslandNoticeRow *notices; /* Only the visible rows; NULL title and body hide content. */
    int notice_count, notice_offset, notice_unread; /* Total, first visible index, total unread. */
    IslandNoticeMode notice_mode;
    int notice_slot, notice_focus; /* Detail slot and focused hit code (0 means none). */
    const IslandQuick *quick; /* NULL hides the Quick Tools shortcut. */
} IslandScene;

typedef enum {
    ISLAND_HIT_BODY,
    ISLAND_HIT_TOGGLE,
    ISLAND_HIT_PREVIOUS,
    ISLAND_HIT_NEXT,
    ISLAND_HIT_SEEK,
    ISLAND_HIT_VOLUME,
    ISLAND_HIT_OUTPUT_MUTE,
    ISLAND_HIT_INPUT_MUTE,
    ISLAND_HIT_BRIGHTNESS,
    ISLAND_HIT_PLAYER,
    ISLAND_HIT_RAISE,
    ISLAND_HIT_SHUFFLE,
    ISLAND_HIT_LOOP,
} IslandHit;

void island_view_draw(cairo_t *cr, const IslandScene *scene);
gboolean island_view_cover_hit(const IslandScene *s, double x, double y);
/* Absolute row index, or -1 (ignore), -2 (close), -3 (previous), -4 (next). */
int island_view_source_hit(const IslandScene *s, double x, double y);
/* Surface coordinates: -1 ignore, 0 open, 2–5 modes, 6 toggle,
 * 7 reset, 8 minus one minute, 9 plus one minute. */
int island_view_time_hit(const IslandScene *s, double x, double y);
/* Surface coordinates; 0 means no control. Secondary codes are NOTICE_ACTION + i*8 + index. */
int island_view_notice_hit(const IslandScene *s, double x, double y);
/* Step through the same visible controls in reading order, wrapping at the ends. */
int island_view_notice_focus_step(const IslandScene *s, int direction);
gboolean island_view_notice_focusable(const IslandScene *s, int hit);
gboolean island_view_banner_close_hit(const IslandScene *s, double x, double y);
/* Expanded Home buttons at surface coordinates. */
gboolean island_view_shelf_hit(const IslandScene *s, double x, double y);
gboolean island_view_quick_hit(const IslandScene *s, double x, double y);
gboolean island_view_settings_hit(const IslandScene *s, double x, double y);
/* Localized accessible name for the Settings shortcut. */
const char *island_view_settings_label(void);
/* Surface coordinates: action index in IslandQuick.enabled, or -1. */
int island_view_quick_action(const IslandScene *s, double x, double y);
gboolean island_view_nav_hit(const IslandScene *s, double x, double y, IslandPage *page);
/* Zero-based position in the configured order, including disabled pages. */
IslandPage island_view_page_at(const IslandScene *s, guint position);
gboolean island_view_page_enabled(const IslandScene *s, IslandPage page);
double island_view_page_offset(const IslandScene *s);
double island_view_side_inset(const IslandScene *scene, double y);
gboolean island_view_contains(const IslandScene *scene, double x, double y);
IslandHit island_view_hit(const IslandScene *scene, double x, double y,
                          double *fraction);
/* Expanded Home, surface coordinates: -1 none, 0–5 display kind, 6 pin/unpin. */
enum { DISPLAY_PIN = 6 };
int island_view_display_hit(const IslandScene *s, double x, double y);
const IslandPerformanceOrder *island_view_performance_order(const IslandScene *s);
int island_view_performance_count(const IslandScene *s);
/* Surface coordinates: 0 none, 1 volume, 2 brightness. */
int island_view_slider_hover(const IslandScene *s, double x, double y);
/* Center of a visible auto-slider icon in scene-local coordinates. */
gboolean island_view_slider_icon(const IslandScene *s, int kind, double *cx, double *cy);
/* Actionable button at surface coordinates; optional output is scene-local. */
gboolean island_view_button_at(const IslandScene *s, double x, double y, cairo_rectangle_t *bounds);
double island_view_volume_fraction(const IslandScene *scene, double x);
/* Hit fraction is NAN for the sun/label (scroll only). This maps a drag in surface coords. */
double island_view_brightness_fraction(const IslandScene *scene, double x);
double island_view_seek_fraction(const IslandScene *scene, double x);

#endif
