// Menus, settings, save slots and progression (handoff "Structure", "Player state", "Persistence").
// Part of the game.dll unity build, included by game_main.cpp after the gameplay helpers.
//
//   Title     three save slots (new or continue), erase a slot, settings, quit.
//   Pause     (Esc / Start) resume, level select, back to the hub, restart, settings, quit.
//   Settings  FOV, sensitivity, invert Y, volumes, present mode, fullscreen, comfort options, keys.
//
// Progression: the save slot remembers which Cores of each level were found (by their order in
// the level). Cores found before stay in the level as ghosts. Getting a Core in a level autosaves
// and takes you back to the hub (the "waystation" level) a few seconds later. Hub domes are warp
// entities (Blender: apo_warp = "<level>", apo_cores = N) that open once the slot has N Cores.
//
// A menu freezes the simulation: the ticks only gather the menu keys (menus_tick).

enum UiKey : u32 {
    UIK_UP = 1u << 0,
    UIK_DOWN = 1u << 1,
    UIK_LEFT = 1u << 2,
    UIK_RIGHT = 1u << 3,
    UIK_ACCEPT = 1u << 4,
    UIK_BACK = 1u << 5,
};

enum : u32 {
    VKM_BACKSPACE = 0x08,
    VKM_RETURN = 0x0D,
    VKM_ESCAPE = 0x1B,
    VKM_LEFT = 0x25,
    VKM_UP = 0x26,
    VKM_RIGHT = 0x27,
    VKM_DOWN = 0x28,
};

static const char* HUB_LEVEL = "waystation";

// --- settings ------------------------------------------------------------------------------------

static void settings_save(GameState* s) {
    if (!g_engine->write_save) return;
    blob_seal(&s->settings, sizeof(Settings), SETTINGS_MAGIC, SETTINGS_VERSION);
    const void* parts[1] = {&s->settings};
    u64 sizes[1] = {sizeof(Settings)};
    if (!g_engine->write_save("settings.bin", parts, sizes, 1)) LOGW("settings: could not write settings.bin");
    s->settings_dirty = false;
}

static void settings_apply(GameState* s) {
    if (!s->settings_loaded) return;  // until the first frame, the .cfg files rule
    const Settings& t = s->settings;
    s->cam.fov_deg = clampf(t.fov_deg, 60.0f, 140.0f);
    s->cam.mouse_sensitivity = clampf(t.sensitivity, 0.05f, 20.0f);
    s->cam.mouse_invert_y = t.invert_y ? 1.0f : 0.0f;
    s->cam.pad_invert_y = t.pad_invert_y ? 1.0f : 0.0f;
    s->cam.fov_kick = clampf(t.fov_kick, 0.0f, 3.0f);
    s->cam.gravity_indicator = t.gravity_indicator ? 1.0f : 0.0f;
    s->cam.rumble = clampf(t.rumble, 0.0f, 1.0f);
    f32 slew = s->cfg_body_slew * clampf(t.gravity_turn, 0.1f, 4.0f);
    f32 hop = t.auto_hop ? 1.0f : 0.0f;
    if (slew != s->move.body_up_slew_rad_per_s || hop != s->move.auto_hop) {
        s->move.body_up_slew_rad_per_s = slew;
        s->move.auto_hop = hop;
        if (s->mode == MODE_PLAY) start_recording(s);  // replays carry the tuning they were made with
    }
    s->scene.bloom_strength = s->cfg_bloom * clampf(t.bloom, 0.0f, 2.0f);
}

static void settings_from_camera(GameState* s) {
    s->settings.invert_y = s->cam.mouse_invert_y > 0.5f;
    s->settings.pad_invert_y = s->cam.pad_invert_y > 0.5f;
    s->settings.fov_kick = s->cam.fov_kick;
    s->settings.gravity_indicator = s->cam.gravity_indicator > 0.5f;
    s->settings.rumble = s->cam.rumble;
}

// camera.cfg was edited by hand while running: its FOV and sensitivity become the settings.
static void settings_camera_cfg_changed(GameState* s) {
    if (!s->settings_loaded) return;
    s->settings.fov_deg = s->cam.fov_deg;
    s->settings.sensitivity = s->cam.mouse_sensitivity;
    settings_from_camera(s);
    settings_save(s);
}

// --- save slots ----------------------------------------------------------------------------------

static bool slot_read(u32 index, SaveSlot* out) {
    char name[16];
    slot_file_name(index, name);
    u64 got = g_engine->read_save ? g_engine->read_save(name, out, sizeof(SaveSlot)) : 0;
    if (blob_check(out, got, sizeof(SaveSlot), SAVE_MAGIC, SAVE_VERSION) && out->used) return true;
    if (got) LOGW("save: %s is damaged or from another version; it reads as empty", name);
    memset(out, 0, sizeof(*out));
    return false;
}

