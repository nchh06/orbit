#include "settings_preview.h"

#define PREVIEW_W 400
#define PREVIEW_H 475
#define INK 0xf4f7ff
#define MUTED 0xb0bfda
#define EDGE 0x5c719f
#define BLUE 0xa4bbff
#define PANEL 0x101a30

typedef struct {
    GtkDrawingArea parent;
    GWeakRef window;
    int group;
    gboolean vi;
} SettingsPreview;

typedef GtkDrawingAreaClass SettingsPreviewClass;

G_DEFINE_TYPE(SettingsPreview, settings_preview, GTK_TYPE_DRAWING_AREA)

typedef struct {
    guint bg, surface, line, text, muted, accent, on_accent;
} Colors;

typedef struct {
    const char *css, *name;
    Colors light, dark;
    guint sky, ridge, moon;
} Palette;

static const Palette palettes[] = {
    {"orbit-midnight", "Midnight",
     {0xf4f7ff, 0xe9eef9, 0xc7d1e4, 0x182238, 0x4c5b75, 0x3458cb, 0xffffff},
     {0x10131a, 0x1c2129, 0x353d4a, 0xf3f7ff, 0xb4bdcb, 0x8ba4ff, 0x10131a},
     0x15234f, 0x4a65a7, 0xc0d2ff},
    {"orbit-obsidian", "Obsidian",
     {0xf7f7f8, 0xebebee, 0xcfcfd4, 0x18181b, 0x515158, 0x222228, 0xffffff},
     {0x111113, 0x202023, 0x3b3b40, 0xf6f6f7, 0xbcbcc4, 0xededef, 0x111113},
     0x232632, 0x575d73, 0xe4e5f0},
    {"orbit-graphite", "Graphite",
     {0xf8f6fc, 0xeee9f4, 0xd6cee2, 0x251d32, 0x5e526b, 0x7146b8, 0xffffff},
     {0x18181b, 0x232328, 0x404047, 0xf7f4ff, 0xc4baca, 0xa78bfa, 0x18181b},
     0x241e4c, 0x6959a3, 0xd6c5ff},
    {"orbit-aurora", "Aurora",
     {0xf2faf7, 0xe4f1ec, 0xc2d8d0, 0x152c26, 0x436259, 0x007566, 0xffffff},
     {0x101817, 0x1c2825, 0x374b45, 0xf1fff8, 0xb5cbc1, 0x5eead4, 0x101817},
     0x132f3e, 0x357e85, 0xacfae7},
    {"orbit-nord", "Nord",
     {0xebf1f6, 0xe1e9f0, 0xc2cedb, 0x263447, 0x4d6072, 0x2d627c, 0xffffff},
     {0x242933, 0x303845, 0x4e5b6c, 0xf4f9ff, 0xc2cfdd, 0x88c0d0, 0x242933},
     0x1b2b43, 0x527690, 0xc6e8f5},
};

typedef struct {
    cairo_t *cr;
    PangoLayout *layout;
    PangoFontDescription *font;
    const Colors *color;
    gboolean vi;
} Scene;

typedef struct {
    const char *en, *vi, *detail_en, *detail_vi;
} Copy;

static const Copy captions[] = {
    [0] = {"Screen example", "Mô phỏng màn hình", "No change to your screen", "Không đổi màn hình đang dùng"},
    [1] = {"Orbit bar example", "Mô phỏng thanh Orbit", "Sample bar", "Thanh Orbit mẫu"},
    [2] = {"Motion example", "Mô phỏng chuyển động", "Compact and expanded", "Thu gọn và mở rộng"},
    [3] = {"Media example", "Mô phỏng trình phát", "Cover art and spectrum", "Ảnh bìa và phổ âm"},
    [4] = {"Notification example", "Mô phỏng thông báo", "App banner", "Biểu ngữ ứng dụng"},
    [5] = {"Calendar example", "Mô phỏng lịch", "Month and holidays", "Lịch tháng và ngày lễ"},
    [6] = {"Shelf example", "Mô phỏng khay tệp", "Pinned items and thumbnails", "Mục đã ghim và ảnh thu nhỏ"},
    [7] = {"Quick Tools example", "Mô phỏng tiện ích", "Controls and system stats", "Điều khiển và chỉ số"},
    [8] = {"Fullscreen example", "Mô phỏng toàn màn hình", "Hyprland example", "Ví dụ trên Hyprland"},
    [9] = {"Settings window preview", "Xem trước cửa sổ cài đặt", "Settings window only", "Chỉ áp dụng cho cửa sổ cài đặt"},
};

static void rgb(cairo_t *cr, guint color, double alpha)
{
    cairo_set_source_rgba(cr, (color >> 16 & 255) / 255.,
                         (color >> 8 & 255) / 255., (color & 255) / 255., alpha);
}

static void stop(cairo_pattern_t *pattern, double at, guint color, double alpha)
{
    cairo_pattern_add_color_stop_rgba(pattern, at, (color >> 16 & 255) / 255.,
                                     (color >> 8 & 255) / 255., (color & 255) / 255., alpha);
}

static void rounded(cairo_t *cr, double x, double y, double w, double h, double r)
{
    cairo_new_sub_path(cr);
    cairo_arc(cr, x+w-r, y+r, r, -G_PI/2, 0);
    cairo_arc(cr, x+w-r, y+h-r, r, 0, G_PI/2);
    cairo_arc(cr, x+r, y+h-r, r, G_PI/2, G_PI);
    cairo_arc(cr, x+r, y+r, r, G_PI, 3*G_PI/2);
    cairo_close_path(cr);
}

