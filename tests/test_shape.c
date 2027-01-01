#include "island_holidays.h"
#include "island_view.h"
#include "orbit_display.h"

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(condition) do { \
    if (!(condition)) { \
        fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #condition); \
        exit(EXIT_FAILURE); \
    } \
} while (0)

static uint32_t pixel_at(cairo_surface_t *image, int x, int y)
{
    const unsigned char *row = cairo_image_surface_get_data(image)
                               + y * cairo_image_surface_get_stride(image);
    uint32_t pixel;
    memcpy(&pixel, row + x * sizeof pixel, sizeof pixel);
    return pixel;
}

static unsigned alpha_at(cairo_surface_t *image, int x, int y)
{
    return pixel_at(image, x, y) >> 24;
}

static unsigned green_at(cairo_surface_t *image, int x, int y)
{
    return (pixel_at(image, x, y) >> 8) & 255;
}

static cairo_surface_t *render_scene(const IslandScene *s)
{
    cairo_surface_t *image = cairo_image_surface_create(CAIRO_FORMAT_ARGB32,
        (int)ceil(s->x + s->width) + 2, (int)ceil(s->y + s->height) + 2);
    cairo_t *cr = cairo_create(image);
    island_view_draw(cr, s);
    CHECK(cairo_status(cr) == CAIRO_STATUS_SUCCESS);
    cairo_destroy(cr);
    cairo_surface_flush(image);
    return image;
}

static int region_changes(cairo_surface_t *a, cairo_surface_t *b,
                          int x0, int y0, int x1, int y1)
{
    int changes = 0;
    for (int y = y0; y < y1; ++y)
        for (int x = x0; x < x1; ++x)
            changes += pixel_at(a, x, y) != pixel_at(b, x, y);
    return changes;
}

static void check_capsule(const IslandScene *s, gboolean clear_top, gboolean clear_bottom)
{
    int left = (int)s->x, right = (int)(s->x + s->width) - 1;
    int top = (int)s->y, bottom = (int)(s->y + s->height) - 1;
    int center = (left + right) / 2;
    cairo_surface_t *image = render_scene(s);

    CHECK(alpha_at(image, left, top) == (clear_top ? 0 : 255));
    CHECK(alpha_at(image, right, top) == (clear_top ? 0 : 255));
    CHECK(alpha_at(image, left, bottom) == (clear_bottom ? 0 : 255));
    CHECK(alpha_at(image, right, bottom) == (clear_bottom ? 0 : 255));
    CHECK(alpha_at(image, center, top) == 255);
    CHECK(alpha_at(image, center, bottom) == 255);
    CHECK(alpha_at(image, center, top - 1) == 0);
    CHECK(alpha_at(image, center, bottom + 1) == 0);
    CHECK(alpha_at(image, left - 1, (top + bottom) / 2) == 0);
    CHECK(alpha_at(image, right + 1, (top + bottom) / 2) == 0);

    CHECK(island_view_contains(s, left + .5, top + .5) == !clear_top);
    CHECK(island_view_contains(s, right + .5, top + .5) == !clear_top);
    CHECK(island_view_contains(s, left + .5, bottom + .5) == !clear_bottom);
    CHECK(island_view_contains(s, right + .5, bottom + .5) == !clear_bottom);
    CHECK(island_view_contains(s, center + .5, top + .5));
    CHECK(island_view_contains(s, center + .5, bottom + .5));
    CHECK(!island_view_contains(s, center, top - .1));
    CHECK(!island_view_contains(s, center, bottom + 1));
    CHECK(!island_view_contains(s, left - .1, (top + bottom) / 2));
    CHECK(!island_view_contains(s, right + 1, (top + bottom) / 2));
    cairo_surface_destroy(image);
}

static void check_dynamic_content(void)
{
    IslandScene s = {
        .width = 248, .height = 44, .radius = 28,
        .dynamic_motion = TRUE, .hide_border = TRUE, .page_progress = 1,
        .date_time = "21:48", .media = {.has_player = TRUE, .playing = TRUE,
                                        .can_toggle = TRUE, .title = "Music"},
    };
    CHECK(island_view_hit(&s, 218, 22, NULL) == ISLAND_HIT_BODY);
    cairo_surface_t *clock = render_scene(&s);
    s.music_progress = 1;
    CHECK(island_view_hit(&s, 218, 22, NULL) == ISLAND_HIT_TOGGLE);
    cairo_surface_t *playing = render_scene(&s);
    CHECK(region_changes(clock, playing, 15, 6, 57, 39) > 100);
    CHECK(region_changes(clock, playing, 203, 6, 234, 39) > 50);
    cairo_surface_destroy(playing);
    cairo_surface_destroy(clock);

    /* The cover is still visible after the compact play button has gone. */
    s.width = 360;
    s.height = 138;
    s.expansion = .44;
    CHECK(island_view_hit(&s, 330, 24, NULL) == ISLAND_HIT_BODY);
    cairo_surface_t *opening = render_scene(&s);
    s.media.has_player = s.media.playing = FALSE;
    cairo_surface_t *idle = render_scene(&s);
    CHECK(region_changes(opening, idle, 16, 20, 144, 124) > 100);
    cairo_surface_destroy(idle);
    cairo_surface_destroy(opening);
}

static void check_compact_clock_minutes(void)
{
    const char *labels[] = {"Thứ Sáu 01/01 · 08:17", "Friday 01/01 · 08:17"};
    for (guint i = 0; i < G_N_ELEMENTS(labels); ++i) {
        IslandScene s = {
            .width = 192, .height = 36, .radius = 18, .round_top = TRUE,
            .page_progress = 1, .hide_border = TRUE, .date_time = labels[i],
            .clock_font = "monospace", .font_scale = 120,
        };
        /* Both labels exceed the text width at 120% in a monospace font. */
        for (int pinned = 0; pinned <= 1; ++pinned) {
            s.width = pinned ? 220 : 192;
            s.display_kind = pinned ? ORBIT_DISPLAY_CLOCK : ORBIT_DISPLAY_AUTO;
            s.display_mode = pinned ? ORBIT_DISPLAY_MODE_PINNED : ORBIT_DISPLAY_MODE_AUTO;
            s.date_time = labels[i];
            cairo_surface_t *clock = render_scene(&s);
            s.date_time = "08:17";
            cairo_surface_t *time_only = render_scene(&s);
            CHECK(region_changes(clock, time_only, 0, 0, s.width, s.height) == 0);
            s.date_time = "08:13";
            cairo_surface_t *earlier = render_scene(&s);
            CHECK(region_changes(clock, earlier, 0, 0, s.width, s.height) > 0);
            cairo_surface_destroy(earlier);
            cairo_surface_destroy(time_only);
            cairo_surface_destroy(clock);
        }

        /* When there is room, keep the full label instead of dropping the date. */
        s.width = 248;
        s.display_kind = ORBIT_DISPLAY_AUTO;
        s.display_mode = ORBIT_DISPLAY_MODE_AUTO;
        s.date_time = labels[i];
        cairo_surface_t *full = render_scene(&s);
        s.date_time = "08:17";
        cairo_surface_t *time_only = render_scene(&s);
        CHECK(region_changes(full, time_only, 0, 0, s.width, s.height) > 100);
        cairo_surface_destroy(time_only);
        cairo_surface_destroy(full);
    }
}

static void check_display_selection(void)
{
    IslandScene s = {
        .width = 248, .height = 44, .radius = 22, .round_top = TRUE,
        .hide_border = TRUE, .dynamic_motion = TRUE, .page_progress = 1,
        .date_time = "21:48", .music_progress = 1, .accent = 0x64edaf,
        .media = {.has_player = TRUE, .playing = TRUE, .can_toggle = TRUE,
                  .title = "One more song"},
        .audio = {.has_output = TRUE, .output_volume = .5},
    };
    s.cover = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 8, 8);
    cairo_t *cover = cairo_create(s.cover);
    cairo_set_source_rgb(cover, .4, .6, .8);
    cairo_paint(cover);
    cairo_destroy(cover);
    cairo_surface_t *auto_media = render_scene(&s);
    CHECK(island_view_cover_hit(&s, 34, 22));
    s.display_mode = ORBIT_DISPLAY_MODE_PINNED;
    cairo_surface_t *auto_with_mode = render_scene(&s);
    CHECK(region_changes(auto_media, auto_with_mode, 0, 0, 248, 44) == 0);
    cairo_surface_destroy(auto_with_mode);

    s.display_kind = ORBIT_DISPLAY_CLOCK;
    s.time_tools = s.timer_active = s.timer_running = TRUE;
    s.timer_seconds = 42;
    s.timer_progress = .4;
    CHECK(island_view_hit(&s, 218, 22, NULL) == ISLAND_HIT_BODY);
    CHECK(!island_view_cover_hit(&s, 34, 22));
    cairo_surface_t *pinned = render_scene(&s);
    s.music_progress = 0;
    s.media.has_player = FALSE;
    s.timer_seconds = 99;
    cairo_surface_t *same_clock = render_scene(&s);
    CHECK(region_changes(pinned, same_clock, 0, 0, 248, 44) == 0);
    cairo_surface_destroy(same_clock);
    s.display_mode = ORBIT_DISPLAY_MODE_MANUAL;
    cairo_surface_t *manual = render_scene(&s);
    CHECK(region_changes(pinned, manual, 228, 14, 242, 30) > 10);
    CHECK(region_changes(pinned, manual, 0, 0, 228, 44) == 0);
    cairo_surface_destroy(manual);
    cairo_surface_destroy(pinned);

    s.display_kind = ORBIT_DISPLAY_MEDIA;
    s.media.has_player = TRUE;
    s.media.playing = FALSE;
    CHECK(island_view_hit(&s, 218, 22, NULL) == ISLAND_HIT_TOGGLE);
    CHECK(island_view_cover_hit(&s, 34, 22));
    cairo_surface_t *paused = render_scene(&s);
    CHECK(region_changes(auto_media, paused, 54, 14, 170, 30) > 50); /* track title */
    s.media.playing = TRUE;
    cairo_surface_t *playing = render_scene(&s);
    CHECK(region_changes(paused, playing, 210, 14, 227, 30) > 30); /* play vs pause */
    s.media.can_toggle = FALSE;
    CHECK(island_view_hit(&s, 218, 22, NULL) == ISLAND_HIT_BODY);
    s.media.can_toggle = TRUE;
    cairo_surface_destroy(paused);
    cairo_surface_destroy(playing);
    cairo_surface_destroy(auto_media);

    /* Both renderer and hit-test must respect the visible overlay. */
    s.display_mode = ORBIT_DISPLAY_MODE_PINNED;
    for (int overlay = 0; overlay < 3; ++overlay) {
        s.display_kind = ORBIT_DISPLAY_MEDIA;
        s.audio_feedback = overlay == 0 ? ISLAND_AUDIO_FEEDBACK_OUTPUT : ISLAND_AUDIO_FEEDBACK_NONE;
        s.system_notice = overlay == 1 ? "Battery low" : NULL;
        s.app_name = overlay == 2 ? "Orbit" : NULL;
        if (s.app_name)
            s.height = 86;
        CHECK(island_view_hit(&s, 218, 22, NULL) == ISLAND_HIT_BODY);
        CHECK(!island_view_cover_hit(&s, 34, 22));
        cairo_surface_t *over_media = render_scene(&s);
        s.display_kind = ORBIT_DISPLAY_PERFORMANCE;
        s.display_cpu = 44;
        s.display_ram = 50;
        cairo_surface_t *over_performance = render_scene(&s);
        CHECK(region_changes(over_media, over_performance, 0, 0, 248, (int)s.height) == 0);
        cairo_surface_destroy(over_performance);
        cairo_surface_destroy(over_media);
    }
    s.app_name = NULL;
    s.width = 192;
    s.height = 36;
    s.radius = 18;

    s.display_kind = ORBIT_DISPLAY_TIMER;
    s.timer_seconds = 45;
    cairo_surface_t *timer = render_scene(&s);
    s.timer_seconds = 33;
    cairo_surface_t *later = render_scene(&s);
    CHECK(region_changes(timer, later, 35, 7, 88, 22) > 20);
    cairo_surface_destroy(later);
    cairo_surface_destroy(timer);

    const IslandNoticeRow private_row = {.title = "Private title", .body = "Private body"};
    s.notification_center = TRUE;
    s.display_kind = ORBIT_DISPLAY_NOTIFICATIONS;
    cairo_surface_t *zero_unread = render_scene(&s);
    s.notices = &private_row;
    s.notice_count = 1;
    cairo_surface_t *read_item = render_scene(&s);
    CHECK(region_changes(zero_unread, read_item, 0, 0, 192, 36) == 0);
    s.notice_unread = 1;
    cairo_surface_t *one_unread = render_scene(&s);
    CHECK(region_changes(zero_unread, one_unread, 46, 18, 150, 34) > 10);
    cairo_surface_destroy(one_unread);
    cairo_surface_destroy(read_item);
    cairo_surface_destroy(zero_unread);

    s.display_kind = ORBIT_DISPLAY_PERFORMANCE;
    s.width = 320;
    s.height = 40;
    s.radius = 20;
    s.display_cpu = s.display_ram = s.display_temp = s.display_gpu = -1;
    cairo_surface_t *loading = render_scene(&s);
    s.display_cpu = 50;
    cairo_surface_t *usage = render_scene(&s);
    CHECK(region_changes(loading, usage, 22, 8, 297, 29) > 50);
    cairo_surface_destroy(usage);
    cairo_surface_destroy(loading);

    s.width = 440;
    s.height = 208;
    s.expansion = 1;
    s.display_kind = ORBIT_DISPLAY_AUTO;
    cairo_surface_t *expanded_auto = render_scene(&s);
    const IslandHit transport = island_view_hit(&s, 289, 168, NULL);
    CHECK(transport == ISLAND_HIT_TOGGLE);
    for (int kind = ORBIT_DISPLAY_CLOCK; kind <= ORBIT_DISPLAY_PERFORMANCE; ++kind) {
        s.display_kind = kind;
        cairo_surface_t *expanded_manual = render_scene(&s);
        CHECK(region_changes(expanded_auto, expanded_manual, 0, 0, 440, 208) == 0);
        CHECK(island_view_hit(&s, 289, 168, NULL) == transport);
        cairo_surface_destroy(expanded_manual);
    }
    cairo_surface_destroy(expanded_auto);
    cairo_surface_destroy(s.cover);
}

static void check_compact_volume(void)
{
    const int sizes[][2] = {{192, 36}, {224, 40}, {248, 44}, {248, 48}};
    for (unsigned i = 0; i < G_N_ELEMENTS(sizes); ++i) {
        const int w = sizes[i][0], h = sizes[i][1], cy = h / 2;
        const int left = 44, right = w - 60, readout = w - 52;
        const int span = right - left;
        IslandScene s = {
            .width = w, .height = h, .radius = 28,
            .dynamic_motion = TRUE, .hide_border = TRUE,
            .accent = 0x64edaf, .music_progress = 1, .date_time = "21:48",
            .media = {.has_player = TRUE, .playing = TRUE, .can_toggle = TRUE,
                      .title = "Music"},
            .audio = {.has_output = TRUE, .output_volume = .4, .has_input = TRUE},
        };
        const int button_x = w - 30;
        CHECK(island_view_hit(&s, button_x, cy, NULL) == ISLAND_HIT_TOGGLE);
        s.audio_feedback = ISLAND_AUDIO_FEEDBACK_OUTPUT;
        const int clicks[] = {24, (left + right) / 2, button_x};
        for (unsigned j = 0; j < G_N_ELEMENTS(clicks); ++j) {
            CHECK(island_view_contains(&s, clicks[j], cy));
            CHECK(island_view_hit(&s, clicks[j], cy, NULL) == ISLAND_HIT_BODY);
        }
        s.expansion = .13;  /* Even while the old compact controls fade back. */
        CHECK(island_view_hit(&s, button_x, cy, NULL) == ISLAND_HIT_BODY);
        s.expansion = 0;

        cairo_surface_t *normal = render_scene(&s);
        CHECK(green_at(normal, 20, cy) > 150);                   /* speaker */
        CHECK(green_at(normal, left + span / 4, cy) > 150);      /* fill */
        CHECK(green_at(normal, left + span * 3 / 4, cy) < 100);  /* track */
        CHECK(green_at(normal, left + span / 4, cy - 4) < 100);
        CHECK(alpha_at(normal, 0, h - 1) == 0);

        s.audio.output_volume = 0;
        cairo_surface_t *zero = render_scene(&s);
        CHECK(green_at(zero, left + span / 4, cy) > 35);           /* empty track */
        CHECK(green_at(zero, left + span / 4, cy) < 100);
        CHECK(region_changes(normal, zero, readout, cy - 8, w - 12, cy + 8) > 10);

        s.audio.output_volume = 1;
        cairo_surface_t *full = render_scene(&s);
        s.audio.output_volume = 1.25;
        cairo_surface_t *boosted = render_scene(&s);
        CHECK(green_at(boosted, right - 3, cy) > 150);
        CHECK(region_changes(full, boosted, left, cy - 2, right, cy + 2) == 0);
        CHECK(region_changes(full, boosted, readout, cy - 8, w - 12, cy + 8) > 10);

        s.audio.output_volume = .4;
        s.audio.output_muted = TRUE;
        cairo_surface_t *muted = render_scene(&s);
        CHECK(region_changes(normal, muted, 13, cy - 11, 35, cy + 11) > 10);
        CHECK(green_at(muted, left + span / 4, cy) > green_at(zero, left + span / 4, cy));
        CHECK(green_at(muted, left + span / 4, cy) < green_at(normal, left + span / 4, cy));
        CHECK(island_view_hit(&s, button_x, cy, NULL) == ISLAND_HIT_BODY);

        s.audio.has_output = FALSE;
        cairo_surface_t *unavailable = render_scene(&s);
        s.audio.output_volume = NAN;
        s.audio.output_muted = FALSE;
        cairo_surface_t *still_unavailable = render_scene(&s);
        CHECK(region_changes(unavailable, still_unavailable, 0, 0, w, h) == 0);
        CHECK(green_at(unavailable, w - 25, cy) < 35);
        CHECK(island_view_hit(&s, button_x, cy, NULL) == ISLAND_HIT_BODY);

        s.audio.has_output = TRUE;  /* An invalid level must not look like 0%. */
        cairo_surface_t *unknown = render_scene(&s);
        CHECK(green_at(unknown, left + span / 4, cy) < green_at(zero, left + span / 4, cy));
        CHECK(region_changes(unknown, zero, readout, cy - 8, w - 12, cy + 8) > 10);

        s.audio_feedback = ISLAND_AUDIO_FEEDBACK_INPUT;
        cairo_surface_t *mic = render_scene(&s);
        s.audio.output_volume = .4;
        cairo_surface_t *same_mic = render_scene(&s);
        CHECK(region_changes(mic, same_mic, 0, 0, w, h) == 0);

        s.audio_feedback = ISLAND_AUDIO_FEEDBACK_OUTPUT;
        s.dynamic_motion = FALSE;
        cairo_surface_t *static_hud = render_scene(&s);
        CHECK(region_changes(static_hud, normal, 0, 0, w, h) == 0);

        cairo_surface_destroy(static_hud);
        cairo_surface_destroy(same_mic);
        cairo_surface_destroy(mic);
        cairo_surface_destroy(unknown);
        cairo_surface_destroy(still_unavailable);
        cairo_surface_destroy(unavailable);
        cairo_surface_destroy(muted);
        cairo_surface_destroy(boosted);
        cairo_surface_destroy(full);
        cairo_surface_destroy(zero);
        cairo_surface_destroy(normal);
    }
}

static void check_system_notice(void)
{
    const int sizes[][2] = {{224, 40}, {248, 44}};
    for (unsigned i = 0; i < G_N_ELEMENTS(sizes); ++i) {
        const gboolean playing = i == 1;
        const int w = sizes[i][0], h = sizes[i][1];
        const int x = 7, y = 4, cx = x + w / 2, cy = y + h / 2;
        IslandScene s = {
            .x = x, .y = y, .width = w, .height = h, .radius = h / 2,
            .hide_border = TRUE, .dynamic_motion = TRUE,
            .accent = 0x64edaf, .date_time = "21:48", .music_progress = playing,
            .media = {.has_player = playing, .playing = playing, .can_toggle = TRUE,
                      .title = "Music"},
            .audio = {.has_output = TRUE, .output_volume = .65, .has_input = TRUE},
            .page_progress = 1,
        };
        const int button = x + w - 30;
        CHECK(island_view_hit(&s, button, cy, NULL) ==
              (playing ? ISLAND_HIT_TOGGLE : ISLAND_HIT_BODY));
        cairo_surface_t *regular = render_scene(&s);

        s.system_notice = "Độ sáng";
        s.brightness_notice = TRUE;
        const int clicks[] = {x + 35, cx, button};
        for (unsigned j = 0; j < G_N_ELEMENTS(clicks); ++j) {
            CHECK(island_view_contains(&s, clicks[j], cy));
            CHECK(island_view_hit(&s, clicks[j], cy, NULL) == ISLAND_HIT_BODY);
            CHECK(!island_view_nav_hit(&s, clicks[j], cy, NULL));
            CHECK(!island_view_button_at(&s, clicks[j], cy, NULL));
        }
        cairo_surface_t *zero = render_scene(&s);
        s.brightness_percent = 45;
        cairo_surface_t *partial = render_scene(&s);
        CHECK(alpha_at(partial, x, y + h - 1) == 0);
        CHECK(green_at(partial, x + 42, cy) > 150); /* sun ray */
        CHECK(green_at(partial, cx - 30, cy) > 150); /* fill */
        CHECK(green_at(partial, cx + 18, cy) < 100); /* track */
        CHECK(green_at(zero, cx - 30, cy) < 100);
        CHECK(region_changes(zero, partial, x + w - 60, cy - 8, x + w - 24, cy + 8) > 10);

        s.brightness_percent = 100;
        cairo_surface_t *full = render_scene(&s);
        CHECK(green_at(full, cx + 18, cy) > 150);
        CHECK(region_changes(partial, full, x + w - 60, cy - 8, x + w - 24, cy + 8) > 10);

        const IslandAudioFeedback feedbacks[] = {
            ISLAND_AUDIO_FEEDBACK_OUTPUT, ISLAND_AUDIO_FEEDBACK_INPUT,
        };
        for (unsigned j = 0; j < G_N_ELEMENTS(feedbacks); ++j) {
            s.audio_feedback = feedbacks[j];
            cairo_surface_t *combined = render_scene(&s);
            CHECK(island_view_hit(&s, button, cy, NULL) == ISLAND_HIT_BODY);
            s.system_notice = NULL;
            cairo_surface_t *audio_only = render_scene(&s);
            CHECK(region_changes(combined, audio_only, x, y, x + w, y + h) == 0);
            cairo_surface_destroy(audio_only);
            cairo_surface_destroy(combined);
            s.system_notice = "Độ sáng";
        }
        s.audio_feedback = ISLAND_AUDIO_FEEDBACK_NONE;
        s.system_notice = NULL;
        cairo_surface_t *restored = render_scene(&s);
        CHECK(region_changes(regular, restored, x, y, x + w, y + h) == 0);
        cairo_surface_destroy(restored);
        cairo_surface_destroy(full);
        cairo_surface_destroy(partial);
        cairo_surface_destroy(zero);
        cairo_surface_destroy(regular);

        s.brightness_notice = FALSE;
        s.system_notice = "";
        cairo_surface_t *empty = render_scene(&s);
        const char *const labels[] = {
            "Tai nghe · 100%", "Đã kết nối Bluetooth", "Caps Lock · Bật",
            "Pin yếu · 20%", "Đã cắm sạc · 20%",
        };
        for (unsigned j = 0; j < G_N_ELEMENTS(labels); ++j) {
            s.system_notice = labels[j];
            cairo_surface_t *text = render_scene(&s);
            int first = x + w, last = x;
            for (int px = x; px < x + w; ++px) {
                if (region_changes(empty, text, px, y, px + 1, y + h) > 0) {
                    first = MIN(first, px);
                    last = MAX(last, px);
                }
            }
            CHECK(last - first > 30);
            CHECK(abs(first + last - 2 * cx) <= 6);
            cairo_surface_destroy(text);
        }
        cairo_surface_destroy(empty);
    }
}