static void slot_write(GameState* s) {
    if (s->slot_index < 0 || !g_engine->write_save) return;
    SaveSlot* sl = &s->slot;
    sl->used = 1;
    sl->unlocked_powers |= s->gameplay.power.unlocked;
    if (s->map_id == MAP_GARDEN && s->level_count) {
        const char* here = s->level_names[s->level_index];
        str_format(sl->level, sizeof(sl->level), "%s", here);
        if (LevelProgress* lp = save_level(sl, here, true))
            lp->shards_best = s->gameplay.shards > lp->shards_best ? s->gameplay.shards : lp->shards_best;
    }
    sl->trials_size = trial_book_serialize(&s->trial_book, sl->trials, sizeof(sl->trials));
    blob_seal(sl, sizeof(SaveSlot), SAVE_MAGIC, SAVE_VERSION);
    char name[16];
    slot_file_name((u32)s->slot_index, name);
    const void* parts[1] = {sl};
    u64 sizes[1] = {sizeof(SaveSlot)};
    if (!g_engine->write_save(name, parts, sizes, 1)) LOGW("save: could not write %s", name);
}

static void slot_erase(u32 index) {
    static SaveSlot empty;
    memset(&empty, 0, sizeof(empty));
    blob_seal(&empty, sizeof(SaveSlot), SAVE_MAGIC, SAVE_VERSION);
    char name[16];
    slot_file_name(index, name);
    const void* parts[1] = {&empty};
    u64 sizes[1] = {sizeof(SaveSlot)};
    if (g_engine->write_save) g_engine->write_save(name, parts, sizes, 1);
    LOGI("save: slot %u erased", index + 1);
}

// --- levels and progression ----------------------------------------------------------------------

static i32 hub_index(GameState* s) {
    if (!s->level_count) load_level_list(s);
    return level_list_find(s->level_names, s->level_count, HUB_LEVEL);
}

static bool in_hub(GameState* s) { return s->map_id == MAP_GARDEN && hub_index(s) == (i32)s->level_index; }

static void go_to_level(GameState* s, u32 index) {
    if (!s->level_count) load_level_list(s);
    if (index >= s->level_count) return;
    slot_write(s);  // keep what this visit found
    s->map_id = MAP_GARDEN;
    s->level_index = index;
    build_world(s);
    s->mode = MODE_PLAY;
    spawn_player(s);
    start_recording(s);
    s->hub_timer = 0.0f;
    slot_write(s);  // and remember where we are
    LOGI("level: %s", s->level_names[index]);
}

// After a level is built: mark the Cores this slot found before (ghosts that count for nothing),
// and hand the slot's Core total to the warps.
static void progress_apply(GameState* s) {
    GameplayState* g = &s->gameplay;
    g->cores_saved = s->slot_index >= 0 ? save_total_cores(&s->slot) : 0;
    if (s->map_id != MAP_GARDEN || s->slot_index < 0 || !s->level_count) return;
    LevelProgress* lp = save_level(&s->slot, s->level_names[s->level_index], true);
    if (!lp) return;
    lp->visited = 1;
    u32 ordinal = 0, pool = 0;
    for (u32 i = 0; i < s->map.entity_count; ++i) {
        u32 type = s->map.entity_defs[i].type;
        if (type >= ENT_TYPE_COUNT) continue;  // gameplay_reset skips these, so pool slots do too
        if (type == ENT_CORE) {
            if (ordinal < 32 && (lp->cores_mask & (1u << ordinal)) && pool < MAX_ENTITIES) {
                g->entities.items[pool].state = CORE_SAVED;
                g->cores += 1;
            }
            ordinal += 1;
        }
        pool += 1;
    }
    lp->cores_total = ordinal;
}