static void box(cairo_t *cr, double x, double y, double w, double h, double r,
                guint fill, double alpha, guint line, double border)
{
    rounded(cr, x, y, w, h, r);
    rgb(cr, fill, alpha);
    cairo_fill_preserve(cr);
    if (border > 0) {
        rgb(cr, line, border);
        cairo_set_line_width(cr, 1);
        cairo_stroke(cr);
    } else {
        cairo_new_path(cr);
    }
}

static void disk(cairo_t *cr, double x, double y, double radius, guint color, double alpha)
{
    cairo_arc(cr, x, y, radius, 0, 2*G_PI);
    rgb(cr, color, alpha);
    cairo_fill(cr);
}

static void line(cairo_t *cr, double x, double y, double x2, double y2,
                 guint color, double alpha, double width)
{
    cairo_move_to(cr, x, y);
    cairo_line_to(cr, x2, y2);
    cairo_set_line_width(cr, width);
    rgb(cr, color, alpha);
    cairo_stroke(cr);
}

static void text(Scene *s, double x, double y, double w, const char *str, int size,
                 PangoWeight weight, guint color, PangoAlignment align)
{
    pango_font_description_set_absolute_size(s->font, size * PANGO_SCALE);
    pango_font_description_set_weight(s->font, weight);
    pango_layout_set_font_description(s->layout, s->font);
    pango_layout_set_text(s->layout, str, -1);
    pango_layout_set_width(s->layout, (int)(w * PANGO_SCALE));
    pango_layout_set_alignment(s->layout, align);
    cairo_move_to(s->cr, x, y);
    rgb(s->cr, color, 1);
    pango_cairo_show_layout(s->cr, s->layout);
}

#define LABEL(x,y,w,str,size,weight,c) \
    text(s, x, y, w, str, size, weight, c, PANGO_ALIGN_LEFT)
#define CENTER(x,y,w,str,size,weight,c) \
    text(s, x, y, w, str, size, weight, c, PANGO_ALIGN_CENTER)
#define TR(english,vietnamese) (s->vi ? (vietnamese) : (english))

typedef struct { double x, y; } Point;

static void polygon(cairo_t *cr, const Point *p, gsize n, guint color, double alpha)
{
    cairo_move_to(cr, p[0].x, p[0].y);
    for (gsize i = 1; i < n; ++i) cairo_line_to(cr, p[i].x, p[i].y);
    cairo_close_path(cr);
    rgb(cr, color, alpha);
    cairo_fill(cr);
}

static guint32 speck(guint32 *state)
{
    *state = *state * 1664525u + 1013904223u;
    return *state >> 8;
}

static void pine(cairo_t *cr, double x, double y, double h, guint color)
{
    for (int i = 0; i < 4; ++i) {
        const double top = y - h + i*h*.17, foot = top + h*.42;
        const double half = h*(.09 + i*.026);
        const Point branches[] = {{x,top},{x-half,foot},{x,foot-h*.07},{x+half,foot}};
        polygon(cr, branches, G_N_ELEMENTS(branches), color, 1);
    }
    line(cr, x, y-h*.27, x, y, color, 1, h*.045);
}