static void check_notch_shape(void)
{
    IslandScene s = {
        .hide_border = TRUE, .x = 16, .y = 8,
        .width = 192, .height = 36, .radius = 28,
    };
    CHECK(island_view_side_inset(&s, s.y) == 0);
    CHECK(fabs(island_view_side_inset(&s, s.y + 4) - sqrt(80)) < 1e-9);
    CHECK(island_view_side_inset(&s, s.y + 12) == 12);
    CHECK(island_view_side_inset(&s, s.y + 24) > 12);
    cairo_surface_t *bare = render_scene(&s);
    CHECK(pixel_at(bare, 70, 24) == 0xff000000);
    CHECK(alpha_at(bare, 16, 12) == 0);
    CHECK(alpha_at(bare, 30, 12) == 255);
    CHECK(island_view_contains(&s, 17, 8));
    CHECK(!island_view_contains(&s, 17, 12));
    CHECK(!island_view_contains(&s, 20, 25));
    CHECK(!island_view_contains(&s, 204, 25));

    /* Compare both snapped edges at every row, away from antialiasing. */
    for (int y = 8; y < 44; ++y) {
        const double upper_inset = island_view_side_inset(&s, y);
        const double lower_inset = island_view_side_inset(&s, y + 1 - 1e-6);
        for (int x = 12; x < 212; ++x) {
            const double edge_distance = fmin(x + .5 - s.x, s.x + s.width - x - .5);
            if (edge_distance <= upper_inset - 1 || edge_distance >= lower_inset + 1)
                CHECK(alpha_at(bare, x, y) == (island_view_contains(&s, x + .5, y + .5)
                                            ? 255 : 0));
        }
    }
    s.shadow = TRUE;
    cairo_surface_t *shadow = render_scene(&s);
    CHECK(alpha_at(shadow, 25, 25) > 0);
    CHECK(!island_view_contains(&s, 25.5, 25.5));
    cairo_surface_destroy(shadow);
    s.shadow = FALSE;
    s.hide_border = FALSE;
    cairo_surface_t *border = render_scene(&s);
    CHECK(region_changes(bare, border, 16, 8, 208, 44) > 50);
    CHECK(pixel_at(border, 70, 24) == 0xff000000);
    cairo_surface_destroy(border);
    cairo_surface_destroy(bare);
    s.hide_border = TRUE;
    s.surface_opacity = .70;
    cairo_surface_t *translucent = render_scene(&s);
    CHECK(alpha_at(translucent, 70, 24) >= 177 && alpha_at(translucent, 70, 24) <= 180);
    cairo_surface_destroy(translucent);
    s.surface_opacity = 1;
    s.round_top = TRUE;
    check_capsule(&s, TRUE, TRUE);
    s.radius = 0;
    check_capsule(&s, FALSE, FALSE);
    s.round_top = FALSE;
    check_capsule(&s, FALSE, FALSE);
}

static void check_notch_content(void)
{
    IslandPanel panel = {0};
    IslandScene s = {
        .hide_border = TRUE, .radius = 28,
        .x = 12, .y = 4, .width = 248, .height = 44, .page_progress = 1,
        .date_time = "Thứ Ba 15/12 · 21:48", .panel = &panel,
        .media = {.has_player = TRUE, .playing = TRUE, .can_toggle = TRUE,
                  .can_previous = TRUE, .can_next = TRUE, .can_seek = TRUE,
                  .position_us = 30 * G_USEC_PER_SEC, .length_us = 120 * G_USEC_PER_SEC,
                  .title = "Tên bài hát rất dài để kiểm tra cách hiển thị",
                  .artist = "Nghệ sĩ"},
        .audio = {.has_output = TRUE, .output_volume = .65, .has_input = TRUE},
        .show_battery = TRUE, .battery_percent = -1,
    };
    const double button = s.x + s.width - 30;
    CHECK(island_view_hit(&s, button, s.y + 22, NULL) == ISLAND_HIT_TOGGLE);
    CHECK(island_view_hit(&s, s.x + s.width / 2, s.y + 22, NULL) == ISLAND_HIT_BODY);
    CHECK(!island_view_nav_hit(&s, s.x + 37, s.y + 20, NULL));
    cairo_surface_t *music = render_scene(&s);
    CHECK(pixel_at(music, s.x + s.width / 2, s.y + 22) == 0xff000000);
    s.audio_feedback = ISLAND_AUDIO_FEEDBACK_OUTPUT;
    CHECK(island_view_hit(&s, button, s.y + 22, NULL) == ISLAND_HIT_BODY);
    cairo_surface_t *hud = render_scene(&s);
    CHECK(region_changes(music, hud, 24, 10, 250, 42) > 100);
    cairo_surface_destroy(hud);
    s.audio_feedback = ISLAND_AUDIO_FEEDBACK_NONE;
    s.system_notice = "Đang sạc";
    CHECK(island_view_hit(&s, button, s.y + 22, NULL) == ISLAND_HIT_BODY);
    s.system_notice = NULL;
    s.media.playing = FALSE;
    cairo_surface_t *paused = render_scene(&s);
    CHECK(region_changes(music, paused, 95, 12, 177, 35) > 50);
    CHECK(island_view_hit(&s, button, s.y + 22, NULL) == ISLAND_HIT_BODY);
    cairo_surface_destroy(paused);
    cairo_surface_destroy(music);

    s.width = 680;
    s.height = 208;
    s.expansion = 1;
    IslandPage page;
    CHECK(island_view_nav_hit(&s, s.x + 40, s.y + 21, &page) && page == PAGE_HOME);
    CHECK(island_view_nav_hit(&s, s.x + 66, s.y + 21, &page) && page == PAGE_SHELF);
    CHECK(island_view_nav_hit(&s, s.x + 550, s.y + 85, &page) && page == PAGE_CALENDAR);
    CHECK(!island_view_nav_hit(&s, s.x + 419, s.y + 85, NULL));
    CHECK(!island_view_nav_hit(&s, s.x + 550, s.y + 21, NULL));
    CHECK(!island_view_button_at(&s, s.x + 644, s.y + 21, NULL));
    s.no_file_shelf = TRUE;
    CHECK(!island_view_nav_hit(&s, s.x + 66, s.y + 21, NULL));
    s.no_calendar = TRUE;
    CHECK(!island_view_nav_hit(&s, s.x + 550, s.y + 85, NULL));
    s.no_file_shelf = s.no_calendar = FALSE;
    cairo_surface_t *settled = render_scene(&s);
    const uint32_t today = pixel_at(settled, s.x + 558, s.y + 96);
    CHECK((today & 255) > ((today >> 16) & 255));
    s.player_icon = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 24, 24);
    cairo_t *icon_cr = cairo_create(s.player_icon);
    cairo_set_source_rgb(icon_cr, .8, .2, .1);
    cairo_paint(icon_cr);
    cairo_destroy(icon_cr);
    cairo_surface_t *badged = render_scene(&s);
    CHECK(region_changes(settled, badged, s.x + 129, s.y + 159, s.x + 158, s.y + 188) > 200);
    CHECK(region_changes(settled, badged, s.x + 28, s.y + 58, s.x + 129, s.y + 159) == 0);
    cairo_surface_destroy(badged);
    cairo_surface_destroy(s.player_icon);
    s.player_icon = NULL;
    s.battery_percent = 65;
    s.on_ac = TRUE;
    CHECK(!island_view_button_at(&s, s.x + 574, s.y + 21, NULL));
    CHECK(!island_view_button_at(&s, s.x + 644, s.y + 21, NULL));
    cairo_surface_t *charging = render_scene(&s);
    CHECK(region_changes(settled, charging, s.x + 622, s.y + 8, s.x + 660, s.y + 32) > 30);
    CHECK(region_changes(settled, charging, s.x, s.y + 40, s.x + 680, s.y + 208) == 0);
    cairo_surface_destroy(settled);

    s.previous_page = PAGE_SHELF;
    s.page_progress = .5;
    const double offset = island_view_page_offset(&s);
    CHECK(fabs(offset + 9) < 1e-9);
    cairo_surface_t *sliding = render_scene(&s);
    CHECK(region_changes(charging, sliding, s.x, s.y, s.x + 680, s.y + 40) == 0);
    CHECK(region_changes(charging, sliding, s.x, s.y + 40, s.x + 680, s.y + 208) > 100);
    cairo_surface_destroy(charging);
    cairo_surface_destroy(sliding);

    double fraction;
    CHECK(island_view_hit(&s, s.x + offset + 289, s.y + 119, &fraction) == ISLAND_HIT_SEEK);
    CHECK(fabs(fraction - .5) < 1e-9);
    CHECK(island_view_hit(&s, s.x + offset + 229, s.y + 168, NULL) == ISLAND_HIT_PREVIOUS);
    CHECK(island_view_hit(&s, s.x + offset + 289, s.y + 168, NULL) == ISLAND_HIT_TOGGLE);
    CHECK(island_view_hit(&s, s.x + offset + 349, s.y + 168, NULL) == ISLAND_HIT_NEXT);
    CHECK(island_view_hit(&s, s.x + 443, s.y + 21, &fraction) == ISLAND_HIT_VOLUME);
    CHECK(fabs(fraction - .5) < 1e-9);
    CHECK(island_view_hit(&s, s.x + 506, s.y + 21, NULL) == ISLAND_HIT_OUTPUT_MUTE);
    CHECK(island_view_hit(&s, s.x + 540, s.y + 21, NULL) == ISLAND_HIT_INPUT_MUTE);
    CHECK(island_view_seek_fraction(&s, -20) == 0 && island_view_seek_fraction(&s, 720) == 1);
    CHECK(island_view_volume_fraction(&s, -20) == 0 && island_view_volume_fraction(&s, 720) == 1);
    s.media.has_player = FALSE;
    s.width = 440;
    s.no_calendar = TRUE;
    CHECK(island_view_hit(&s, s.x + offset + 289, s.y + 140, &fraction) == ISLAND_HIT_VOLUME);
    CHECK(fabs(fraction - .5) < 1e-9);
    CHECK(island_view_hit(&s, s.x + 203, s.y + 21, NULL) == ISLAND_HIT_BODY);
    s.audio.has_output = s.audio.has_input = FALSE;
    CHECK(island_view_hit(&s, s.x + offset + 289, s.y + 140, NULL) == ISLAND_HIT_BODY);
    CHECK(island_view_hit(&s, s.x + 300, s.y + 21, NULL) == ISLAND_HIT_BODY);

    s.width = 680;
    s.no_calendar = FALSE;
    s.media.has_player = TRUE;
    s.height = ISLAND_CALENDAR_HEIGHT;
    s.page_progress = 1;
    s.expanded_clock = "16:48";
    cairo_surface_t *previous_body = render_scene(&s);
    s.previous_page = PAGE_HOME;
    s.page = PAGE_CALENDAR;
    s.page_progress = 0;
    s.page_transition = TRUE;
    cairo_surface_t *switch_start = render_scene(&s);
    CHECK(region_changes(previous_body, switch_start, s.x, s.y + 40,
                         s.x + s.width, s.y + s.height) == 0);
    CHECK(island_view_hit(&s, s.x + 289, s.y + 168, NULL) == ISLAND_HIT_BODY);
    CHECK(island_view_nav_hit(&s, s.x + 40, s.y + 21, &page) && page == PAGE_HOME);
    s.page_progress = .5;
    CHECK(fabs(island_view_page_offset(&s) - 9) < 1e-9);
    cairo_surface_t *switch_middle = render_scene(&s);
    CHECK(region_changes(switch_start, switch_middle, s.x, s.y, s.x + 680, s.y + 40) == 0);
    CHECK(region_changes(switch_start, switch_middle, s.x, s.y + 40,
                         s.x + s.width, s.y + s.height) > 100);
    /* The moved, faded cover remains visible while the calendar enters. */
    CHECK(green_at(switch_middle, s.x + 26, s.y + 90) > 0);
    s.previous_page = PAGE_CALENDAR;
    s.page = PAGE_HOME;
    CHECK(fabs(island_view_page_offset(&s) + 9) < 1e-9);
    s.previous_page = PAGE_HOME;
    s.page = PAGE_CALENDAR;
    s.page_progress = 1;
    cairo_surface_t *switch_end = render_scene(&s);
    CHECK(region_changes(switch_middle, switch_end, s.x, s.y + 40,
                         s.x + s.width, s.y + s.height) > 100);
    cairo_surface_destroy(previous_body);
    cairo_surface_destroy(switch_start);
    cairo_surface_destroy(switch_middle);
    cairo_surface_destroy(switch_end);
}

static void check_brightness_controls(void)
{
    const struct {
        gboolean media;
        int width, height, y, start, end;
        double volume;
        int volume_y, speaker, mic, audio_y;
    } cases[] = {
        {FALSE, 440, 208, 173, 203, 369, 289, 140, 266, 300, 21},
        {TRUE, 440, 208, 21, 135, 161, 222.5, 21, 266, 300, 21},
        {TRUE, 680, 208, 21, 308, 362, 443, 21, 506, 540, 21},
    };
    IslandPanel panel = {0};
    for (unsigned i = 0; i < G_N_ELEMENTS(cases); ++i) {
        IslandScene s = {
            .x = 13, .y = 6, .radius = 28, .expansion = 1, .page_progress = 1,
            .width = cases[i].width, .height = cases[i].height,
            .no_calendar = cases[i].width == 440, .panel = &panel,
            .media = {.has_player = cases[i].media, .can_seek = TRUE, .title = "Orbit",
                      .length_us = 100 * G_USEC_PER_SEC},
            .audio = {.has_output = TRUE, .output_volume = .60, .has_input = TRUE},
            .show_battery = TRUE, .battery_percent = 60, .accent = 0x64edaf,
        };
        if (!cases[i].media) {
            s.previous_page = PAGE_SHELF;
            s.page_progress = .5;
        }
        const double offset = !cases[i].media ? island_view_page_offset(&s) : 0;
        const double start = s.x + cases[i].start + offset, end = s.x + cases[i].end + offset;
        const double mid = (start + end) / 2, sun = start - 16, label = end + 18;
        const double y = s.y + cases[i].y;
        CHECK(island_view_hit(&s, mid, y, NULL) != ISLAND_HIT_BRIGHTNESS);
        CHECK(isnan(island_view_brightness_fraction(&s, mid)));
        cairo_surface_t *disabled = render_scene(&s);
        s.screen_percent = 100;
        cairo_surface_t *disabled_full = render_scene(&s);
        CHECK(region_changes(disabled, disabled_full, 0, 0, s.x + s.width, s.y + s.height) == 0);
        cairo_surface_destroy(disabled_full);

        s.has_brightness = TRUE;
        cairo_surface_t *full = render_scene(&s);
        s.screen_percent = 0;
        cairo_surface_t *zero = render_scene(&s);
        CHECK(region_changes(disabled, full, sun - 8, y - 8, sun + 8, y + 8) > 30);
        CHECK(region_changes(zero, full, start + 6, y - 2, end - 5, y + 2) > 20);
        CHECK(region_changes(zero, full, end + 4, y - 8, end + 33, y + 8) > 12);
        cairo_surface_destroy(zero);
        cairo_surface_destroy(full);
        cairo_surface_destroy(disabled);

        double fraction;
        CHECK(island_view_hit(&s, sun, y, &fraction) == ISLAND_HIT_BRIGHTNESS && isnan(fraction));
        CHECK(island_view_hit(&s, label, y, &fraction) == ISLAND_HIT_BRIGHTNESS && isnan(fraction));
        CHECK(island_view_hit(&s, mid, y, &fraction) == ISLAND_HIT_BRIGHTNESS && fraction == .5);
        CHECK(island_view_hit(&s, start, y, &fraction) == ISLAND_HIT_BRIGHTNESS && fraction == 0);
        CHECK(island_view_hit(&s, end, y, &fraction) == ISLAND_HIT_BRIGHTNESS && fraction == 1);
        CHECK(island_view_brightness_fraction(&s, start - 100) == 0);
        CHECK(island_view_brightness_fraction(&s, end + 100) == 1);
        CHECK(island_view_hit(&s, mid, y + 15, NULL) != ISLAND_HIT_BRIGHTNESS);
        CHECK(!island_view_nav_hit(&s, sun, y, NULL));
        CHECK(!island_view_button_at(&s, label, y, NULL));

        const double volume = s.x + cases[i].volume + offset;
        const double audio_y = s.y + cases[i].audio_y;
        CHECK(island_view_hit(&s, volume, s.y + cases[i].volume_y, &fraction) == ISLAND_HIT_VOLUME);
        CHECK(fraction == .5);
        CHECK(island_view_hit(&s, s.x + cases[i].speaker, audio_y, NULL) == ISLAND_HIT_OUTPUT_MUTE);
        CHECK(island_view_hit(&s, s.x + cases[i].mic, audio_y, NULL) == ISLAND_HIT_INPUT_MUTE);
        if (cases[i].media) {
            CHECK(island_view_hit(&s, s.x + 289, s.y + 119,
                                  NULL) == ISLAND_HIT_SEEK);
        }

        s.page = PAGE_SHELF;
        CHECK(island_view_hit(&s, mid, y, NULL) == ISLAND_HIT_BODY);
        s.page = PAGE_HOME;
        s.expansion = 0;
        CHECK(island_view_hit(&s, mid, y, NULL) != ISLAND_HIT_BRIGHTNESS);
    }

    /* Hardware brightness does not depend on the presence of audio devices. */
    IslandScene s = {.width = 440, .height = 208, .radius = 28, .expansion = 1,
                     .has_brightness = TRUE};
    CHECK(island_view_hit(&s, 286, 173, NULL) == ISLAND_HIT_BRIGHTNESS);
    s.media.has_player = TRUE;
    CHECK(island_view_hit(&s, 328, 21, NULL) == ISLAND_HIT_BRIGHTNESS);
}

static void check_auto_sliders(void)
{
    const IslandPanel panel = {0};
    for (int wide = 0; wide <= 1; ++wide) {
        for (int player = 0; player < 3; ++player) {
            IslandScene s = {
                .x = 13, .y = 6, .radius = 28, .expansion = 1, .page_progress = 1,
                .width = wide ? 680 : 440,
                .height = 208,
                .no_calendar = !wide, .panel = &panel,
                .media = {.has_player = player == 1, .can_seek = TRUE, .can_toggle = TRUE,
                          .length_us = 100 * G_USEC_PER_SEC, .title = "Orbit"},
                .demo_media = player == 2,
                .audio = {.has_output = TRUE, .output_volume = .66, .has_input = TRUE},
                .show_battery = TRUE, .battery_percent = 60, .accent = 0x64edaf,
                .auto_sliders = TRUE, .has_brightness = TRUE, .screen_percent = 32,
                .notification_center = TRUE, .notice_unread = 5,
                .expanded_clock = "16:48",
            };
            double vx, bx, vy, by, fraction;
            CHECK(island_view_slider_icon(&s, 1, &vx, &vy));
            CHECK(island_view_slider_icon(&s, 2, &bx, &by));
            CHECK(vy == by && bx < vx);
            vx += s.x;
            bx += s.x;
            vy += s.y;
            CHECK(vx - bx == 34);
            CHECK(island_view_notice_hit(&s, s.x + 92, vy) == 1);
            CHECK(island_view_slider_hover(&s, s.x + 92, vy) == 0);
            CHECK(!island_view_button_at(&s, vx + 68, vy, NULL));
            CHECK(island_view_hit(&s, vx + 34, vy, NULL) == ISLAND_HIT_INPUT_MUTE);
            CHECK(island_view_slider_hover(&s, vx, vy) == 1);
            CHECK(island_view_slider_hover(&s, bx, vy) == 2);
            CHECK(island_view_hit(&s, vx, vy, NULL) == ISLAND_HIT_OUTPUT_MUTE);
            CHECK(island_view_hit(&s, bx, vy, &fraction) == ISLAND_HIT_BRIGHTNESS && isnan(fraction));

            const double rail_y = vy;
            const double volume_x = s.x + (wide ? 451.5 : 215);
            const double brightness_x = s.x + (wide ? 434.5 : 183.5);
            CHECK(island_view_slider_hover(&s, volume_x, rail_y) == 0);
            CHECK(island_view_hit(&s, volume_x, rail_y, NULL) == ISLAND_HIT_BODY);
            cairo_surface_t *hidden = render_scene(&s);

            s.slider_kind = 1;
            CHECK(island_view_slider_hover(&s, volume_x, rail_y) == 1);
            CHECK(island_view_hit(&s, volume_x, rail_y, NULL) == ISLAND_HIT_BODY);
            CHECK(!island_view_slider_icon(&s, 2, NULL, NULL));
            CHECK(island_view_hit(&s, bx, vy, NULL) == ISLAND_HIT_BODY);
            for (double x = vx; x >= volume_x; --x)
                CHECK(island_view_slider_hover(&s, x, vy) == 1);
            CHECK(island_view_slider_hover(&s, volume_x, s.y + 44) == 0);
            CHECK(island_view_hit(&s, volume_x, s.y + 50, NULL) == ISLAND_HIT_BODY);
            s.slider_progress = .18;
            CHECK(island_view_hit(&s, volume_x, rail_y, NULL) == ISLAND_HIT_BODY);
            CHECK(island_view_slider_hover(&s, volume_x, rail_y) == 1);
            CHECK(island_view_volume_fraction(&s, volume_x) == .5);
            cairo_surface_t *opening = render_scene(&s);
            s.slider_progress = 1;
            CHECK(island_view_slider_hover(&s, bx, vy) == 1);
            CHECK(island_view_slider_icon(&s, 1, &fraction, NULL) && fraction + s.x == vx);
            CHECK(island_view_hit(&s, volume_x, rail_y, &fraction) == ISLAND_HIT_VOLUME && fraction == .5);
            CHECK(island_view_hit(&s, vx, vy, NULL) == ISLAND_HIT_OUTPUT_MUTE);
            CHECK(island_view_volume_fraction(&s, -20) == 0 && island_view_volume_fraction(&s, 800) == 1);
            cairo_surface_t *volume = render_scene(&s);
            CHECK(region_changes(hidden, opening, volume_x - 4, rail_y - 4,
                                 volume_x + 4, rail_y + 4) == 0);
            CHECK(region_changes(opening, volume, volume_x - 4, rail_y - 4,
                                 volume_x + 4, rail_y + 4) > 10);

            s.slider_kind = 2;
            CHECK(island_view_slider_hover(&s, vx, vy) == 1);
            CHECK(island_view_slider_hover(&s, brightness_x, rail_y) == 2);
            for (double x = bx; x >= brightness_x; --x)
                CHECK(island_view_slider_hover(&s, x, vy) == 2);
            CHECK(island_view_hit(&s, brightness_x, s.y + 44, NULL) == ISLAND_HIT_BODY);
            CHECK(island_view_hit(&s, brightness_x, rail_y, &fraction) ==
                  ISLAND_HIT_BRIGHTNESS && fraction == .5);
            CHECK(island_view_brightness_fraction(&s, -20) == 0 &&
                  island_view_brightness_fraction(&s, 800) == 1);
            CHECK(island_view_hit(&s, bx, vy, &fraction) == ISLAND_HIT_BRIGHTNESS && isnan(fraction));
            CHECK(island_view_slider_hover(&s, brightness_x, rail_y + 19) == 0);
            cairo_surface_t *bright = render_scene(&s);
            CHECK(region_changes(volume, bright, brightness_x - 10, rail_y - 4,
                                 brightness_x + 10, rail_y + 4) > 15);
            CHECK(island_view_slider_icon(&s, 1, &fraction, NULL) && fraction + s.x == vx);
            CHECK(island_view_slider_icon(&s, 2, &fraction, NULL) && fraction + s.x == bx);
            /* Neither pill paints the previous below-row area or the clock. */
            CHECK(region_changes(hidden, volume, s.x, s.y + 33, s.x + s.width, s.y + 57) == 0);
            CHECK(region_changes(hidden, bright, s.x, s.y + 33, s.x + s.width, s.y + 57) == 0);
            CHECK(region_changes(hidden, volume, vx - 8, vy - 8, vx + 8, vy + 8) > 100);

            /* Removing devices must not leave invisible hit targets. Demo
             * audio is intentionally independent of real hardware. */
            s.audio.has_output = s.audio.has_input = FALSE;
            if (s.demo_media)
                CHECK(island_view_slider_icon(&s, 1, NULL, NULL));
            else {
                CHECK(!island_view_slider_icon(&s, 1, NULL, NULL));
                CHECK(island_view_slider_icon(&s, 2, &bx, &by));
                CHECK(island_view_hit(&s, s.x + bx, s.y + by, &fraction) ==
                      ISLAND_HIT_BRIGHTNESS && isnan(fraction));
            }
            s.has_brightness = FALSE;
            CHECK(!island_view_slider_icon(&s, 2, NULL, NULL));
            s.expansion = 0;
            CHECK(!island_view_slider_icon(&s, 1, NULL, NULL));
            CHECK(island_view_slider_hover(&s, vx, vy) == 0);
            s.expansion = 1;
            s.sources_open = TRUE;
            CHECK(island_view_slider_hover(&s, vx, vy) == 0);
            s.sources_open = FALSE;
            s.page = PAGE_NOTIFICATIONS;
            CHECK(island_view_slider_hover(&s, vx, vy) == 0);
            cairo_surface_destroy(hidden);
            cairo_surface_destroy(opening);
            cairo_surface_destroy(volume);
            cairo_surface_destroy(bright);
        }
    }
}

