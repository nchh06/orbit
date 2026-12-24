#include "island_history.h"
#include <string.h>

struct IslandCapture {
    IslandHistory *owner;
    GCancellable *cancel;
    guint timeout;
    void (*done)(gpointer, gboolean);
    gpointer data;
    char text[ISLAND_HISTORY_BYTES + 1];
};

static void finish_capture(IslandCapture *read, gsize size)
{
    g_clear_handle_id(&read->timeout, g_source_remove);
    if (read->owner) {
        IslandHistory *history = read->owner;
        history->pending = NULL;
        gboolean ok = size && size <= ISLAND_HISTORY_BYTES &&
                      g_utf8_validate(read->text, size, NULL);
        if (ok) {
            guint i = 0;
            while (i + 1 < ISLAND_HISTORY_SIZE && history->items[i] &&
                   strcmp(history->items[i], read->text) != 0)
                i++;
            g_free(history->items[i]);
            memmove(history->items + 1, history->items, i * sizeof(char *));
            history->items[0] = g_strndup(read->text, size);
        }
        read->done(read->data, ok);
    }
    g_object_unref(read->cancel);
    g_free(read);
}

static void text_ready(GObject *source, GAsyncResult *result, gpointer data)
{
    gsize size = 0;
    gboolean ok = g_input_stream_read_all_finish(G_INPUT_STREAM(source), result, &size, NULL);
    finish_capture(data, ok ? size : 0);
}

static void stream_ready(GObject *source, GAsyncResult *result, gpointer data)
{
    IslandCapture *read = data;
    g_autoptr(GInputStream) stream = gdk_clipboard_read_finish(GDK_CLIPBOARD(source), result, NULL, NULL);
    if (!stream || !read->owner) {
        finish_capture(read, 0);
        return;
    }
    g_input_stream_read_all_async(stream, read->text, sizeof read->text, G_PRIORITY_DEFAULT,
                                  read->cancel, text_ready, read);
}

static gboolean expire(gpointer data)
{
    IslandCapture *read = data;
    read->timeout = 0;
    g_cancellable_cancel(read->cancel);
    return G_SOURCE_REMOVE;
}

void island_history_capture(IslandHistory *history, GdkClipboard *clipboard,
                            void (*done)(gpointer, gboolean), gpointer data)
{
    static const char *types[] = {"text/plain;charset=utf-8", "text/plain", NULL};
    if (history->pending)
        return;
    IslandCapture *read = g_new0(IslandCapture, 1);
    read->owner = history;
    read->done = done;
    read->data = data;
    read->cancel = g_cancellable_new();
    history->pending = read;
    read->timeout = g_timeout_add_seconds(3, expire, read);
    gdk_clipboard_read_async(clipboard, types, G_PRIORITY_DEFAULT, read->cancel, stream_ready, read);
}

void island_history_cancel(IslandHistory *history)
{
    IslandCapture *read = history->pending;
    if (!read)
        return;
    history->pending = NULL;
    read->owner = NULL;
    g_clear_handle_id(&read->timeout, g_source_remove);
    g_cancellable_cancel(read->cancel);
}

void island_history_clear(IslandHistory *history)
{
    island_history_cancel(history);
    for (guint i = 0; i < ISLAND_HISTORY_SIZE; i++)
        g_clear_pointer(&history->items[i], g_free);
}