/* One deterministic, vector-painted vista, composed in a square viewport. */
static void landscape(cairo_t *cr, const Palette *p)
{
    cairo_pattern_t *g = cairo_pattern_create_linear(0, 0, 0, 352);
    stop(g, 0, p->sky, 1);
    stop(g, .58, p->ridge, 1);
    stop(g, 1, p->sky, 1);
    cairo_set_source(cr, g);
    cairo_paint(cr);
    cairo_pattern_destroy(g);

    g = cairo_pattern_create_radial(248, 137, 28, 248, 137, 154);
    stop(g, 0, p->moon, .28);
    stop(g, 1, p->moon, 0);
    cairo_set_source(cr, g);
    cairo_paint(cr);
    cairo_pattern_destroy(g);

    guint32 seed = 39121;
    for (int i = 0; i < 185; ++i) {
        const double x = (speck(&seed) % 3520) / 10.;
        const double y = (speck(&seed) % 1900) / 10.;
        const double a = (speck(&seed) % 23) / 100.;
        disk(cr, x, y, i % 17 == 0 ? .80 : .32, p->moon, a);
    }
    cairo_save(cr);
    cairo_arc(cr, 248, 145, 47, 0, 2*G_PI);
    cairo_clip(cr);
    g = cairo_pattern_create_linear(0, 98, 0, 192);
    stop(g, 0, p->moon, 1);
    stop(g, 1, p->ridge, 1);
    cairo_set_source(cr, g);
    cairo_paint(cr);
    cairo_pattern_destroy(g);
    const Point moon_bands[] = {{196,127},{281,107},{302,112},{302,126},{199,141}};
    polygon(cr, moon_bands, G_N_ELEMENTS(moon_bands), p->ridge, .18);
    line(cr, 220, 163, 295, 156, p->sky, .18, 4);
    cairo_restore(cr);

    cairo_move_to(cr, 0, 116);
    cairo_curve_to(cr, 75, 100, 88, 99, 155, 115);
    cairo_curve_to(cr, 227, 133, 254, 94, 352, 109);
    cairo_line_to(cr, 352, 118);
    cairo_curve_to(cr, 265, 107, 215, 142, 157, 124);
    cairo_curve_to(cr, 85, 106, 74, 108, 0, 125);
    cairo_close_path(cr);
    rgb(cr, p->ridge, .67);
    cairo_fill(cr);
    const Point cloud[] = {{0,73},{53,77},{120,76},{154,79},{211,86},{115,85},{49,83},{0,84}};
    polygon(cr, cloud, G_N_ELEMENTS(cloud), p->ridge, .34);

    for (int i = 0; i < 3; ++i) {
        const double x = 185 + i*9, y = 119 + (i == 1 ? 8 : 0);
        cairo_move_to(cr, x-3, y);
        cairo_curve_to(cr, x-1, y-1, x, y-1, x+1, y+1);
        cairo_curve_to(cr, x+3, y-1, x+4, y-1, x+6, y);
        rgb(cr, p->sky, .75);
        cairo_set_line_width(cr, 1);
        cairo_stroke(cr);
    }

    const Point far[] = {{0,196},{25,174},{44,175},{62,155},{86,161},{109,144},{125,149},
                         {160,176},{206,181},{235,170},{258,175},{291,157},{309,165},
                         {333,136},{352,134},{352,246},{0,246}};
    const Point snow[] = {{57,179},{80,168},{99,167},{111,154},{121,157},{133,172},
                          {144,178},{121,166},{113,163},{104,171},{82,175},{68,175}};
    const Point mid[] = {{0,210},{28,190},{49,188},{83,182},{111,169},{133,184},{146,189},
                         {187,202},{209,195},{231,184},{255,181},{278,190},{295,186},
                         {319,197},{336,190},{352,187},{352,241},{0,241}};
    const Point shore[] = {{0,218},{43,206},{86,210},{139,223},{168,215},{219,223},
                           {267,219},{309,228},{352,214},{352,230},{315,239},{275,236},
                           {212,236},{154,230},{83,230},{0,244}};
    polygon(cr, far, G_N_ELEMENTS(far), p->ridge, 1);
    polygon(cr, snow, G_N_ELEMENTS(snow), p->moon, .27);
    polygon(cr, mid, G_N_ELEMENTS(mid), p->sky, .62);
    polygon(cr, shore, G_N_ELEMENTS(shore), p->sky, .82);

    for (int i = 0; i < 118; ++i) {
        const double y = 231+(speck(&seed) % 1180)/10.;
        const double x = (speck(&seed) % 3520)/10.;
        const double w = 1+(speck(&seed) % 154)/10.;
        line(cr, x, y, x+w, y, p->moon, i % 5 == 0 ? .18 : .075, .55);
    }
    for (int i = 0; i < 23; ++i) {
        const double y = 202+i*6.6;
        const double x = 238+(speck(&seed) % 350)/10.-17.5;
        line(cr, x-6-i*.21, y, x+6+i*.21, y, p->moon, .15, .7);
    }
    const Point left[] = {{0,284},{26,287},{52,303},{79,309},{99,326},{140,334},
                          {163,352},{0,352}};
    const Point right[] = {{352,254},{337,269},{318,274},{301,294},{278,308},{257,315},
                           {248,327},{227,334},{213,352},{352,352}};
    polygon(cr, left, G_N_ELEMENTS(left), p->sky, 1);
    polygon(cr, right, G_N_ELEMENTS(right), p->sky, 1);
    for (int i = 0; i < 25; ++i) {
        const double x = i < 12 ? i*8.5 : 254+(i-12)*8;
        const double y = i < 12 ? 288+x*.47 : 318-(x-254)*.44;
        const double h = 8+(speck(&seed) % 200)/10.;
        pine(cr, x, y, h, p->sky);
        if (i % 4 == 0) pine(cr, x+6, y+13, h*.8, 0x233650);
    }
    g = cairo_pattern_create_linear(0, 292, 0, 352);
    stop(g, 0, 0x080f21, 0);
    stop(g, 1, 0x080f21, .39);
    cairo_set_source(cr, g);
    cairo_paint(cr);
    cairo_pattern_destroy(g);
}

static void panel(cairo_t *cr, double x, double y, double w, double h)
{
    box(cr, x, y+5, w, h, 16, 0x080f21, .58, 0, 0);
    box(cr, x, y, w, h, 16, PANEL, .99, EDGE, .9);
}

static void orbit_clock(Scene *s, double x, double y, gboolean outline)
{
    box(s->cr, x, y, 112, 29, 14, 0x0b1326, .97, BLUE, outline ? .85 : 0);
    CENTER(x+2, y+5, 94, "09:41", 13, PANGO_WEIGHT_BOLD, INK);
    disk(s->cr, x+93, y+14, 4, BLUE, .9);
    disk(s->cr, x+93, y+14, 2.9, PANEL, 1);
    disk(s->cr, x+93, y+14, 1, BLUE, 1);
}

static void monitor(cairo_t *cr, double x, double y, guint color)
{
    box(cr, x, y, 12, 9, 1, 0, 0, color, 1);
    line(cr, x+6, y+9, x+6, y+12, color, 1, 1);
    line(cr, x+3.5, y+12, x+8.5, y+12, color, 1, 1);
}

static void orbit_logo(cairo_t *cr, double x, double y, guint color)
{
    cairo_save(cr);
    cairo_translate(cr, x, y);
    cairo_rotate(cr, -.58);
    cairo_scale(cr, 1, .46);
    cairo_arc(cr, 0, 0, 10, 0, 2*G_PI);
    cairo_restore(cr);
    rgb(cr, color, 1);
    cairo_set_line_width(cr, 1.2);
    cairo_stroke(cr);
    cairo_arc(cr, x, y, 5.7, 0, 2*G_PI);
    cairo_stroke(cr);
}

static void play_surface(cairo_t *cr, double x, double y, double size)
{
    cairo_save(cr);
    cairo_translate(cr, x, y);
    cairo_scale(cr, size/90, size/90);
    rounded(cr, 0, 0, 90, 90, 10);
    cairo_clip(cr);
    cairo_pattern_t *gradient = cairo_pattern_create_linear(0, 0, 0, 85);
    stop(gradient, 0, 0x3a4979, 1);
    stop(gradient, 1, 0xe092aa, 1);
    cairo_set_source(cr, gradient);
    cairo_paint(cr);
    cairo_pattern_destroy(gradient);
    disk(cr, 58, 35, 20, 0xffbacd, .9);
    const Point back[] = {{0,68},{17,50},{28,57},{50,38},{68,57},{90,47},{90,90},{0,90}};
    const Point front[] = {{0,82},{21,74},{42,78},{59,69},{73,72},{90,62},{90,90},{0,90}};
    polygon(cr, back, G_N_ELEMENTS(back), 0x263b61, 1);
    polygon(cr, front, G_N_ELEMENTS(front), 0x172a48, 1);
    cairo_restore(cr);
}