static void check_button_highlight(void)
{
    const IslandNoticeRow notices[] = {
        {.title = "Unread", .unread = TRUE}, {.title = "Read"}, {.title = "Open", .action = TRUE},
    };
    const IslandSourceRow sources[] = {{.label = "Tự chọn"}, {.label = "VLC"}};
    IslandPanel panel = {.year = 2024, .month = 2, .selected_day = 2};
    IslandScene s = {
        .x = 12, .y = 8, .width = 680, .height = 208,
        .radius = 28, .expansion = 1, .page_progress = 1,
        .panel = &panel, .accent = 0x64edaf,
        .audio = {.has_output = TRUE, .output_volume = .65},
        .media = {.has_player = TRUE, .playing = TRUE, .can_toggle = TRUE, .can_next = TRUE,
                  .can_seek = TRUE, .can_raise = TRUE, .can_shuffle = TRUE, .player_count = 2,
                  .length_us = 120 * G_USEC_PER_SEC, .title = "Orbit"},
        .auto_sliders = TRUE, .has_brightness = TRUE, .notification_center = TRUE,
        .time_tools = TRUE, .sources = sources, .source_count = G_N_ELEMENTS(sources),
        .notices = notices, .notice_count = G_N_ELEMENTS(notices),
    };
    cairo_rectangle_t b;
    const double cy = s.y + 168, cx = s.x + 289;
    CHECK(island_view_button_at(&s, cx, cy, &b));
    CHECK(b.x + b.width / 2 == cx - s.x && b.y + b.height / 2 == cy - s.y);
    CHECK(!island_view_button_at(&s, cx - 60, cy, NULL)); /* Previous disabled. */
    CHECK(island_view_button_at(&s, cx + 60, cy, NULL));
    CHECK(!island_view_button_at(&s, cx, s.y + 119, NULL)); /* Seek. */

    cairo_surface_t *plain = render_scene(&s);
    s.hover_button = b;
    cairo_surface_t *hover = render_scene(&s);
    s.button_press = 1;
    cairo_surface_t *pressed = render_scene(&s);
    const int left = s.x + b.x, right = left + b.width;
    const int top = s.y + b.y, bottom = top + b.height;
    CHECK(region_changes(plain, hover, left, top, right, bottom) > 100);
    CHECK(region_changes(hover, pressed, left + 7, top + 7, right - 7, bottom - 7) > 20);
    /* At the top edge of the pause glyph, shrink moves the ink
     * inward; the middle remains bright in both frames. */
    CHECK(green_at(hover, cx - 6, cy - 11) > green_at(pressed, cx - 6, cy - 11) + 60);
    CHECK(green_at(pressed, cx - 6, cy) > 180);
    CHECK(region_changes(hover, pressed, 0, 0, left, s.y + s.height) == 0);
    CHECK(region_changes(hover, pressed, right, 0, s.x + s.width, s.y + s.height) == 0);
    s.hover_button.width = 0;
    cairo_surface_t *disabled = render_scene(&s);
    CHECK(region_changes(plain, disabled, 0, 0, s.x + s.width, s.y + s.height) == 0);
    cairo_surface_destroy(plain);
    cairo_surface_destroy(hover);
    cairo_surface_destroy(pressed);
    cairo_surface_destroy(disabled);

    s.media.can_toggle = FALSE;
    CHECK(!island_view_button_at(&s, cx, cy, NULL));
    const double header = s.y + 21;
    CHECK(island_view_button_at(&s, s.x + 118, header, NULL));
    CHECK(island_view_button_at(&s, s.x + 91, header, NULL));
    CHECK(island_view_button_at(&s, s.x + 65.5, header, NULL));
    CHECK(island_view_button_at(&s, s.x + 369, s.y + 71, NULL)); /* Sources. */
    CHECK(island_view_button_at(&s, s.x + 47, s.y + 80, NULL)); /* Artwork. */
    CHECK(island_view_button_at(&s, s.x + 190, cy, NULL)); /* Shuffle. */
    CHECK(island_view_button_at(&s, s.x + 550, s.y + 85, NULL)); /* Week preview. */
    CHECK(!island_view_button_at(&s, s.x + 644, header, NULL)); /* No Settings target. */

    double ax, ay;
    CHECK(island_view_slider_icon(&s, 1, &ax, &ay));
    CHECK(island_view_button_at(&s, s.x + ax, s.y + ay, NULL));
    s.slider_kind = 1;
    s.slider_progress = 1;
    CHECK(!island_view_button_at(&s, s.x + ax - 48, s.y + ay, NULL));
    CHECK(!island_view_slider_icon(&s, 2, &ax, &ay));
    s.slider_kind = 2;
    CHECK(island_view_slider_icon(&s, 2, &ax, &ay));
    CHECK(!island_view_button_at(&s, s.x + ax, s.y + ay, NULL)); /* Sun is scroll-only. */
    s.auto_sliders = FALSE;
    s.audio.has_output = FALSE;
    s.audio.has_input = TRUE;
    CHECK(!island_view_button_at(&s, s.x + 576, s.y + 21, NULL));

    s.page = PAGE_TIME;
    CHECK(!island_view_button_at(&s, s.x + s.width - 43, s.y + 59, NULL));
    CHECK(island_view_button_at(&s, s.x + s.width / 2 + 90, s.y + 135, NULL));
    CHECK(island_view_button_at(&s, s.x + 40, header, NULL));
    CHECK(!island_view_button_at(&s, s.x + 66, header, NULL)); /* Current page. */
    s.timer_running = TRUE;
    CHECK(!island_view_button_at(&s, s.x + s.width / 2 + 90, s.y + 135, NULL));
    s.page = PAGE_HOME;
    s.sources_open = TRUE;
    CHECK(island_view_button_at(&s, s.x + 60, s.y + 97, NULL));
    CHECK(!island_view_button_at(&s, s.x + 60, s.y + 97 + 19, NULL));
    s.sources_loading = TRUE;
    CHECK(!island_view_button_at(&s, s.x + 60, s.y + 97, NULL));
    s.sources_open = FALSE;

    s.page = PAGE_NOTIFICATIONS;
    s.height = 256;
    CHECK(island_view_button_at(&s, s.x + 50, s.y + 100, NULL));
    CHECK(island_view_button_at(&s, s.x + 50, s.y + 100 + 47, NULL)); /* Details even when read. */
    CHECK(island_view_button_at(&s, s.x + 50, s.y + 100 + 2 * 47, NULL));
    CHECK(island_view_button_at(&s, s.x + s.width - 43, s.y + 100 + 47, NULL));
    CHECK(island_view_button_at(&s, s.x + 40, header, NULL)); /* Back to Home. */

    s.page = PAGE_CALENDAR;
    s.height = ISLAND_CALENDAR_HEIGHT;
    gboolean found_day = FALSE, found_selected = FALSE;
    for (double x = 20; x < s.width - 20; x += 4) {
        const guint day = island_panel_day_at(&panel, x, 117, s.width);
        if (day == 1) {
            CHECK(island_view_button_at(&s, s.x + x, s.y + 117, NULL));
            found_day = TRUE;
        } else if (day == 2) {
            CHECK(!island_view_button_at(&s, s.x + x, s.y + 117, NULL));
            found_selected = TRUE;
        } else if (!day) {
            CHECK(!island_view_button_at(&s, s.x + x, s.y + 117, NULL));
        }
    }
    CHECK(found_day && found_selected);
    s.page = PAGE_SHELF;
    s.height = 256;
    CHECK(!island_view_button_at(&s, s.x + s.width - 88, s.y + 88, NULL));
    g_autoptr(GFile) file = g_file_new_for_path("/tmp/orbit-hover-fixture.txt");
    CHECK(island_panel_add(&panel, file));
    gboolean found_remove = FALSE;
    for (double x = s.x + s.width - 102; x < s.x + s.width - 16; ++x)
        found_remove |= island_view_button_at(&s, x, s.y + 89, NULL);
    CHECK(found_remove);
    island_panel_clear(&panel);

    s.expansion = 0;
    CHECK(!island_view_button_at(&s, s.x + 40, header, NULL));
}

static void check_media_extras(void)
{
    IslandScene s = {
        .width = 440, .height = 208,
        .x = 7, .y = 5, .radius = 28, .expansion = 1, .page_progress = 1,
        .no_calendar = TRUE, .accent = 0x64edaf,
        .media = {.has_player = TRUE, .playing = TRUE, .title = "Một bài hát",
                  .artist = "Nghệ sĩ", .can_previous = TRUE, .can_next = TRUE,
                  .can_toggle = TRUE, .can_seek = TRUE, .player_count = 1,
                  .length_us = 148 * G_USEC_PER_SEC, .position_us = 40 * G_USEC_PER_SEC},
    };
    const int meta_y = s.y + 71;
    const int chip_x = s.x + 353;
    const int cover_x = s.x + 95;
    const int app_x = s.x + 141;
    const int app_y = s.y + 172;
    const int button_y = s.y + 168;
    const int shuffle_x = s.x + 190;
    const int loop_x = s.x + 388;
    const int play_x = s.x + 289;
    const int step = 60;
    const int lyric_y = s.y + 138;
    CHECK(island_view_hit(&s, chip_x, meta_y, NULL) == ISLAND_HIT_BODY);
    CHECK(island_view_hit(&s, cover_x, meta_y, NULL) == ISLAND_HIT_BODY);
    CHECK(island_view_hit(&s, shuffle_x, button_y, NULL) == ISLAND_HIT_BODY);
    CHECK(island_view_hit(&s, loop_x, button_y, NULL) == ISLAND_HIT_BODY);
    cairo_surface_t *plain = render_scene(&s);

    s.media.player_count = 2;
    s.media.can_raise = s.media.can_shuffle = s.media.can_loop = TRUE;
    CHECK(island_view_hit(&s, chip_x, meta_y, NULL) == ISLAND_HIT_PLAYER);
    CHECK(island_view_hit(&s, cover_x, meta_y, NULL) == ISLAND_HIT_RAISE);
    CHECK(island_view_hit(&s, app_x, app_y, NULL) == ISLAND_HIT_RAISE);
    CHECK(island_view_hit(&s, shuffle_x, button_y, NULL) == ISLAND_HIT_SHUFFLE);
    CHECK(island_view_hit(&s, loop_x, button_y, NULL) == ISLAND_HIT_LOOP);
    CHECK(island_view_hit(&s, play_x, button_y, NULL) == ISLAND_HIT_TOGGLE);
    CHECK(island_view_hit(&s, play_x - step, button_y, NULL) == ISLAND_HIT_PREVIOUS);
    CHECK(island_view_hit(&s, play_x + step, button_y, NULL) == ISLAND_HIT_NEXT);
    CHECK(island_view_hit(&s, play_x, s.y + 119, NULL) == ISLAND_HIT_SEEK);
    cairo_surface_t *automatic = render_scene(&s);
    CHECK(region_changes(plain, automatic, chip_x - 45, meta_y - 10,
                         chip_x + 45, meta_y + 10) > 100);
    CHECK(region_changes(plain, automatic, shuffle_x - 12, button_y - 12,
                         shuffle_x + 12, button_y + 12) > 60);
    CHECK(region_changes(plain, automatic, loop_x - 12, button_y - 12,
                         loop_x + 12, button_y + 12) > 60);

    s.media.manual_player = s.media.shuffle = TRUE;
    s.media.player_name = "Shortwave";
    s.media.loop_mode = 2;
    s.lyric = "Giữ lại một chút nắng";
    cairo_surface_t *playlist = render_scene(&s);
    CHECK(region_changes(automatic, playlist, chip_x - 39, meta_y - 8,
                         chip_x + 20, meta_y + 8) > 20);
    CHECK(region_changes(automatic, playlist, play_x - 50, lyric_y - 8,
                         play_x + 50, lyric_y + 8) > 40);
    CHECK(region_changes(automatic, playlist, shuffle_x - 12, button_y - 12,
                         shuffle_x + 12, button_y + 12) > 60);
    CHECK(region_changes(automatic, playlist, loop_x - 12, button_y - 12,
                         loop_x + 12, button_y + 12) > 60);
    s.media.loop_mode = 1;
    cairo_surface_t *track = render_scene(&s);
    CHECK(region_changes(playlist, track, loop_x - 4, button_y - 4,
                         loop_x + 4, button_y + 4) > 1);
    cairo_surface_destroy(plain);
    cairo_surface_destroy(automatic);
    cairo_surface_destroy(playlist);
    cairo_surface_destroy(track);

    s.previous_page = PAGE_SHELF;
    s.page_progress = .5;
    const double offset = island_view_page_offset(&s);
    CHECK(offset != 0);
    CHECK(island_view_hit(&s, chip_x + offset, meta_y, NULL) == ISLAND_HIT_PLAYER);
    CHECK(island_view_hit(&s, cover_x + offset, meta_y, NULL) == ISLAND_HIT_RAISE);
    CHECK(island_view_hit(&s, shuffle_x + offset, button_y, NULL) == ISLAND_HIT_SHUFFLE);
    CHECK(island_view_hit(&s, loop_x + offset, button_y, NULL) == ISLAND_HIT_LOOP);
    s.page = PAGE_SHELF;
    CHECK(island_view_hit(&s, chip_x, meta_y, NULL) == ISLAND_HIT_BODY);
    s.page = PAGE_HOME;
    s.expansion = 0;
    CHECK(island_view_hit(&s, chip_x, meta_y, NULL) == ISLAND_HIT_BODY);
    CHECK(island_view_hit(&s, cover_x, meta_y, NULL) == ISLAND_HIT_BODY);
    CHECK(island_view_hit(&s, shuffle_x, button_y, NULL) == ISLAND_HIT_BODY);
    CHECK(island_view_hit(&s, loop_x, button_y, NULL) == ISLAND_HIT_BODY);
}

static void check_source_list(void)
{
    IslandPanel panel = {0};
    for (int narrow = 0; narrow <= 1; ++narrow) {
        IslandSourceRow rows[] = {
            {.label = "Tự chọn", .detail = "Ưu tiên nguồn đang phát", .active = TRUE},
            {.label = "Firefox", .detail = "Một bài hát", .playing = TRUE},
            {.label = "VLC"},
            {.label = "Một tên thẻ trình duyệt rất dài", .detail = "Trình duyệt"},
        };
        IslandScene s = {
            .x = 7, .y = 5, .width = narrow ? 440 : 680,
            .height = 208, .radius = 28,
            .expansion = 1, .page_progress = 1, .no_calendar = narrow,
            .panel = &panel, .accent = 0x64edaf, .date_time = "21:48",
            .audio = {.has_output = TRUE, .has_input = TRUE, .output_volume = .65},
            .has_brightness = TRUE, .screen_percent = 45,
            .show_battery = TRUE, .battery_percent = 87,
            .sources = rows, .source_count = G_N_ELEMENTS(rows),
        };
        const int right = s.x + s.width - 28;
        const int chip_x = s.x + 369;
        const int chip_y = s.y + 83;
        const int brightness_x = s.x + 286;
        const int brightness_y = s.y + 173;
        CHECK(island_view_hit(&s, chip_x, chip_y, NULL) == ISLAND_HIT_BODY);
        CHECK(island_view_source_hit(&s, chip_x, chip_y) == -1);
        cairo_surface_t *without_chip = render_scene(&s);
        s.tab_sources = TRUE;
        CHECK(island_view_hit(&s, chip_x, chip_y, NULL) == ISLAND_HIT_PLAYER);
        CHECK(island_view_hit(&s, brightness_x, brightness_y, NULL) == ISLAND_HIT_BRIGHTNESS);
        cairo_surface_t *with_chip = render_scene(&s);
        CHECK(region_changes(without_chip, with_chip, chip_x - 25, chip_y - 10,
                             chip_x + 25, chip_y + 10) > 40);
        cairo_surface_destroy(without_chip);
        cairo_surface_destroy(with_chip);
        s.expansion = 0;
        CHECK(island_view_hit(&s, chip_x, chip_y, NULL) == ISLAND_HIT_BODY);
        s.expansion = 1;
        s.page = PAGE_SHELF;
        CHECK(island_view_hit(&s, chip_x, chip_y, NULL) == ISLAND_HIT_BODY);
        s.page = PAGE_HOME;

        s.media = (IslandMediaSnapshot){
            .has_player = TRUE, .player_count = 1, .title = "Nhạc",
            .playing = TRUE, .can_toggle = TRUE,
        };
        CHECK(island_view_hit(&s, chip_x, s.y + 71, NULL) == ISLAND_HIT_PLAYER);
        cairo_surface_t *home = render_scene(&s);

        const int title_y = s.y + 59;
        const int row1 = s.y + 97;
        const int row_step = 39;
        const int row2 = row1 + row_step, row3 = row2 + row_step;
        const int body_x = s.x + 60, top = s.y + 40;
        s.sources_open = TRUE;
        CHECK(island_view_source_hit(&s, body_x, row1) == 0);
        CHECK(island_view_source_hit(&s, body_x, row2) == 1);
        CHECK(island_view_source_hit(&s, body_x, row3) == 2);
        CHECK(island_view_source_hit(&s, body_x, row1 + 19) == -1);
        CHECK(island_view_source_hit(&s, s.x - 1, row1) == -1);
        CHECK(island_view_source_hit(&s, right - 15, title_y) == -2);
        CHECK(island_view_source_hit(&s, right - 85, title_y) == -1);
        CHECK(island_view_source_hit(&s, right - 50, title_y) == -4);
        CHECK(island_view_hit(&s, s.x + s.width / 2, s.y + 168, NULL) ==
              ISLAND_HIT_BODY);
        CHECK(!island_view_nav_hit(&s, s.x + 40, s.y + 21, NULL));
        CHECK(!island_view_nav_hit(&s, s.x + 520, row1, NULL));
        cairo_surface_t *list = render_scene(&s);
        CHECK(region_changes(home, list, body_x, top, right, row3) > 300);
        cairo_surface_destroy(home);
        s.media.title = "Không còn hiện tiêu đề bài hát";
        s.media.has_player = FALSE;
        s.show_battery = FALSE;
        cairo_surface_t *same_list = render_scene(&s);
        CHECK(region_changes(list, same_list, s.x, top, s.x + s.width, s.y + s.height) == 0);
        cairo_surface_destroy(same_list);
        /* A space keeps the label in the same place but hides all detail ink. */
        rows[0].detail = " ";
        cairo_surface_t *blank_detail = render_scene(&s);
        CHECK(region_changes(list, blank_detail, body_x, row1 + 1,
                             body_x + 180, row1 + 6) > 15);
        CHECK(region_changes(list, blank_detail, body_x, row1 + 6,
                             body_x + 180, row1 + 13) > 15);
        CHECK(region_changes(list, blank_detail, body_x, row1 + 15,
                             body_x + 180, row1 + 18) == 0);
        cairo_surface_destroy(blank_detail);
        rows[0].detail = "Ưu tiên nguồn đang phát";
        rows[0].active = rows[1].playing = FALSE;
        cairo_surface_t *no_badges = render_scene(&s);
        CHECK(region_changes(list, no_badges, s.x + 26, row1 - 10, body_x, row1 + 10) > 40);
        CHECK(region_changes(list, no_badges, right - 85, row2 - 10, right, row2 + 10) > 40);
        cairo_surface_destroy(no_badges);

        s.source_offset = ISLAND_SOURCE_ROWS;
        CHECK(island_view_source_hit(&s, body_x, row1) == 3);
        CHECK(island_view_source_hit(&s, body_x, row2) == -1);
        CHECK(island_view_source_hit(&s, right - 85, title_y) == -3);
        CHECK(island_view_source_hit(&s, right - 50, title_y) == -1);
        cairo_surface_t *last = render_scene(&s);
        CHECK(region_changes(list, last, body_x, top, right, row3) > 300);
        cairo_surface_destroy(list);
        cairo_surface_destroy(last);

        s.sources_loading = TRUE;
        CHECK(island_view_source_hit(&s, body_x, row1) == -1);
        CHECK(island_view_source_hit(&s, right - 85, title_y) == -1);
        CHECK(island_view_source_hit(&s, right - 15, title_y) == -2);
        cairo_surface_t *loading = render_scene(&s);
        s.sources_loading = FALSE;
        s.source_count = 0;
        CHECK(island_view_source_hit(&s, body_x, row1) == -1);
        CHECK(island_view_source_hit(&s, right - 15, title_y) == -2);
        cairo_surface_t *empty = render_scene(&s);
        CHECK(region_changes(loading, empty, body_x, row1, right, row3) > 40);
        cairo_surface_destroy(loading);
        cairo_surface_destroy(empty);
    }
}

