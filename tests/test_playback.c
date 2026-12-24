#include "island_playback.h"

static IslandMediaSnapshot player(const char *id, gboolean playing, guint64 revision)
{
    return (IslandMediaSnapshot){
        .has_player = TRUE, .playing = playing, .player_id = id, .track_revision = revision,
    };
}

static void expect(IslandPlayback *s, IslandMediaSnapshot m, gint64 now, gboolean direct,
    IslandPlaybackEvent event, gboolean has_player, gboolean playing, gboolean holding)
{
    g_assert_cmpint(island_playback_update(s, m, now, direct), ==, event);
    g_assert_cmpint(s->has_player, ==, has_player);
    g_assert_cmpint(s->playing, ==, playing);
    g_assert_cmpint(s->holding, ==, holding);
}

static void test_baseline_and_pause_boundary(void)
{
    IslandPlayback s = {0};
    IslandMediaSnapshot playing = player("one", TRUE, 1);
    IslandMediaSnapshot paused = player("one", FALSE, 1);

    expect(&s, playing, 0, TRUE, PLAYBACK_NONE, TRUE, TRUE, FALSE);
    expect(&s, paused, 10, FALSE, PLAYBACK_NONE, TRUE, TRUE, TRUE);
    expect(&s, paused, 600009, FALSE, PLAYBACK_NONE, TRUE, TRUE, TRUE);
    expect(&s, paused, 600010, FALSE, PLAYBACK_PAUSE, TRUE, FALSE, FALSE);
    expect(&s, paused, 600011, FALSE, PLAYBACK_NONE, TRUE, FALSE, FALSE);
    expect(&s, playing, 600012, FALSE, PLAYBACK_PLAY, TRUE, TRUE, FALSE);
    island_playback_clear(&s);
}

static void test_missing_boundary(void)
{
    IslandPlayback s = {0};
    IslandMediaSnapshot playing = player("one", TRUE, 1);
    IslandMediaSnapshot missing = {0};

    expect(&s, missing, 0, FALSE, PLAYBACK_NONE, FALSE, FALSE, FALSE);
    expect(&s, playing, 1, FALSE, PLAYBACK_PLAY, TRUE, TRUE, FALSE);
    expect(&s, missing, 2, TRUE, PLAYBACK_NONE, TRUE, TRUE, TRUE);
    expect(&s, missing, 2000001, FALSE, PLAYBACK_NONE, TRUE, TRUE, TRUE);
    expect(&s, missing, 2000002, FALSE, PLAYBACK_STOP, FALSE, FALSE, FALSE);
    expect(&s, missing, 2000003, FALSE, PLAYBACK_NONE, FALSE, FALSE, FALSE);
    island_playback_clear(&s);
}

static void test_recovery_and_track_changes(void)
{
    IslandPlayback s = {0};
    IslandMediaSnapshot old = player("one", TRUE, 1);
    IslandMediaSnapshot paused = player("one", FALSE, 2);
    IslandMediaSnapshot missing = {0};
    char *new_id = g_strdup("two");
    IslandMediaSnapshot next = player(new_id, TRUE, 3);

    expect(&s, old, 0, FALSE, PLAYBACK_NONE, TRUE, TRUE, FALSE);
    expect(&s, paused, 1, FALSE, PLAYBACK_NONE, TRUE, TRUE, TRUE);
    old.track_revision = 2;
    expect(&s, old, 600000, TRUE, PLAYBACK_NONE, TRUE, TRUE, FALSE);
    expect(&s, old, 600001, TRUE, PLAYBACK_NONE, TRUE, TRUE, FALSE);
    expect(&s, missing, 600002, FALSE, PLAYBACK_NONE, TRUE, TRUE, TRUE);
    expect(&s, next, 2600001, TRUE, PLAYBACK_NONE, TRUE, TRUE, FALSE);
    g_free(new_id);
    next.player_id = "two";
    expect(&s, next, 2600002, TRUE, PLAYBACK_NONE, TRUE, TRUE, FALSE);
    for (gint64 i = 0; i < 100; i++) {
        next.track_revision++;
        expect(&s, next, 2600003 + i, FALSE, PLAYBACK_NONE, TRUE, TRUE, FALSE);
    }
    expect(&s, next, 2600103, TRUE, PLAYBACK_NONE, TRUE, TRUE, FALSE);
    next.track_revision++;
    expect(&s, next, 2600104, TRUE, PLAYBACK_TRACK, TRUE, TRUE, FALSE);
    next.track_revision++;
    expect(&s, next, 2600105, TRUE, PLAYBACK_TRACK, TRUE, TRUE, FALSE);
    island_playback_clear(&s);
}

static void test_flaps_share_deadline(void)
{
    IslandPlayback s = {0};
    IslandMediaSnapshot playing = player("one", TRUE, 1);
    IslandMediaSnapshot paused = player("one", FALSE, 1);
    IslandMediaSnapshot missing = {0};

    expect(&s, playing, 0, FALSE, PLAYBACK_NONE, TRUE, TRUE, FALSE);
    for (gint64 now = 1; now <= 600000; now++)
        expect(&s, now % 2 ? missing : paused, now, FALSE, PLAYBACK_NONE, TRUE, TRUE, TRUE);
    expect(&s, paused, 600001, FALSE, PLAYBACK_PAUSE, TRUE, FALSE, FALSE);

    expect(&s, playing, 700000, FALSE, PLAYBACK_PLAY, TRUE, TRUE, FALSE);
    for (gint64 now = 700001; now < 1300001; now++)
        expect(&s, now % 2 ? paused : missing, now, FALSE, PLAYBACK_NONE, TRUE, TRUE, TRUE);
    expect(&s, missing, 1300001, FALSE, PLAYBACK_NONE, TRUE, TRUE, TRUE);
    expect(&s, missing, 2700000, FALSE, PLAYBACK_NONE, TRUE, TRUE, TRUE);
    expect(&s, missing, 2700001, FALSE, PLAYBACK_STOP, FALSE, FALSE, FALSE);
    island_playback_clear(&s);
}