static void general(Scene *s)
{
    cairo_t *cr = s->cr;
    box(cr, .5, 24, 351, 47, 2, 0x101c41, .38, 0, 0);
    const double dashes[] = {3, 3};
    cairo_set_dash(cr, dashes, G_N_ELEMENTS(dashes), 0);
    line(cr, 0, 24, 352, 24, BLUE, .55, 1);
    line(cr, 0, 71, 352, 71, BLUE, .55, 1);
    cairo_set_dash(cr, NULL, 0, 0);
    orbit_clock(s, 120, 25, FALSE);
    LABEL(14, 52, 174, TR("Space reserved for Orbit", "Vùng chừa cho Orbit"), 10, PANGO_WEIGHT_MEDIUM, INK);
    line(cr, 329, 5, 329, 22, BLUE, .9, 1);
    line(cr, 325, 5, 333, 5, BLUE, .9, 1);
    line(cr, 325, 22, 333, 22, BLUE, .9, 1);
    LABEL(284, 6, 39, "45 px", 10, PANGO_WEIGHT_MEDIUM, INK);

    box(cr, 21, 80, 148, 137, 9, 0x080e22, .45, 0, 0);
    box(cr, 18, 76, 148, 137, 9, 0x111e40, .93, BLUE, .59);
    box(cr, 19, 77, 146, 23, 7, 0x253960, 1, 0, 0);
    line(cr, 19, 100, 165, 100, EDGE, .8, 1);
    for (int i = 0; i < 3; ++i) disk(cr, 29+i*8, 89, 1.75, BLUE, .72);
    LABEL(62, 83, 99, TR("App window", "Cửa sổ ứng dụng"), 9, PANGO_WEIGHT_MEDIUM, INK);
    box(cr, 27, 110, 35, 86, 4, 0x253760, .78, 0, 0);
    line(cr, 34, 120, 54, 120, BLUE, .53, 2);
    for (int i = 0; i < 4; ++i) line(cr, 34, 130+i*10, 49+(i%3)*4, 130+i*10, BLUE, .38, 1.5);
    for (int i = 0; i < 6; ++i) line(cr, 72, 113+i*12, 151-(i%3)*12, 113+i*12, BLUE, i == 0 ? .68 : .35, i == 0 ? 3 : 1.6);

    box(cr, 91, 328, 170, 16, 8, PANEL, .65, EDGE, .44);
    for (int i = 0; i < 7; ++i)
        box(cr, 108+i*21, 333, 8, 6, 2, BLUE, i == 0 ? 1 : .57, 0, 0);
}

static void motion(Scene *s)
{
    cairo_t *cr = s->cr;
    box(cr, 110, 47, 132, 24, 12, 0x172743, .91, 0, 0);
    CENTER(110, 52, 132, TR("Compact", "Thu gọn"), 11, PANGO_WEIGHT_SEMIBOLD, INK);
    orbit_clock(s, 120, 79, TRUE);
    for (int i = 0; i < 3; ++i)
        box(cr, 104-i*18, 139+i*31, 144+i*36, 40, 15, 0x182746, .32+i*.08, BLUE, .24+i*.13);
    cairo_move_to(cr, 176, 113);
    cairo_curve_to(cr, 159, 137, 239, 130, 227, 166);
    cairo_curve_to(cr, 214, 199, 98, 185, 135, 224);
    rgb(cr, BLUE, .65);
    cairo_set_line_width(cr, 1.5);
    const double dashes[] = {4, 4};
    cairo_set_dash(cr, dashes, G_N_ELEMENTS(dashes), 0);
    cairo_stroke(cr);
    cairo_set_dash(cr, NULL, 0, 0);
    const Point arrow[] = {{127,221},{140,228},{139,215}};
    polygon(cr, arrow, G_N_ELEMENTS(arrow), BLUE, .77);
    panel(cr, 49, 238, 254, 62);
    line(cr, 66, 258, 75, 258, BLUE, 1, 1.5);
    line(cr, 66, 262, 73, 262, BLUE, 1, 1.5);
    line(cr, 76, 256, 81, 260, BLUE, 1, 1.5);
    line(cr, 81, 260, 76, 264, BLUE, 1, 1.5);
    LABEL(94, 250, 187, TR("Expanded", "Mở rộng"), 14, PANGO_WEIGHT_SEMIBOLD, INK);
    line(cr, 94, 275, 188, 275, MUTED, .63, 2);
    line(cr, 94, 283, 221, 283, MUTED, .35, 2);
}

