#include "island_inbox.h"

#include <string.h>

typedef struct {
    guint id;
    const char *app, *title, *body, *desktop, *icon;
    const char *const *actions;
} Notice;

static void add_string(GVariantBuilder *dict, const char *key, const char *value)
{
    if (value)
        g_variant_builder_add(dict, "{sv}", key, g_variant_new_string(value));
}

static void snapshot(IslandInbox *inbox, const Notice *notices, gsize count)
{
    GVariantBuilder list;
    g_variant_builder_init(&list, G_VARIANT_TYPE("aa{sv}"));
    for (gsize i = 0; i < count; i++) {
        const Notice *notice = &notices[i];
        GVariantBuilder dict;
        g_variant_builder_init(&dict, G_VARIANT_TYPE_VARDICT);
        g_variant_builder_add(&dict, "{sv}", "id", g_variant_new_uint32(notice->id));
        add_string(&dict, "app_name", notice->app);
        add_string(&dict, "summary", notice->title);
        add_string(&dict, "body", notice->body);
        add_string(&dict, "desktop_entry", notice->desktop);
        add_string(&dict, "icon", notice->icon);
        if (notice->actions)
            g_variant_builder_add(&dict, "{sv}", "actions", g_variant_new_strv(notice->actions, -1));
        g_variant_builder_add_value(&list, g_variant_builder_end(&dict));
    }
    g_autoptr(GVariant) value = g_variant_ref_sink(g_variant_builder_end(&list));
    island_inbox_update(inbox, value);
}

#define SNAPSHOT(inbox, ...)                                                                            \
    snapshot(inbox, (Notice[]){__VA_ARGS__}, G_N_ELEMENTS(((Notice[]){__VA_ARGS__})))

static const IslandMessage *expect_head(IslandInbox *inbox, guint id)
{
    const IslandMessage *message = island_inbox_peek(inbox);
    g_assert_nonnull(message);
    g_assert_cmpuint(message->id, ==, id);
    return message;
}

static void test_lifecycle(void)
{
    IslandInbox *inbox = island_inbox_new(NULL, NULL, FALSE);
    SNAPSHOT(inbox, {.id = 1, .title = "already active"});
    g_assert_null(island_inbox_peek(inbox));

    SNAPSHOT(inbox, {.id = 1, .title = "not replayed"}, {.id = 3, .title = "first"},
             {.id = 2, .title = "second"});
    g_assert_cmpstr(expect_head(inbox, 3)->title, ==, "first");

    /* Reversed input order and replacements don't move already queued items. */
    SNAPSHOT(inbox, {.id = 2, .title = "second updated"}, {.id = 3, .title = "first updated"});
    g_assert_cmpstr(expect_head(inbox, 3)->title, ==, "first updated");
    island_inbox_pop(inbox);
    g_assert_cmpstr(expect_head(inbox, 2)->title, ==, "second updated");

    SNAPSHOT(inbox, {.id = 3, .title = "popped"}, {.id = 4, .title = "new"});
    expect_head(inbox, 4); /* 2 was closed, 3 was popped. */
    island_inbox_clear(inbox);
    SNAPSHOT(inbox, {.id = 3}, {.id = 4, .title = "cleared"});
    g_assert_null(island_inbox_peek(inbox));

    snapshot(inbox, NULL, 0);
    SNAPSHOT(inbox, {.id = 3, .title = "ID reused"});
    g_assert_cmpstr(expect_head(inbox, 3)->title, ==, "ID reused");
    island_inbox_free(inbox);
}

static void test_remove(void)
{
    IslandInbox *inbox = island_inbox_new(NULL, NULL, FALSE);
    snapshot(inbox, NULL, 0);
    Notice notices[] = {{.id = 5}, {.id = 1}, {.id = 8}};
    snapshot(inbox, notices, 3);
    g_assert_cmpuint(island_inbox_at(inbox, 1)->id, ==, 1);
    island_inbox_remove(inbox, 1);
    island_inbox_remove(inbox, 1);
    snapshot(inbox, notices, 3);
    expect_head(inbox, 5);
    g_assert_cmpuint(island_inbox_at(inbox, 1)->id, ==, 8);
    g_assert_null(island_inbox_at(inbox, 2));
    island_inbox_free(inbox);
}

static void test_capacity(void)
{
    IslandInbox *inbox = island_inbox_new(NULL, NULL, FALSE);
    snapshot(inbox, NULL, 0);
    Notice notices[10] = {0};
    for (guint i = 0; i < G_N_ELEMENTS(notices); i++)
        notices[i].id = i + 1;
    snapshot(inbox, notices, G_N_ELEMENTS(notices));
    for (guint id = 3; id <= 10; id++) {
        expect_head(inbox, id);
        island_inbox_pop(inbox);
    }
    snapshot(inbox, notices, G_N_ELEMENTS(notices));
    g_assert_null(island_inbox_peek(inbox));

    /* Prune closed items before overflow can evict a still-active message. */
    snapshot(inbox, NULL, 0);
    snapshot(inbox, notices, 8);
    SNAPSHOT(inbox, {.id = 9}, {.id = 1});
    expect_head(inbox, 1);
    island_inbox_pop(inbox);
    expect_head(inbox, 9);
    island_inbox_free(inbox);
}

static void test_native_capacity(void)
{
    IslandInbox *inbox = island_inbox_new_native(NULL, NULL, FALSE);
    snapshot(inbox, NULL, 0);
    Notice notices[65] = {0};
    for (guint i = 0; i < G_N_ELEMENTS(notices); i++)
        notices[i].id = i + 1;
    snapshot(inbox, notices, 64);
    expect_head(inbox, 1);
    g_assert_cmpuint(island_inbox_at(inbox, 63)->id, ==, 64);
    snapshot(inbox, notices, G_N_ELEMENTS(notices));
    for (guint id = 2; id <= 65; id++) {
        expect_head(inbox, id);
        island_inbox_pop(inbox);
    }
    g_assert_null(island_inbox_peek(inbox));
    island_inbox_free(inbox);
}