static void test_direct_and_optional_strings(void)
{
    IslandPlayback s = {0};
    IslandMediaSnapshot paused = player(NULL, FALSE, 1);
    IslandMediaSnapshot playing = player(NULL, TRUE, 1);

    expect(&s, paused, 0, TRUE, PLAYBACK_NONE, TRUE, FALSE, FALSE);
    expect(&s, paused, 1, TRUE, PLAYBACK_NONE, TRUE, FALSE, FALSE);
    expect(&s, playing, 2, TRUE, PLAYBACK_PLAY, TRUE, TRUE, FALSE);
    expect(&s, playing, 3, TRUE, PLAYBACK_NONE, TRUE, TRUE, FALSE);
    expect(&s, paused, 4, TRUE, PLAYBACK_PAUSE, TRUE, FALSE, FALSE);
    expect(&s, playing, 5, TRUE, PLAYBACK_PLAY, TRUE, TRUE, FALSE);
    expect(&s, paused, 6, TRUE, PLAYBACK_PAUSE, TRUE, FALSE, FALSE);
    paused.track_revision++;
    expect(&s, paused, 7, TRUE, PLAYBACK_TRACK, TRUE, FALSE, FALSE);
    playing.track_revision = paused.track_revision;
    expect(&s, playing, 8, TRUE, PLAYBACK_PLAY, TRUE, TRUE, FALSE);
    expect(&s, paused, 9, FALSE, PLAYBACK_NONE, TRUE, TRUE, TRUE);
    expect(&s, paused, 10, TRUE, PLAYBACK_NONE, TRUE, TRUE, TRUE);
    expect(&s, paused, 600009, FALSE, PLAYBACK_PAUSE, TRUE, FALSE, FALSE);
    island_playback_clear(&s);
    island_playback_clear(&s);
    expect(&s, playing, 600010, FALSE, PLAYBACK_NONE, TRUE, TRUE, FALSE);
    island_playback_clear(&s);
}

static void test_dedupe(void)
{
    IslandPlayback s = {0};
    IslandMediaSnapshot missing = {0};
    IslandMediaSnapshot playing = player("one", TRUE, 1);
    IslandMediaSnapshot paused = player("one", FALSE, 1);

    expect(&s, missing, 0, FALSE, PLAYBACK_NONE, FALSE, FALSE, FALSE);
    expect(&s, playing, 1, FALSE, PLAYBACK_PLAY, TRUE, TRUE, FALSE);
    expect(&s, paused, 2, FALSE, PLAYBACK_NONE, TRUE, TRUE, TRUE);
    expect(&s, paused, 600002, FALSE, PLAYBACK_PAUSE, TRUE, FALSE, FALSE);
    expect(&s, playing, 600003, FALSE, PLAYBACK_PLAY, TRUE, TRUE, FALSE);
    expect(&s, missing, 600004, FALSE, PLAYBACK_NONE, TRUE, TRUE, TRUE);
    expect(&s, missing, 2600004, FALSE, PLAYBACK_STOP, FALSE, FALSE, FALSE);
    playing.track_revision++;
    expect(&s, playing, 2600005, FALSE, PLAYBACK_NONE, TRUE, TRUE, FALSE);
    expect(&s, missing, 2600006, FALSE, PLAYBACK_NONE, TRUE, TRUE, TRUE);
    expect(&s, missing, 4600006, FALSE, PLAYBACK_NONE, FALSE, FALSE, FALSE);
    expect(&s, playing, 4600007, FALSE, PLAYBACK_PLAY, TRUE, TRUE, FALSE);
    expect(&s, missing, 4600008, FALSE, PLAYBACK_NONE, TRUE, TRUE, TRUE);
    expect(&s, missing, 6600008, FALSE, PLAYBACK_STOP, FALSE, FALSE, FALSE);
    expect(&s, playing, 7600007, FALSE, PLAYBACK_PLAY, TRUE, TRUE, FALSE);

    expect(&s, missing, 7600008, FALSE, PLAYBACK_NONE, TRUE, TRUE, TRUE);
    expect(&s, missing, 9600008, FALSE, PLAYBACK_STOP, FALSE, FALSE, FALSE);
    expect(&s, playing, 9600009, TRUE, PLAYBACK_PLAY, TRUE, TRUE, FALSE);
    island_playback_clear(&s);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/playback/baseline-and-pause-boundary", test_baseline_and_pause_boundary);
    g_test_add_func("/playback/missing-boundary", test_missing_boundary);
    g_test_add_func("/playback/recovery-and-track-changes", test_recovery_and_track_changes);
    g_test_add_func("/playback/flaps-share-deadline", test_flaps_share_deadline);
    g_test_add_func("/playback/direct-and-optional-strings", test_direct_and_optional_strings);
    g_test_add_func("/playback/dedupe", test_dedupe);
    return g_test_run();
}