static void media(Scene *s)
{
    cairo_t *cr = s->cr;
    orbit_clock(s, 120, -3, FALSE);
    panel(cr, 23, 103, 306, 166);
    play_surface(cr, 41, 123, 90);
    LABEL(149, 129, 158, TR("Now playing", "Đang phát"), 10, PANGO_WEIGHT_SEMIBOLD, BLUE);
    LABEL(149, 147, 158, TR("Across the Pines", "Qua miền xanh"), 17, PANGO_WEIGHT_BOLD, INK);
    LABEL(149, 170, 158, TR("Sample track", "Nhạc mẫu"), 11, PANGO_WEIGHT_NORMAL, MUTED);
    const int bars[] = {5,11,8,17,10,20,13,7,15,23,11,17,7,13,9,4};
    for (gsize i = 0; i < G_N_ELEMENTS(bars); ++i)
        line(cr, 151+i*7.4, 199-bars[i]/2., 151+i*7.4, 199+bars[i]/2.,
             BLUE, i < 9 ? .95 : .48, 2.3);
    line(cr, 41, 226, 310, 226, EDGE, .8, 2);
    line(cr, 41, 226, 138, 226, BLUE, 1, 2);
    disk(cr, 138, 226, 2.5, BLUE, 1);
    LABEL(41, 238, 35, "1:12", 10, PANGO_WEIGHT_NORMAL, MUTED);
    text(s, 274, 238, 36, "3:28", 10, PANGO_WEIGHT_NORMAL, MUTED, PANGO_ALIGN_RIGHT);
    disk(cr, 176, 247, 11, BLUE, 1);
    line(cr, 174, 243, 174, 251, PANEL, 1, 1.6);
    line(cr, 178, 243, 178, 251, PANEL, 1, 1.6);
    const Point prev[] = {{140,247},{147,242},{147,252}};
    const Point next[] = {{213,247},{206,242},{206,252}};
    polygon(cr, prev, G_N_ELEMENTS(prev), BLUE, .9);
    polygon(cr, next, G_N_ELEMENTS(next), BLUE, .9);
    line(cr, 137, 242, 137, 252, BLUE, .9, 1.3);
    line(cr, 216, 242, 216, 252, BLUE, .9, 1.3);
}

static void bell(cairo_t *cr, double x, double y)
{
    cairo_move_to(cr, x-6, y+3);
    cairo_curve_to(cr, x-4, y+1, x-4, y-2, x-4, y-3);
    cairo_curve_to(cr, x-4, y-8, x+4, y-8, x+4, y-3);
    cairo_curve_to(cr, x+4, y-2, x+4, y+1, x+6, y+3);
    cairo_close_path(cr);
    rgb(cr, BLUE, 1);
    cairo_set_line_width(cr, 1.3);
    cairo_stroke(cr);
    disk(cr, x, y+6, 1.2, BLUE, 1);
}

static void notifications(Scene *s)
{
    cairo_t *cr = s->cr;
    orbit_clock(s, 120, -3, FALSE);
    const double dashes[] = {3, 5};
    cairo_set_dash(cr, dashes, G_N_ELEMENTS(dashes), 0);
    line(cr, 176, 29, 176, 80, BLUE, .86, 1.2);
    cairo_set_dash(cr, NULL, 0, 0);
    disk(cr, 176, 81, 3.5, BLUE, 1);
    box(cr, 37, 164, 278, 90, 14, PANEL, .48, EDGE, .67);
    box(cr, 46, 184, 260, 90, 14, PANEL, .41, EDGE, .55);
    panel(cr, 23, 92, 306, 102);
    box(cr, 39, 109, 36, 36, 10, 0x314678, 1, 0, 0);
    bell(cr, 57, 127);
    LABEL(89, 112, 188, TR("Sample notification", "Thông báo mẫu"), 10, PANGO_WEIGHT_SEMIBOLD, BLUE);
    LABEL(89, 128, 213, TR("Time for a break", "Đã đến giờ nghỉ"), 17, PANGO_WEIGHT_BOLD, INK);
    LABEL(89, 152, 213, TR("From Timer", "Từ ứng dụng Hẹn giờ"), 11, PANGO_WEIGHT_NORMAL, MUTED);
    line(cr, 302, 112, 309, 119, MUTED, 1, 1);
    line(cr, 309, 112, 302, 119, MUTED, 1, 1);
    line(cr, 39, 177, 313, 177, EDGE, .78, 1.5);
    line(cr, 39, 177, 235, 177, BLUE, 1, 1.5);
    box(cr, 117, 239, 118, 20, 10, 0x243959, 1, 0, 0);
    CENTER(117, 243, 118, TR("Sample banner", "Biểu ngữ mẫu"), 9, PANGO_WEIGHT_SEMIBOLD, INK);
}

static void calendar(Scene *s)
{
    cairo_t *cr = s->cr;
    orbit_clock(s, 120, -3, FALSE);
    panel(cr, 42, 59, 268, 232);
    box(cr, 57, 75, 12, 11, 2, 0, 0, BLUE, 1);
    line(cr, 57, 79, 69, 79, BLUE, .9, 1);
    line(cr, 60, 73, 60, 77, BLUE, .9, 1);
    line(cr, 66, 73, 66, 77, BLUE, .9, 1);
    LABEL(77, 71, 180, TR("September 2026", "Tháng 9, 2026"), 15, PANGO_WEIGHT_SEMIBOLD, INK);
    line(cr, 267, 76, 263, 80, BLUE, 1, 1.3);
    line(cr, 263, 80, 267, 84, BLUE, 1, 1.3);
    line(cr, 280, 76, 284, 80, BLUE, 1, 1.3);
    line(cr, 284, 80, 280, 84, BLUE, 1, 1.3);
    line(cr, 57, 95, 295, 95, EDGE, .6, 1);
    const char *const en[] = {"Mon","Tue","Wed","Thu","Fri","Sat","Sun"};
    const char *const vi[] = {"T2","T3","T4","T5","T6","T7","CN"};
    for (int i = 0; i < 7; ++i)
        CENTER(57+i*34, 104, 34, s->vi ? vi[i] : en[i], 9, PANGO_WEIGHT_MEDIUM, MUTED);
    for (int day = 1; day <= 30; ++day) {
        const double x = 57+(day%7)*34, y = 126+(day/7)*25;
        char number[4];
        g_snprintf(number, sizeof number, "%d", day);
        if (day == 2) box(cr, x+6, y-3, 22, 20, 5, BLUE, 1, 0, 0);
        CENTER(x, y, 34, number, 11, day == 2 ? PANGO_WEIGHT_BOLD : PANGO_WEIGHT_MEDIUM,
               day == 2 ? PANEL : INK);
    }
    line(cr, 57, 250, 295, 250, EDGE, .6, 1);
    disk(cr, 62, 270, 2.75, 0x86e6dc, 1);
    LABEL(74, 262, 219, TR("Sep 2 · Vietnam National Day", "2 tháng 9 · Quốc khánh"), 11, PANGO_WEIGHT_MEDIUM, INK);
}