// Newly collected Cores into the slot (autosave), warps, and the trip back to the hub.
static void progress_tick(GameState* s, f32 dt) {
    if (s->mode != MODE_PLAY) return;
    GameplayState* g = &s->gameplay;
    u32 ev = g->events;
    if (s->slot_index >= 0) s->slot.play_time += dt;
    if ((ev & EV_CORE) && s->slot_index >= 0 && s->map_id == MAP_GARDEN) {
        const char* level = s->level_names[s->level_index];
        u32 ordinal = 0, pool = 0, found = 0, cores_in_level = 0;
        for (u32 i = 0; i < s->map.entity_count; ++i)
            if (s->map.entity_defs[i].type == ENT_CORE) cores_in_level += 1;
        for (u32 i = 0; i < s->map.entity_count; ++i) {
            u32 type = s->map.entity_defs[i].type;
            if (type >= ENT_TYPE_COUNT) continue;
            if (type == ENT_CORE) {
                if (pool < MAX_ENTITIES && !g->entities.alive[pool] && save_mark_core(&s->slot, level, ordinal, cores_in_level)) found += 1;
                ordinal += 1;
            }
            pool += 1;
        }
        g->cores_saved = save_total_cores(&s->slot);
        slot_write(s);  // autosave on every Core (handoff "Persistence")
        str_format(s->banner, sizeof(s->banner), found ? "CORE GET!  %u Cores" : "CORE (found before)", g->cores_saved);
        s->banner_time = 3.0f;
        LOGI("save: %s, %u Cores in slot %d", found ? "new Core" : "Core found before", g->cores_saved, s->slot_index + 1);
        if (!in_hub(s) && hub_index(s) >= 0) s->hub_timer = 3.0f;
    }
    if (ev & EV_WARP) {
        if (g->warp_to >= 0 && (u32)g->warp_to < s->level_count) {
            u32 to = (u32)g->warp_to;
            go_to_level(s, to);
            str_format(s->banner, sizeof(s->banner), "%s", level_title(s, to));
            s->banner_time = 2.5f;
            return;
        }
        str_format(s->banner, sizeof(s->banner), "This dome leads nowhere yet");
        s->banner_time = 2.0f;
    }
    if (ev & EV_WARP_LOCKED) {
        str_format(s->banner, sizeof(s->banner), "Needs %u Cores (you have %u)", g->warp_need, g->cores_saved);
        s->banner_time = 2.0f;
    }
    if (s->hub_timer > 0.0f) {
        s->hub_timer -= dt;
        if (s->hub_timer <= 0.0f) {
            i32 hub = hub_index(s);
            if (hub >= 0) {
                go_to_level(s, (u32)hub);
                str_format(s->banner, sizeof(s->banner), "Back at the Waystation  (%u Cores)", s->gameplay.cores_saved);
                s->banner_time = 2.5f;
            }
        }
    }
}

static void start_slot(GameState* s, u32 index) {
    if (!slot_read(index, &s->slot)) {
        memset(&s->slot, 0, sizeof(s->slot));
        s->slot.used = 1;
        LOGI("save: new game in slot %u", index + 1);
    } else {
        LOGI("save: slot %u, %u Cores, at %s", index + 1, save_total_cores(&s->slot), s->slot.level);
    }
    // This slot's best times (speed challenges).
    memset(&s->trial_book, 0, sizeof(s->trial_book));
    if (s->slot.trials_size && !trial_book_deserialize(&s->trial_book, s->slot.trials, s->slot.trials_size))
        LOGW("save: best times in slot %u are from another version; starting fresh", index + 1);
    s->slot_index = (i32)index;
    s->settings.last_slot = index;
    settings_save(s);
    load_level_list(s);
    i32 at = level_list_find(s->level_names, s->level_count, s->slot.level);
    go_to_level(s, at >= 0 ? (u32)at : 0u);
    s->menu = MENU_NONE;
    s->request_capture = 1;
}

// --- input ---------------------------------------------------------------------------------------

// Called first in every tick. Returns true while a menu is up (the tick then does nothing else).
static bool menus_tick(GameState* s, const TickInput* in) {
    const u8* kp = in->key_pressed;
    u16 pp = in->pad.pressed;
    u32 k = 0;
    if (kp[VKM_UP] || kp['W'] || (pp & PAD_DPAD_UP)) k |= UIK_UP;
    if (kp[VKM_DOWN] || kp['S'] || (pp & PAD_DPAD_DOWN)) k |= UIK_DOWN;
    if (kp[VKM_LEFT] || kp['A'] || (pp & PAD_DPAD_LEFT)) k |= UIK_LEFT;
    if (kp[VKM_RIGHT] || kp['D'] || (pp & PAD_DPAD_RIGHT)) k |= UIK_RIGHT;
    if (kp[VKM_RETURN] || kp[KEY_SPACE] || (pp & PAD_A)) k |= UIK_ACCEPT;
    bool esc = kp[VKM_ESCAPE] || (pp & PAD_START);
    if (esc || (pp & PAD_B)) k |= UIK_BACK;
    if (s->binding_action >= 0 && !s->captured_vk) {
        for (u32 vk = 1; vk < 256; ++vk)
            if (kp[vk]) {
                s->captured_vk = vk;
                break;
            }
    }
    if (s->menu == MENU_NONE) {
        if (esc) {  // Esc / Start pauses (the engine also frees the mouse)
            s->menu = MENU_PAUSE;
            s->focus[MENU_PAUSE] = 0;
            s->ui_keys = 0;
            return true;
        }
        return false;
    }
    s->ui_keys |= k;
    return true;
}

