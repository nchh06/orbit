#include "island_holidays.h"

#include <math.h>

typedef struct {
    int month;
    int day;
    guint groups;
    const char *name;
} FixedHoliday;

static const FixedHoliday fixed_holidays[] = {
    {  1,  1, ISLAND_HOLIDAY_VN | ISLAND_HOLIDAY_WORLD, "Tết Dương lịch" },
    {  2, 14, ISLAND_HOLIDAY_WORLD, "Lễ Tình nhân" },
    {  2, 27, ISLAND_HOLIDAY_VN, "Ngày Thầy thuốc Việt Nam" },
    {  3,  8, ISLAND_HOLIDAY_WORLD, "Ngày Quốc tế Phụ nữ" },
    {  3, 26, ISLAND_HOLIDAY_VN, "Ngày thành lập Đoàn TNCS Hồ Chí Minh" },
    {  4, 22, ISLAND_HOLIDAY_WORLD, "Ngày Trái Đất" },
    {  4, 30, ISLAND_HOLIDAY_VN, "Ngày Giải phóng miền Nam, thống nhất đất nước" },
    {  5,  1, ISLAND_HOLIDAY_VN | ISLAND_HOLIDAY_WORLD, "Ngày Quốc tế Lao động" },
    {  5, 19, ISLAND_HOLIDAY_VN, "Ngày sinh Chủ tịch Hồ Chí Minh" },
    {  6,  1, ISLAND_HOLIDAY_WORLD, "Ngày Quốc tế Thiếu nhi" },
    {  6,  5, ISLAND_HOLIDAY_WORLD, "Ngày Môi trường Thế giới" },
    {  6, 28, ISLAND_HOLIDAY_VN, "Ngày Gia đình Việt Nam" },
    {  7, 27, ISLAND_HOLIDAY_VN, "Ngày Thương binh - Liệt sĩ" },
    {  8, 19, ISLAND_HOLIDAY_VN, "Ngày Cách mạng Tháng Tám thành công" },
    {  9,  2, ISLAND_HOLIDAY_VN, "Ngày Quốc khánh Việt Nam" },
    { 10, 20, ISLAND_HOLIDAY_VN, "Ngày Phụ nữ Việt Nam" },
    { 10, 31, ISLAND_HOLIDAY_WORLD, "Halloween" },
    { 11, 20, ISLAND_HOLIDAY_VN, "Ngày Nhà giáo Việt Nam" },
    { 12, 22, ISLAND_HOLIDAY_VN, "Ngày thành lập Quân đội nhân dân Việt Nam" },
    { 12, 25, ISLAND_HOLIDAY_WORLD, "Lễ Giáng sinh" },
};

static const struct {
    int month;
    int day; /* 0 means the last day of the month. */
    const char *name;
} lunar_holidays[] = {
    {  1,  1, "Tết Nguyên đán" },
    {  1,  2, "Tết Nguyên đán" },
    {  1,  3, "Tết Nguyên đán" },
    {  1, 15, "Tết Nguyên tiêu" },
    {  3,  3, "Tết Hàn thực" },
    {  3, 10, "Giỗ Tổ Hùng Vương" },
    {  4, 15, "Lễ Phật đản" },
    {  5,  5, "Tết Đoan ngọ" },
    {  7, 15, "Lễ Vu Lan" },
    {  8, 15, "Tết Trung thu" },
    { 12, 23, "Tết Táo Quân" },
    { 12,  0, "Giao thừa" },
};

enum { LUNAR_FIRST_YEAR = 2000, LUNAR_LAST_YEAR = 2050 };
typedef struct {
    guint8 month;
    guint8 day;
    guint8 leap;
    guint8 holiday; /* 0 if none; otherwise a one-based index into lunar_holidays. */
} LunarDate;

/* Each solar year is published once and then stays immutable. */
static LunarDate lunar_dates[LUNAR_LAST_YEAR - LUNAR_FIRST_YEAR + 1][366];
static gsize lunar_ready[G_N_ELEMENTS(lunar_dates)];

static int julian_day(int year, int month, int day)
{
    int a = (14 - month) / 12;
    int y = year + 4800 - a;
    int m = month + 12 * a - 3;
    return day + (153 * m + 2) / 5 + 365 * y + y / 4 - y / 100 + y / 400 - 32045;
}

static double sin_deg(double degrees)
{
    return sin(degrees * G_PI / 180.0);
}

