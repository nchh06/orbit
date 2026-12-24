#include "island_focus.h"

static const char monitors[] =
    "[{\"id\":0,\"name\":\"A\",\"scale\":1,\"activeWorkspace\":{\"id\":1}},"
    "{\"id\":2,\"name\":\"B\",\"scale\":1.25,\"activeWorkspace\":{\"id\":2},"
    "\"specialWorkspace\":{\"id\":-99}}]";

#define WINDOW(output, space, app, state) \
    "{\"monitor\":" #output ",\"workspace\":{\"id\":" #space "},\"mapped\":true," \
    "\"hidden\":false,\"class\":\"" app "\",\"fullscreen\":" #state "}"

static void modes(void)
{
    const char clients[] = "[" WINDOW(0,1,"Video",2) "," WINDOW(0,1,"steam_app_42",0)
        "," WINDOW(2,2,"gamescope",2) "," WINDOW(2,-99,"slides",3) "]";
    for (int i = 0; i < 4; ++i) {
        g_autoptr(GHashTable) table = island_focus_outputs(monitors, clients, i&1, i&2, NULL, NULL);
        g_assert_cmpint(GPOINTER_TO_INT(g_hash_table_lookup(table,"A")), ==,
                        (i&2) ? ISLAND_FOCUS_GAME : (i&1) ? ISLAND_FOCUS_FULLSCREEN : ISLAND_FOCUS_NORMAL);
        g_assert_cmpint(GPOINTER_TO_INT(g_hash_table_lookup(table,"B")), ==,
                        (i&1) ? ISLAND_FOCUS_FULLSCREEN : ISLAND_FOCUS_NORMAL);
    }
}

static void classes(void)
{
    const char clients[] = "[" WINDOW(0,1,"Steam",1) "," WINDOW(0,1,"steam_app_xyz",0)
        "," WINDOW(0,2,"gamescope",2) "," WINDOW(2,-99,"Gamescope",0) ","
        "{\"monitor\":0,\"workspace\":{\"id\":1},\"mapped\":true,\"hidden\":false,"
        "\"class\":\"Other\",\"initialClass\":\"Sim\"}]";
    g_autoptr(GHashTable) a = island_focus_outputs(monitors, clients, TRUE, TRUE, NULL, NULL);
    g_assert_cmpuint(g_hash_table_size(a), ==, 1);
    g_assert_true(g_hash_table_contains(a, "B"));
    g_autoptr(GHashTable) b = island_focus_outputs(monitors, clients, TRUE, TRUE, "Test, SIM ", "gamescope");
    g_assert_cmpuint(g_hash_table_size(b), ==, 1);
    g_assert_true(g_hash_table_contains(b, "A"));
    g_autoptr(GHashTable) c = island_focus_outputs(monitors, clients, TRUE, TRUE, "other", "Sim, Gamescope");
    g_assert_cmpuint(g_hash_table_size(c), ==, 0);
}

static void invalid(void)
{
    const char *cases[] = {"{", "null", "{}", "[null,0,{}]",
        "[{\"monitor\":0,\"workspace\":{\"id\":1},\"mapped\":true,\"hidden\":true,\"fullscreen\":2},"
        "{\"monitor\":0,\"workspace\":{\"id\":1},\"mapped\":false,\"hidden\":false,\"fullscreen\":2}]"};
    for (guint i = 0; i < G_N_ELEMENTS(cases); i++) {
        g_autoptr(GHashTable) t = island_focus_outputs(monitors, cases[i], TRUE, TRUE, NULL, NULL);
        g_assert_cmpuint(g_hash_table_size(t), ==, 0);
    }
}

#define TARGET(address, pid, mapped, hidden, current, initial, space) \
    "{\"address\":\"" address "\",\"pid\":" #pid ",\"mapped\":" #mapped ",\"hidden\":" #hidden \
    ",\"class\":\"" current "\",\"initialClass\":\"" initial "\",\"workspace\":{\"id\":" #space "}}"

static void assert_target(const char *clients, const char *desktop, const char *wm_class,
    guint32 pid, const char *expected)
{
    g_autofree char *target = island_focus_target(clients, desktop, wm_class, pid);
    g_assert_cmpstr(target, ==, expected);
}

