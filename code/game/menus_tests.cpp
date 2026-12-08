// Headless tests for save files, the level list, warps and the menu widgets. Included by
// game_tests.cpp (fixtures: test_tuning, world_floor, cmd_none, g_tw, TICK).

#include "core/level_list.h"
#include "game/save.h"
#include "game/ui.h"

// Save files: a sealed blob reads back; a flipped byte, a wrong size or version does not.
static void test_save_blob(TestContext* t) {
    static Settings st;
    settings_default(&st);
    st.fov_deg = 110.0f;
    blob_seal(&st, sizeof(Settings), SETTINGS_MAGIC, SETTINGS_VERSION);
    TEST_CHECK(t, blob_check(&st, sizeof(Settings), sizeof(Settings), SETTINGS_MAGIC, SETTINGS_VERSION));
    TEST_CHECK(t, !blob_check(&st, sizeof(Settings) - 4, sizeof(Settings), SETTINGS_MAGIC, SETTINGS_VERSION));
    TEST_CHECK(t, !blob_check(&st, sizeof(Settings), sizeof(Settings), SETTINGS_MAGIC, SETTINGS_VERSION + 1));
    TEST_CHECK(t, !blob_check(&st, sizeof(Settings), sizeof(Settings), SAVE_MAGIC, SETTINGS_VERSION));
    st.fov_deg = 111.0f;  // changed after sealing: the checksum catches it
    TEST_CHECK(t, !blob_check(&st, sizeof(Settings), sizeof(Settings), SETTINGS_MAGIC, SETTINGS_VERSION));

    // Default bindings: every action has a key and no key does two things.
    settings_default(&st);
    bool unique = true, all = true;
    for (u32 a = 0; a < ACT_COUNT; ++a) {
        all = all && st.binds[a][0] != 0;
        for (u32 k = 0; k < 2; ++k)
            for (u32 b = 0; b < ACT_COUNT; ++b)
                for (u32 l = 0; l < 2; ++l)
                    if ((a != b || k != l) && st.binds[a][k] && st.binds[a][k] == st.binds[b][l]) unique = false;
    }
    TEST_CHECK(t, all && unique && st.fov_deg == 120.0f);
    TEST_CHECK(t, strcmp(key_name(0x20), "Space") == 0 && strcmp(key_name('Q'), "Q") == 0 && strcmp(key_name(0x7B), "F12") == 0);
    char name[16];
    slot_file_name(2, name);
    TEST_CHECK(t, strcmp(name, "slot2.bin") == 0);
}

// Progress: Cores are counted once per level and ordinal; levels are found by name.
static void test_save_progress(TestContext* t) {
    static SaveSlot sl;
    memset(&sl, 0, sizeof(sl));
    TEST_CHECK(t, save_mark_core(&sl, "garden", 0, 3));
    TEST_CHECK(t, !save_mark_core(&sl, "garden", 0, 3));
    TEST_CHECK(t, save_mark_core(&sl, "garden", 2, 3));
    TEST_CHECK(t, save_mark_core(&sl, "thicket", 1, 2));
    TEST_CHECK(t, save_total_cores(&sl) == 3 && sl.level_count == 2);
    const LevelProgress* g = save_level(&sl, "garden", false);
    TEST_CHECK(t, g && g->cores_mask == 0x5u && g->cores_total == 3);
    TEST_CHECK(t, !save_level(&sl, "nowhere", false));
    TEST_CHECK(t, !save_level(&sl, "a_name_that_is_far_too_long_for_a_slot", true));
    // The best-times book round-trips inside the slot.
    static TrialBook book, back;
    memset(&book, 0, sizeof(book));
    trial_book_submit(&book, "garden", 41234, 0.001f, MEDAL_GOLD);
    sl.trials_size = trial_book_serialize(&book, sl.trials, sizeof(sl.trials));
    blob_seal(&sl, sizeof(SaveSlot), SAVE_MAGIC, SAVE_VERSION);
    TEST_CHECK(t, blob_check(&sl, sizeof(SaveSlot), sizeof(SaveSlot), SAVE_MAGIC, SAVE_VERSION));
    TEST_CHECK(t, sl.trials_size > 0 && trial_book_deserialize(&back, sl.trials, sl.trials_size));
    const TrialRecord* r = trial_book_find(&back, "garden");
    TEST_CHECK(t, r && r->best_ticks == 41234 && r->medal == MEDAL_GOLD);

    // levels.txt parsing.
    static char names[8][LEVEL_NAME_MAX];
    u32 n = level_list_parse("# comment\nwaystation\r\n  garden  # first world\n\nthicket\n", names, 8);
    TEST_CHECK(t, n == 3 && strcmp(names[1], "garden") == 0 && level_list_find(names, n, "thicket") == 2 && level_list_find(names, n, "x") == -1);
    // Titles after the name: trimmed, cut at '#', and the name when a line has none.
    static char titles[8][LEVEL_TITLE_MAX];
    n = level_list_parse("waystation   The Waystation  \r\ngarden2\tThicket # World 1\ngarden3\n", names, 8, titles);
    TEST_CHECK(t, n == 3 && strcmp(names[0], "waystation") == 0 && strcmp(titles[0], "The Waystation") == 0);
    TEST_CHECK(t, strcmp(names[1], "garden2") == 0 && strcmp(titles[1], "Thicket") == 0);
    TEST_CHECK(t, strcmp(names[2], "garden3") == 0 && strcmp(titles[2], "garden3") == 0);
}