// --- frame ---------------------------------------------------------------------------------------

static void settings_load(GameState* s, const FrameInput* in) {
    s->settings_loaded = true;
    static Settings tmp;
    u64 got = g_engine->read_save ? g_engine->read_save("settings.bin", &tmp, sizeof(tmp)) : 0;
    if (blob_check(&tmp, got, sizeof(Settings), SETTINGS_MAGIC, SETTINGS_VERSION)) {
        s->settings = tmp;
        LOGI("settings: loaded (FOV %.0f, sensitivity %.2f, %s)", tmp.fov_deg, tmp.sensitivity, tmp.tearless ? "tearless" : "tearing");
    } else {
        if (got) LOGW("settings: settings.bin is damaged or from another version; using defaults");
        settings_default(&s->settings);
        // First run: start from what the .cfg files and the engine say now.
        s->settings.fov_deg = s->cam.fov_deg;
        s->settings.sensitivity = s->cam.mouse_sensitivity;
        s->settings.master_volume = in->master_volume;
        s->settings.tearless = in->tearless;
        s->settings.fullscreen = in->fullscreen;
        s->settings.msaa = in->msaa ? in->msaa : 4;
        s->settings.shadows = in->shadows;
        s->settings.auto_hop = s->move.auto_hop > 0.5f ? 1 : 0;
        settings_from_camera(s);
        settings_save(s);
    }
    s->request_tearless = (i8)(s->settings.tearless ? 1 : 0);
    if ((s->settings.fullscreen != 0) != (in->fullscreen != 0)) s->request_fullscreen = 1;
    s->request_msaa = (u8)s->settings.msaa;
    s->request_shadows = (i8)(s->settings.shadows ? 1 : 0);
    settings_apply(s);
    if (s->menu == MENU_TITLE && s->settings.skip_title) start_slot(s, s->settings.last_slot % SAVE_SLOTS);
}

static void menus_frame_begin(GameState* s, const FrameInput* in, RenderFrame* out) {
    (void)out;
    if (!s->settings_loaded) settings_load(s, in);
    // F2 / F11 change these behind the menu's back: keep the settings in step.
    if (s->request_tearless < 0 && s->settings.tearless != in->tearless) {
        s->settings.tearless = in->tearless;
        s->settings_dirty = true;
    }
    if (!s->request_msaa && in->msaa && s->settings.msaa != in->msaa) {  // graphics.cfg edited
        s->settings.msaa = in->msaa;
        s->settings_dirty = true;
    }
    if (s->request_shadows < 0 && s->settings.shadows != in->shadows) {
        s->settings.shadows = in->shadows;
        s->settings_dirty = true;
    }
    if (!s->request_fullscreen && s->settings.fullscreen != in->fullscreen) {
        s->settings.fullscreen = in->fullscreen;
        s->settings_dirty = true;
    }
}

static void close_menu(GameState* s) {
    if (s->settings_dirty) settings_save(s);
    s->menu = MENU_NONE;
    s->binding_action = -1;
    s->request_capture = 1;
}

static void bind_key(GameState* s, u32 action, u32 slot, u32 vk) {
    Settings* t = &s->settings;
    for (u32 a = 0; a < ACT_COUNT; ++a)  // a key does one thing
        for (u32 k = 0; k < 2; ++k)
            if (t->binds[a][k] == vk) t->binds[a][k] = 0;
    t->binds[action][slot] = vk;
    if (!t->binds[action][0] && t->binds[action][1]) {  // keep the main key filled
        t->binds[action][0] = t->binds[action][1];
        t->binds[action][1] = 0;
    }
    s->settings_dirty = true;
}

static void menu_title(GameState* s, Ui* u, const UiInput& ui) {
    if (!s->slot_info[0].h.magic && !s->slot_info[1].h.magic && !s->slot_info[2].h.magic) {
        for (u32 i = 0; i < SAVE_SLOTS; ++i) {
            slot_read(i, &s->slot_info[i]);
            s->slot_info[i].h.magic = 1;  // read (even when empty)
        }
    }
    ui_begin(u, g_engine, ui, &s->focus[MENU_TITLE], "APOAPSIS", SAVE_SLOTS + 3);
    for (u32 i = 0; i < SAVE_SLOTS; ++i) {
        const SaveSlot& sl = s->slot_info[i];
        char label[48], note[64];
        str_format(label, sizeof(label), "Slot %u", i + 1);
        if (sl.used) str_format(note, sizeof(note), "%u Cores  %s  %.0f min", save_total_cores(&sl), level_title_of(s, sl.level), sl.play_time / 60.0f);
        else str_format(note, sizeof(note), "new game");
        if (ui_button(u, label, note)) {
            memset(s->slot_info, 0, sizeof(s->slot_info));
            start_slot(s, i);
            return;
        }
    }
    if (ui_button(u, "Erase a slot")) s->menu = MENU_ERASE;
    if (ui_button(u, "Settings")) {
        s->menu_back = MENU_TITLE;
        s->menu = MENU_SETTINGS;
    }
    if (ui_button(u, "Quit")) s->request_quit = 1;
    ui_label(u, "Arrows / WASD and Enter, a pad, or the mouse");
    ui_end(u);
}