static double cos_deg(double degrees)
{
    return cos(degrees * G_PI / 180.0);
}

/* Espenak/Meeus Delta T approximation, in seconds. Calendar boundaries
 * need UT, while the ephemerides use terrestrial time (TT). */
static double delta_t(double jd)
{
    double t = (jd - 2451545.0) / 365.2425;
    if (t < 5.0)
        return 63.86 + t * (0.3345 + t * (-0.060374 +
               t * (0.0017275 + t * (0.000651814 + t * 0.00002373599))));
    if (t < 50.0)
        return 62.92 + t * (0.32217 + t * 0.005589);
    double u = (t + 180.0) / 100.0;
    return -20.0 + 32.0 * u * u - 0.5628 * (150.0 - t);
}

static const double new_moon_epoch = 2451550.09765;
static const double synodic_month = 29.530588853;
static const double utc_offset = 7.0 / 24.0;

/* Meeus, Astronomical Algorithms (2nd ed.), ch. 49: true conjunction
 * from lunation number relative to January 2000, including planetary terms. */
static int new_moon_day(int lunation)
{
    double k = lunation;
    double t = k / 1236.85;
    double jde = new_moon_epoch + synodic_month * k +
                 t * t * (0.0001337 + t * (-0.000000150 + t * 0.00000000073));
    double e = 1.0 - t * (0.002516 + 0.0000074 * t);
    double m = 2.5534 + 29.10535670 * k - t * t * (0.0000014 + 0.00000011 * t);
    double p = 201.5643 + 385.81693528 * k +
               t * t * (0.0107582 + t * (0.00001238 - t * 0.000000058));
    double f = 160.7108 + 390.67050284 * k -
               t * t * (0.0016118 + t * (0.00000227 - t * 0.000000011));
    double node = 124.7746 - 1.56375588 * k + t * t * (0.0020672 + 0.00000215 * t);
    jde += -0.40720 * sin_deg(p) + 0.17241 * e * sin_deg(m)
           + 0.01608 * sin_deg(2*p) + 0.01039 * sin_deg(2*f)
           + 0.00739 * e * sin_deg(p-m) - 0.00514 * e * sin_deg(p+m)
           + 0.00208 * e * e * sin_deg(2*m) - 0.00111 * sin_deg(p-2*f)
           - 0.00057 * sin_deg(p+2*f) + 0.00056 * e * sin_deg(2*p+m)
           - 0.00042 * sin_deg(3*p) + 0.00042 * e * sin_deg(m+2*f)
           + 0.00038 * e * sin_deg(m-2*f) - 0.00024 * e * sin_deg(2*p-m)
           - 0.00017 * sin_deg(node) - 0.00007 * sin_deg(p+2*m)
           + 0.00004 * sin_deg(2*p-2*f) + 0.00004 * sin_deg(3*m)
           + 0.00003 * sin_deg(p+m-2*f) + 0.00003 * sin_deg(2*p+2*f)
           - 0.00003 * sin_deg(p+m+2*f) + 0.00003 * sin_deg(p-m+2*f)
           - 0.00002 * sin_deg(p-m-2*f) - 0.00002 * sin_deg(3*p+m)
           + 0.00002 * sin_deg(4*p);
    static const double planetary[][3] = { /* amplitude, phase, rate */
        { 0.000165, 251.88, 0.016321 }, { 0.000164, 251.83, 26.651886 },
        { 0.000126, 349.42, 36.412478 }, { 0.000110, 84.66, 18.206239 },
        { 0.000062, 141.74, 53.303771 }, { 0.000060, 207.14, 2.453732 },
        { 0.000056, 154.84, 7.306860 }, { 0.000047, 34.52, 27.261239 },
        { 0.000042, 207.19, 0.121824 }, { 0.000040, 291.34, 1.844379 },
        { 0.000037, 161.72, 24.198154 }, { 0.000035, 239.56, 25.513099 },
        { 0.000023, 331.55, 3.592518 },
    };
    jde += 0.000325 * sin_deg(299.77 + 0.107408 * k - 0.009173 * t * t);
    for (guint i = 0; i < G_N_ELEMENTS(planetary); i++)
        jde += planetary[i][0] * sin_deg(planetary[i][1] + planetary[i][2] * k);
    return (int)floor(jde - delta_t(jde) / 86400.0 + 0.5 + utc_offset);
}