static void check_time_controls(void)
{
    IslandPanel panel = {0};
    for (int wide = 0; wide <= 1; ++wide) {
        IslandScene s = {
            .x = 11, .y = 6, .width = wide ? 680 : 440,
            .height = 208, .radius = 28, .expansion = 1, .page_progress = 1,
            .date_time = "Thứ Ba · 21:48", .panel = &panel, .no_calendar = !wide,
            .tab_sources = TRUE, .show_battery = TRUE, .battery_percent = 60,
            .has_brightness = TRUE, .audio = {.has_output = TRUE, .has_input = TRUE},
            .accent = 0x64edaf, .timer_seconds = 300,
        };
        const int trigger_x = s.x + 65, trigger_y = s.y + 22;
        CHECK(island_view_time_hit(&s, trigger_x, trigger_y) == -1);
        cairo_surface_t *disabled = render_scene(&s);
        s.time_tools = TRUE;
        cairo_surface_t *enabled = render_scene(&s);
        CHECK(region_changes(disabled, enabled, trigger_x - 10, trigger_y - 10,
                             trigger_x + 10, trigger_y + 10) > 60);
        cairo_surface_destroy(disabled);
        cairo_surface_destroy(enabled);
        for (int player = 0; player < 2; ++player) {
            s.media = (IslandMediaSnapshot){.has_player = player, .can_raise = TRUE,
                                            .player_count = 2, .title = "Orbit"};
            for (int y = s.y + 7; y <= s.y + 37; ++y) {
                for (int x = trigger_x - 16; x <= trigger_x + 16; ++x) {
                    if (island_view_time_hit(&s, x, y) != 0)
                        continue;
                    IslandPage target;
                    CHECK(island_view_nav_hit(&s, x, y, &target) && target == PAGE_TIME);
                    CHECK(island_view_hit(&s, x, y, NULL) == ISLAND_HIT_BODY);
                }
            }
            CHECK(island_view_time_hit(&s, trigger_x, trigger_y) == 0);
        }
        s.expansion = 0;
        CHECK(island_view_time_hit(&s, trigger_x, trigger_y) == -1);
        s.expansion = 1;
        s.sources_open = TRUE;
        CHECK(island_view_time_hit(&s, trigger_x, trigger_y) == -1);
        s.sources_open = FALSE;
        s.page = PAGE_SHELF;
        CHECK(island_view_time_hit(&s, trigger_x, trigger_y) == -1);
        s.page = PAGE_TIME;
        const int cx = s.x + s.width / 2, card_y = s.y + 135;
        const int control_y = s.y + 182;
        const int close_x = s.x + s.width - 43;
        const int close_y = s.y + 59;
        CHECK(island_view_time_hit(&s, close_x, close_y) == -1);
        CHECK(island_view_time_hit(&s, cx - 45, control_y) == 6);
        CHECK(island_view_time_hit(&s, cx + 60, control_y) == 7);
        CHECK(island_view_time_hit(&s, cx - 90, card_y) == 8);
        CHECK(island_view_time_hit(&s, cx + 90, card_y) == 9);
        IslandPage target;
        CHECK(island_view_nav_hit(&s, s.x + 40, s.y + 21, &target) && target == PAGE_HOME);
        CHECK(island_view_hit(&s, cx, control_y, NULL) == ISLAND_HIT_BODY);
        cairo_surface_t *idle = render_scene(&s);
        s.timer_active = TRUE; /* A paused timer cannot be adjusted. */
        CHECK(island_view_time_hit(&s, cx + 90, card_y) == -1);
        CHECK(island_view_time_hit(&s, cx - 45, control_y) == 6);
        cairo_surface_t *paused = render_scene(&s);
        CHECK(region_changes(idle, paused, cx - 118, card_y - 15,
                             cx - 69, card_y + 10) > 50);
        CHECK(region_changes(idle, paused, cx - 100, control_y - 8,
                             cx + 17, control_y + 8) > 25);
        cairo_surface_destroy(idle);
        cairo_surface_destroy(paused);
        s.timer_active = FALSE;
        s.time_mode = 1;
        CHECK(island_view_time_hit(&s, cx - 90, card_y) == -1);
        CHECK(island_view_time_hit(&s, cx + 90, card_y) == -1);
        s.agenda_enabled = TRUE;
        const double tab_width = MIN(488, s.width - 56) / 4;
        const int tab_y = s.y + 89;
        for (int i = 0; i < 4; ++i)
            CHECK(island_view_time_hit(&s, cx + (i - 1.5) * tab_width, tab_y) == 2 + i);
        s.time_mode = 3;
        CHECK(island_view_time_hit(&s, cx - 45, control_y) == -1);
        s.time_tools = FALSE;
        CHECK(island_view_time_hit(&s, cx + 1.5 * tab_width, tab_y) == -1);
        s.page = PAGE_HOME;
        CHECK(island_view_time_hit(&s, trigger_x, trigger_y) == 0);

        if (wide) {
            const int left = s.x + 422, right = s.x + s.width - 28;
            const int top = s.y + 119, bottom = s.y + 192;
            s.agenda_status = "Chưa kết nối lịch";
            cairo_surface_t *unconnected = render_scene(&s);
            s.agenda_status = "Không có sự kiện";
            cairo_surface_t *empty = render_scene(&s);
            s.agenda_status = "Không có quyền truy cập lịch";
            cairo_surface_t *denied = render_scene(&s);
            CHECK(region_changes(unconnected, empty, left, top, right, bottom) > 20);
            CHECK(region_changes(empty, denied, left, top, right, bottom) > 20);
            s.agenda_lines[0] = "09:00 · Họp nhóm";
            s.agenda_lines[1] = "11:00 · Hẹn khám";
            s.agenda_lines[2] = "15:30 · Uống trà";
            s.agenda_next = "Tiếp theo sau 18 phút";
            cairo_surface_t *events = render_scene(&s);
            CHECK(region_changes(denied, events, left, s.y + 165, right, bottom) > 50);
            IslandPage page;
            CHECK(island_view_nav_hit(&s, right - 25, s.y + 128, &page));
            CHECK(page == PAGE_CALENDAR);
            cairo_surface_destroy(events);
            cairo_surface_destroy(denied);
            cairo_surface_destroy(empty);
            cairo_surface_destroy(unconnected);
        }
    }
}

static void check_time_navigation(void)
{
    const IslandPanel panel = {0};
    const IslandQuick quick = {.enabled = {TRUE}};
    IslandScene s = {
        .x = 13, .y = 8, .width = 440, .height = 256, .radius = 28,
        .expansion = 1, .round_top = TRUE, .hide_border = TRUE, .page_progress = 1,
        .page = PAGE_TIME, .panel = &panel, .quick = &quick,
        .time_tools = TRUE, .agenda_enabled = TRUE, .notification_center = TRUE,
        .timer_seconds = 174, .timer_running = TRUE, .timer_active = TRUE, .timer_progress = .42,
        .expanded_clock = "18:42",
    };
    const IslandPage order[] = {PAGE_HOME, PAGE_SHELF, PAGE_CALENDAR,
                                PAGE_NOTIFICATIONS, PAGE_QUICK, PAGE_TIME};
    for (guint i = 0; i < G_N_ELEMENTS(order); ++i)
        CHECK(island_view_page_at(&s, i) == order[i]);
    const int x[] = {40, 92, 118, 144, 170};
    IslandPage target;
    for (guint i = 0; i < G_N_ELEMENTS(x); ++i) {
        cairo_rectangle_t b;
        CHECK(island_view_nav_hit(&s, s.x + x[i], s.y + 21, &target) && target == order[i]);
        CHECK(island_view_button_at(&s, s.x + x[i], s.y + 21, &b));
        CHECK(b.x + b.width / 2 == x[i]);
    }
    CHECK(!island_view_nav_hit(&s, s.x + 66, s.y + 21, NULL));
    CHECK(island_view_time_hit(&s, s.x + 66, s.y + 21) == -1);
    s.no_calendar = TRUE;
    CHECK(island_view_nav_hit(&s, s.x + 118, s.y + 21, &target) && target == PAGE_NOTIFICATIONS);
    CHECK(!island_view_nav_hit(&s, s.x + 170, s.y + 21, NULL));
    s.no_calendar = FALSE;

    const double left = 28, y = s.y + 89;
    s.page_transition = TRUE;
    s.previous_page = PAGE_HOME;
    s.page_progress = .5;
    CHECK(island_view_time_hit(&s, s.x + left + 120, y) == -1);
    CHECK(island_view_nav_hit(&s, s.x + 40, s.y + 21, &target) && target == PAGE_HOME);
    s.page_progress = .8;
    const double slide = island_view_page_offset(&s);
    CHECK(slide > 0);
    cairo_rectangle_t b;
    CHECK(island_view_button_at(&s, s.x + left + 120 + slide, y, &b));
    CHECK(island_view_time_hit(&s, s.x + left + 120 + slide, y) == 3);
    CHECK(fabs(b.x - (left + 96 + slide)) < .001);

    /* Timer data changes only the sliding body, not the header or silhouette. */
    cairo_surface_t *moving = render_scene(&s);
    s.timer_seconds = 173;
    cairo_surface_t *updated = render_scene(&s);
    CHECK(region_changes(moving, updated, s.x, s.y, s.x + s.width, s.y + 40) == 0);
    CHECK(region_changes(moving, updated, s.x + 150, s.y + 105, s.x + 290, s.y + 160) > 20);
    CHECK(alpha_at(updated, s.x, s.y) == 0 && alpha_at(updated, s.x + 439, s.y + 255) == 0);
    cairo_surface_destroy(updated);
    cairo_surface_destroy(moving);

    s.page = PAGE_NOTIFICATIONS;
    s.previous_page = PAGE_TIME;
    s.page_progress = .45;
    CHECK(island_view_time_hit(&s, s.x + left + 120, y) == -1);
    s.app_name = "Synthetic";
    cairo_surface_t *redacted = render_scene(&s);
    s.timer_seconds = 120;
    s.agenda_lines[0] = "Synthetic event";
    cairo_surface_t *same = render_scene(&s);
    CHECK(region_changes(redacted, same, s.x, s.y, s.x + s.width, s.y + s.height) == 0);
    CHECK(!island_view_nav_hit(&s, s.x + 40, s.y + 21, NULL));
    cairo_surface_destroy(same);
    cairo_surface_destroy(redacted);
}

static void check_holiday_month(void)
{
    /* February 1, 2024 was a Thursday. Test the VN holiday with its selection chip. */
    const struct { guint day; guint32 color; } dates[] = {
        {27, 0xffab9d}, /* Vietnamese Doctors' Day */
        {14, 0x9bbfff}, /* Valentine's Day */
        {10, 0xf1ce8e}, /* Tết Nguyên đán */
        {13, 0},        /* Ordinary day */
    };
    IslandPanel panel = {.year = 2024, .month = 2, .selected_day = 27, .lunar_dates = TRUE};
    IslandScene s = {
        .x = 9, .y = 6, .width = 680,
        .height = ISLAND_CALENDAR_HEIGHT, .radius = 28, .expansion = 1, .page_progress = 1,
        .page = PAGE_CALENDAR, .panel = &panel, .accent = 0x64edaf,
    };
    panel.holiday_groups = 0;
    cairo_surface_t *no_holidays = render_scene(&s);
    panel.holiday_groups = ISLAND_HOLIDAY_VN | ISLAND_HOLIDAY_WORLD | ISLAND_HOLIDAY_LUNAR;
    cairo_surface_t *holidays = render_scene(&s);
    const double cell = 394.16 / 7.0;
    const int row = 37;
    for (guint i = 0; i < G_N_ELEMENTS(dates); ++i) {
        const int slot = 3 + dates[i].day - 1;
        const int x = s.x + 16 + 18 + (slot % 7 + .5) * cell;
        const int top = s.y + 102 + slot / 7 * row, y = top + row / 2 - 7;
        const int changes = region_changes(no_holidays, holidays, x - 20, top,
                                           x + 20, top + row);
        if (!dates[i].color) {
            CHECK(changes == 0);
            continue;
        }
        CHECK(changes > 20);
        /* Selection keeps its own background; other holidays tint the full chip. */
        if (dates[i].day == panel.selected_day)
            CHECK(changes == region_changes(no_holidays, holidays, x - 10, y - 8, x + 11, y + 8));
        else
            CHECK(changes > 500);
        CHECK(region_changes(no_holidays, holidays, x + 15, top, x + 20, top + row) == 0);
        int colored = 0;
        for (int py = y - 8; py < y + 8; ++py)
            for (int px = x - 10; px < x + 11; ++px)
                colored += (pixel_at(holidays, px, py) & 0xffffff) == dates[i].color;
        CHECK(colored > 0);
    }
    cairo_surface_destroy(holidays);
    cairo_surface_destroy(no_holidays);
}

static void check_calendar_details(void)
{
    IslandPanel panel = {
        .year = 2024, .month = 1, .selected_day = 2, .holiday_groups = ISLAND_HOLIDAY_VN,
    };
    IslandScene s = {
        .x = 9, .y = 6, .width = 680,
        .height = ISLAND_CALENDAR_HEIGHT, .radius = 28, .expansion = 1, .page_progress = 1,
        .page = PAGE_CALENDAR, .panel = &panel, .accent = 0x64edaf,
    };
    const int detail_left = s.x + 449;
    const int detail_top = s.y + 196;
    const int detail_right = s.x + s.width - 35;
    const int detail_bottom = s.y + 324;
    panel.holiday_groups = ISLAND_HOLIDAY_VN;
    panel.lunar_dates = FALSE;
    cairo_surface_t *upcoming = render_scene(&s);
    panel.lunar_dates = TRUE;
    cairo_surface_t *lunar = render_scene(&s);
    CHECK(region_changes(upcoming, lunar, s.x + 20, s.y + 102,
                         s.x + 420, s.y + 210) > 100);
    panel.hover_day = 4;
    panel.events[0] = "09:30 · Họp nhóm";
    panel.events[1] = "10:15 · Xem báo cáo";
    cairo_surface_t *events = render_scene(&s);
    CHECK(region_changes(lunar, events, detail_left, detail_top,
                         detail_right, detail_bottom) > 50);
    panel.holiday_groups = 0;
    cairo_surface_t *only_events = render_scene(&s);
    CHECK(region_changes(events, only_events, detail_left, detail_top,
                         detail_right, detail_bottom) == 0);
    panel.hover_day = 0;
    cairo_surface_t *no_hover = render_scene(&s);
    CHECK(region_changes(only_events, no_hover, s.x + 120, s.y + 102,
                         s.x + 250, s.y + 125) > 20);
    panel.previous_year = 2023;
    panel.previous_month = 12;
    panel.slide_direction = 1;
    panel.slide_progress = .45;
    cairo_surface_t *sliding = render_scene(&s);
    CHECK(region_changes(no_hover, sliding, s.x, s.y, s.x + s.width, s.y + 100) == 0);
    CHECK(region_changes(no_hover, sliding, detail_left, detail_top,
                         detail_right, detail_bottom) == 0);
    CHECK(region_changes(no_hover, sliding, s.x + 20, s.y + 102,
                         s.x + 420, s.y + 210) > 100);
    cairo_surface_destroy(sliding);
    cairo_surface_destroy(no_hover);
    cairo_surface_destroy(only_events);
    cairo_surface_destroy(events);
    cairo_surface_destroy(lunar);
    cairo_surface_destroy(upcoming);
    panel.slide_direction = 0;
    panel.events[0] = panel.events[1] = NULL;
}

static void check_holiday_agenda(void)
{
    IslandPanel panel = {0};
    for (int week = 0; week <= 1; ++week) {
        IslandScene s = {
            .x = 11, .y = 6, .width = week ? 680 : 440,
            .height = 208, .radius = 28, .expansion = 1, .page_progress = 1,
            .panel = &panel, .agenda_enabled = TRUE, .agenda_holidays = TRUE,
            .time_tools = !week, .page = week ? PAGE_HOME : PAGE_TIME, .time_mode = 3,
            .agenda_status = " ", .agenda_next = " ", .agenda_lines = {" ", " "},
            .accent = 0x64edaf,
        };
        const int left = s.x + (week ? 422 : 40);
        const int right = s.x + s.width - (week ? 28 : 40);
        const int title_y = s.y + (week ? 128 : 122);
        const int first_y = s.y + (week ? 144 : 141);
        const int step = week ? 14 : 15;
        cairo_surface_t *quiet = render_scene(&s);
        s.agenda_heading = "Ngày lễ sắp tới";
        s.agenda_status = "Không có quyền truy cập lịch";
        s.agenda_lines[0] = "01/01 · Tết Dương lịch";
        s.agenda_lines[1] = "30/04 · Ngày Thống nhất";
        s.agenda_next = "01/05 · Quốc tế Lao động";
        cairo_surface_t *full = render_scene(&s);
        CHECK(region_changes(quiet, full, left, title_y - 7, right, title_y + 7) > 30);
        for (int row = 0; row < 4; ++row) {
            const int row_y = first_y + row * step;
            CHECK(region_changes(quiet, full, left, row_y - 6, right, row_y + 6) > 30);
        }
        if (week) {
            IslandPage page;
            CHECK(region_changes(quiet, full, right - 80, title_y - 7, right, title_y + 7) == 0);
            CHECK(island_view_nav_hit(&s, right - 25, title_y, &page));
            CHECK(page == PAGE_CALENDAR);
        }
        cairo_surface_destroy(full);
        cairo_surface_destroy(quiet);
    }
}

static void check_compact_timer(void)
{
    IslandScene s = {
        .x = 8, .y = 5, .width = 248, .height = 44, .radius = 28,
        .page_progress = 1, .dynamic_motion = TRUE, .music_progress = 1,
        .media = {.has_player = TRUE, .playing = TRUE, .can_toggle = TRUE, .title = "Orbit"},
        .time_tools = TRUE, .timer_active = TRUE, .timer_running = TRUE,
        .timer_seconds = 90, .timer_progress = .4, .accent = 0x64edaf,
    };
    const int l = s.x + 25, r = s.x + s.width - 25, y = s.y + 22;
    cairo_surface_t *running = render_scene(&s);
    CHECK(island_view_hit(&s, s.x + s.width - 30, y, NULL) == ISLAND_HIT_BODY);
    s.timer_running = FALSE;
    cairo_surface_t *paused = render_scene(&s);
    CHECK(region_changes(running, paused, l, y - 9, r, y + 11) > 20);
    s.timer_progress = .8;
    cairo_surface_t *later = render_scene(&s);
    CHECK(region_changes(paused, later, l, y + 7, r, y + 11) > 20);
    cairo_surface_destroy(running);
    cairo_surface_destroy(paused);
    cairo_surface_destroy(later);

    for (int audio = 0; audio <= 1; ++audio) {
        s.system_notice = audio ? NULL : "Đã kết nối Bluetooth";
        s.audio_feedback = audio ? ISLAND_AUDIO_FEEDBACK_OUTPUT : ISLAND_AUDIO_FEEDBACK_NONE;
        s.timer_active = TRUE;
        cairo_surface_t *notice = render_scene(&s);
        s.timer_active = FALSE;
        cairo_surface_t *without_timer = render_scene(&s);
        CHECK(region_changes(notice, without_timer, 0, 0, s.x + s.width, s.y + s.height) == 0);
        cairo_surface_destroy(without_timer);
        cairo_surface_destroy(notice);
    }
}

static cairo_surface_t *solid_cover(double red, double blue)
{
    cairo_surface_t *cover = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 21, 16);
    cairo_t *cr = cairo_create(cover);
    cairo_set_source_rgb(cr, red, 0, blue);
    cairo_paint(cr);
    cairo_destroy(cr);
    return cover;
}

static void check_app_banner(void)
{
    cairo_surface_t *icon = solid_cover(1, 0);
    const int width = 416, pad = 28;
    const int left = pad + 52;
    const char *body =
        "Đây là một dòng thông báo dài để kiểm tra việc rút gọn ở cuối dòng, "
        "kể cả khi có thêm nhiều ký tự sẽ không vừa trong khung. A";
    IslandScene s = {
        .width = width, .height = 86,
        .radius = 28, .hide_border = TRUE, .accent = 0x64edaf,
        .app_name = "Thư", .app_title = "<b></b>", .app_body = body,
        .app_icon = icon, .app_action = TRUE, .expansion = 0,
    };
    cairo_surface_t *banner = render_scene(&s);
    CHECK(pixel_at(banner, pad + 20, 43) == 0xffff0000);
    CHECK(alpha_at(banner, 0, 85) == 0);
    CHECK(island_view_contains(&s, width - pad, 43));
    CHECK(island_view_hit(&s, width - pad, 43, NULL) == ISLAND_HIT_BODY);
    s.banner_close = TRUE;
    cairo_surface_t *closable = render_scene(&s);
    int close_x = width - 38;
    CHECK(island_view_banner_close_hit(&s, close_x, 43));
    CHECK(!island_view_banner_close_hit(&s, close_x - 19, 43));
    CHECK(region_changes(banner, closable, close_x - 10, 33, close_x + 10, 53) > 50);
    cairo_surface_destroy(closable);
    s.banner_close = FALSE;

    s.app_title = " ";  /* Empty markup tags must render as literal text. */
    cairo_surface_t *blank_title = render_scene(&s);
    CHECK(region_changes(banner, blank_title, left, 33, left + 95, 51) > 40);
    CHECK(region_changes(banner, blank_title, left, 16, width - pad, 32) == 0);
    cairo_surface_destroy(blank_title);
    s.app_title = "<b></b>";

    char *ellipsized = g_strdup(body);
    ellipsized[strlen(ellipsized) - 1] = 'B';
    s.app_body = ellipsized;
    cairo_surface_t *same_body = render_scene(&s);
    CHECK(region_changes(banner, same_body, 0, 0, width, 86) == 0);
    cairo_surface_destroy(same_body);
    g_free(ellipsized);
    s.app_body = " ";
    cairo_surface_t *blank_body = render_scene(&s);
    CHECK(region_changes(banner, blank_body, left, 53, width - pad - 24, 70) > 100);
    CHECK(region_changes(banner, blank_body, 0, 70, width, 86) == 0);
    cairo_surface_destroy(blank_body);
    s.app_body = body;

    s.app_action = FALSE;
    cairo_surface_t *no_action = render_scene(&s);
    CHECK(region_changes(banner, no_action, width - pad - 9, 38, width - pad, 48) > 8);
    cairo_surface_destroy(no_action);
    s.app_action = TRUE;

    s.app_icon = NULL;
    s.date_time = "Chi tiết không hiện";
    s.media.has_player = s.media.playing = s.media.can_toggle = TRUE;
    s.audio_feedback = ISLAND_AUDIO_FEEDBACK_OUTPUT;
    s.system_notice = "Đang sạc";
    cairo_surface_t *fallback = render_scene(&s);
    CHECK(green_at(fallback, pad + 20, 48) > 110); /* bell rim */
    CHECK(region_changes(banner, fallback, pad, 23, pad + 40, 63) > 200);
    CHECK(region_changes(banner, fallback, left, 0, width, 86) == 0);
    cairo_surface_destroy(fallback);

    s.app_title = s.app_body = NULL;
    cairo_surface_t *redacted = render_scene(&s);
    s.app_action = FALSE;
    s.demo_media = s.sources_open = TRUE;
    s.page = PAGE_TIME;
    s.time_tools = TRUE;
    cairo_surface_t *same_redacted = render_scene(&s);
    CHECK(region_changes(redacted, same_redacted, 0, 0, width, 86) == 0);
    int identity = 0;
    for (int y = 0; y < 86; ++y)
        for (int x = 0; x < width; ++x)
            if (green_at(redacted, x, y) > 100) {
                CHECK(abs(x - width / 2) < 45 && abs(y - 43) < 16);
                ++identity;
            }
    CHECK(identity > 70);
    cairo_surface_destroy(same_redacted);
    cairo_surface_destroy(redacted);

    s.demo_media = s.sources_open = s.time_tools = FALSE;
    s.page = PAGE_HOME;
    s.audio_feedback = ISLAND_AUDIO_FEEDBACK_NONE;
    s.system_notice = NULL;
    const int compact = 248, button = compact - 30;
    s.width = compact;
    s.height = 44;
    CHECK(island_view_hit(&s, button, 22, NULL) == ISLAND_HIT_BODY);
    s.app_name = NULL;
    CHECK(island_view_hit(&s, button, 22, NULL) == ISLAND_HIT_TOGGLE);
    s.app_name = "Thư";
    /* Detail stays hidden if only one axis has reached the banner size. */
    const int sizes[][2] = {{compact, 44}, {width, 44}, {compact, 86}, {width, 66}};
    for (unsigned i = 0; i < G_N_ELEMENTS(sizes); ++i) {
        s.width = sizes[i][0];
        s.height = sizes[i][1];
        s.app_title = "Tin nhắn mới";
        s.app_body = body;
        cairo_surface_t *opening = render_scene(&s);
        s.app_title = " ";
        s.app_body = " ";
        cairo_surface_t *blank_opening = render_scene(&s);
        const int changes = region_changes(opening, blank_opening, 0, 0, s.width, s.height);
        CHECK(i == 3 ? changes > 20 : changes == 0);
        cairo_surface_destroy(blank_opening);
        cairo_surface_destroy(opening);
    }
    cairo_surface_destroy(banner);
    cairo_surface_destroy(icon);
}

static void check_cover_alignment(void)
{
    IslandScene s = {.width = 440,
        .height = 208, .radius = 28, .expansion = 1,
        .page_progress = 1, .music_progress = 1, .accent = 0x50eada,
        .media = {.has_player = TRUE, .playing = TRUE}};
    const int x = 28, y = 58, size = 128;
    /* A centered square on landscape/portrait covers must stay square. */
    for (int mode = -1; mode <= 2; mode++) {
        s.media.has_player = mode >= 0;
        if (mode > 0) {
            int w = mode == 1 ? 96 : 64, h = 160 - w;
            s.cover = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);
            cairo_t *cr = cairo_create(s.cover);
            cairo_set_source_rgb(cr, 0, 1, 0);
            cairo_rectangle(cr, w / 2 - 16, h / 2 - 16, 32, 32);
            cairo_fill(cr);
            cairo_destroy(cr);
        }
        cairo_surface_t *image = render_scene(&s);
        int left = size, right = -1, top = size, bottom = -1;
        for (int j = 0; j < size; j++)
            for (int i = 0; i < size; i++)
                if (green_at(image, x + i, y + j) > 110) {
                    left = MIN(left, i);
                    right = MAX(right, i);
                    top = MIN(top, j);
                    bottom = MAX(bottom, j);
                }
        CHECK(right > left && bottom > top);
        CHECK(abs(left + right + 1 - size) <= 1);
        CHECK(abs(top + bottom + 1 - size) <= 1);
        if (mode > 0) {
            CHECK(abs(right - left + 1 - size / 2) <= 1);
            CHECK(abs(bottom - top + 1 - size / 2) <= 1);
            cairo_surface_destroy(s.cover);
            s.cover = NULL;
        }
        cairo_surface_destroy(image);
    }
}