static void menu_pause(GameState* s, Ui* u, const UiInput& ui) {
    i32 hub = hub_index(s);
    bool can_hub = hub >= 0 && !in_hub(s) && s->slot_index >= 0;
    ui_begin(u, g_engine, ui, &s->focus[MENU_PAUSE], "PAUSED", 7);
    if (ui_button(u, "Resume")) {
        close_menu(s);
        return;
    }
    if (ui_button(u, "Level select")) {
        s->menu = MENU_LEVELS;
        s->focus[MENU_LEVELS] = 0;
    }
    if (ui_button(u, "Back to the Waystation", nullptr, can_hub)) {
        go_to_level(s, (u32)hub);
        close_menu(s);
        return;
    }
    if (ui_button(u, "Restart level")) {
        if (s->map_id == MAP_GARDEN) go_to_level(s, s->level_index);
        else {
            build_world(s);
            s->mode = MODE_PLAY;
            spawn_player(s);
            start_recording(s);
        }
        close_menu(s);
        return;
    }
    if (ui_button(u, "Settings")) {
        s->menu_back = MENU_PAUSE;
        s->menu = MENU_SETTINGS;
    }
    if (ui_button(u, "Save and quit to title")) {
        slot_write(s);
        if (s->settings_dirty) settings_save(s);
        memset(s->slot_info, 0, sizeof(s->slot_info));
        s->menu = MENU_TITLE;
        return;
    }
    if (ui_button(u, "Quit game")) {
        slot_write(s);
        if (s->settings_dirty) settings_save(s);
        s->request_quit = 1;
    }
    char line[96];
    str_format(line, sizeof(line), "%s  |  %u Cores in slot %d",
               s->map_id == MAP_GARDEN ? level_title(s, s->level_index) : current_map_name(s), s->gameplay.cores_saved,
               s->slot_index + 1);
    ui_label(u, line);
    if (ui_end(u)) close_menu(s);
}

// A world is the name without its trailing number or "boss" (garden2, gardenboss -> garden). Once a
// world's first level has been visited (through its hub dome), all of its levels are in the level select.
static void world_of(const char* level, char* out, u32 cap) {
    u32 n = (u32)strlen(level);
    if (n > 4 && strcmp(level + n - 4, "boss") == 0) n -= 4;
    while (n > 0 && level[n - 1] >= '0' && level[n - 1] <= '9') --n;
    if (n >= cap) n = cap - 1;
    memcpy(out, level, n);
    out[n] = 0;
}

static bool world_entered(GameState* s, const char* level) {
    char world[LEVEL_NAME_MAX];
    world_of(level, world, sizeof(world));
    const LevelProgress* lp = save_level(&s->slot, world, false);
    return lp && lp->visited;
}

static void menu_levels(GameState* s, Ui* u, const UiInput& ui) {
    if (!s->level_count) load_level_list(s);
    i32 hub = hub_index(s);
    u32 list[48], n = 0;
    for (u32 i = 0; i < s->level_count && n < ARRAY_COUNT(list); ++i) {
        const LevelProgress* lp = save_level(&s->slot, s->level_names[i], false);
        if (i == 0 || (i32)i == hub || (lp && lp->visited) || world_entered(s, s->level_names[i])) list[n++] = i;
    }
    ui_begin(u, g_engine, ui, &s->focus[MENU_LEVELS], "LEVEL SELECT", n + 1, 56);
    for (u32 r = 0; r < n; ++r) {
        u32 i = list[r];
        const LevelProgress* lp = save_level(&s->slot, s->level_names[i], false);
        char note[48];
        if (lp && lp->cores_total) str_format(note, sizeof(note), "%u / %u Cores", popcount32(lp->cores_mask), lp->cores_total);
        else str_format(note, sizeof(note), "%s", (i32)i == hub ? "hub" : "not visited");
        const TrialRecord* tr = trial_book_find(&s->trial_book, s->level_names[i]);
        if (tr && tr->best_ticks) {
            char with_time[48];
            str_format(with_time, sizeof(with_time), "%s  %s %.2f s", note, medal_name(tr->medal), (f32)tr->best_ticks * tr->tick_s);
            str_format(note, sizeof(note), "%s", with_time);
        }
        if (ui_button(u, level_title(s, i), note)) {
            go_to_level(s, i);
            close_menu(s);
            return;
        }
    }
    bool back = ui_button(u, "Back");
    ui_label(u, "A world's levels appear once you enter it through its hub dome");
    if (ui_end(u) || back) s->menu = MENU_PAUSE;
}

