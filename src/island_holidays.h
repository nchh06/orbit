#ifndef ISLAND_HOLIDAYS_H
#define ISLAND_HOLIDAYS_H

#include <glib.h>

enum {
    ISLAND_HOLIDAY_VN = 1,
    ISLAND_HOLIDAY_WORLD = 2,
    ISLAND_HOLIDAY_LUNAR = 4,
};

/* Gregorian date. Fixed dates support years 1–9999; Vietnamese lunar dates
 * use UTC+7 and support Gregorian years 2000–2050 inclusive. Returns a static
 * Vietnamese label, or NULL. On overlap, lunar > VN > world. */
const char *island_holiday_name(guint groups, int year, int month, int day);

/* Same matching and priority as island_holiday_name(); returns one group or 0. */
guint island_holiday_group(guint groups, int year, int month, int day);

/* Convert a Gregorian date in 2000–2050 to its Vietnamese lunar date (UTC+7).
 * All outputs are optional and are left unchanged on failure. */
gboolean island_lunar_date(int year, int month, int day,
                           int *lunar_month, int *lunar_day, gboolean *leap);

#endif
