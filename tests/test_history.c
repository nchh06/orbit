#include "island_history.h"
#include <gtk/gtk.h>

static void captured(gpointer data, gboolean ok)
{
    *(int *)data = ok;
}

static void capture(IslandHistory *history, GdkClipboard *clipboard, const char *text, int expected)
{
    int status = -1;
    gdk_clipboard_set_text(clipboard, text);
    island_history_capture(history, clipboard, captured, &status);
    while (history->pending)
        g_main_context_iteration(NULL, TRUE);
    g_assert_cmpint(status, ==, expected);
}

int main(void)
{
    /* Never set a user's clipboard when invoked outside a private test session. */
    if (g_strcmp0(g_getenv("ISLAND_TEST_DISPLAY"), g_getenv("WAYLAND_DISPLAY")) ||
        g_strcmp0(g_getenv("WAYLAND_DISPLAY"), "orbit-test") ||
        g_strcmp0(g_getenv("GDK_BACKEND"), "wayland") || g_getenv("WAYLAND_SOCKET"))
        return 77;
    gtk_init();
    IslandHistory history = {0};
    GdkClipboard *clipboard = gdk_display_get_clipboard(gdk_display_get_default());
    capture(&history, clipboard, "A", TRUE);
    capture(&history, clipboard, "B", TRUE);
    capture(&history, clipboard, "Tiếng Việt", TRUE);
    capture(&history, clipboard, "B", TRUE);
    g_assert_cmpstr(history.items[1], ==, "Tiếng Việt");
    capture(&history, clipboard, "D", TRUE);
    g_assert_cmpstr(history.items[2], ==, "Tiếng Việt");
    g_autofree char *long_text = g_strnfill(ISLAND_HISTORY_BYTES + 1, 'x');
    capture(&history, clipboard, long_text, FALSE);
    g_assert_cmpstr(history.items[0], ==, "D");
    int status = -1;
    island_history_capture(&history, clipboard, captured, &status);
    island_history_clear(&history);
    while (g_main_context_iteration(NULL, FALSE))
        continue;
    g_assert_cmpint(status, ==, -1);
    for (guint i = 0; i < ISLAND_HISTORY_SIZE; i++)
        g_assert_null(history.items[i]);
    g_print("PASS explicit clipboard history: UTF-8, bounds, eviction, deduplication, cancellation, clear\n");
}