static void test_filters(void)
{
    IslandInbox *inbox =
        island_inbox_new("  Café, Org.Example, Mail, , ", " private , quiet.desktop", FALSE);
    snapshot(inbox, NULL, 0);
    SNAPSHOT(inbox, {.id = 1, .app = "  CAFÉ  "}, {.id = 2, .desktop = "org.example"},
             {.id = 3, .app = "Mail", .desktop = "QUIET.DESKTOP"},
             {.id = 4, .app = "PRIVATE", .desktop = "Org.Example"},
             {.id = 5, .app = "Mailer", .desktop = "org.example.desktop"});
    g_assert_cmpstr(expect_head(inbox, 1)->app, ==, "CAFÉ");
    island_inbox_pop(inbox);
    g_assert_cmpstr(expect_head(inbox, 2)->desktop, ==, "org.example");
    SNAPSHOT(inbox, {.id = 2, .app = "private", .desktop = "org.example"}, {.id = 3, .app = "Mail"},
             {.id = 5, .app = "Mail"});
    g_assert_null(island_inbox_peek(inbox));
    island_inbox_free(inbox);

    inbox = island_inbox_new(" , ", "private", FALSE);
    snapshot(inbox, NULL, 0);
    SNAPSHOT(inbox, {.id = 1, .app = "PRIVATE"}, {.id = 2, .app = "unlisted"});
    expect_head(inbox, 2);
    island_inbox_free(inbox);
}

static void test_content(void)
{
    const char *const actions[] = {"open", "Open", "default", "Click", NULL};
    const char *const no_default[] = {"open", "default", "default", NULL};
    IslandInbox *inbox = island_inbox_new(NULL, NULL, FALSE);
    snapshot(inbox, NULL, 0);
    g_autofree char *chars = g_strnfill(255, 'x');
    g_autofree char *title = g_strconcat(chars, "é", NULL);
    g_autofree char *body = g_strnfill(2048, 'b');
    SNAPSHOT(inbox,
             {.id = 1,
              .app = " \t  Café\r\n  Shop  ",
              .title = title,
              .body = body,
              .desktop = "org.example",
              .icon = "mail-unread-symbolic",
              .actions = actions},
             {.id = 2,
              .title = "  First\xE2\x80\xA8"
                       "Second \t ",
              .icon = "/tmp/icon.png",
              .actions = no_default},
             {.id = 3, .icon = "file:///tmp/icon.png"}, {.id = 4, .icon = "relative/icon.png"});

    const IslandMessage *message = expect_head(inbox, 1);
    g_assert_cmpstr(message->app, ==, "Café Shop");
    g_assert_cmpstr(message->title, ==, chars);
    g_assert_true(g_utf8_validate(message->title, -1, NULL));
    g_assert_cmpuint(strlen(message->body), ==, 512);
    g_assert_cmpstr(message->desktop, ==, "org.example");
    g_assert_cmpstr(message->icon, ==, "mail-unread-symbolic");
    g_assert_true(message->action);
    island_inbox_pop(inbox);

    message = expect_head(inbox, 2);
    g_assert_cmpstr(message->title, ==, "First Second");
    g_assert_null(message->icon);
    g_assert_false(message->action);
    island_inbox_pop(inbox);
    g_assert_null(expect_head(inbox, 3)->icon);
    island_inbox_pop(inbox);
    g_assert_null(expect_head(inbox, 4)->icon);
    island_inbox_free(inbox);
}

static void test_hidden(void)
{
    const char *const actions[] = {"default", "Open", NULL};
    IslandInbox *inbox = island_inbox_new(NULL, NULL, TRUE);
    snapshot(inbox, NULL, 0);
    SNAPSHOT(inbox, {.id = G_MAXUINT,
                     .app = "Mail",
                     .title = "secret",
                     .body = "private",
                     .desktop = "org.example.Mail",
                     .icon = "mail",
                     .actions = actions});
    const IslandMessage *message = expect_head(inbox, G_MAXUINT);
    g_assert_null(message->title);
    g_assert_null(message->body);
    g_assert_cmpstr(message->app, ==, "Mail");
    g_assert_cmpstr(message->desktop, ==, "org.example.Mail");
    g_assert_cmpstr(message->icon, ==, "mail");
    g_assert_true(message->action);
    island_inbox_free(inbox);
}

static void test_invalid_snapshot(void)
{
    IslandInbox *inbox = island_inbox_new(NULL, NULL, FALSE);
    g_autoptr(GVariant) invalid = g_variant_ref_sink(g_variant_new_string("invalid snapshot"));
    island_inbox_update(inbox, invalid);
    SNAPSHOT(inbox, {.id = 1});
    g_assert_null(island_inbox_peek(inbox));
    SNAPSHOT(inbox, {.id = 1}, {.id = 2});
    island_inbox_update(inbox, invalid);
    expect_head(inbox, 2);
    island_inbox_free(inbox);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/inbox/lifecycle", test_lifecycle);
    g_test_add_func("/inbox/capacity", test_capacity);
    g_test_add_func("/inbox/native-capacity", test_native_capacity);
    g_test_add_func("/inbox/remove", test_remove);
    g_test_add_func("/inbox/filters", test_filters);
    g_test_add_func("/inbox/content", test_content);
    g_test_add_func("/inbox/hidden", test_hidden);
    g_test_add_func("/inbox/invalid-snapshot", test_invalid_snapshot);
    return g_test_run();
}