static double series(const double terms[][3], guint len, double t)
{
    double value = 0.0;
    for (guint i = 0; i < len; i++)
        value += terms[i][0] * cos(terms[i][1] + terms[i][2] * t);
    return value;
}

/* Apparent solar longitude at the start of a Vietnamese civil day.
 * Truncated VSOP87 Earth longitude (Meeus ch. 25), with aberration,
 * FK5 offset and nutation. Every 30 degrees is a principal solar term. */
static int solar_sector(int day)
{
    static const double l0[][3] = {
        { 175347046, 0, 0 }, { 3341656, 4.6692568, 6283.0758500 },
        { 34894, 4.62610, 12566.15170 }, { 3497, 2.7441, 5753.3849 },
        { 3418, 2.8289, 3.5231 }, { 3136, 3.6277, 77713.7715 },
        { 2676, 4.4181, 7860.4194 }, { 2343, 6.1352, 3930.2097 },
        { 1324, 0.7425, 11506.7698 }, { 1273, 2.0371, 529.6910 },
        { 1199, 1.1096, 1577.3435 }, { 990, 5.233, 5884.927 },
        { 902, 2.045, 26.298 }, { 857, 3.508, 398.149 },
        { 780, 1.179, 5223.694 }, { 753, 2.533, 5507.553 },
        { 505, 4.583, 18849.228 }, { 492, 4.205, 775.523 },
        { 357, 2.920, 0.067 }, { 317, 5.849, 11790.629 },
        { 284, 1.899, 796.298 }, { 271, 0.315, 10977.079 },
        { 243, 0.345, 5486.778 }, { 206, 4.806, 2544.314 },
        { 205, 1.869, 5573.143 }, { 202, 2.458, 6069.777 },
        { 156, 0.833, 213.299 }, { 132, 3.411, 2942.463 },
        { 126, 1.083, 20.775 }, { 115, 0.645, 0.980 },
        { 103, 0.636, 4694.003 }, { 102, 0.976, 15720.839 },
        { 102, 4.267, 7.114 }, { 99, 6.21, 2146.17 },
    };
    static const double l1[][3] = {
        { 628331966747.0, 0, 0 }, { 206059, 2.678235, 6283.075850 },
        { 4303, 2.6351, 12566.1517 }, { 425, 1.590, 3.523 },
        { 119, 5.796, 26.298 }, { 109, 2.966, 1577.344 },
        { 93, 2.59, 18849.23 }, { 72, 1.14, 529.69 },
        { 68, 1.87, 398.15 }, { 67, 4.41, 5507.55 },
        { 59, 2.89, 5223.69 }, { 56, 2.17, 155.42 },
    };
    static const double l2[][3] = {
        { 52919, 0, 0 }, { 8720, 1.0721, 6283.0758 },
        { 309, 0.867, 12566.152 }, { 27, 0.05, 3.52 },
    };
    double jd = day - 0.5 - utc_offset;
    double t = (jd + delta_t(jd) / 86400.0 - 2451545.0) / 365250.0;
    double earth = (series(l0, G_N_ELEMENTS(l0), t) +
                    t * (series(l1, G_N_ELEMENTS(l1), t) +
                         t * series(l2, G_N_ELEMENTS(l2), t))) / 1e8;
    double century = 10.0 * t;
    double sun = 280.4665 + 36000.7698 * century;
    double moon = 218.3165 + 481267.8813 * century;
    double node = 125.04452 - 1934.136261 * century;
    double nutation = -17.20 * sin_deg(node) - 1.32 * sin_deg(2*sun)
                      - 0.23 * sin_deg(2*moon) + 0.21 * sin_deg(2*node);
    double anomaly = 357.52911 + 35999.05029 * century;
    double radius = 1.00014 - 0.01671 * cos_deg(anomaly) - 0.00014 * cos_deg(2*anomaly);
    double longitude = earth * 180.0 / G_PI + 180.0 +
                       (nutation - 20.4898 / radius - 0.09033) / 3600.0;
    longitude -= 360.0 * floor(longitude / 360.0);
    return (int)(longitude / 30.0);
}

/* Lunar month 11 is the month containing the December solstice (270°).
 * Anchor at Dec 31 and step back if its month starts after the solstice. */
static int solstice_lunation(int year)
{
    int dec31 = julian_day(year, 12, 31);
    int k = (int)floor((dec31 - new_moon_epoch) / synodic_month);
    while (new_moon_day(k + 1) <= dec31)
        k++;
    while (new_moon_day(k) > dec31 || solar_sector(new_moon_day(k)) == 9)
        k--;
    return k;
}