static void shelf(Scene *s)
{
    cairo_t *cr = s->cr;
    orbit_clock(s, 120, -3, FALSE);
    panel(cr, 25, 102, 302, 147);
    box(cr, 41, 123, 14, 10, 2, 0, 0, BLUE, 1);
    box(cr, 41, 121, 6, 3, 1, BLUE, 1, 0, 0);
    LABEL(63, 115, 240, TR("Shelf", "Khay tệp"), 15, PANGO_WEIGHT_SEMIBOLD, INK);
    line(cr, 39, 140, 313, 140, EDGE, .59, 1);
    const char *const names[] = {TR("Lake.png", "Hồ núi.png"),
                                  TR("Notes.txt", "Ghi chú.txt"),
                                  TR("Guide.pdf", "Tài liệu.pdf")};
    const char *const types[] = {"PNG","TXT","PDF"};
    for (int i = 0; i < 3; ++i) {
        const double x = 39+i*93;
        box(cr, x, 150, 88, 79, 8, 0x1b2a47, 1, EDGE, .75);
        if (i == 0) {
            play_surface(cr, x+24, 156, 40);
            disk(cr, x+69, 161, 7, PANEL, .9);
            line(cr, x+69, 157, x+69, 165, BLUE, 1, 1.15);
            line(cr, x+66, 162, x+72, 162, BLUE, 1, 1.15);
            line(cr, x+67, 158, x+71, 158, BLUE, 1, 1.15);
        } else {
            box(cr, x+28, 157, 32, 36, 8, 0x314571, 1, 0, 0);
            box(cr, x+37, 164, 14, 20, 2, 0, 0, BLUE, 1);
            for (int j = 0; j < 3; ++j) line(cr, x+40, 171+j*4, x+48, 171+j*4, BLUE, .92, 1);
        }
        CENTER(x+2, 198, 84, names[i], 10, PANGO_WEIGHT_MEDIUM, INK);
        CENTER(x+2, 213, 84, types[i], 8, PANGO_WEIGHT_MEDIUM, MUTED);
    }
    box(cr, 90, 263, 172, 23, 11, 0x243959, 1, 0, 0);
    CENTER(90, 268, 172, TR("Sample files · 3 items", "Tệp minh họa · 3 mục"), 10, PANGO_WEIGHT_SEMIBOLD, INK);
}

static void tool_icon(cairo_t *cr, int tool, double x, double y)
{
    if (tool == 0) {
        for (int i = 0; i < 3; ++i) {
            cairo_arc(cr, x, y+4, 5+i*3.6, 3.96, 5.46);
            rgb(cr, BLUE, 1);
            cairo_set_line_width(cr, 1.35);
            cairo_stroke(cr);
        }
        disk(cr, x, y+4, 1.35, BLUE, 1);
    } else if (tool == 1) {
        const guint lilac = 0xd4baff;
        line(cr, x, y-8, x, y+8, lilac, 1, 1.4);
        line(cr, x, y-8, x+5, y-4, lilac, 1, 1.4);
        line(cr, x+5, y-4, x-5, y+4, lilac, 1, 1.4);
        line(cr, x-5, y-4, x+5, y+4, lilac, 1, 1.4);
        line(cr, x+5, y+4, x, y+8, lilac, 1, 1.4);
    } else {
        const guint mint = 0x8be2da;
        box(cr, x-3, y-8, 6, 11, 3, 0, 0, mint, 1);
        cairo_arc(cr, x, y, 6.5, 0, G_PI);
        rgb(cr, mint, 1);
        cairo_set_line_width(cr, 1.35);
        cairo_stroke(cr);
        line(cr, x, y+6, x, y+9, mint, 1, 1.35);
    }
}

static void tools(Scene *s)
{
    cairo_t *cr = s->cr;
    orbit_clock(s, 120, -3, FALSE);
    panel(cr, 26, 78, 300, 191);
    LABEL(44, 91, 254, TR("Quick Tools", "Tiện ích nhanh"), 16, PANGO_WEIGHT_SEMIBOLD, INK);
    const char *const names[] = {"Wi-Fi", "Bluetooth", TR("Mic", "Mic")};
    for (int i = 0; i < 3; ++i) {
        const double x = 43+91*i;
        box(cr, x, 116, 84, 53, 9, 0x213150, 1, EDGE, .68);
        tool_icon(cr, i, x+42, 134);
        CENTER(x+2, 147, 80, names[i], 10, PANGO_WEIGHT_MEDIUM, INK);
    }
    disk(cr, 52, 190, 3, BLUE, 1);
    line(cr, 45, 190, 47, 190, BLUE, 1, 1.3);
    line(cr, 57, 190, 59, 190, BLUE, 1, 1.3);
    line(cr, 52, 183, 52, 185, BLUE, 1, 1.3);
    line(cr, 52, 195, 52, 197, BLUE, 1, 1.3);
    line(cr, 66, 190, 307, 190, EDGE, .74, 3);
    line(cr, 66, 190, 223, 190, BLUE, 1, 3);
    disk(cr, 223, 190, 3.5, BLUE, 1);
    line(cr, 43, 206, 309, 206, EDGE, .62, 1);
    for (int i = 0; i < 2; ++i) {
        const double x = 64+i*133;
        cairo_arc(cr, x, 235, 11, 0, 2*G_PI);
        rgb(cr, EDGE, 1);
        cairo_set_line_width(cr, 2.6);
        cairo_stroke(cr);
        cairo_arc(cr, x, 235, 11, -G_PI/2, -G_PI/2+2*G_PI*(i == 0 ? .32 : .48));
        rgb(cr, i == 0 ? BLUE : 0x8be2da, 1);
        cairo_stroke(cr);
        LABEL(x+19, 221, 63, i == 0 ? "CPU" : "RAM", 9, PANGO_WEIGHT_MEDIUM, MUTED);
        LABEL(x+19, 233, 63, i == 0 ? "32%" : "48%", 14, PANGO_WEIGHT_SEMIBOLD, INK);
    }
}

