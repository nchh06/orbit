#ifndef ISLAND_HISTORY_H
#define ISLAND_HISTORY_H

#include <gdk/gdk.h>

enum { ISLAND_HISTORY_SIZE = 3, ISLAND_HISTORY_BYTES = 4096 };
typedef struct IslandCapture IslandCapture;
typedef struct {
    char *items[ISLAND_HISTORY_SIZE];
    IslandCapture *pending;
} IslandHistory;

/* A single explicit read. Cancel before disposing the owner or hiding the page. */
void island_history_capture(IslandHistory *history, GdkClipboard *clipboard,
                            void (*done)(gpointer, gboolean), gpointer data);
void island_history_cancel(IslandHistory *history);
void island_history_clear(IslandHistory *history);

#endif