static void add_lunar_span(LunarDate *dates, int jan1, int next_jan1, int first, int end)
{
    int month = 11;
    gboolean leap_pending = end - first == 13;
    int start = new_moon_day(first);
    int start_sector = solar_sector(start);
    for (int k = first; k < end && start < next_jan1; k++) {
        int next = new_moon_day(k + 1);
        int next_sector = solar_sector(next);
        /* In a 13-month span, the first month with no principal term
         * repeats the preceding month number and has no observances. */
        gboolean leap = leap_pending && start_sector == next_sector;
        int date_month = leap ? (month == 1 ? 12 : month - 1) : month;
        for (int day = MAX(start, jan1); day < MIN(next, next_jan1); day++) {
            LunarDate *date = &dates[day - jan1];
            date->month = (guint8)date_month;
            date->day = (guint8)(day - start + 1);
            date->leap = (guint8)leap;
        }
        if (leap) {
            leap_pending = FALSE;
        } else {
            for (guint i = 0; i < G_N_ELEMENTS(lunar_holidays); i++) {
                if (lunar_holidays[i].month != month)
                    continue;
                int day = lunar_holidays[i].day ? start + lunar_holidays[i].day - 1 : next - 1;
                if (day >= jan1 && day < next_jan1)
                    dates[day - jan1].holiday = (guint8)(i + 1);
            }
            month = month % 12 + 1;
        }
        start = next;
        start_sector = next_sector;
    }
}

static const LunarDate *cached_lunar_date(int year, int month, int day)
{
    if (year < LUNAR_FIRST_YEAR || year > LUNAR_LAST_YEAR)
        return NULL;
    guint index = (guint)(year - LUNAR_FIRST_YEAR);
    int jan1 = julian_day(year, 1, 1);
    if (g_once_init_enter(&lunar_ready[index])) {
        int next_jan1 = julian_day(year + 1, 1, 1);
        int winter = solstice_lunation(year);
        add_lunar_span(lunar_dates[index], jan1, next_jan1, solstice_lunation(year - 1), winter);
        add_lunar_span(lunar_dates[index], jan1, next_jan1, winter, solstice_lunation(year + 1));
        g_once_init_leave(&lunar_ready[index], 1);
    }
    return &lunar_dates[index][julian_day(year, month, day) - jan1];
}

static gboolean valid_civil_date(int year, int month, int day)
{
    return year >= 1 && year <= 9999 && month >= 1 && month <= 12 &&
           day >= 1 && day <= 31 && g_date_valid_dmy((GDateDay)day, (GDateMonth)month, (GDateYear)year);
}

static guint match_holiday(guint groups, int year, int month, int day, const char **name)
{
    if (!groups || !valid_civil_date(year, month, day))
        return 0;

    if (groups & ISLAND_HOLIDAY_LUNAR) {
        const LunarDate *date = cached_lunar_date(year, month, day);
        if (date && date->holiday) {
            if (name)
                *name = lunar_holidays[date->holiday - 1].name;
            return ISLAND_HOLIDAY_LUNAR;
        }
    }
    for (guint i = 0; i < G_N_ELEMENTS(fixed_holidays); i++) {
        const FixedHoliday *holiday = &fixed_holidays[i];
        guint enabled = groups & holiday->groups;
        if (enabled && holiday->month == month && holiday->day == day) {
            if (name)
                *name = holiday->name;
            return (enabled & ISLAND_HOLIDAY_VN) ? ISLAND_HOLIDAY_VN : ISLAND_HOLIDAY_WORLD;
        }
    }
    return 0;
}

const char *island_holiday_name(guint groups, int year, int month, int day)
{
    const char *name = NULL;
    match_holiday(groups, year, month, day, &name);
    return name;
}

guint island_holiday_group(guint groups, int year, int month, int day)
{
    return match_holiday(groups, year, month, day, NULL);
}

gboolean island_lunar_date(int year, int month, int day,
                           int *lunar_month, int *lunar_day, gboolean *leap)
{
    if (!valid_civil_date(year, month, day))
        return FALSE;
    const LunarDate *date = cached_lunar_date(year, month, day);
    if (!date || !date->month)
        return FALSE;
    if (lunar_month)
        *lunar_month = date->month;
    if (lunar_day)
        *lunar_day = date->day;
    if (leap)
        *leap = date->leap;
    return TRUE;
}