// Warps: shut until the slot has enough Cores; an unknown target reports -1.
static void test_warps(TestContext* t) {
    MoveTuning m = test_tuning();
    world_floor(&g_tw);
    static GameplayState g;
    Entity door = {};
    door.type = ENT_WARP;
    door.pos = V3(0, 0.1f, 0);
    door.dir = V3(0, 1, 0);
    door.radius = 1.0f;
    door.value = warp_value(4, 8);
    TEST_CHECK(t, warp_level(door.value) == 4 && warp_cores(door.value) == 8);
    TEST_CHECK(t, warp_level(warp_value(WARP_NO_LEVEL, 55)) == WARP_NO_LEVEL && warp_cores(warp_value(WARP_NO_LEVEL, 55)) == 55);
    gameplay_reset(&g, &door, 1, V3(0, 0.02f, 0), 0);
    g.cores_saved = 3;
    SimWorld w = {};
    w.coll = &g_tw;
    w.play = &g;
    w.spawn_pos = V3(0, 0.02f, 0);
    PlayerState s = {};
    player_spawn(&s, V3(0, 0.02f, 0), 0, &m);
    PlayerCmd idle = cmd_none();
    u32 locked = 0, open = 0;
    for (u32 i = 0; i < 1500; ++i) {
        sim_step(&s, &idle, &m, &w, TICK, nullptr);
        if (g.events & EV_WARP_LOCKED) locked++;
        if (g.events & EV_WARP) open++;
    }
    TEST_CHECK(t, locked == 2 && open == 0 && g.warp_need == 8);  // once per second of standing in it
    g.cores_saved = 8;
    for (u32 i = 0; i < 1100; ++i) {
        sim_step(&s, &idle, &m, &w, TICK, nullptr);
        if (g.events & EV_WARP) open++;
    }
    TEST_CHECK(t, open >= 1 && g.warp_to == 4);
    // Saved Cores are ghosts: collecting one does not count again.
    Entity core = {};
    core.type = ENT_CORE;
    core.pos = V3(0, 0.9f, 0);
    core.dir = V3(0, 1, 0);
    core.radius = 1.0f;
    gameplay_reset(&g, &core, 1, V3(0, 0.02f, 0), 0);
    g.entities.items[0].state = CORE_SAVED;
    g.cores = 1;
    sim_step(&s, &idle, &m, &w, TICK, nullptr);
    TEST_CHECK(t, (g.events & EV_CORE) && g.cores == 1 && g.entities.live == 0);
}

// Menu widgets without drawing: focus moves and wraps, accept / click activate, sliders step and
// follow a click on the bar, toggles flip, back is reported.
static void test_ui_widgets(TestContext* t) {
    UiInput in = {};
    in.screen_w = 1280, in.screen_h = 720, in.line_h = 16, in.char_w = 9;
    i32 focus = 0;
    Ui u = {};
    // Up from the first row wraps to the last.
    in.up = true;
    ui_begin(&u, nullptr, in, &focus, "TEST", 3);
    ui_button(&u, "a");
    ui_button(&u, "b");
    ui_button(&u, "c");
    TEST_CHECK(t, focus == 2);
    // Accept activates only the focused row.
    in.up = false;
    in.accept = true;
    ui_begin(&u, nullptr, in, &focus, "TEST", 3);
    bool a = ui_button(&u, "a"), b = ui_button(&u, "b"), c = ui_button(&u, "c");
    TEST_CHECK(t, !a && !b && c && !ui_end(&u));
    // A slider steps right; a toggle flips on accept.
    in.accept = false;
    in.right = true;
    focus = 0;
    f32 v = 1.0f;
    u32 flag = 0;
    ui_begin(&u, nullptr, in, &focus, "TEST", 2);
    TEST_CHECK(t, ui_slider(&u, "s", &v, 0.0f, 2.0f, 0.25f, "%.2f") && v == 1.25f);
    TEST_CHECK(t, !ui_toggle(&u, "t", &flag) && flag == 0);
    in.right = false;
    in.accept = true;
    focus = 1;
    ui_begin(&u, nullptr, in, &focus, "TEST", 2);
    ui_slider(&u, "s", &v, 0.0f, 2.0f, 0.25f, "%.2f");
    TEST_CHECK(t, ui_toggle(&u, "t", &flag) && flag == 1);
    // A click on a row focuses and activates it; a click on a slider's bar sets the value there.
    in.accept = false;
    ui_begin(&u, nullptr, in, &focus, "TEST", 2);
    f32 row0_y = u.y;
    f32 bar_w = u.w * 0.38f, bar_x = u.x + u.w - bar_w - in.char_w * 9.0f;
    in.clicked = true;
    in.mouse_x = bar_x + bar_w * 0.5f;
    in.mouse_y = row0_y + u.row_h * 0.4f;
    ui_begin(&u, nullptr, in, &focus, "TEST", 2);
    ui_slider(&u, "s", &v, 0.0f, 2.0f, 0.25f, "%.2f");
    ui_toggle(&u, "t", &flag);
    TEST_CHECK(t, focus == 0 && v == 1.0f);
    // Choices wrap both ways; back is reported when nothing used it.
    in.clicked = false;
    in.left = true;
    focus = 0;
    u32 pick = 0;
    static const char* const names[] = {"x", "y", "z"};
    ui_begin(&u, nullptr, in, &focus, "TEST", 1);
    TEST_CHECK(t, ui_choice(&u, "c", &pick, names, 3) && pick == 2);
    in.left = false;
    in.back = true;
    ui_begin(&u, nullptr, in, &focus, "TEST", 1);
    ui_choice(&u, "c", &pick, names, 3);
    TEST_CHECK(t, ui_end(&u));
}
