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

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/focus/modes", modes);
    g_test_add_func("/focus/classes", classes);
    g_test_add_func("/focus/invalid", invalid);
    return g_test_run();
}