static void check_cover_crossfade(void)
{
    cairo_surface_t *red = solid_cover(1, 0), *blue = solid_cover(0, 1);
    /* Check both compact and expanded cover slots. */
    for (int expanded = 0; expanded <= 1; ++expanded) {
        IslandScene s = {
            .width = expanded ? 440 : 248,
            .height = expanded ? 208 : 44, .radius = 28,
            .expansion = expanded, .page_progress = 1, .music_progress = 1,
            .media = {.has_player = TRUE, .playing = TRUE},
            .cover = blue,
        };
        const int x = expanded ? 91 : 34;
        const int y = expanded ? 122 : 22;
        cairo_surface_t *unblended = render_scene(&s);
        CHECK(pixel_at(unblended, x, y) == 0xff0000ff);
        s.previous_cover = red;
        cairo_surface_t *old = render_scene(&s);
        CHECK(pixel_at(old, x, y) == 0xffff0000);
        s.cover_progress = .5;
        cairo_surface_t *half = render_scene(&s);
        const uint32_t mix = pixel_at(half, x, y);
        CHECK(alpha_at(half, x, y) == 255);
        CHECK(green_at(half, x, y) == 0);
        CHECK(abs((int)((mix >> 16) & 255) - 128) <= 1);
        CHECK(abs((int)(mix & 255) - 128) <= 1);
        s.cover_progress = 1;
        cairo_surface_t *settled = render_scene(&s);
        CHECK(region_changes(unblended, settled, 0, 0, s.width, s.height) == 0);
        cairo_surface_destroy(unblended);
        cairo_surface_destroy(old);
        cairo_surface_destroy(half);
        cairo_surface_destroy(settled);
    }
    cairo_surface_destroy(red);
    cairo_surface_destroy(blue);
}

static void write_scaled_preview(IslandScene s, const char *dir, const char *name, double scale)
{
    if (!dir || !*dir)
        return;
    s.x = s.y = 0;
    cairo_surface_t *image = cairo_image_surface_create(CAIRO_FORMAT_ARGB32,
        (int)ceil(s.width * scale), (int)ceil(s.height * scale));
    cairo_surface_set_device_scale(image, scale, scale);
    cairo_t *cr = cairo_create(image);
    island_view_draw(cr, &s);
    CHECK(cairo_status(cr) == CAIRO_STATUS_SUCCESS);
    cairo_destroy(cr);
    g_autofree char *path = g_build_filename(dir, name, NULL);
    CHECK(cairo_surface_write_to_png(image, path) == CAIRO_STATUS_SUCCESS);
    cairo_surface_destroy(image);
}

static void write_preview(IslandScene s, const char *dir, const char *name)
{
    write_scaled_preview(s, dir, name, 1);
}

static cairo_surface_t *graphic_cover(gboolean soft)
{
    cairo_surface_t *surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 256, 256);
    cairo_t *cr = cairo_create(surface);
    cairo_pattern_t *wash = cairo_pattern_create_linear(15, 220, 230, 22);
    cairo_pattern_add_color_stop_rgb(wash, 0, .06, .06, .27);
    cairo_pattern_add_color_stop_rgb(wash, .44, .53, .17, .60);
    cairo_pattern_add_color_stop_rgb(wash, 1, .98, .29, .37);
    cairo_set_source(cr, wash);
    cairo_paint(cr);
    cairo_pattern_destroy(wash);
    wash = cairo_pattern_create_radial(166, 83, 5, 166, 83, soft ? 124 : 46);
    cairo_pattern_add_color_stop_rgba(wash, 0, 1, .91, .61, 1);
    cairo_pattern_add_color_stop_rgba(wash, soft ? 1 : .99, 1, .45, .25, soft ? 0 : 1);
    cairo_set_source(cr, wash);
    cairo_arc(cr, 166, 83, soft ? 124 : 46, 0, 2 * G_PI);
    cairo_fill(cr);
    cairo_pattern_destroy(wash);
    if (!soft) {
        for (int i = 0; i < 11; i++) {
            cairo_set_source_rgba(cr, .98, .75, .67, .79 - i * .039);
            cairo_set_line_width(cr, 2.2);
            cairo_move_to(cr, 0, 150 + 10 * i);
            cairo_curve_to(cr, 58, 59 + 12 * i, 167, 236 + 9 * i, 256, 144 + 12 * i);
            cairo_stroke(cr);
        }
        cairo_set_source_rgb(cr, 1, .89, .76);
        cairo_select_font_face(cr, "serif", CAIRO_FONT_SLANT_ITALIC, CAIRO_FONT_WEIGHT_BOLD);
        cairo_set_font_size(cr, 26);
        cairo_move_to(cr, 20, 49);
        cairo_show_text(cr, "Afterglow");
    }
    cairo_destroy(cr);
    return surface;
}

static void check_cover_options(void)
{
    cairo_surface_t *art = graphic_cover(FALSE), *blur = graphic_cover(TRUE);
    cairo_surface_t *red = solid_cover(1, 0);
    cairo_surface_t *blue = solid_cover(0, 1);
    cairo_surface_t *badge = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 32, 32);
    cairo_t *cr = cairo_create(badge);
    cairo_set_source_rgb(cr, .19, .10, .22);
    cairo_paint(cr);
    cairo_set_source_rgb(cr, 1, .64, .46);
    cairo_set_line_width(cr, 2.6);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    for (int i = 0; i < 5; i++) {
        const int x = 8 + 4 * i, extent[] = {3, 6, 9, 6, 3};
        cairo_move_to(cr, x, 16 - extent[i]);
        cairo_line_to(cr, x, 16 + extent[i]);
    }
    cairo_stroke(cr);
    cairo_destroy(cr);
    const char *previews = g_getenv("ISLAND_COVER_PREVIEW_DIR");
    IslandScene s = {.x = 12, .y = 6, .width = 440,
        .height = 208, .radius = 28, .expansion = 1,
        .page_progress = 1, .music_progress = 1, .accent = 0xfca68f,
        .media = {.has_player = TRUE, .playing = TRUE, .can_raise = TRUE,
            .title = "Afterglow", .artist = "Night Archives", .can_toggle = TRUE},
        .cover = red};
    const int x = s.x + 28, y = s.y + 58;
    const int size = 128, cx = x + size / 2, cy = y + size / 2;
    cairo_surface_t *original = render_scene(&s);
    s.cover_scale = 100;
    s.cover_shape = "default";
    cairo_surface_t *defaults = render_scene(&s);
    CHECK(region_changes(original, defaults, 0, 0, s.x + s.width, s.y + s.height) == 0);
    cairo_surface_destroy(original);
    cairo_surface_destroy(defaults);

    s.cover_scale = 70;
    s.cover_shape = "square";
    const int inset = (int)ceil(.15 * size) + 1;
    cairo_surface_t *square = render_scene(&s);
    CHECK(pixel_at(square, x + inset, y + inset) == 0xffff0000);
    CHECK(pixel_at(square, x + 2, cy) != 0xffff0000);
    CHECK(island_view_cover_hit(&s, x + inset, y + inset));
    CHECK(!island_view_cover_hit(&s, x + 2, cy));
    cairo_surface_destroy(square);
    s.cover_shape = "rounded";
    s.cover_radius = 30;
    CHECK(!island_view_cover_hit(&s, x + inset, y + inset));
    CHECK(island_view_cover_hit(&s, cx, y + inset));
    s.cover_shape = "circle";
    CHECK(!island_view_cover_hit(&s, x + inset, y + inset));
    CHECK(island_view_cover_hit(&s, cx, cy));
    CHECK(island_view_hit(&s, cx, cy, NULL) == ISLAND_HIT_RAISE);
    CHECK(island_view_hit(&s, x + 2, cy, NULL) != ISLAND_HIT_RAISE);
    cairo_rectangle_t bounds;
    CHECK(island_view_button_at(&s, cx, cy, &bounds));
    CHECK(fabs(bounds.width - .70 * size) < 1e-6);
    CHECK(fabs(bounds.x - (x - s.x + .15 * size)) < 1e-6);
    cairo_surface_t *circle = render_scene(&s);
    CHECK(pixel_at(circle, x + inset, y + inset) != 0xffff0000);
    cairo_surface_destroy(circle);

    s.cover_shape = "square";
    s.cover_vinyl = TRUE;
    s.previous_cover = red;
    s.cover = blue;
    s.cover_progress = .5;
    cairo_surface_t *blend = render_scene(&s);
    const uint32_t mix = pixel_at(blend, cx, cy + size / 6);
    CHECK(abs((int)((mix >> 16) & 255) - 128) <= 1);
    CHECK(abs((int)(mix & 255) - 128) <= 1);
    CHECK(pixel_at(blend, cx, cy) != mix);
    CHECK(!island_view_cover_hit(&s, x + inset, y + inset));
    cairo_surface_destroy(blend);
    s.cover = NULL;
    CHECK(island_view_cover_hit(&s, cx, cy));
    s.cover_progress = 1;
    CHECK(!island_view_cover_hit(&s, cx, cy));
    cairo_surface_t *fallback = render_scene(&s);
    s.cover_vinyl = FALSE;
    s.cover_shape = "circle";
    cairo_surface_t *plain_fallback = render_scene(&s);
    CHECK(region_changes(fallback, plain_fallback, x, y, x + size, y + size) == 0);
    cairo_surface_destroy(fallback);
    cairo_surface_destroy(plain_fallback);
    s.previous_cover = NULL;
    s.cover = art;
    s.cover_shape = "rounded";
    cairo_surface_t *plain = render_scene(&s);
    s.cover_hover = 1;
    cairo_surface_t *zoom = render_scene(&s);
    CHECK(region_changes(plain, zoom, x, y, x + size, y + size) > 40);
    CHECK(region_changes(plain, zoom, x + size, y, s.x + s.width, y + size) == 0);
    cairo_surface_destroy(plain);
    cairo_surface_destroy(zoom);

    s.cover_scale = 90;
    s.cover_hover = 0;
    s.date_time = "Thứ Tư · 21:48";
    s.media.length_us = 213 * G_USEC_PER_SEC;
    s.media.position_us = 74 * G_USEC_PER_SEC;
    s.media.can_seek = TRUE;
    s.media.can_previous = s.media.can_next = TRUE;
    s.player_icon = badge;
    write_preview(s, previews, "cover-notch-rounded.png");
    s.player_icon = blue; /* Synthetic badge isolates the rotation from its overlay. */
    s.cover_vinyl = TRUE;
    cairo_surface_t *still = render_scene(&s);
    s.cover_angle = G_PI / 2;
    cairo_surface_t *turned = render_scene(&s);
    CHECK(region_changes(still, turned, x, y, x + size, y + size) > 60);
    int badge_pixels = 0;
    for (int dy = 0; dy < size; dy++) {
        for (int dx = 0; dx < size; dx++) {
            if (pixel_at(still, x + dx, y + dy) == 0xff0000ff) {
                CHECK(pixel_at(turned, x + dx, y + dy) == 0xff0000ff);
                badge_pixels++;
            }
        }
    }
    CHECK(badge_pixels > 10);
    s.cover_angle = .43;
    s.player_icon = badge;
    write_preview(s, previews, "cover-notch-vinyl.png");
    s.player_icon = blue;
    s.cover_angle = G_PI / 2;
    s.cover_blur = blur;
    cairo_surface_t *backdrop = render_scene(&s);
    CHECK(region_changes(turned, backdrop, x + size, y, s.x + s.width - 20, y + 30) > 200);
    CHECK(pixel_at(turned, cx + size / 5, cy) == pixel_at(backdrop, cx + size / 5, cy));
    CHECK(alpha_at(backdrop, s.x - 1, cy) == 0);
    s.player_icon = badge;
    s.cover_angle = .43;
    write_preview(s, previews, "cover-notch-blurred.png");
    cairo_surface_destroy(backdrop);
    cairo_surface_destroy(still);
    cairo_surface_destroy(turned);

    s.page = PAGE_CALENDAR;
    CHECK(!island_view_cover_hit(&s, cx, cy));
    cairo_surface_t *other_page = render_scene(&s);
    s.cover_blur = NULL;
    cairo_surface_t *without_blur = render_scene(&s);
    CHECK(region_changes(other_page, without_blur, 0, 0, s.x + s.width, s.y + s.height) == 0);
    cairo_surface_destroy(other_page);
    cairo_surface_destroy(without_blur);
    s.page = PAGE_HOME;
    s.previous_page = PAGE_CALENDAR;
    s.page_progress = .4;
    const double offset = island_view_page_offset(&s);
    const double right_inside = x + .94 * size;
    CHECK(fabs(offset) > 8);
    CHECK(island_view_cover_hit(&s, right_inside + offset, cy));
    CHECK(!island_view_cover_hit(&s, right_inside + fabs(offset), cy));
    s.page_progress = 0;
    CHECK(!island_view_cover_hit(&s, cx + island_view_page_offset(&s), cy));
    s.previous_page = PAGE_HOME;
    s.page_progress = 1;
    s.expansion = 0;
    s.width = 248;
    s.height = 44;
    const double compact_x = s.x + 34, compact_y = s.y + 22;
    CHECK(island_view_cover_hit(&s, compact_x, compact_y));
    s.cover_blur = blur;
    cairo_surface_t *compact = render_scene(&s);
    s.cover_blur = NULL;
    cairo_surface_t *no_compact_blur = render_scene(&s);
    CHECK(region_changes(compact, no_compact_blur, 0, 0, s.x + s.width, s.y + s.height) == 0);
    cairo_surface_destroy(compact);
    cairo_surface_destroy(no_compact_blur);
    s.app_name = "Orbit";
    CHECK(!island_view_cover_hit(&s, compact_x, compact_y));
    cairo_surface_destroy(art);
    cairo_surface_destroy(blur);
    cairo_surface_destroy(red);
    cairo_surface_destroy(blue);
    cairo_surface_destroy(badge);
}

static void check_custom_colors(void)
{
    const guint32 explicit = 0x01000000u;
    const char *previews = g_getenv("ISLAND_COLOR_PREVIEW_DIR");
    cairo_surface_t *cover = solid_cover(0, 1);
    IslandScene s = {
        .width = 248, .height = 44, .radius = 28,
        .hide_border = TRUE, .page_progress = 1, .system_notice = "Độ sáng",
        .brightness_notice = TRUE, .brightness_percent = 65,
    };
    const int cx = s.width / 2, fill_x = cx - 30;
    cairo_surface_t *defaults = render_scene(&s);
    CHECK(pixel_at(defaults, fill_x, 22) == 0xff9addcc);
    CHECK(alpha_at(defaults, cx, 6) == 255);
    CHECK(pixel_at(defaults, cx, 6) == 0xff000000);

    s.background_rgb = explicit;
    cairo_surface_t *black = render_scene(&s);
    CHECK(pixel_at(black, cx, 6) == 0xff000000);
    const int changes = region_changes(defaults, black, 0, 0, s.width, s.height);
    CHECK(changes == 0);
    cairo_surface_destroy(black);
    cairo_surface_destroy(defaults);

    s.background_rgb = explicit | 0xffffff;
    s.accent_rgb = explicit; /* Protected gray, not the inherited mint. */
    cairo_surface_t *light = render_scene(&s);
    const uint32_t background = pixel_at(light, cx, 6);
    const uint32_t fill = pixel_at(light, fill_x, 22);
    const unsigned gray = background & 255, bright_gray = fill & 255;
    CHECK(gray >= 48 && gray <= 56);
    CHECK(background == (0xff000000u | gray * 0x010101u));
    CHECK(pixel_at(light, cx, 37) == background);
    CHECK(bright_gray >= 162 && bright_gray <= 166);
    CHECK(fill == (0xff000000u | bright_gray * 0x010101u));
    cairo_surface_destroy(light);
    s.surface_opacity = .85;
    s.hide_border = FALSE;
    write_preview(s, previews, "colors-notch-light.png");

    s.background_rgb = explicit | 0x15273b;
    s.accent_rgb = explicit | 0xffffff;
    s.surface_opacity = .70;
    s.hide_border = TRUE;
    cairo_surface_t *translucent = render_scene(&s);
    const uint32_t premultiplied = pixel_at(translucent, cx, 6);
    CHECK(abs((int)(premultiplied >> 24) - 179) <= 1);
    CHECK(abs((int)((premultiplied >> 16) & 255) - 15) <= 1);
    CHECK(abs((int)((premultiplied >> 8) & 255) - 27) <= 1);
    CHECK(abs((int)(premultiplied & 255) - 41) <= 1);
    CHECK(pixel_at(translucent, fill_x, 22) == 0xffffffff);
    CHECK(alpha_at(translucent, 0, 43) == 0);
    cairo_surface_destroy(translucent);

    s.surface_opacity = 1;
    cairo_surface_t *solid = render_scene(&s);
    CHECK(pixel_at(solid, cx, 6) == 0xff15273b);
    CHECK(pixel_at(solid, cx, 37) == 0xff15273b);
    cairo_surface_destroy(solid);

    s.width = 440;
    s.height = 208;
    s.expansion = 1;
    s.system_notice = NULL;
    s.no_calendar = TRUE;
    s.cover = cover;
    s.media = (IslandMediaSnapshot){
        .has_player = TRUE, .playing = TRUE, .can_toggle = TRUE,
        .can_previous = TRUE, .can_next = TRUE, .can_seek = TRUE,
        .title = "Một chút nắng", .artist = "Radio Orbit", .player_count = 1,
        .position_us = 42 * G_USEC_PER_SEC, .length_us = 145 * G_USEC_PER_SEC,
    };
    s.accent = 0x80adff; /* Mimic the artwork-derived input set by main.c. */
    s.accent_rgb = explicit | 0xffaf83;
    cairo_surface_t *custom = render_scene(&s);
    s.accent = 0x7cefba;
    cairo_surface_t *other_cover_tint = render_scene(&s);
    CHECK(region_changes(custom, other_cover_tint, 0, 0, s.width, s.height) == 0);
    s.accent_rgb = 0;
    cairo_surface_t *inherited = render_scene(&s);
    CHECK(region_changes(custom, inherited, 0, 0, s.width, s.height) > 100);
    CHECK(pixel_at(custom, 91, 122) == 0xff0000ff);
    cairo_surface_destroy(custom);
    cairo_surface_destroy(other_cover_tint);
    cairo_surface_destroy(inherited);

    s.cover = NULL; /* Use the accent-tinted placeholder in the previews. */
    s.hide_border = FALSE;
    s.accent_rgb = explicit | 0xffaf83;
    s.expanded_clock = "16:48";
    s.audio = (IslandAudioSnapshot){.has_output = TRUE, .output_volume = .65};
    s.has_brightness = TRUE;
    s.screen_percent = 48;
    write_preview(s, previews, "colors-notch-custom.png");
    cairo_surface_destroy(cover);
}

static void write_notice_preview(IslandScene s, const char *name)
{
    write_preview(s, g_getenv("ISLAND_NOTICE_PREVIEW_DIR"), name);
}

static void check_expanded_clock(void)
{
    IslandPanel panel = {.year = 2026, .month = 12, .selected_day = 23, .lunar_dates = TRUE,
                         .events = {"Họp nhóm thiết kế"}};
    g_autoptr(GFile) file = g_file_new_for_path("/tmp/Bản nháp thiết kế.pdf");
    CHECK(island_panel_add(&panel, file));
    panel.pinned[0] = TRUE;
    panel.details[0] = g_strdup("PDF · 824 kB");
    const IslandNoticeRow notices[] = {
        {.app = "Lịch", .title = "Họp nhóm thiết kế", .body = "Bắt đầu sau 15 phút.",
         .time = "16:35", .action = TRUE, .unread = TRUE},
        {.app = "Orbit Radio", .title = "Danh sách phát mới", .time = "15:51"},
    };
    const IslandSourceRow sources[] = {
        {.label = "Orbit Radio", .detail = "Giữ lại một chút nắng", .active = TRUE, .playing = TRUE},
        {.label = "Trình duyệt", .detail = "Phiên phát khác"},
    };
    const struct {
        const char *name;
        IslandPage page;
        gboolean playing, drop, time, sources, auto_sliders;
        int slider_kind;
    } cases[] = {
        {"home-idle", PAGE_HOME, FALSE, FALSE, FALSE, FALSE, TRUE, 0},
        {"home-playing-brightness", PAGE_HOME, TRUE, FALSE, FALSE, FALSE, TRUE, 2},
        {"home-playing-volume", PAGE_HOME, TRUE, FALSE, FALSE, FALSE, TRUE, 1},
        {"home-playing-fixed", PAGE_HOME, TRUE, FALSE, FALSE, FALSE, FALSE, 0},
        {"calendar", PAGE_CALENDAR, FALSE, FALSE, FALSE, FALSE, TRUE, 0},
        {"shelf", PAGE_SHELF, FALSE, FALSE, FALSE, FALSE, TRUE, 0},
        {"shelf-drag", PAGE_SHELF, FALSE, TRUE, FALSE, FALSE, TRUE, 0},
        {"notifications", PAGE_NOTIFICATIONS, FALSE, FALSE, FALSE, FALSE, TRUE, 0},
        {"time-tools", PAGE_TIME, TRUE, FALSE, TRUE, FALSE, TRUE, 0},
        {"sources", PAGE_HOME, TRUE, FALSE, FALSE, TRUE, TRUE, 0},
    };
    for (int narrow = 0; narrow <= 1; ++narrow) {
        for (guint i = 0; i < G_N_ELEMENTS(cases); ++i) {
            const gboolean home = cases[i].page == PAGE_HOME;
            const gboolean playing = cases[i].playing;
            if (narrow && (!home || cases[i].time || cases[i].sources))
                continue; /* The narrow fixtures cover the Home panel. */
            panel.drop_active = cases[i].drop;
            IslandScene s = {
                .x = 8, .y = 6, .width = narrow ? 440 : 680,
                .height = cases[i].page == PAGE_CALENDAR ? ISLAND_CALENDAR_HEIGHT :
                    home ? 208 : 256,
                .radius = 28, .expansion = 1,
                .no_calendar = narrow, .page = cases[i].page, .page_progress = 1, .panel = &panel,
                .dynamic_motion = cases[i].slider_kind != 0, .elastic_motion = i <= 2, .music_progress = playing,
                .date_time = "Thứ Tư 23/12", .accent = 0x86dcc3,
                .show_battery = TRUE, .on_ac = TRUE, .battery_percent = 94,
                .time_tools = TRUE, .agenda_enabled = TRUE, .timer_seconds = 300,
                .notification_center = TRUE, .quick = &(IslandQuick){.enabled = {TRUE}}, .notices = notices,
                .notice_count = G_N_ELEMENTS(notices), .notice_unread = 1,
                .sources = sources, .source_count = G_N_ELEMENTS(sources), .tab_sources = TRUE,
                .sources_open = cases[i].sources,
                .has_brightness = TRUE, .screen_percent = 72,
                .auto_sliders = cases[i].auto_sliders, .slider_kind = cases[i].slider_kind,
                .slider_progress = cases[i].slider_kind ? 1 : 0,
                .audio = {.has_output = TRUE, .output_volume = .68, .has_input = TRUE},
                .media = {
                    .has_player = playing, .playing = playing, .title = "Giữ lại một chút nắng",
                    .artist = "Orbit Radio", .can_toggle = TRUE, .can_previous = TRUE,
                    .can_next = TRUE, .can_loop = TRUE, .can_shuffle = TRUE, .can_seek = TRUE,
                    .length_us = 200 * G_USEC_PER_SEC, .position_us = 82 * G_USEC_PER_SEC,
                },
            };
            /* Keep the label spacing but omit clock ink in the reference frame. */
            s.expanded_clock = "";
            cairo_surface_t *without = render_scene(&s);
            s.expanded_clock = "16:48";
            s.date_time = "Thứ Tư 23/12 · 16:48";
            cairo_surface_t *with = render_scene(&s);
            const int cx = s.x + s.width / 2, cy = s.y + 34;
            const int top = cy - 7, bottom = cy + 7;
            CHECK(region_changes(without, with, cx - 22, top, cx, bottom) > 25);
            CHECK(region_changes(without, with, cx, top, cx + 22, bottom) > 25);
            CHECK(region_changes(without, with, 0, 0, s.x + s.width, s.y + s.height) ==
                  region_changes(without, with, cx - 22, top, cx + 22, bottom));
            for (int y = top; y < bottom; ++y)
                for (int x = cx - 22; x < cx + 22; ++x)
                    if (pixel_at(without, x, y) != pixel_at(with, x, y))
                        CHECK(green_at(without, x, y) < 100);
            cairo_surface_destroy(with);
            cairo_surface_destroy(without);

            g_autofree char *name = g_strdup_printf("clock-%s-%s.png",
                narrow ? "notch-440" : "notch-680", cases[i].name);
            write_preview(s, g_getenv("ISLAND_CLOCK_PREVIEW_DIR"), name);

            if (i == 0) {
                s.width = 192;
                s.height = 36;
                s.expansion = 0;
                with = render_scene(&s);
                s.expanded_clock = NULL;
                without = render_scene(&s);
                CHECK(region_changes(without, with, 0, 0, s.x + s.width, s.y + s.height) == 0);
                cairo_surface_destroy(with);
                cairo_surface_destroy(without);
            }
        }
    }
    island_panel_clear(&panel);
}

