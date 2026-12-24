#define _GNU_SOURCE
#include "island_privacy.h"

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wpedantic"
#include <pipewire/link.h>
#include <pipewire/node.h>
#pragma GCC diagnostic pop

/* Drive the same metadata handlers as the registry, without creating a
 * PipeWire context or talking to any server. */
IslandPrivacy *island_privacy_metadata_new(void (*changed)(guint, gpointer), gpointer data);
void island_privacy_metadata_node(IslandPrivacy *privacy, const struct pw_node_info *info);
void island_privacy_metadata_link(IslandPrivacy *privacy, const struct pw_link_info *info);
void island_privacy_metadata_remove(IslandPrivacy *privacy, guint id);
void island_privacy_metadata_publish(IslandPrivacy *privacy);

typedef struct {
    guint count, mask;
} Changes;

static void changed(guint mask, gpointer data)
{
    Changes *changes = data;
    changes->count++;
    changes->mask = mask;
}

static void expect(IslandPrivacy *privacy, const Changes *changes, guint count, guint mask)
{
    island_privacy_metadata_publish(privacy);
    g_assert_cmpuint(changes->count, ==, count);
    g_assert_cmpuint(changes->mask, ==, mask);
    g_assert_cmpuint(island_privacy_active(privacy), ==, mask);
}

static void node(IslandPrivacy *privacy, guint id, enum pw_node_state state,
                 const char *media_class, const char *key, const char *value)
{
    const struct spa_dict_item items[] = {
        { "media.class", media_class },
        { key, value },
    };
    struct spa_dict props = { .n_items = key ? 2 : 1, .items = items };
    const struct pw_node_info info = {
        .id = id,
        .change_mask = PW_NODE_CHANGE_MASK_PROPS | PW_NODE_CHANGE_MASK_STATE,
        .state = state,
        .props = &props,
    };
    island_privacy_metadata_node(privacy, &info);
}

static void link_state(IslandPrivacy *privacy, guint id, guint output, guint input, enum pw_link_state state) { const struct pw_link_info info = {
    .id = id, .output_node_id = output, .input_node_id = input,
    .change_mask = PW_LINK_CHANGE_MASK_STATE, .state = state,
};
island_privacy_metadata_link(privacy, &info); }

static void test_baseline(void)
{
    Changes changes = {0};
    IslandPrivacy *privacy = island_privacy_metadata_new(changed, &changes);
    g_assert_cmpuint(island_privacy_active(privacy), ==, 0);
    g_assert_cmpuint(changes.count, ==, 0);
    expect(privacy, &changes, 1, 0);
    expect(privacy, &changes, 1, 0);
    island_privacy_free(privacy);
}