static void menu_settings(GameState* s, Ui* u, const UiInput& ui) {
    Settings* t = &s->settings;
    ui_begin(u, g_engine, ui, &s->focus[MENU_SETTINGS], "SETTINGS", 22, 52);
    bool changed = false;
    changed |= ui_slider(u, "Field of view", &t->fov_deg, 60.0f, 140.0f, 5.0f, "%.0f");
    changed |= ui_slider(u, "Mouse sensitivity", &t->sensitivity, 0.1f, 10.0f, 0.1f, "%.1f");
    changed |= ui_toggle(u, "Invert mouse Y", &t->invert_y);
    changed |= ui_toggle(u, "Invert pad Y", &t->pad_invert_y);
    changed |= ui_slider(u, "Master volume", &t->master_volume, 0.0f, 2.0f, 0.05f, "%.2f");
    changed |= ui_slider(u, "Effects volume", &t->sfx_volume, 0.0f, 1.0f, 0.05f, "%.2f");
    static const char* const present[] = {"Tearing (lowest latency)", "Tearless (latent sync)"};
    if (ui_choice(u, "Present mode", &t->tearless, present, 2)) {
        s->request_tearless = (i8)t->tearless;
        changed = true;
    }
    u32 fs = t->fullscreen;
    if (ui_toggle(u, "Fullscreen", &fs)) {
        t->fullscreen = fs;
        s->request_fullscreen = 1;
        changed = true;
    }
    static const char* const aa[] = {"Off", "2x", "4x"};
    u32 aa_i = t->msaa >= 4 ? 2u : t->msaa == 2 ? 1u : 0u;
    if (ui_choice(u, "Anti-aliasing (MSAA)", &aa_i, aa, 3)) {
        t->msaa = aa_i == 2 ? 4u : aa_i == 1 ? 2u : 1u;
        s->request_msaa = (u8)t->msaa;
        changed = true;
    }
    if (ui_toggle(u, "Shadows", &t->shadows)) {
        s->request_shadows = (i8)t->shadows;
        changed = true;
    }
    changed |= ui_slider(u, "Gravity turn speed (comfort)", &t->gravity_turn, 0.25f, 2.0f, 0.25f, "x%.2f");
    changed |= ui_slider(u, "Bloom (comfort)", &t->bloom, 0.0f, 1.5f, 0.1f, "x%.1f");
    changed |= ui_toggle(u, "Auto-hop (hold jump)", &t->auto_hop);
    changed |= ui_toggle(u, "Gravity arrow (comfort)", &t->gravity_indicator);
    changed |= ui_slider(u, "Speed FOV kick", &t->fov_kick, 0.0f, 1.5f, 0.1f, "%.1f");
    changed |= ui_slider(u, "Pad rumble", &t->rumble, 0.0f, 1.0f, 0.1f, "%.1f");
    changed |= ui_toggle(u, "Crosshair", &t->crosshair);
    changed |= ui_toggle(u, "Debug text and keys (M N F4-F9)", &t->show_debug);
    changed |= ui_toggle(u, "Skip the title screen", &t->skip_title);
    if (ui_button(u, "Key bindings")) {
        s->menu = MENU_BINDS;
        s->focus[MENU_BINDS] = 0;
    }
    if (ui_button(u, "Reset to defaults")) {
        Settings keep = *t;
        settings_default(t);
        t->tearless = keep.tearless;
        t->fullscreen = keep.fullscreen;
        t->last_slot = keep.last_slot;
        changed = true;
    }
    bool back = ui_button(u, "Back");
    if (changed) {
        s->settings_dirty = true;
        settings_apply(s);
    }
    if (ui_end(u) || back) {
        if (s->settings_dirty) settings_save(s);
        s->menu = s->menu_back ? s->menu_back : MENU_PAUSE;
    }
}