static void check_expanded_notice(void)
{
    IslandQuick quick = {.enabled = {TRUE, TRUE, TRUE, TRUE, TRUE},
                        .status = "Bộ công cụ sẵn sàng"};
    const IslandPanel panel = {.year = 2026, .month = 12, .selected_day = 23};
    const IslandNoticeRow row = {.app = "Lịch", .title = "Họp nhóm", .unread = TRUE};
    const double expansions[] = {0, .999};
    IslandScene s = {
        .x = 8, .y = 6, .width = 680, .height = 208,
        .radius = 28, .expansion = 1,
        .date_time = "Thứ Tư 23/12 · 16:48", .expanded_clock = "16:48",
        .quick = &quick, .panel = &panel, .notification_center = TRUE,
        .time_tools = TRUE,
        .notices = &row, .notice_count = 1, .notice_unread = 1,
        .audio = {.has_output = TRUE, .has_input = TRUE, .output_volume = .68},
        .has_brightness = TRUE, .screen_percent = 72,
        .media = {.has_player = TRUE, .playing = TRUE, .title = "Giữ lại một chút nắng",
                  .artist = "Orbit Radio", .can_toggle = TRUE},
    };
    const IslandPage pages[] = {PAGE_HOME, PAGE_HOME, PAGE_CALENDAR, PAGE_SHELF,
                                PAGE_NOTIFICATIONS, PAGE_QUICK, PAGE_QUICK};
    for (guint i = 0; i < G_N_ELEMENTS(pages); ++i) {
        const gboolean idle = i == 0;
        s.previous_page = s.page = pages[i];
        s.width = idle ? 440 : 680;
        s.no_calendar = idle;
        s.height = s.page == PAGE_CALENDAR ? ISLAND_CALENDAR_HEIGHT :
                   s.page == PAGE_HOME ? 208 : 256;
        s.media.has_player = s.media.playing = !idle;
        quick.camera_on = quick.camera_capture = quick.video_enabled =
            quick.video_mode = quick.recording = i == G_N_ELEMENTS(pages) - 1;
        s.expanded_notice = NULL;
        cairo_surface_t *without = render_scene(&s);
        s.expanded_notice = "Chia sẻ màn hình · Bật";
        cairo_surface_t *with = render_scene(&s);
        s.expanded_notice = "Camera · Đã tắt";
        cairo_surface_t *other = render_scene(&s);
        const int w = s.x + s.width, h = s.y + s.height, cx = s.x + s.width / 2;
        /* No changes outside the notice lane, including the centered
         * clock, the camera controls and the button or page labels. */
        const gboolean tools = s.page == PAGE_QUICK;
        const int left = tools ? cx - 104 : s.x + 28;
        const int right = tools ? cx + 104 : cx - 34;
        const int cy = s.y + (tools ? 21 : 40);
        const int top = cy - (tools ? 7 : 5), bottom = cy + (tools ? 7 : 5);
        int changes = region_changes(without, with, left, top, right, bottom);
        CHECK(changes > 100);
        CHECK(changes == region_changes(without, with, 0, 0, w, h));
        CHECK(region_changes(with, other, left, top, right, bottom) > 100);
        for (int y = top; y < bottom; ++y)
            for (int x = left; x < right; ++x)
                if (pixel_at(without, x, y) != pixel_at(with, x, y))
                    CHECK(green_at(without, x, y) < 100);
        cairo_surface_destroy(other);
        cairo_surface_destroy(with);
        cairo_surface_destroy(without);
    }

    s.page = s.previous_page = PAGE_HOME;
    for (guint i = 0; i < G_N_ELEMENTS(expansions); ++i) {
        s.expansion = expansions[i];
        s.width = i ? 680 : 192;
        s.height = i ? 208 : 36;
        s.expanded_notice = "";
        cairo_surface_t *without = render_scene(&s);
        s.expanded_notice = "Camera · Đã tắt";
        cairo_surface_t *with = render_scene(&s);
        CHECK(region_changes(without, with, 0, 0, s.x + s.width, s.y + s.height) == 0);
        cairo_surface_destroy(with);
        cairo_surface_destroy(without);
    }
}

static void check_page_transition_guards(void)
{
    const IslandPanel panel = {.year = 2026, .month = 12};
    IslandQuick quick = {.enabled = {TRUE, TRUE, TRUE, TRUE, TRUE}, .camera_capture = TRUE};
    IslandScene s = {
        .width = 440, .height = 208, .radius = 28, .expansion = 1,
        .page = PAGE_HOME, .previous_page = PAGE_HOME, .page_progress = 1,
        .no_calendar = TRUE, .no_file_shelf = TRUE, .panel = &panel, .quick = &quick,
    };
    cairo_surface_t *settled = render_scene(&s);
    s.page_transition = TRUE;
    s.page = PAGE_SHELF;
    s.page_progress = .5;
    cairo_surface_t *hidden = render_scene(&s);
    CHECK(region_changes(settled, hidden, 0, 0, s.width, s.height) == 0);
    cairo_surface_destroy(hidden);
    cairo_surface_destroy(settled);

    s.page = PAGE_HOME;
    s.previous_page = PAGE_QUICK;
    const struct { double expansion; int width, height; const char *app; } overrides[] = {
        {0, 192, 36, NULL}, {1, 440, 208, "Orbit"},
    };
    for (guint i = 0; i < G_N_ELEMENTS(overrides); ++i) {
        s.expansion = overrides[i].expansion;
        s.width = overrides[i].width;
        s.height = overrides[i].height;
        s.app_name = overrides[i].app;
        s.page_progress = 1;
        settled = render_scene(&s);
        s.page_progress = .5;
        cairo_surface_t *guarded = render_scene(&s);
        CHECK(region_changes(settled, guarded, 0, 0, s.width, s.height) == 0);
        cairo_surface_destroy(guarded);
        cairo_surface_destroy(settled);
    }
    s.app_name = NULL;
    s.width = 680;
    s.height = 256;
    quick.frame = solid_cover(.8, .2);
    s.page = PAGE_HOME;
    s.page_progress = 0;
    quick.camera_on = FALSE;
    cairo_surface_t *leaving_closed = render_scene(&s);
    quick.camera_on = TRUE;
    cairo_surface_t *leaving_live = render_scene(&s);
    CHECK(region_changes(leaving_closed, leaving_live, 0, 0, s.width, s.height) == 0);
    s.page = PAGE_QUICK;
    s.page_progress = 1;
    cairo_surface_t *active_live = render_scene(&s);
    CHECK(region_changes(leaving_live, active_live, 0, 0, s.width, s.height) > 100);
    cairo_surface_destroy(active_live);
    cairo_surface_destroy(leaving_live);
    cairo_surface_destroy(leaving_closed);
    cairo_surface_destroy(quick.frame);
}

static unsigned quick_hits(const IslandScene *s)
{
    unsigned hits = 0;
    for (int y = 1; y < s->height; y += 4)
        for (int x = 1; x < s->width; x += 4) {
            int action = island_view_quick_action(s, s->x + x, s->y + y);
            if (action < 0)
                continue;
            CHECK(action < QUICK_COUNT);
            CHECK((action == 4) == (y < 40));
            hits |= 1u << action;
            cairo_rectangle_t b;
            CHECK(island_view_button_at(s, s->x + x, s->y + y, &b));
            CHECK(x >= b.x && x < b.x + b.width && y >= b.y && y < b.y + b.height);
        }
    return hits;
}

static void check_quick_tools(void)
{
    IslandQuick q = {.metrics = METRICS_ALL, .values = {23, 65, 43, 51, 82, 31},
                     .favorite = {"Dolphin", "Firefox", "Kate"},
                     .history = {"Đoạn văn bản", "Mục thứ hai", "Dòng thứ ba"},
                     .state = {1, 0, 1, -1}, .camera_capture = TRUE};
    const IslandPanel panel = {0};
    const char *preview_dir = g_getenv("ISLAND_QUICK_PREVIEW_DIR");
    const unsigned camera_basic = (1u << 4) | (1u << QUICK_MIRROR) | (1u << QUICK_ENLARGE);
    const unsigned camera_all = camera_basic | (1u << QUICK_SHUTTER) | (1u << QUICK_DELAY);
    for (guint i = 0; i < G_N_ELEMENTS(q.enabled); i++)
        q.enabled[i] = TRUE;
    IslandScene s = {.x = 8, .y = 6, .width = 680, .height = 256,
                     .expansion = 1, .radius = 28, .page_progress = 1,
                     .page = PAGE_QUICK, .expanded_clock = "16:48", .quick = &q,
                     .show_battery = TRUE, .battery_percent = 77, .panel = &panel};
    const int cx = s.x + s.width / 2, cy = s.y + 21;
    const int cam_x = s.x + 110;
    IslandPage page;
    cairo_rectangle_t b;
    CHECK(quick_hits(&s) == 65535u);
    CHECK(island_view_quick_action(&s, cam_x, cy) == 4);
    CHECK(island_view_button_at(&s, cam_x, cy, &b) && b.width >= 30 && b.height >= 28);
    CHECK(!island_view_nav_hit(&s, cam_x, cy, NULL));
    CHECK(island_view_nav_hit(&s, s.x + 40, cy, &page) && page == PAGE_HOME);
    CHECK(!island_view_button_at(&s, cx, cy, NULL));
    CHECK(island_view_nav_hit(&s, s.x + 66, cy, &page) && page == PAGE_SHELF);
    CHECK(!island_view_button_at(&s, s.x + s.width - 106, cy, NULL));
    CHECK(!island_view_button_at(&s, s.x + s.width - 49, cy, NULL));
    s.page_progress = .5;
    CHECK(island_view_quick_action(&s, cam_x, cy) == -1);
    s.page_progress = .8;
    CHECK(island_view_page_offset(&s) > 0);
    CHECK(island_view_button_at(&s, cam_x, cy, &b) && b.x == 92);
    s.page_progress = 1;
    write_preview(s, preview_dir, "notch.png");

    s.height = 256;
    q.camera_on = TRUE;
    CHECK(quick_hits(&s) == camera_basic);
    CHECK(!island_view_button_at(&s, cx, s.y + 223, NULL));
    q.frame = cairo_image_surface_create(CAIRO_FORMAT_RGB24, 640, 360);
    cairo_t *camera = cairo_create(q.frame);
    cairo_set_source_rgb(camera, 35 / 255., 80 / 255., 93 / 255.);
    cairo_paint(camera);
    cairo_set_source_rgb(camera, 121 / 255., 71 / 255., 95 / 255.);
    cairo_rectangle(camera, 320, 0, 320, 360);
    cairo_fill(camera);
    cairo_set_source_rgb(camera, .94, .76, .55);
    cairo_arc(camera, 487, 112, 47, 0, 2 * G_PI);
    cairo_fill(camera);
    cairo_destroy(camera);
    CHECK(quick_hits(&s) == camera_all);
    cairo_surface_t *with_capture = render_scene(&s);
    q.camera_capture = FALSE;
    CHECK(quick_hits(&s) == camera_basic);
    CHECK(island_view_quick_action(&s, cx - 43, s.y + 223) == QUICK_MIRROR);
    CHECK(island_view_quick_action(&s, cx + 43, s.y + 223) == QUICK_ENLARGE);
    cairo_surface_t *preview_only = render_scene(&s);
    CHECK(green_at(with_capture, cx, s.y + 223) > 220);
    CHECK(green_at(preview_only, cx, s.y + 223) < 150);
    write_preview(s, preview_dir, "notch-camera-view-only.png");
    cairo_surface_destroy(with_capture);
    cairo_surface_destroy(preview_only);
    q.camera_capture = TRUE;
    q.photo_busy = TRUE;
    const unsigned locked = (1u << 4) | (1u << QUICK_ENLARGE);
    CHECK(quick_hits(&s) == locked);
    q.photo_busy = FALSE;

    q.camera_zoom = TRUE;
    q.progress = 0;
    cairo_surface_t *opening = render_scene(&s);
    q.progress = 1;
    cairo_surface_t *open = render_scene(&s);
    CHECK(region_changes(opening, open, 0, 60, s.width, 190) > 1000);
    cairo_surface_destroy(opening);
    q.camera_zoom = FALSE;

    const int sample_y = s.y + 167;
    CHECK((pixel_at(open, cx - 45, sample_y) & 0xffffff) == 0x23505d);
    CHECK((pixel_at(open, cx + 45, sample_y) & 0xffffff) == 0x79475f);
    CHECK((pixel_at(open, cx - 90, sample_y) & 0xffffff) == 0x23505d);
    CHECK((pixel_at(open, cx - 130, sample_y) & 0xffffff) != 0x23505d);
    CHECK(island_view_quick_action(&s, cx, s.y + 223) == QUICK_SHUTTER);
    write_preview(s, preview_dir, "notch-camera.png");
    q.video_enabled = q.video_mode = TRUE;
    CHECK(quick_hits(&s) == (camera_all | (1u << QUICK_MODE) |
                             (1u << QUICK_VIDEO_MIC) | (1u << QUICK_QUALITY)));
    write_preview(s, preview_dir, "notch-video.png");
    for (int i = 0; i < 3; i++) {
        IslandScene variant = s;
        variant.font_family = i == 2 ? "Noto Sans" : "Cantarell";
        variant.font_scale = i == 0 ? 85 : i == 1 ? 100 : 120;
        q.video_height = i == 0 ? 480 : i == 1 ? 720 : 1080;
        q.camera_delay = 10;
        cairo_surface_t *image = render_scene(&variant);
        int top = 256, bottom = 0;
        for (int y = 205; y < 241; y++)
            for (int x = cx + 24; x < cx + 90; x++)
                if (island_view_quick_action(&variant, x, s.y + y) == QUICK_QUALITY &&
                    green_at(image, x, s.y + y) > 100) {
                    top = MIN(top, y);
                    bottom = MAX(bottom, y);
                }
        CHECK(bottom - top >= 5 && abs(top + bottom - 445) <= 3);
        cairo_surface_destroy(image);
        if (i == 2)
            write_preview(variant, preview_dir, "notch-1080.png");
    }
    q.camera_delay = 0;
    q.recording = TRUE;
    q.video_seconds = 73;
    CHECK(quick_hits(&s) == (locked | (1u << QUICK_SHUTTER) | (1u << QUICK_VIDEO_MIC)));
    q.video_mic = TRUE;
    write_preview(s, preview_dir, "notch-record.png");
    q.video_mic = FALSE;
    q.recording = FALSE;
    q.finalizing = TRUE;
    CHECK(quick_hits(&s) == locked);
    q.finalizing = q.video_enabled = q.video_mode = FALSE;
    q.camera_mirror = TRUE;
    cairo_surface_t *mirrored = render_scene(&s);
    CHECK(pixel_at(open, cx - 45, sample_y) == pixel_at(mirrored, cx + 45, sample_y));
    CHECK(pixel_at(open, cx + 45, sample_y) == pixel_at(mirrored, cx - 45, sample_y));
    cairo_surface_destroy(mirrored);
    cairo_surface_destroy(open);

    s.height = 300;
    q.camera_large = TRUE;
    CHECK(island_view_quick_action(&s, cx, s.y + 267) == QUICK_SHUTTER);
    CHECK(island_view_quick_action(&s, cx, s.y + 223) == -1);
    s.height = 344;
    CHECK(quick_hits(&s) == camera_all);
    CHECK(island_view_quick_action(&s, cx, s.y + 311) == QUICK_SHUTTER);
    cairo_surface_t *large = render_scene(&s);
    CHECK((pixel_at(large, cx - 45, s.y + 239) & 0xffffff) == 0x79475f);
    q.camera_delay = 10;
    q.countdown = 5;
    q.status = "Đang chờ chụp";
    CHECK(quick_hits(&s) == (locked | (1u << QUICK_SHUTTER)));
    CHECK(island_view_quick_action(&s, cx, s.y + 311) == QUICK_SHUTTER);
    cairo_surface_t *countdown = render_scene(&s);
    CHECK(region_changes(large, countdown, cx - 55, s.y + 137,
                         cx + 55, s.y + 210) > 1000);
    write_preview(s, preview_dir, "notch-camera-large.png");
    cairo_surface_destroy(large);
    cairo_surface_destroy(countdown);
    g_clear_pointer(&q.frame, cairo_surface_destroy);
    q.camera_on = q.camera_mirror = q.camera_large = FALSE;
    q.camera_delay = q.countdown = 0;
    q.status = NULL;
    IslandQuick defaults = q;
    for (int j = 4; j < 16; j++)
        defaults.enabled[j] = FALSE;
    s.quick = &defaults;
    s.height = 256;
    write_preview(s, preview_dir, "notch-default.png");
    cairo_surface_t *without_webcam = render_scene(&s);
    defaults.enabled[4] = TRUE;
    cairo_surface_t *with_webcam = render_scene(&s);
    /* A camera shortcut must change only the header, not the paired
     * cards and two rows of gauges. */
    CHECK(region_changes(without_webcam, with_webcam, cam_x - 18, s.y,
                         cam_x + 18, s.y + 40) > 50);
    CHECK(region_changes(without_webcam, with_webcam, s.x, s.y + 40,
                         s.x + s.width, s.y + s.height) == 0);
    CHECK(quick_hits(&s) == 31u);
    write_preview(s, preview_dir, "notch-webcam.png");
    cairo_surface_destroy(without_webcam);
    cairo_surface_destroy(with_webcam);
    defaults.animating = TRUE;
    defaults.progress = .4;
    cairo_surface_t *moving = render_scene(&s);
    defaults.animating = FALSE;
    cairo_surface_t *settled = render_scene(&s);
    CHECK(region_changes(moving, settled, 0, 60, s.width, 250) > 25);
    cairo_surface_destroy(moving);
    cairo_surface_destroy(settled);
    for (guint mask = 0; mask <= METRICS_ALL; mask++) {
        defaults.metrics = mask;
        cairo_surface_destroy(render_scene(&s));
    }
    puts("Quick Tools: webcam header, unchanged body, camera actions, mirror and 256/344 previews passed");
}

static void check_home_shortcuts(void)
{
    IslandPanel panel = {0};
    const IslandQuick tools = {.enabled = {TRUE}};
    const char *date = "Thứ Tư 23/12 · 16:48";
    IslandScene s = {
        .x = 12, .y = 8, .width = 440, .height = 208,
        .radius = 24, .expansion = 1, .page_progress = 1,
        .panel = &panel, .no_calendar = TRUE,
        .show_battery = TRUE, .battery_percent = 94, .on_ac = TRUE,
        .audio = {.has_output = TRUE, .output_volume = .68, .has_input = TRUE},
        .has_brightness = TRUE, .screen_percent = 72, .accent = 0x86dcc3,
        .date_time = date, .media = {
            .has_player = TRUE, .playing = TRUE, .title = "Giữ lại một chút nắng",
            .artist = "Orbit Radio", .can_toggle = TRUE, .can_previous = TRUE,
            .can_next = TRUE, .can_seek = TRUE, .length_us = 200 * G_USEC_PER_SEC,
            .position_us = 82 * G_USEC_PER_SEC,
        },
    };
    const int step = 26, cx0 = 40;
    const int y = s.y + 21;
    for (int mask = 0; mask < 16; ++mask) {
        s.time_tools = (mask & 1) != 0;
        s.no_file_shelf = (mask & 2) == 0;
        s.notification_center = (mask & 4) != 0;
        s.quick = (mask & 8) ? &tools : NULL;
        int x = s.x + cx0 + step;
        for (int i = 0; i < 4; ++i) {
            if (!(mask & (1 << i)))
                continue;
            CHECK((island_view_time_hit(&s, x, y) == 0) == (i == 0));
            CHECK(island_view_shelf_hit(&s, x, y) == (i == 1));
            CHECK((island_view_notice_hit(&s, x, y) == 1) == (i == 2));
            CHECK(island_view_quick_hit(&s, x, y) == (i == 3));
            CHECK(island_view_hit(&s, x, y, NULL) == ISLAND_HIT_BODY);
            cairo_rectangle_t b;
            CHECK(island_view_button_at(&s, x, y, &b));
            CHECK(b.x + b.width / 2 == x - s.x && b.y + b.height / 2 == y - s.y);
            x += step;
        }
        CHECK(!island_view_quick_hit(&s, x, y));
    }

    const int bell = s.x + cx0 + 3 * step, quick = bell + step;
    s.auto_sliders = TRUE; /* Test shortcut ink independently of fixed rail reflow. */
    s.quick = NULL;
    CHECK(!island_view_button_at(&s, quick, y, NULL));
    cairo_surface_t *disabled = render_scene(&s);
    s.quick = &tools;
    cairo_surface_t *plain = render_scene(&s);
    CHECK(region_changes(disabled, plain, quick - 10, y - 10, quick + 10, y + 10) > 45);
    CHECK(region_changes(disabled, plain, 0, 0, quick - 12, s.y + s.height) == 0);

    /* Neither an idle background pill nor a count shifts the bell ink. */
    for (int dy = -9; dy <= 9; ++dy)
        CHECK(pixel_at(plain, bell - 10, y + dy) == pixel_at(plain, bell - 15, y + dy));
    CHECK(green_at(plain, bell, y + 4) > 120);
    s.notice_unread = 32;
    cairo_surface_t *unread = render_scene(&s);
    CHECK(region_changes(plain, unread, bell - 1, y - 13, bell + 13, y - 2) > 55);
    CHECK(region_changes(plain, unread, 0, y - 2, s.x + s.width, s.y + s.height) == 0);
    CHECK(region_changes(plain, unread, bell + 13, 0, s.x + s.width, y - 2) == 0);
    CHECK(island_view_notice_hit(&s, bell + 11, y - 10) == 1);

    for (int x = bell; x <= quick; x += step) {
        CHECK(island_view_button_at(&s, x, y, &s.hover_button));
        cairo_surface_t *hover = render_scene(&s);
        s.button_press = 1;
        cairo_surface_t *pressed = render_scene(&s);
        const int left = s.x + s.hover_button.x, right = left + s.hover_button.width;
        CHECK(region_changes(unread, hover, left, y - 14, right, y + 14) > 350);
        CHECK(region_changes(hover, pressed, left, y - 14, right, y + 14) > 50);
        CHECK(region_changes(hover, pressed, left - step, y - 14, left, y + 14) == 0);
        CHECK(region_changes(hover, pressed, right, y - 14, right + step, y + 14) == 0);
        s.hover_button.width = s.button_press = 0;
        cairo_surface_destroy(pressed);
        cairo_surface_destroy(hover);
    }

    for (int autos = 0; autos <= 1; ++autos) {
        s.auto_sliders = autos != 0;
        if (autos) {
            double vx, bx, sy;
            CHECK(island_view_slider_icon(&s, 1, &vx, &sy));
            CHECK(island_view_slider_icon(&s, 2, &bx, NULL));
            CHECK(island_view_quick_hit(&s, quick, y));
            s.slider_kind = 2;
            CHECK(island_view_quick_hit(&s, quick, y));
            s.slider_progress = 1;
            CHECK(!island_view_quick_hit(&s, quick, y));
            CHECK(!island_view_notice_hit(&s, bell, y));
            CHECK(!island_view_button_at(&s, quick, y, NULL));
            CHECK(island_view_slider_hover(&s, quick, y + 13) == 0);
            CHECK(island_view_hit(&s, s.x + bx - 48, s.y + sy, NULL) == ISLAND_HIT_BRIGHTNESS);
            CHECK(island_view_hit(&s, s.x + vx, s.y + sy, NULL) == ISLAND_HIT_OUTPUT_MUTE);
            s.slider_kind = 0;
            s.slider_progress = 0;
            CHECK(island_view_quick_hit(&s, quick, y));
            CHECK(island_view_notice_hit(&s, bell, y) == 1);
        } else {
            CHECK(island_view_hit(&s, s.x + 204, y, NULL) == ISLAND_HIT_VOLUME);
            CHECK(island_view_hit(&s, s.x + 289, s.y + 193, NULL) == ISLAND_HIT_BRIGHTNESS);
        }
        for (int count = 0; count <= 32; count += 32) {
            s.notice_unread = count;
            g_autofree char *name = g_strdup_printf("home-notch-440-%s-unread-%d.png",
                autos ? "auto" : "fixed", count);
            write_notice_preview(s, name);
        }
    }
    s.page = PAGE_NOTIFICATIONS;
    CHECK(!island_view_quick_hit(&s, quick, y));
    s.page = PAGE_HOME;
    s.sources_open = TRUE;
    CHECK(!island_view_quick_hit(&s, quick, y));
    s.sources_open = FALSE;
    s.page = PAGE_TIME;
    CHECK(island_view_quick_hit(&s, quick, y));
    s.page = PAGE_HOME;
    s.app_name = "Orbit";
    CHECK(!island_view_quick_hit(&s, quick, y));
    s.app_name = NULL;
    s.expansion = 0;
    CHECK(!island_view_quick_hit(&s, quick, y));
    cairo_surface_destroy(unread);
    cairo_surface_destroy(plain);
    cairo_surface_destroy(disabled);
}