static void test_running_capture(void)
{
    Changes changes = {0};
    IslandPrivacy *privacy = island_privacy_metadata_new(changed, &changes);
    node(privacy, 12, PW_NODE_STATE_RUNNING, "Audio/Source", NULL, NULL);
    node(privacy, 13, PW_NODE_STATE_RUNNING, "Stream/Input/Audio", NULL, NULL);
    link_state(privacy, 14, 12, 13, PW_LINK_STATE_ACTIVE);
    g_assert_cmpuint(changes.count, ==, 0);
    expect(privacy, &changes, 1, ISLAND_PRIVACY_MIC);
    node(privacy, 15, PW_NODE_STATE_RUNNING, "Stream/Input/Audio", NULL, NULL);
    link_state(privacy, 16, 12, 15, PW_LINK_STATE_ACTIVE);
    island_privacy_metadata_remove(privacy, 14);
    expect(privacy, &changes, 1, ISLAND_PRIVACY_MIC);

    node(privacy, 22, PW_NODE_STATE_RUNNING, "Video/Source", "device.api", "libcamera");
    node(privacy, 23, PW_NODE_STATE_RUNNING, "Stream/Input/Video", NULL, NULL);
    link_state(privacy, 24, 22, 23, PW_LINK_STATE_PAUSED);
    expect(privacy, &changes, 1, ISLAND_PRIVACY_MIC);
    link_state(privacy, 24, 22, 23, PW_LINK_STATE_ACTIVE);
    node(privacy, 32, PW_NODE_STATE_RUNNING, "Video/Source", "node.name", "xdpw-stream-0");
    node(privacy, 33, PW_NODE_STATE_RUNNING, "Stream/Input/Video", NULL, NULL);
    link_state(privacy, 34, 32, 33, PW_LINK_STATE_ACTIVE);
    expect(privacy, &changes, 2, ISLAND_PRIVACY_MIC | ISLAND_PRIVACY_CAMERA | ISLAND_PRIVACY_SCREEN);

    struct pw_node_info state = {
        .id = 15, .change_mask = PW_NODE_CHANGE_MASK_STATE, .state = PW_NODE_STATE_IDLE,
    };
    island_privacy_metadata_node(privacy, &state);
    island_privacy_metadata_remove(privacy, 22);
    expect(privacy, &changes, 3, ISLAND_PRIVACY_SCREEN);
    state.state = PW_NODE_STATE_RUNNING;
    island_privacy_metadata_node(privacy, &state);
    expect(privacy, &changes, 4, ISLAND_PRIVACY_MIC | ISLAND_PRIVACY_SCREEN);
    island_privacy_metadata_remove(privacy, 16);
    island_privacy_metadata_remove(privacy, 34);
    expect(privacy, &changes, 5, 0);
    island_privacy_free(privacy);
}

static void test_ignored_metadata(void)
{
    Changes changes = {0};
    IslandPrivacy *privacy = island_privacy_metadata_new(changed, &changes);
    node(privacy, 12, PW_NODE_STATE_RUNNING, "Audio/Source", NULL, NULL);
    node(privacy, 13, PW_NODE_STATE_RUNNING, "Stream/Input/Audio", "node.link-group", "loopback-1");
    node(privacy, 14, PW_NODE_STATE_RUNNING, "Stream/Input/Audio", "node.passive", "true");
    node(privacy, 15, PW_NODE_STATE_RUNNING, "Stream/Input/Audio", "stream.capture.sink", "1");
    node(privacy, 16, PW_NODE_STATE_RUNNING, "Audio/Sink", NULL, NULL);
    node(privacy, 17, PW_NODE_STATE_RUNNING, "Stream/Input/Audio", NULL, NULL);
    link_state(privacy, 51, 12, 13, PW_LINK_STATE_ACTIVE);
    link_state(privacy, 52, 12, 14, PW_LINK_STATE_ACTIVE);
    link_state(privacy, 53, 12, 15, PW_LINK_STATE_ACTIVE);
    link_state(privacy, 54, 16, 17, PW_LINK_STATE_ACTIVE);
    node(privacy, 22, PW_NODE_STATE_RUNNING, "Stream/Output/Video", "media.name", "Video playback");
    node(privacy, 23, PW_NODE_STATE_RUNNING, "Stream/Input/Video", NULL, NULL);
    link_state(privacy, 55, 22, 23, PW_LINK_STATE_ACTIVE);
    node(privacy, 24, PW_NODE_STATE_IDLE, "Video/Source", "device.api", "v4l2");
    link_state(privacy, 56, 24, 23, PW_LINK_STATE_ACTIVE);
    expect(privacy, &changes, 1, 0);

    node(privacy, 22, PW_NODE_STATE_RUNNING, "Stream/Output/Video", "media.name", "KWin-ScreenCast-12");
    expect(privacy, &changes, 2, ISLAND_PRIVACY_SCREEN);
    island_privacy_metadata_remove(privacy, 55);
    node(privacy, 13, PW_NODE_STATE_RUNNING, "Stream/Input/Audio", "node.link-group", "");
    expect(privacy, &changes, 3, ISLAND_PRIVACY_MIC);
    island_privacy_free(privacy);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/privacy/zero-baseline-once", test_baseline);
    g_test_add_func("/privacy/running-capture-aggregation", test_running_capture);
    g_test_add_func("/privacy/ignored-metadata", test_ignored_metadata);
    return g_test_run();
}