static void menu_binds(GameState* s, Ui* u, UiInput ui) {
    Settings* t = &s->settings;
    bool waiting = s->binding_action >= 0;
    if (waiting) {
        // The ticks caught the next key press: Esc cancels, Backspace clears.
        if (s->captured_vk) {
            u32 vk = s->captured_vk;
            if (vk == VKM_BACKSPACE) {
                t->binds[s->binding_action][s->binding_slot] = 0;
                s->settings_dirty = true;
            } else if (vk != VKM_ESCAPE) {
                bind_key(s, (u32)s->binding_action, s->binding_slot, vk);
            }
            s->binding_action = -1;
            s->captured_vk = 0;
        }
        ui = {ui.mouse_x, ui.mouse_y, false, false, false, false, false, false, false, false, ui.screen_w, ui.screen_h, ui.line_h, ui.char_w};
    }
    ui_begin(u, g_engine, ui, &s->focus[MENU_BINDS], "KEY BINDINGS", ACT_COUNT + 2, 52);
    for (u32 a = 0; a < ACT_COUNT; ++a) {
        char value[48];
        if (s->binding_action == (i32)a) str_format(value, sizeof(value), "%s", s->binding_slot ? "... / press a key" : "press a key / ...");
        else str_format(value, sizeof(value), "%s / %s", key_name(t->binds[a][0]), key_name(t->binds[a][1]));
        i32 step;
        if (ui_value_row(u, action_name(a), value, &step)) {
            s->binding_action = (i32)a;
            s->binding_slot = step < 0 || (u->in.right && !u->in.accept) ? 1u : 0u;  // Right: the second key
            s->captured_vk = 0;
        }
    }
    if (ui_button(u, "Reset bindings")) {
        Settings d;
        settings_default(&d);
        memcpy(t->binds, d.binds, sizeof(t->binds));
        s->settings_dirty = true;
    }
    bool back = ui_button(u, "Back");
    ui_label(u, s->binding_action >= 0 ? "Press a key or mouse button.  Esc cancels, Backspace clears."
                                       : "Enter / click: main key    Right: second key");
    if (!waiting && (ui_end(u) || back)) s->menu = MENU_SETTINGS;
}

static void menu_erase(GameState* s, Ui* u, const UiInput& ui) {
    if (s->menu == MENU_ERASE) {
        ui_begin(u, g_engine, ui, &s->focus[MENU_ERASE], "ERASE A SLOT", SAVE_SLOTS + 1);
        for (u32 i = 0; i < SAVE_SLOTS; ++i) {
            char label[32], note[48];
            str_format(label, sizeof(label), "Slot %u", i + 1);
            const SaveSlot& sl = s->slot_info[i];
            if (sl.used) str_format(note, sizeof(note), "%u Cores", save_total_cores(&sl));
            else str_format(note, sizeof(note), "empty");
            if (ui_button(u, label, note, sl.used != 0)) {
                s->erase_slot = i;
                s->menu = MENU_ERASE_CONFIRM;
                s->focus[MENU_ERASE_CONFIRM] = 1;  // "keep it" by default
            }
        }
        bool back = ui_button(u, "Back");
        if (ui_end(u) || back) s->menu = MENU_TITLE;
        return;
    }
    char title[32];
    str_format(title, sizeof(title), "ERASE SLOT %u?", s->erase_slot + 1);
    ui_begin(u, g_engine, ui, &s->focus[MENU_ERASE_CONFIRM], title, 2);
    if (ui_button(u, "Erase it (cannot be undone)")) {
        slot_erase(s->erase_slot);
        if (s->slot_index == (i32)s->erase_slot) s->slot_index = -1;
        memset(s->slot_info, 0, sizeof(s->slot_info));
        s->menu = MENU_TITLE;
        return;
    }
    bool keep = ui_button(u, "Keep it");
    if (ui_end(u) || keep) s->menu = MENU_ERASE;
}

// Warp doors: a ring on the floor, green when open, red when it needs more Cores.
static void warp_draw(GameState* s, RenderFrame* out) {
    const GameplayState& g = s->gameplay;
    f32 t = (f32)((f64)s->ticks * (f64)s->tick_dt);
    for (u32 i = 0; i < MAX_ENTITIES; ++i) {
        if (!g.entities.alive[i] || g.entities.items[i].type != ENT_WARP) continue;
        const Entity& en = g.entities.items[i];
        bool exists = warp_level(en.value) != WARP_NO_LEVEL;
        bool open = exists && g.cores_saved >= warp_cores(en.value);
        vec3 c = !exists ? V3(0.4f, 0.4f, 0.45f) : open ? V3(0.4f, 2.0f, 0.8f) : V3(1.8f, 0.35f, 0.25f);
        quat up_rot = quat_from_to(V3(0, 1, 0), en.dir);
        if (out->mesh_count < RENDER_MAX_MESHES) {
            DrawMesh* d = &out->meshes[out->mesh_count++];
            d->mesh = MESH_TORUS;
            f32 r = en.radius * (1.0f + (open ? 0.05f * std::sin(t * 3.0f) : 0.0f));
            d->model = mat4_trs(en.pos + en.dir * 0.1f, up_rot * quat_axis_angle(V3(0, 1, 0), t * 0.7f), V3(r, r, r));
            d->color = V4(c, 0);
        }
        if (open && out->mesh_count < RENDER_MAX_MESHES) {
            DrawMesh* d = &out->meshes[out->mesh_count++];
            d->mesh = MESH_ATMOSPHERE;
            d->model = mat4_trs(en.pos + en.dir * 1.2f, up_rot, V3(en.radius, 1.4f, en.radius));
            d->color = V4(0.4f, 1.0f, 0.6f, 1.2f);
        }
    }
}