static void check_notification_center(void)
{
    cairo_surface_t *icon = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 32, 32);
    cairo_t *cr = cairo_create(icon);
    cairo_set_source_rgb(cr, .42, .77, .99);
    cairo_arc(cr, 16, 16, 15, 0, 2 * G_PI);
    cairo_fill(cr);
    cairo_set_source_rgb(cr, .11, .22, .32);
    cairo_rectangle(cr, 7, 10, 18, 12);
    cairo_fill(cr);
    cairo_set_source_rgb(cr, .82, .93, 1);
    cairo_move_to(cr, 7, 10);
    cairo_line_to(cr, 16, 17);
    cairo_line_to(cr, 25, 10);
    cairo_stroke(cr);
    cairo_destroy(cr);

    const IslandNoticeRow rows[] = {
        {.app = "Thư", .title = "Lịch họp chiều nay", .time = "Vừa xong", .icon = icon,
         .body = "Mình đã cập nhật tài liệu cho buổi họp lúc 15:30.",
         .action = TRUE, .unread = TRUE},
        {.app = "Lịch", .title = "Nhắc việc", .time = "16:42",
         .body = "Gửi bản tổng hợp cho cả nhóm trước 17:00.", .unread = TRUE},
        {.app = "Tin nhắn", .time = "16:35"},
    };
    IslandPanel panel = {0};
    IslandScene s = {
        .x = 11, .y = 9, .width = 680, .height = 256, .radius = 24,
        .expansion = 1, .page_progress = 1,
        .date_time = "Thứ Tư · 16:48", .panel = &panel, .accent = 0x86dcc3,
        .agenda_enabled = TRUE, .has_brightness = TRUE, .screen_percent = 65,
        .media = {.has_player = TRUE},
        .audio = {.has_output = TRUE, .output_volume = .5, .has_input = TRUE},
        .notices = rows, .notice_count = 8, .notice_offset = 3, .notice_unread = 5,
    };
    const int width = s.width, height = s.height;
    const int ox = s.x, oy = s.y, bell_x = 118;
    const int right = width - 28;
    cairo_surface_t *home = render_scene(&s);
    CHECK(island_view_notice_hit(&s, ox + bell_x, oy + 22) == 0);
    s.page = PAGE_NOTIFICATIONS;
    cairo_surface_t *disabled = render_scene(&s);
    CHECK(region_changes(home, disabled, ox, oy, ox + width, oy + height) == 0);
    cairo_surface_destroy(disabled);

    s.page = PAGE_HOME;
    s.notification_center = TRUE;
    CHECK(island_view_notice_hit(&s, ox + bell_x, oy + 22) == 1);
    CHECK(island_view_hit(&s, ox + bell_x, oy + 22, NULL) == ISLAND_HIT_BODY);
    CHECK(island_view_time_hit(&s, ox + 65, oy + 22) == 0);
    CHECK(!island_view_button_at(&s, ox + width - 36, oy + 22, NULL));
    CHECK(island_view_hit(&s, ox + 465, oy + 21, NULL) == ISLAND_HIT_BRIGHTNESS);
    CHECK(island_view_hit(&s, ox + 518, oy + 21, NULL) == ISLAND_HIT_VOLUME);
    CHECK(island_view_hit(&s, ox + width - 104, oy + 21, NULL) == ISLAND_HIT_OUTPUT_MUTE);
    CHECK(island_view_hit(&s, ox + width - 70, oy + 21, NULL) == ISLAND_HIT_INPUT_MUTE);
    cairo_surface_t *bell = render_scene(&s);
    CHECK(region_changes(home, bell, ox + bell_x - 13, oy + 8, ox + bell_x + 13, oy + 35) > 60);
    cairo_surface_destroy(home);
    s.notice_unread = 0;
    cairo_surface_t *read = render_scene(&s);
    CHECK(region_changes(bell, read, ox + bell_x - 1, oy + 8, ox + bell_x + 13, oy + 20) > 25);
    cairo_surface_destroy(bell);
    cairo_surface_destroy(read);

    s.page = PAGE_NOTIFICATIONS;
    s.notice_unread = 5;
    IslandPage page = PAGE_NOTIFICATIONS;
    CHECK(island_view_nav_hit(&s, ox + 40, oy + 22, &page) && page == PAGE_HOME);
    CHECK(island_view_notice_hit(&s, ox + right - 25, oy + 56) == 2);
    CHECK(island_view_notice_hit(&s, ox + 38, oy + 238) == 3);
    CHECK(island_view_notice_hit(&s, ox + right - 15, oy + 238) == 4);
    for (int i = 0; i < ISLAND_NOTICE_ROWS; ++i) {
        CHECK(island_view_notice_hit(&s, ox + 100, oy + 100 + 47 * i) == 10 + i);
        CHECK(island_view_notice_hit(&s, ox + right - 15, oy + 100 + 47 * i) == 20 + i);
        CHECK(island_view_notice_hit(&s, ox + 100, oy + 131 + 47 * i) == 0);
    }

    cairo_surface_t *full = render_scene(&s);
    for (int row = 0; row < ISLAND_NOTICE_ROWS; ++row)
        CHECK(green_at(full, ox + 55, oy + 108 + row * 47) > 19);
    CHECK(green_at(full, ox + 50, oy + 108) > 95);
    CHECK(green_at(full, ox + 35, oy + 24) > 65); /* Existing Home icon. */
    write_notice_preview(s, "notices-notch-680.png");

    IslandNoticeRow changed[G_N_ELEMENTS(rows)];
    memcpy(changed, rows, sizeof changed);
    changed[2].title = "Nội dung thử";
    changed[2].body = "Dòng thứ hai";
    s.notices = changed;
    cairo_surface_t *revealed = render_scene(&s);
    CHECK(region_changes(full, revealed, ox, oy + 180, ox + width, oy + 224) > 50);
    CHECK(region_changes(full, revealed, ox, oy, ox + width, oy + 180) == 0);
    cairo_surface_destroy(revealed);
    cairo_surface_destroy(full);

    /* The caller supplies only the visible slice, even on the last page. */
    s.notices = &rows[2];
    s.notice_offset = 7;
    CHECK(island_view_notice_hit(&s, ox + right - 15, oy + 238) == 0);
    CHECK(island_view_notice_hit(&s, ox + 100, oy + 100) == 10);
    CHECK(island_view_notice_hit(&s, ox + 100, oy + 148) == 0);
    cairo_surface_destroy(render_scene(&s));
    /* Incoming rows follow the same translated coordinates as other pages. */
    s.expanded_clock = "16:48";
    cairo_surface_t *settled = render_scene(&s);
    s.page_progress = .5;
    const double shift = island_view_page_offset(&s);
    CHECK(shift > 0);
    CHECK(island_view_notice_hit(&s, ox + right + shift - 15, oy + 100) == 20);
    cairo_surface_t *moving = render_scene(&s);
    CHECK(region_changes(settled, moving, ox, oy, ox + width, oy + 40) == 0);
    CHECK(region_changes(settled, moving, ox, oy + 40, ox + width, oy + 220) > 500);
    s.expanded_clock = "";
    cairo_surface_t *moving_without_clock = render_scene(&s);
    const int cx = ox + width / 2, cy = oy + 34;
    const int clock_ink = region_changes(moving_without_clock, moving, cx - 22, cy - 7,
                                         cx + 22, cy + 7);
    CHECK(clock_ink > 50);
    CHECK(clock_ink == region_changes(moving_without_clock, moving, 0, 0, ox + width, oy + height));
    cairo_surface_destroy(moving_without_clock);
    cairo_surface_destroy(moving);
    cairo_surface_destroy(settled);
    s.page_progress = .15;
    CHECK(island_view_notice_hit(&s, ox + 100, oy + 100) == 0);
    s.page_progress = 1;
    s.notices = NULL;
    s.notice_count = s.notice_offset = s.notice_unread = 0;
    CHECK(island_view_notice_hit(&s, ox + right - 25, oy + 56) == 0);
    CHECK(island_view_notice_hit(&s, ox + 100, oy + 100) == 0);
    CHECK(island_view_notice_hit(&s, ox + 38, oy + 238) == 0);
    cairo_surface_destroy(render_scene(&s));
    IslandScene narrow = {
        .width = 440, .height = 208, .radius = 24, .expansion = 1,
        .no_calendar = TRUE, .show_battery = TRUE, .battery_percent = 70,
        .notification_center = TRUE, .quick = &(IslandQuick){.enabled = {TRUE}}, .time_tools = TRUE,
        .panel = &(IslandPanel){0}, .has_brightness = TRUE, .screen_percent = 64,
        .media = {.has_player = TRUE}, .audio = {.has_output = TRUE, .has_input = TRUE},
    };
    CHECK(island_view_notice_hit(&narrow, 118, 21) == 1);
    CHECK(island_view_hit(&narrow, 118, 21, NULL) == ISLAND_HIT_BODY);
    CHECK(island_view_hit(&narrow, 198, 21, NULL) == ISLAND_HIT_VOLUME);
    double fraction = NAN;
    CHECK(island_view_hit(&narrow, 283, 193, &fraction) == ISLAND_HIT_BRIGHTNESS);
    CHECK(isfinite(fraction) && fraction > 0 && fraction < 1);
    cairo_surface_destroy(render_scene(&narrow));
    cairo_surface_destroy(icon);
}

static void check_notification_actions(void)
{
    IslandNoticeRow rows[ISLAND_NOTICE_ROWS] = {
        {.app = "Orbit Test", .title = "Build finished", .body = "Synthetic result", .action_count = 8,
         .actions = {"Xem bản tổng hợp kết quả thông báo rất dài · 成功 · 🚀",
                     "Archive", "Reply", "Later", "Mark read", "Share", "Flag", "Choose B"}},
        {.app = "Orbit Test", .title = "No target", .body = "Nothing to open"},
        {.app = "Orbit Test"},
    };
    for (guint w = 0; w < 2; ++w) {
        IslandScene s = {
            .x = 11, .y = 9, .width = w ? 440 : 680, .height = 256, .radius = 24,
            .expansion = 1, .page_progress = 1, .page = PAGE_NOTIFICATIONS,
            .expanded_clock = "16:48", .notification_center = TRUE,
            .notices = rows, .notice_count = G_N_ELEMENTS(rows),
        };
        const double right = s.x + s.width - 28;
        const double row = s.y + 105;
        const double inline_x = right - (w ? 172 : 282);
        cairo_rectangle_t b;
        CHECK(island_view_notice_hit(&s, s.x + 90, row) == NOTICE_BODY);
        CHECK(island_view_notice_hit(&s, inline_x, row) == NOTICE_ACTION);
        CHECK(island_view_button_at(&s, inline_x, row, &b) && b.width == 104 && b.height == 30);
        CHECK(island_view_notice_hit(&s, right - 60, row) == NOTICE_MORE);
        CHECK(island_view_notice_hit(&s, right - 33, row) == 0); /* Gap before delete. */
        CHECK(island_view_notice_hit(&s, right - 15, row) == NOTICE_DELETE);
        CHECK(!island_view_notice_focusable(&s, NOTICE_ACTION + 2));
        CHECK(!island_view_notice_focusable(&s, NOTICE_ACTION + 2 * ISLAND_NOTICE_ACTIONS));
        CHECK(island_view_notice_focus_step(&s, 1) == NOTICE_BODY);
        cairo_surface_t *list = render_scene(&s);

        s.notice_mode = ISLAND_NOTICE_MORE;
        CHECK(!island_view_notice_focusable(&s, NOTICE_DELETE));
        CHECK(!island_view_notice_focusable(&s, NOTICE_CLEAR));
        CHECK(island_view_notice_hit(&s, s.x + 48, s.y + 56) == NOTICE_BACK);
        s.notice_focus = NOTICE_BACK;
        const double column = (s.width - 56 - 6) / 2;
        for (int i = 0; i < ISLAND_NOTICE_ACTIONS; ++i) {
            CHECK(island_view_notice_focus_step(&s, 1) == NOTICE_ACTION + i);
            s.notice_focus = NOTICE_ACTION + i;
            const double x = s.x + 28 + (i % 2) * (column + 6) + column / 2;
            const double y = s.y + 111 + (i / 2) * 39;
            CHECK(island_view_notice_hit(&s, x, y) == s.notice_focus);
            CHECK(island_view_button_at(&s, x, y, &b) && b.width == column && b.height == 33);
        }
        CHECK(island_view_notice_focus_step(&s, 1) == NOTICE_BACK);
        CHECK(island_view_notice_focus_step(&s, -1) == NOTICE_ACTION + 6);
        cairo_surface_t *focused = render_scene(&s);
        s.notice_focus = 0;
        cairo_surface_t *overflow = render_scene(&s);
        CHECK(region_changes(list, overflow, s.x, s.y, s.x + s.width, s.y + 40) == 0);
        CHECK(region_changes(focused, overflow, s.x, s.y + 210, s.x + s.width, s.y + 245) > 100);
        CHECK(region_changes(focused, overflow, s.x, s.y, s.x + s.width, s.y + 210) == 0);
        if (!w)
            write_notice_preview(s, "notice-actions-overflow.png");

        s.notice_mode = ISLAND_NOTICE_DETAILS;
        s.notice_slot = 1;
        CHECK(island_view_notice_focus_step(&s, 1) == NOTICE_BACK);
        CHECK(!island_view_notice_focusable(&s, NOTICE_ACTION));
        CHECK(island_view_notice_hit(&s, right - 15, row) == 0);
        cairo_surface_t *details = render_scene(&s);
        CHECK(region_changes(overflow, details, s.x, s.y, s.x + s.width, s.y + 40) == 0);
        CHECK(region_changes(overflow, details, s.x, s.y + 94, s.x + s.width, s.y + 240) > 500);
        cairo_surface_destroy(details);
        cairo_surface_destroy(overflow);
        cairo_surface_destroy(focused);
        cairo_surface_destroy(list);
    }
    puts("Notification center: inline/overflow hits, eight keyboard stops, focus ring and clock passed");
}

static void check_settings_shortcut(void)
{
    const IslandPanel panel = {0};
    const IslandQuick tools = {.enabled = {TRUE}};
    IslandScene s = {
        .x = 13, .y = 17, .height = 256, .radius = 40, .expansion = 1,
        .page_progress = 1, .panel = &panel, .quick = &tools,
        .time_tools = TRUE, .notification_center = TRUE, .notice_unread = 32,
        .expanded_clock = "18:42", .show_battery = TRUE,
        .accent = 0x87ddc7, .has_brightness = TRUE, .screen_percent = 72,
        .display_available = 1u << ORBIT_DISPLAY_AUTO,
        .media = {.has_player = TRUE, .playing = TRUE, .title = "Synthetic track"},
        .audio = {.output_volume = .68},
    };
    const int cy = s.y + 21;
    for (int wide = 0; wide <= 1; ++wide) {
        s.width = wide ? 680 : 440;
        s.no_calendar = !wide;
        for (int battery = 0; battery <= 1; ++battery) {
            s.battery_percent = battery ? 100 : -1;
            const int cx = s.x + s.width - (battery ? 105 : 32);
            /* Check the entire target against every header audio layout. */
            for (int flags = 0; flags < 32; ++flags) {
                s.audio.has_input = !!(flags & 1);
                s.audio.has_output = !!(flags & 2);
                s.media.has_player = !!(flags & 4);
                s.has_brightness = !!(flags & 8);
                s.round_top = !!(flags & 16);
                for (int slider = -1; slider <= 2; ++slider) {
                    s.auto_sliders = slider >= 0;
                    s.slider_kind = MAX(slider, 0);
                    s.slider_progress = slider > 0;
                    cairo_rectangle_t bounds;
                    CHECK(island_view_button_at(&s, cx, cy, &bounds));
                    CHECK(bounds.x == cx - s.x - 14 && bounds.y == 7);
                    CHECK(bounds.width == 28 && bounds.height == 28);
                    for (int dy = -14; dy <= 14; ++dy) {
                        for (int dx = -14; dx <= 14; ++dx) {
                            const double x = cx + dx, y = cy + dy;
                            CHECK(island_view_settings_hit(&s, x, y));
                            CHECK(island_view_hit(&s, x, y, NULL) == ISLAND_HIT_BODY);
                            CHECK(island_view_slider_hover(&s, x, y) == 0);
                        }
                    }
                    CHECK(!island_view_settings_hit(&s, cx + 15, cy));
                    CHECK(!island_view_settings_hit(&s, cx, cy + 15));
                }
            }
            /* Check that hover and press change only the new button's ink. */
            cairo_surface_t *rest = render_scene(&s);
            CHECK(island_view_button_at(&s, cx, cy, &s.hover_button));
            cairo_surface_t *hover = render_scene(&s);
            s.button_press = 1;
            cairo_surface_t *pressed = render_scene(&s);
            CHECK(region_changes(rest, hover, cx - 14, cy - 14, cx + 14, cy + 14) > 300);
            CHECK(region_changes(hover, pressed, cx - 14, cy - 14, cx + 14, cy + 14) > 50);
            CHECK(region_changes(hover, pressed, 0, 0, cx - 14, s.y + s.height) == 0);
            CHECK(region_changes(hover, pressed, cx + 14, 0, s.x + s.width, s.y + s.height) == 0);
            s.hover_button = (cairo_rectangle_t){0};
            s.button_press = 0;
            cairo_surface_destroy(pressed);
            cairo_surface_destroy(hover);
            cairo_surface_destroy(rest);
        }
    }

    const int cx = s.x + s.width - 105;
    CHECK(!island_view_settings_hit(&s, NAN, cy));
    CHECK(!island_view_settings_hit(&s, cx, NAN));
    for (int i = 0; i < 6; ++i) {
        IslandScene hidden = s;
        switch (i) {
        case 0: hidden.display_available = 0; break;
        case 1: hidden.expansion = 0; break;
        case 2: hidden.page = PAGE_TIME; break;
        case 3: hidden.sources_open = TRUE; break;
        case 4: hidden.app_name = "Orbit"; break;
        case 5: hidden.expansion = .84; break;
        }
        CHECK(!island_view_settings_hit(&hidden, cx, cy));
        CHECK(!island_view_button_at(&hidden, cx, cy, NULL));
    }
    const gboolean vi = g_str_has_prefix(g_get_language_names()[0], "vi");
    CHECK(strcmp(island_view_settings_label(), vi ? "Mở cài đặt" : "Open settings") == 0);
    puts("Settings gear: Home only, isolated hits and hover/press at 440/680, localized name passed");
}