static void brackets(cairo_t *cr, double x, double y, double w, double h, double arm)
{
    for (int i = 0; i < 4; ++i) {
        const double xx = x + (i & 1 ? w : 0), yy = y + (i & 2 ? h : 0);
        cairo_move_to(cr, xx+(i & 1 ? -arm : arm), yy);
        cairo_line_to(cr, xx, yy);
        cairo_line_to(cr, xx, yy+(i & 2 ? -arm : arm));
    }
    rgb(cr, BLUE, 1);
    cairo_set_line_width(cr, 1.65);
    cairo_stroke(cr);
}

static void advanced(Scene *s)
{
    cairo_t *cr = s->cr;
    box(cr, 16, 44, 320, 235, 14, PANEL, .65, BLUE, .73);
    brackets(cr, 31, 59, 290, 205, 15);
    box(cr, 121, 58, 110, 22, 11, PANEL, .62, BLUE, .85);
    line(cr, 129, 77, 223, 61, BLUE, .91, 1.1);
    brackets(cr, 163, 107, 26, 26, 7);
    CENTER(38, 140, 276, TR("Fullscreen", "Toàn màn hình"), 20, PANGO_WEIGHT_BOLD, INK);
    CENTER(38, 169, 276, TR("Orbit is hidden", "Orbit đang ẩn"), 11, PANGO_WEIGHT_MEDIUM, MUTED);
    box(cr, 86, 203, 180, 44, 12, 0x23375c, 1, EDGE, 1);
    cairo_arc(cr, 108, 226, 6, 0, 2*G_PI);
    rgb(cr, BLUE, 1);
    cairo_set_line_width(cr, 1.3);
    cairo_stroke(cr);
    line(cr, 108, 226, 108, 222, BLUE, 1, 1.3);
    line(cr, 108, 226, 111, 227, BLUE, 1, 1.3);
    LABEL(127, 210, 135, TR("Timer", "Hẹn giờ"), 12, PANGO_WEIGHT_SEMIBOLD, INK);
    LABEL(127, 226, 135, TR("Alert allowed", "Cảnh báo được phép"), 10, PANGO_WEIGHT_NORMAL, MUTED);
}

static void settings_window(Scene *s)
{
    cairo_t *cr = s->cr;
    const Colors *c = s->color;
    box(cr, 45, 175, 262, 129, 14, 0x081022, .51, 0, 0);
    box(cr, 45, 170, 262, 129, 14, c->bg, 1, c->line, 1);
    orbit_logo(cr, 64, 187, c->accent);
    LABEL(81, 178, 187, TR("Orbit Settings", "Cài đặt Orbit"), 14, PANGO_WEIGHT_SEMIBOLD, c->text);
    line(cr, 284, 184, 291, 191, c->muted, 1, 1.4);
    line(cr, 291, 184, 284, 191, c->muted, 1, 1.4);
    line(cr, 45, 205, 307, 205, c->line, 1, 1);
    LABEL(60, 220, 192, TR("Reserve screen space", "Chừa chỗ trên màn hình"), 12, PANGO_WEIGHT_MEDIUM, c->text);
    box(cr, 257, 219, 34, 18, 9, c->accent, 1, 0, 0);
    disk(cr, 282, 228, 6.5, c->on_accent, 1);
    line(cr, 60, 249, 291, 249, c->line, 1, 1);
    LABEL(60, 266, 126, TR("Default page", "Trang mặc định"), 12, PANGO_WEIGHT_MEDIUM, c->text);
    box(cr, 194, 260, 97, 26, 7, c->surface, 1, c->line, 1);
    LABEL(204, 266, 66, TR("Home", "Trang chủ"), 11, PANGO_WEIGHT_MEDIUM, c->text);
    line(cr, 274, 272, 278, 276, c->muted, 1, 1.2);
    line(cr, 278, 276, 282, 272, c->muted, 1, 1.2);
}