// What the nearest warp door leads to, when you stand near it.
static void warp_hud(GameState* s, const FrameInput* in, f32 cx, f32 cw, f32 lh) {
    if (s->menu) return;
    const GameplayState& g = s->gameplay;
    const Entity* best = nullptr;
    f32 best_d = 1e9f;
    for (u32 i = 0; i < MAX_ENTITIES; ++i) {
        if (!g.entities.alive[i] || g.entities.items[i].type != ENT_WARP) continue;
        f32 d = length(g.entities.items[i].pos - s->player.pos);
        if (d < best_d) best_d = d, best = &g.entities.items[i];
    }
    if (!best || best_d > best->radius + 5.0f) return;
    u32 level = warp_level(best->value), need = warp_cores(best->value);
    char text[128];
    if (level == WARP_NO_LEVEL || level >= s->level_count) str_format(text, sizeof(text), "This dome leads nowhere yet");
    else if (g.cores_saved >= need) str_format(text, sizeof(text), "%s  -  step in", level_title(s, level));
    else str_format(text, sizeof(text), "%s  -  needs %u Cores (you have %u)", level_title(s, level), need, g.cores_saved);
    g_engine->draw_text(cx - cw * (f32)strlen(text) * 0.5f, in->screen_height * 0.5f + lh * 6.0f, V4(0.85f, 1.0f, 0.9f, 0.95f), text);
}

static void menus_frame_end(GameState* s, const FrameInput* in, RenderFrame* out) {
    warp_draw(s, out);
    for (u32 i = 0; i < out->emitter_count; ++i) out->emitters[i].gain *= clampf(s->settings.sfx_volume, 0.0f, 1.0f);
    out->set_master_volume = clampf(s->settings.master_volume, 0.0f, 2.0f);
    out->hide_engine_hud = s->settings.show_debug ? 0 : 1;

    UiInput ui = {};
    ui.mouse_x = in->mouse_x;
    ui.mouse_y = in->mouse_y;
    ui.mouse_moved = absf(in->mouse_x - s->last_mouse_x) + absf(in->mouse_y - s->last_mouse_y) > 0.5f;
    ui.clicked = in->mouse_clicked != 0;
    u32 k = s->ui_keys;
    ui.up = (k & UIK_UP) != 0;
    ui.down = (k & UIK_DOWN) != 0;
    ui.left = (k & UIK_LEFT) != 0;
    ui.right = (k & UIK_RIGHT) != 0;
    ui.accept = (k & UIK_ACCEPT) != 0;
    ui.back = (k & UIK_BACK) != 0;
    ui.screen_w = in->screen_width;
    ui.screen_h = in->screen_height;
    ui.line_h = in->text_line_height;
    ui.char_w = in->text_line_height * 0.55f;
    s->ui_keys = 0;
    s->last_mouse_x = in->mouse_x;
    s->last_mouse_y = in->mouse_y;

    Ui u = {};
    switch (s->menu) {
        case MENU_TITLE: menu_title(s, &u, ui); break;
        case MENU_PAUSE: menu_pause(s, &u, ui); break;
        case MENU_LEVELS: menu_levels(s, &u, ui); break;
        case MENU_SETTINGS: menu_settings(s, &u, ui); break;
        case MENU_BINDS: menu_binds(s, &u, ui); break;
        case MENU_ERASE:
        case MENU_ERASE_CONFIRM: menu_erase(s, &u, ui); break;
        default: break;
    }

    out->menu_open = s->menu != MENU_NONE ? 1 : 0;
    out->capture_mouse = s->request_capture;
    out->quit = s->request_quit;
    out->toggle_fullscreen = s->request_fullscreen;
    out->set_tearless = s->request_tearless;
    out->set_msaa = s->request_msaa;
    out->set_shadows = s->request_shadows;
    s->request_msaa = 0;
    s->request_shadows = -1;
    s->request_capture = s->request_quit = s->request_fullscreen = 0;
    s->request_tearless = -1;
}