static void check_display_row(void)
{
    const char *previews = g_getenv("ISLAND_DISPLAY_PREVIEW_DIR");
    const IslandQuick tools = {.enabled = {TRUE}};
    const gboolean vi = g_str_has_prefix(g_get_language_names()[0], "vi");
    cairo_surface_t *cover = graphic_cover(FALSE);
    const guint all = (1u << (ORBIT_DISPLAY_PERFORMANCE + 1)) - 1;
    IslandScene s = {
        .x = 13, .y = 17, .width = 440, .height = 256, .radius = 28,
        .page_progress = 1, .expansion = 1, .round_top = TRUE, .hide_border = TRUE,
        .display_available = all, .date_time = vi ? "Chủ Nhật 28/12 · 18:42" : "Sunday 28/12 · 18:42",
        .expanded_clock = "18:42", .accent = 0x87ddc7, .no_calendar = TRUE,
        .time_tools = TRUE, .notification_center = TRUE, .notice_unread = 3,
        .show_battery = TRUE, .battery_percent = 94, .on_ac = TRUE, .has_brightness = TRUE,
        .screen_percent = 72, .cover = cover, .quick = &tools,
        .media = {
            .has_player = TRUE, .playing = TRUE, .title = "Afterglow", .artist = "Night Archives",
            .can_toggle = TRUE, .can_previous = TRUE, .can_next = TRUE, .can_seek = TRUE,
            .length_us = 210 * G_USEC_PER_SEC, .position_us = 78 * G_USEC_PER_SEC,
        },
        .audio = {.has_output = TRUE, .output_volume = .68, .has_input = TRUE},
        .display_cpu = 31, .display_ram = 64, .display_temp = 57, .display_gpu = 43,
    };
    const int centers[] = {42, 89, 137, 185, 248, 329, 395};
    for (guint i = 0; i < G_N_ELEMENTS(centers); ++i) {
        const double x = s.x + centers[i];
        cairo_rectangle_t b;
        CHECK(island_view_display_hit(&s, x, s.y + 236) == (int)i);
        CHECK(island_view_display_hit(&s, x, s.y + 221) == -1);
        CHECK(island_view_display_hit(&s, x, s.y + 250) == -1);
        CHECK(island_view_button_at(&s, x, s.y + 236, &b));
        CHECK(b.y == 222 && b.height == 28 && b.x <= centers[i] && b.x + b.width > centers[i]);
        CHECK(island_view_hit(&s, x, s.y + 236, NULL) == ISLAND_HIT_BODY);
    }
    const int boundaries[] = {64, 113, 161, 208, 288, 370};
    for (guint i = 0; i < G_N_ELEMENTS(boundaries); ++i)
        CHECK(island_view_display_hit(&s, s.x + boundaries[i], s.y + 236) == -1);
    IslandScene wide = s;
    wide.width = 680;
    for (guint i = 0; i < G_N_ELEMENTS(centers); ++i)
        CHECK(island_view_display_hit(&wide, wide.x + 20 + (centers[i] - 20) * 1.6,
                                      wide.y + 236) == (int)i);
    CHECK(island_view_hit(&s, s.x + 289, s.y + 168, NULL) == ISLAND_HIT_TOGGLE);
    CHECK(island_view_hit(&s, s.x + 289, s.y + 193, NULL) == ISLAND_HIT_BRIGHTNESS);

    cairo_surface_t *automatic = render_scene(&s);
    IslandScene old = s;
    old.display_available = 0;
    cairo_surface_t *without = render_scene(&old);
    /* The Settings shortcut is the only difference above the display row. */
    CHECK(region_changes(automatic, without, s.x + 325, s.y + 11, s.x + 345, s.y + 31) > 55);
    CHECK(region_changes(automatic, without, s.x, s.y, s.x + 325, s.y + 203) == 0);
    CHECK(region_changes(automatic, without, s.x + 345, s.y, s.x + 440, s.y + 203) == 0);
    CHECK(region_changes(automatic, without, s.x + 325, s.y + 31, s.x + 345, s.y + 203) == 0);
    CHECK(region_changes(automatic, without, s.x + 20, s.y + 222, s.x + 420, s.y + 250) > 800);
    cairo_surface_destroy(without);
    write_preview(s, previews, "home-auto.png");

    IslandScene disabled = s;
    disabled.display_available &= ~((1u << ORBIT_DISPLAY_MEDIA) | (1u << ORBIT_DISPLAY_TIMER));
    disabled.media.has_player = disabled.media.playing = FALSE;
    CHECK(island_view_display_hit(&disabled, s.x + 137, s.y + 236) == -1);
    CHECK(!island_view_button_at(&disabled, s.x + 137, s.y + 236, NULL));
    CHECK(island_view_display_hit(&disabled, s.x + 395, s.y + 236) == 6);
    write_preview(disabled, previews, "home-disabled.png");
    for (int i = 0; i < 7; ++i) {
        IslandScene guarded = s;
        if (i == 0) guarded.page = PAGE_NOTIFICATIONS;
        if (i == 1) guarded.sources_open = TRUE;
        if (i == 2) guarded.page = PAGE_TIME;
        if (i == 3) guarded.app_name = "Orbit";
        if (i == 4) guarded.expansion = .5;
        if (i == 5) guarded.height = 208;
        if (i == 6) guarded.page_transition = TRUE, guarded.previous_page = PAGE_QUICK,
                    guarded.page_progress = .5;
        CHECK(island_view_display_hit(&guarded, s.x + 42, s.y + 236) == -1);
    }

    s.display_selected = s.display_kind = ORBIT_DISPLAY_PERFORMANCE;
    s.display_intent_mode = s.display_mode = ORBIT_DISPLAY_MODE_PINNED;
    cairo_surface_t *pinned = render_scene(&s);
    CHECK(region_changes(automatic, pinned, s.x + 110, s.y + 206, s.x + 420, s.y + 221) > 100);
    CHECK(region_changes(automatic, pinned, s.x + 370, s.y + 222, s.x + 419, s.y + 250) > 100);
    s.display_cpu = 76;
    cairo_surface_t *updated = render_scene(&s);
    CHECK(region_changes(pinned, updated, s.x + 110, s.y + 206, s.x + 420, s.y + 221) > 10);
    CHECK(region_changes(pinned, updated, s.x + 20, s.y + 222, s.x + 420, s.y + 250) == 0);
    cairo_surface_destroy(updated);
    cairo_surface_destroy(pinned);
    cairo_surface_destroy(automatic);
    write_preview(s, previews, "home-pinned.png");
    s.font_scale = 120;
    write_preview(s, previews, "home-pinned-large-font.png");

    IslandScene demo = s;
    demo.display_selected = demo.display_kind = ORBIT_DISPLAY_MEDIA;
    demo.demo_media = TRUE;
    demo.media.title = NULL;
    cairo_surface_t *demo_home = render_scene(&demo);
    write_preview(demo, previews, "home-demo.png");
    demo.demo_media = FALSE;
    demo.media.title = "Midnight City";
    cairo_surface_t *named_home = render_scene(&demo);
    CHECK(region_changes(demo_home, named_home, s.x + 110, s.y + 206, s.x + 420, s.y + 221) == 0);
    cairo_surface_destroy(named_home);
    cairo_surface_destroy(demo_home);
    GString *long_title = g_string_new("Đêm ven biển · ");
    for (int i = 0; i < 128; ++i)
        g_string_append(long_title, "Tiếng sóng ");
    demo.media.title = long_title->str;
    write_preview(demo, previews, "home-long-title.png");
    cairo_surface_t *long_home = render_scene(&demo);
    cairo_surface_destroy(long_home);
    g_string_free(long_title, TRUE);
    demo.width = 280;
    demo.height = 44;
    demo.radius = 22;
    demo.expansion = 0;
    demo.demo_media = TRUE;
    demo.media.title = NULL;
    cairo_surface_t *demo_media = render_scene(&demo);
    write_preview(demo, previews, "compact-demo-media.png");
    demo.demo_media = FALSE;
    demo.media.title = "Midnight City";
    cairo_surface_t *named_media = render_scene(&demo);
    CHECK(region_changes(demo_media, named_media, s.x + 54, s.y + 6, s.x + 195, s.y + 38) == 0);
    cairo_surface_destroy(named_media);
    cairo_surface_destroy(demo_media);

    s.expansion = 0;
    s.width = 400;
    s.height = 40;
    s.radius = 20;
    cairo_surface_t *four = render_scene(&s);
    s.display_gpu = -1;
    cairo_surface_t *three = render_scene(&s);
    CHECK(region_changes(four, three, s.x + 285, s.y + 8, s.x + 370, s.y + 31) > 40);
    cairo_surface_destroy(three);
    cairo_surface_destroy(four);
    s.display_gpu = 43;
    write_preview(s, previews, "compact-performance.png");

    s.width = 220;
    s.height = 36;
    s.radius = 18;
    s.display_kind = ORBIT_DISPLAY_CLOCK;
    cairo_surface_t *date = render_scene(&s);
    s.date_time = vi ? "Chủ Nhật 28/12 · 18:43" : "Sunday 28/12 · 18:43";
    cairo_surface_t *minute = render_scene(&s);
    CHECK(region_changes(date, minute, s.x + 120, s.y + 5, s.x + 199, s.y + 31) > 10);
    cairo_surface_destroy(minute);
    cairo_surface_destroy(date);
    write_preview(s, previews, "compact-clock.png");
    cairo_surface_destroy(cover);
}

static void check_performance_gauges(void)
{
    const char *previews = g_getenv("ISLAND_DISPLAY_PREVIEW_DIR");
    IslandScene s = {
        .width = 296, .height = 40, .radius = 20, .round_top = TRUE, .hide_border = TRUE,
        .page_progress = 1, .date_time = "18:42", .display_kind = ORBIT_DISPLAY_PERFORMANCE,
        .display_mode = ORBIT_DISPLAY_MODE_MANUAL,
        .display_cpu = 12, .display_ram = 71, .display_temp = 55, .display_gpu = -1,
    };
    write_scaled_preview(s, previews, "compact-performance-3-at-125.png", 1.25);
    cairo_surface_t *manual = render_scene(&s);
    s.display_mode = ORBIT_DISPLAY_MODE_AUTO;
    cairo_surface_t *unmarked = render_scene(&s);
    CHECK(region_changes(manual, unmarked, 0, 0, 296, 40) == 0);
    cairo_surface_destroy(manual);
    cairo_surface_destroy(unmarked);

    s.width = 400;
    s.display_mode = ORBIT_DISPLAY_MODE_PINNED;
    s.display_gpu = 43;
    cairo_surface_t *pinned = render_scene(&s);
    s.display_mode = ORBIT_DISPLAY_MODE_MANUAL;
    cairo_surface_t *unpinned = render_scene(&s);
    CHECK(region_changes(pinned, unpinned, 372, 10, 385, 30) > 15);
    CHECK(region_changes(pinned, unpinned, 385, 0, 400, 40) == 0);
    cairo_surface_destroy(pinned);
    cairo_surface_destroy(unpinned);
    s.display_mode = ORBIT_DISPLAY_MODE_PINNED;
    write_scaled_preview(s, previews, "compact-performance-4-pinned-at-125.png", 1.25);

    /* Interpolation changes only the ring; the raw numerical label is stable. */
    s.display_gpu = s.display_temp = -1;
    s.width = 220;
    s.display_cpu = 0;
    s.display_ram = 100;
    s.display_mode = ORBIT_DISPLAY_MODE_MANUAL;
    cairo_surface_t *raw = render_scene(&s);
    s.display_gauges_animated = TRUE;
    s.display_cpu_gauge = s.display_ram_gauge = 50;
    cairo_surface_t *mid = render_scene(&s);
    int changed = 0;
    for (int y = 0; y < 40; ++y) {
        for (int x = 0; x < 220; ++x) {
            if (pixel_at(raw, x, y) == pixel_at(mid, x, y))
                continue;
            CHECK(y >= 13 && y <= 26);
            ++changed;
        }
    }
    CHECK(changed > 35 && changed < 160);
    cairo_surface_destroy(mid);
    s.display_cpu_gauge = -10;
    s.display_ram_gauge = 107;
    cairo_surface_t *clamped = render_scene(&s);
    CHECK(region_changes(raw, clamped, 0, 0, 220, 40) == 0);
    cairo_surface_destroy(clamped);
    s.display_cpu_gauge = NAN;
    s.display_ram_gauge = INFINITY;
    cairo_surface_t *invalid = render_scene(&s);
    CHECK(region_changes(raw, invalid, 0, 0, 220, 40) == 0);
    cairo_surface_destroy(invalid);
    cairo_surface_destroy(raw);

    s.width = 192;
    s.display_cpu = -1;
    s.display_ram = 0;
    s.display_ram_gauge = 0;
    s.display_cpu_gauge = 100; /* A stale sample must not resurrect CPU. */
    cairo_surface_t *one = render_scene(&s);
    s.display_cpu_gauge = 0;
    cairo_surface_t *one_without_stale = render_scene(&s);
    CHECK(region_changes(one, one_without_stale, 0, 0, 192, 40) == 0);
    cairo_surface_destroy(one_without_stale);
    cairo_surface_destroy(one);

    s.display_kind = ORBIT_DISPLAY_AUTO;
    cairo_surface_t *auto_with_metrics = render_scene(&s);
    s.display_ram = -1;
    cairo_surface_t *auto_without_metrics = render_scene(&s);
    CHECK(region_changes(auto_with_metrics, auto_without_metrics, 0, 0, 192, 40) == 0);
    cairo_surface_destroy(auto_without_metrics);
    cairo_surface_destroy(auto_with_metrics);
}

static void check_performance_minimal(void)
{
    const char *previews = g_getenv("ISLAND_DISPLAY_PREVIEW_DIR");
    IslandScene s = {
        .width = 220, .height = 40, .radius = 20, .round_top = TRUE, .hide_border = TRUE,
        .page_progress = 1, .date_time = "18:42", .display_kind = ORBIT_DISPLAY_PERFORMANCE,
        .display_mode = ORBIT_DISPLAY_MODE_MANUAL,
        .display_cpu = 8, .display_ram = 42, .display_temp = -1, .display_gpu = -1,
    };
    cairo_surface_t *gauges = render_scene(&s);
    s.compact_performance_style = ISLAND_PERFORMANCE_MINIMAL;
    cairo_surface_t *minimal = render_scene(&s);
    CHECK(region_changes(gauges, minimal, 17, 10, 203, 30) > 80);
    s.display_gauges_animated = TRUE;
    s.display_cpu_gauge = 93;
    s.display_ram_gauge = 0;
    cairo_surface_t *tween = render_scene(&s);
    CHECK(region_changes(minimal, tween, 0, 0, 220, 40) == 0);
    cairo_surface_destroy(tween);

    s.display_cpu = 100;
    cairo_surface_t *longer = render_scene(&s);
    /* A three-digit CPU value must not move RAM, even with a shorter CPU label before it. */
    CHECK(region_changes(minimal, longer, 17, 10, 122, 30) > 15);
    CHECK(region_changes(minimal, longer, 122, 0, 220, 40) == 0);
    cairo_surface_destroy(longer);
    cairo_surface_destroy(minimal);
    cairo_surface_destroy(gauges);

    s.width = 192;
    s.display_cpu = s.display_ram = -1;
    s.display_mode = ORBIT_DISPLAY_MODE_PINNED;
    cairo_surface_t *empty = render_scene(&s);
    s.compact_performance_style = ISLAND_PERFORMANCE_GAUGES;
    cairo_surface_t *old_empty = render_scene(&s);
    CHECK(region_changes(empty, old_empty, 0, 0, 192, 40) == 0);
    cairo_surface_destroy(old_empty);
    s.compact_performance_style = ISLAND_PERFORMANCE_MINIMAL;
    s.display_gpu = 43;
    cairo_surface_t *cached = render_scene(&s);
    CHECK(region_changes(empty, cached, 17, 10, 149, 30) > 60);
    CHECK(region_changes(empty, cached, 149, 0, 192, 40) == 0);
    cairo_surface_destroy(cached);
    cairo_surface_destroy(empty);
    write_scaled_preview(s, previews, "compact-performance-minimal-gpu-at-125.png", 1.25);

    s.height = 256;
    s.expansion = 1;
    s.radius = 28;
    s.display_available = (1u << (ORBIT_DISPLAY_PERFORMANCE + 1)) - 1;
    s.display_selected = ORBIT_DISPLAY_PERFORMANCE;
    s.display_intent_mode = s.display_mode;
    s.display_cpu = 8;
    s.display_ram = 42;
    s.display_temp = 200;
    const int home_widths[] = {440, 680};
    for (guint i = 0; i < G_N_ELEMENTS(home_widths); ++i) {
        const int width = home_widths[i];
        s.width = width;
        s.compact_performance_style = ISLAND_PERFORMANCE_GAUGES;
        cairo_surface_t *old_home = render_scene(&s);
        s.compact_performance_style = ISLAND_PERFORMANCE_MINIMAL;
        cairo_surface_t *home = render_scene(&s);
        CHECK(region_changes(old_home, home, 110, 206, width - 20, 220) > 100);
        /* The setting changes only Preview content, not the selector below. */
        CHECK(region_changes(old_home, home, 0, 0, width, 206) == 0);
        CHECK(region_changes(old_home, home, 0, 220, width, 256) == 0);
        cairo_surface_destroy(home);
        cairo_surface_destroy(old_home);
    }
    write_preview(s, previews, "home-performance-minimal.png");
    s.display_kind = s.display_selected = ORBIT_DISPLAY_AUTO;
    s.display_mode = s.display_intent_mode = ORBIT_DISPLAY_MODE_AUTO;
    cairo_surface_t *auto_minimal = render_scene(&s);
    s.compact_performance_style = ISLAND_PERFORMANCE_GAUGES;
    cairo_surface_t *auto_gauges = render_scene(&s);
    CHECK(region_changes(auto_minimal, auto_gauges, 0, 0, 680, 256) == 0);
    cairo_surface_destroy(auto_gauges);
    cairo_surface_destroy(auto_minimal);
    puts("Minimal Performance: stable readings, cached/missing values, Home preview and unchanged Auto passed");
}

static void check_performance_order(void)
{
    const IslandPerformanceStyle styles[] = {ISLAND_PERFORMANCE_GAUGES, ISLAND_PERFORMANCE_MINIMAL};
    for (guint i = 0; i < G_N_ELEMENTS(styles); ++i) {
        IslandScene s = {
            .width = 296, .height = 40, .radius = 20, .round_top = TRUE, .hide_border = TRUE,
            .page_progress = 1, .display_kind = ORBIT_DISPLAY_PERFORMANCE,
            .display_mode = ORBIT_DISPLAY_MODE_MANUAL, .compact_performance_style = styles[i],
            .display_cpu = 14, .display_ram = 71, .display_temp = -1, .display_gpu = 43,
        };
        cairo_surface_t *default_order = render_scene(&s);
        s.compact_performance_order = (IslandPerformanceOrder) {
            .specified = TRUE, .count = 4, .items = {METRIC_CPU, METRIC_RAM, METRIC_CPU_TEMP, METRIC_GPU},
        };
        cairo_surface_t *explicit_default = render_scene(&s);
        CHECK(region_changes(default_order, explicit_default, 0, 0, 296, 40) == 0);
        cairo_surface_destroy(explicit_default);
        s.compact_performance_order = (IslandPerformanceOrder) {
            .specified = TRUE, .count = 4, .items = {METRIC_GPU, METRIC_RAM, METRIC_CPU_TEMP, METRIC_CPU},
        };
        cairo_surface_t *reordered = render_scene(&s);
        CHECK(region_changes(default_order, reordered, 17, 9, 140, 31) > 75);
        CHECK(region_changes(default_order, reordered, 152, 9, 279, 31) > 75);
        cairo_surface_destroy(default_order);

        s.compact_performance_order = (IslandPerformanceOrder) {
            .specified = TRUE, .count = 3, .items = {METRIC_GPU, METRIC_RAM, METRIC_CPU},
        };
        cairo_surface_t *without_unavailable = render_scene(&s);
        CHECK(region_changes(reordered, without_unavailable, 0, 0, 296, 40) == 0);
        cairo_surface_destroy(without_unavailable);
        cairo_surface_destroy(reordered);

        s.width = 440;
        s.height = 256;
        s.radius = 28;
        s.expansion = 1;
        s.display_available = (1u << (ORBIT_DISPLAY_PERFORMANCE + 1)) - 1;
        s.display_intent_mode = ORBIT_DISPLAY_MODE_MANUAL;
        s.display_selected = ORBIT_DISPLAY_PERFORMANCE;
        cairo_surface_t *reordered_home = render_scene(&s);
        s.compact_performance_order = (IslandPerformanceOrder){0};
        cairo_surface_t *default_home = render_scene(&s);
        CHECK(region_changes(reordered_home, default_home, 110, 206, 420, 220) > 75);
        CHECK(region_changes(reordered_home, default_home, 0, 220, 440, 256) == 0);
        cairo_surface_destroy(default_home);
        cairo_surface_destroy(reordered_home);
    }
    puts("Card metrics: default, reordered and missing readings match in both styles and Home preview");
}

static void check_performance_colors(void)
{
    IslandScene s = {
        .width = 440, .height = 40, .radius = 20, .round_top = TRUE, .hide_border = TRUE,
        .page_progress = 1, .display_kind = ORBIT_DISPLAY_PERFORMANCE,
        .display_mode = ORBIT_DISPLAY_MODE_PINNED, .display_intent_mode = ORBIT_DISPLAY_MODE_PINNED,
        .display_selected = ORBIT_DISPLAY_PERFORMANCE, .display_available = (1u << (ORBIT_DISPLAY_PERFORMANCE + 1)) - 1,
        .display_cpu = 35, .display_ram = 42, .display_temp = 55, .display_gpu = 63,
        .background_rgb = 0x01ffffff, /* Clamped to the brightest supported dark surface. */
    };
    guint32 *const colors[] = {&s.performance_colors.cpu, &s.performance_colors.ram,
                              &s.performance_colors.cpu_temp, &s.performance_colors.gpu};
    const guint32 custom[] = {0x01000000, 0x01ffe734, 0x0100ff00, 0x01ffe0f0};
    const IslandPerformanceStyle styles[] = {ISLAND_PERFORMANCE_GAUGES, ISLAND_PERFORMANCE_MINIMAL};
    for (guint i = 0; i < G_N_ELEMENTS(styles); ++i) {
        s.compact_performance_style = styles[i];
        for (int expanded = 0; expanded <= 1; ++expanded) {
            s.expansion = expanded;
            s.height = expanded ? 256 : 40;
            s.radius = expanded ? 28 : 20;
            const int y0 = expanded ? 206 : 8, y1 = expanded ? 220 : 32;
            const int x0 = expanded ? 110 : 17, x1 = expanded ? 420 : 397;
            cairo_surface_t *base = render_scene(&s);
            for (guint j = 0; j < G_N_ELEMENTS(colors); ++j) {
                *colors[j] = custom[j];
                cairo_surface_t *tinted = render_scene(&s);
                CHECK(region_changes(base, tinted, x0, y0, x1, y1) > 20);
                CHECK(region_changes(base, tinted, 0, 0, 440, y0) == 0);
                CHECK(region_changes(base, tinted, 0, y1, 440, s.height) == 0);
                CHECK(region_changes(base, tinted, 0, y0, x0, y1) == 0);
                CHECK(region_changes(base, tinted, x1, y0, 440, y1) == 0);
                if (j == 0) {
                    /* Explicit black must render light enough for normal text, not as unset. */
                    unsigned peak = 0;
                    for (int y = y0; y < y1; ++y)
                        for (int x = x0; x < x1; ++x) {
                            const guint32 pixel = pixel_at(tinted, x, y);
                            const unsigned gray = pixel & 255;
                            if ((pixel & 0xffffff) == gray * 0x010101 && pixel != pixel_at(base, x, y))
                                peak = MAX(peak, gray);
                        }
                    if (peak < 190)
                        fprintf(stderr, "Performance color grayscale peak: %u (style %d, Home preview %d)\n",
                                peak, styles[i], expanded);
                    CHECK(peak >= 190);
                }
                cairo_surface_destroy(tinted);
                *colors[j] = 0;
            }
            cairo_surface_destroy(base);
        }
    }

    IslandQuick quick = {.metrics = METRICS_ALL, .values = {35, 42, 55, 63, 50, 20}};
    s.page = PAGE_QUICK;
    s.quick = &quick;
    cairo_surface_t *quick_default = render_scene(&s);
    for (guint i = 0; i < G_N_ELEMENTS(colors); ++i)
        *colors[i] = custom[i];
    cairo_surface_t *quick_custom = render_scene(&s);
    CHECK(region_changes(quick_default, quick_custom, 0, 0, s.width, s.height) == 0);
    cairo_surface_destroy(quick_custom);
    cairo_surface_destroy(quick_default);
    puts("Performance colors: per-metric ink, readable black, Preview only on Home and unchanged Quick Tools passed");
}

int main(void)
{
    check_custom_colors();
    check_dynamic_content();
    check_compact_clock_minutes();
    check_display_selection();
    check_settings_shortcut();
    check_display_row();
    check_performance_gauges();
    check_performance_minimal();
    check_performance_order();
    check_performance_colors();
    check_compact_volume();
    check_system_notice();
    check_notch_shape();
    check_notch_content();
    check_brightness_controls();
    check_auto_sliders();
    check_button_highlight();
    check_media_extras();
    check_source_list();
    check_time_controls();
    check_time_navigation();
    check_holiday_month();
    check_calendar_details();
    check_holiday_agenda();
    check_compact_timer();
    check_app_banner();
    check_expanded_clock();
    check_expanded_notice();
    check_page_transition_guards();
    check_quick_tools();
    check_home_shortcuts();
    check_notification_center();
    check_notification_actions();
    check_cover_alignment();
    check_cover_crossfade();
    check_cover_options();
    IslandScene s = {
        .x = 9, .y = 7, .width = 160, .height = 36, .radius = 24,
        .date_time = "Thứ Ba · 21:48",
    };
    s.round_top = TRUE;
    check_capsule(&s, TRUE, TRUE);
    CHECK(island_view_side_inset(&s, s.y) == 18);
    CHECK(island_view_side_inset(&s, s.y + 18) == 0);
    double inset = 18 - sqrt(128);
    CHECK(fabs(island_view_side_inset(&s, s.y + 4) - inset) < 1e-9);
    CHECK(fabs(island_view_side_inset(&s, s.y + 32) - inset) < 1e-9);
    CHECK(!island_view_contains(&s, s.x + inset - .1, s.y + 4));
    CHECK(island_view_contains(&s, s.x + inset + .1, s.y + 4));
    CHECK(island_view_contains(&s, s.x + s.width - inset - .1, s.y + 4));
    CHECK(!island_view_contains(&s, s.x + s.width - inset + .1, s.y + 4));

    s.radius = 0;
    check_capsule(&s, FALSE, FALSE);
    CHECK(island_view_side_inset(&s, s.y) == 0);

    s.radius = 22;
    s.width = 440;
    s.height = 208;
    s.expansion = 1;
    check_capsule(&s, TRUE, TRUE);
    CHECK(island_view_side_inset(&s, s.y) == 22);
    CHECK(island_view_side_inset(&s, s.y + 128) == 0);

    s.width = 20;
    CHECK(island_view_side_inset(&s, s.y) == 10);

    puts("Orbit rendering, custom colors, Elegant Clock, notices, input geometry, sliders, button highlights, media controls, source list, time tools, agenda, holidays, lyrics, app banners, notification center and cover fades passed");
    return EXIT_SUCCESS;
}