static void draw_preview(GtkDrawingArea *area, cairo_t *cr, int width, int height,
                         gpointer data)
{
    SettingsPreview *preview = data;
    GtkWidget *window = g_weak_ref_get(&preview->window);
    const gboolean dark = window && gtk_widget_has_css_class(window, "orbit-dark");
    const Palette *palette = &palettes[0];
    for (gsize i = 1; window && i < G_N_ELEMENTS(palettes); ++i)
        if (gtk_widget_has_css_class(window, palettes[i].css)) {
            palette = &palettes[i];
            break;
        }
    g_clear_object(&window);
    const int group = preview->group;
    const Copy *copy = &captions[group];
    const Colors *c = dark ? &palette->dark : &palette->light;
    const double scale = MIN(1., MIN(width/(double)PREVIEW_W, height/(double)PREVIEW_H));
    if (scale <= 0) return;

    Scene scene = {cr, gtk_widget_create_pango_layout(GTK_WIDGET(area), NULL),
                   pango_font_description_new(), c, preview->vi};
    Scene *s = &scene;
    pango_layout_set_single_paragraph_mode(s->layout, TRUE);
    pango_layout_set_ellipsize(s->layout, PANGO_ELLIPSIZE_END);
    cairo_save(cr);
    cairo_translate(cr, (width-PREVIEW_W*scale)/2., 0);
    cairo_scale(cr, scale, scale);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);

    box(cr, .5, .5, 399, 474, 15, c->bg, 1, c->line, 1);
    disk(cr, 20, 24, 2.8, c->accent, 1);
    monitor(cr, 370, 18, c->muted);
    char *caption = g_utf8_strup(TR(copy->en, copy->vi), -1);
    PangoAttrList *tracking = pango_attr_list_new();
    pango_attr_list_insert(tracking, pango_attr_letter_spacing_new(PANGO_SCALE));
    pango_layout_set_attributes(s->layout, tracking);
    LABEL(31, 17, 327, caption, 10, PANGO_WEIGHT_SEMIBOLD, c->muted);
    pango_layout_set_attributes(s->layout, NULL);
    pango_attr_list_unref(tracking);
    g_free(caption);

    box(cr, 12.5, 39.5, 375, 384, 13, c->surface, 1, c->line, 1);
    cairo_save(cr);
    cairo_translate(cr, 24, 51);
    rounded(cr, 0, 0, 352, 352, 10);
    cairo_clip(cr);
    landscape(cr, palette);
    switch (group) {
        case 2: motion(s); break;
        case 3: media(s); break;
        case 4: notifications(s); break;
        case 5: calendar(s); break;
        case 6: shelf(s); break;
        case 7: tools(s); break;
        case 8: advanced(s); break;
        case 9: settings_window(s); break;
        default: general(s); break;
    }
    cairo_restore(cr);
    box(cr, 24, 51, 352, 352, 10, 0, 0, c->line, .8);
    line(cr, 186, 414, 214, 414, c->line, 1, 2);
    line(cr, 17, 437, 383, 437, c->line, 1, 1);

    if (group == 9) {
        char mode[48];
        g_snprintf(mode, sizeof mode, "%s · #%06X", dark ? TR("Dark", "Tối") : TR("Light", "Sáng"), c->accent);
        LABEL(19, 447, 138, palette->name, 14, PANGO_WEIGHT_SEMIBOLD, c->text);
        text(s, 165, 448, 215, mode, 12, PANGO_WEIGHT_MEDIUM, c->muted, PANGO_ALIGN_RIGHT);
    } else {
        LABEL(19, 448, 133, TR("Static example", "Mô phỏng tĩnh"), 12, PANGO_WEIGHT_SEMIBOLD, c->text);
        text(s, 153, 449, 227, TR(copy->detail_en, copy->detail_vi), 11,
             PANGO_WEIGHT_NORMAL, c->muted, PANGO_ALIGN_RIGHT);
    }
    cairo_restore(cr);
    pango_font_description_free(s->font);
    g_object_unref(s->layout);
}

static GtkSizeRequestMode preview_get_request_mode(GtkWidget *widget)
{
    (void)widget;
    return GTK_SIZE_REQUEST_HEIGHT_FOR_WIDTH;
}

static void preview_measure(GtkWidget *widget, GtkOrientation orientation, int for_size,
                            int *minimum, int *natural, int *min_baseline, int *nat_baseline)
{
    (void)widget;
    if (orientation == GTK_ORIENTATION_HORIZONTAL) {
        *minimum = 0;
        *natural = PREVIEW_W;
    } else if (for_size < 0) {
        *minimum = 0;
        *natural = PREVIEW_H;
    } else {
        /* The side column may receive less than its natural width. Let the
         * drawing scale down without imposing a full-height minimum. */
        *natural = MIN(PREVIEW_W, for_size) * PREVIEW_H / PREVIEW_W;
        *minimum = MIN(*natural, 360);
    }
    *min_baseline = *nat_baseline = -1;
}

static void preview_theme_changed(GObject *window, GParamSpec *property, SettingsPreview *preview)
{
    (void)window;
    (void)property;
    gtk_widget_queue_draw(GTK_WIDGET(preview));
}

static void settings_preview_finalize(GObject *object)
{
    SettingsPreview *preview = (SettingsPreview *)object;
    g_weak_ref_clear(&preview->window);
    G_OBJECT_CLASS(settings_preview_parent_class)->finalize(object);
}

static void settings_preview_class_init(SettingsPreviewClass *klass)
{
    GtkWidgetClass *widget_class = GTK_WIDGET_CLASS(klass);
    G_OBJECT_CLASS(klass)->finalize = settings_preview_finalize;
    widget_class->get_request_mode = preview_get_request_mode;
    widget_class->measure = preview_measure;
    gtk_widget_class_set_accessible_role(widget_class, GTK_ACCESSIBLE_ROLE_IMG);
}

static void settings_preview_init(SettingsPreview *preview)
{
    g_weak_ref_init(&preview->window, NULL);
    gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(preview), draw_preview, preview, NULL);
    gtk_widget_set_valign(GTK_WIDGET(preview), GTK_ALIGN_START);
    gtk_widget_set_can_target(GTK_WIDGET(preview), FALSE);
}

GtkWidget *settings_preview_new(GtkWindow *window, int group, gboolean vi)
{
    SettingsPreview *preview = g_object_new(settings_preview_get_type(), NULL);
    preview->group = group >= 0 && (gsize)group < G_N_ELEMENTS(captions) ? group : 0;
    preview->vi = vi;
    g_weak_ref_set(&preview->window, window);
    if (window)
        g_signal_connect_object(window, "notify::css-classes",
                                G_CALLBACK(preview_theme_changed), preview, 0);

    const Copy *copy = &captions[preview->group];
    GtkWidget *widget = GTK_WIDGET(preview);
    gtk_accessible_update_property(GTK_ACCESSIBLE(widget),
                                   GTK_ACCESSIBLE_PROPERTY_LABEL, vi ? copy->vi : copy->en,
                                   GTK_ACCESSIBLE_PROPERTY_DESCRIPTION, vi ? copy->detail_vi : copy->detail_en,
                                   -1);
    return widget;
}