static void target_classes(void)
{
    const char clients[] = "["
        TARGET("0xA1", 41, true, false, "org.example.App.Helper", "other", 1) ","
        TARGET("0xb2", 42, true, false, "changed", "Org.Example.App", 9) ","
        TARGET("0xc3", 43, true, false, "LegacyApp", "another", 12) "]";
    assert_target(clients, "org.example.app.desktop", NULL, 0, "0xb2");
    assert_target(clients, "legacy.desktop", "legacyapp", 0, "0xc3");
    assert_target(clients, "org.example.app.desktop", "legacyapp", 0, NULL);
    assert_target(clients, "app.desktop", NULL, 0, "");
    assert_target("[{\"address\":\"0xd4\",\"mapped\":true,\"hidden\":false,\"class\":\"other\","
        "\"title\":\"org.example.App\"}]", "org.example.app.desktop", NULL, 0, "");
    assert_target("[]", "missing.desktop", NULL, 0, "");
    assert_target("[]", NULL, NULL, 0, NULL);
}

static void target_pid(void)
{
    const char clients[] = "["
        TARGET("0xa1", 41, true, false, "different", "other", 9) ","
        TARGET("0xb2", 42, true, false, "App", "App", 1) "]";
    assert_target(clients, "app.desktop", NULL, 41, "0xa1");
    assert_target(clients, NULL, NULL, 41, "0xa1");
    assert_target(clients, "app.desktop", NULL, 50, "0xb2");
    assert_target(clients, "missing.desktop", NULL, 50, "");
    assert_target("[" TARGET("0xa1", 41, true, false, "App", "App", 1) ","
        TARGET("0xb2", 41, true, false, "other", "other", 9) "]",
        "app.desktop", NULL, 41, NULL);
    assert_target("[" TARGET("0xa1", 41, true, true, "other", "other", 1) ","
        TARGET("0xb2", 42, true, false, "App", "App", 9) "]",
        "app.desktop", NULL, 41, NULL);
}

static void target_uncertain(void)
{
    assert_target("[" TARGET("0xa1", 41, false, false, "App", "App", 9) "]",
        "app.desktop", NULL, 0, NULL);
    assert_target("[" TARGET("0xa1", 41, true, false, "App", "App", 1) ","
        TARGET("0xb2", 42, true, true, "App", "App", 9) "]",
        "app.desktop", NULL, 0, NULL);
    assert_target("[" TARGET("0xa1", 41, true, false, "App", "App", 1) ","
        TARGET("0xb2", 42, true, false, "App", "App", 9) "]",
        "app.desktop", NULL, 0, NULL);
    assert_target("[{\"class\":\"App\",\"address\":\"0xa1\",\"mapped\":true}]",
        "app.desktop", NULL, 0, NULL);
    assert_target("[{\"class\":\"App\",\"address\":\"0xa1\",\"mapped\":true,\"hidden\":\"false\"}]",
        "app.desktop", NULL, 0, NULL);
    assert_target("[{\"class\":\"App\",\"address\":\"0xa1\",\"mapped\":true,\"hidden\":false}]",
        "app.desktop", NULL, 41, NULL);
}

static void target_invalid(void)
{
    const char *invalid_clients[] = {NULL, "", "[", "null", "{}", "[1]", "[{}]", "[] trailing"};
    for (guint i = 0; i < G_N_ELEMENTS(invalid_clients); ++i)
        assert_target(invalid_clients[i], "app.desktop", NULL, 0, NULL);
    assert_target("[" TARGET("0xa1, address:0xb2", 41, true, false, "App", "App", 9) "]",
        "app.desktop", NULL, 0, NULL);
    assert_target("[" TARGET("0xa1\\u0000suffix", 41, true, false, "App", "App", 9) "]",
        "app.desktop", NULL, 0, NULL);
    assert_target("[" TARGET("0x", 41, true, false, "App", "App", 9) "]",
        "app.desktop", NULL, 0, NULL);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/focus/modes", modes);
    g_test_add_func("/focus/classes", classes);
    g_test_add_func("/focus/invalid", invalid);
    g_test_add_func("/focus/target/classes", target_classes);
    g_test_add_func("/focus/target/pid", target_pid);
    g_test_add_func("/focus/target/uncertain", target_uncertain);
    g_test_add_func("/focus/target/invalid", target_invalid);
    return g_test_run();
}
