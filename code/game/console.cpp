// Debug console (handoff "Debug tools: console with tunable variables"). Included into
// game_main.cpp. ` (the key left of 1) opens it; while it is open, keys type into it instead of
// moving the player.
//
//   <key> <value>       set any tuning value live, e.g. "jump_velocity 9.5" (or file.key value)
//   <key>               show its value
//   list [text]         every tuning value whose name contains text
//   map <n>             switch map (0 flat, 1 planets, 2 orbit, 3 garden, 4 bosses ...)
//   god                 toggle invulnerability
//   respawn, noclip     as the R and N keys
//   help
//
// Values set here last until the .cfg file is saved again (they are not written back).
// It reuses the tuning bindings: apply_tuning captures them instead of applying when asked.


static const char* g_console_files[] = {"movement.cfg", "camera.cfg", "scene.cfg", "powerups.cfg"};

static void console_print(ConsoleState* c, const char* fmt, ...) {
    char buf[120];
    va_list args;
    va_start(args, fmt);
    vsnprintf(buf, sizeof(buf), fmt, args);
    va_end(args);
    if (c->line_count == CONSOLE_LINES) {
        for (u32 i = 1; i < CONSOLE_LINES; ++i) memcpy(c->lines[i - 1], c->lines[i], sizeof(c->lines[i]));
        c->line_count -= 1;
    }
    str_format(c->lines[c->line_count++], sizeof(c->lines[0]), "%s", buf);
    LOGI("console: %s", buf);
}

// Every binding of a tuning file (captured through on_tuning). Returns the count.
static u32 console_bindings(GameMemory* memory, GameState* s, const char* file, CfgBinding* out, u32 cap) {
    s->tuning_capture = out;
    s->tuning_capture_cap = cap;
    s->tuning_capture_count = 0;
    on_tuning(memory, file, "", 0);
    s->tuning_capture = nullptr;
    return s->tuning_capture_count;
}

static void console_execute(GameMemory* memory, GameState* s, ConsoleState* c, const char* line) {
    char word[64] = {}, arg[64] = {};
    sscanf(line, "%63s %63s", word, arg);
    if (!word[0]) return;
    console_print(c, "> %s", line);
    if (strcmp(word, "help") == 0) {
        console_print(c, "<key> <value> sets a tuning value; <key> shows it; list [text]; map <n>; god; respawn; noclip");
        return;
    }
    if (strcmp(word, "god") == 0) {
        s->god = !s->god;
        console_print(c, "god mode %s", s->god ? "on" : "off");
        return;
    }
    if (strcmp(word, "map") == 0) {
        u32 n = (u32)atoi(arg);
        if (n >= MAP_COUNT) {
            console_print(c, "maps 0..%u", MAP_COUNT - 1);
            return;
        }
        s->map_id = n;
        build_world(s);
        s->mode = MODE_PLAY;
        spawn_player(s);
        start_recording(s);
        console_print(c, "map %s", map_name(n));
        return;
    }
    if (strcmp(word, "respawn") == 0 || strcmp(word, "noclip") == 0) {
        s->console_key = word[0] == 'r' ? 'R' : 'N';
        return;
    }
    bool listing = strcmp(word, "list") == 0;
    const char* want = listing ? arg : word;
    const char* dot = strchr(want, '.');
    char file_filter[32] = {};
    if (!listing && dot && strstr(want, ".cfg.")) {  // file.cfg.key
        u32 n = (u32)(strstr(want, ".cfg.") - want) + 4;
        str_format(file_filter, sizeof(file_filter), "%.*s", n, want);
        want = want + n + 1;
    }
    u32 shown = 0;
    for (u32 f = 0; f < ARRAY_COUNT(g_console_files); ++f) {
        if (file_filter[0] && strcmp(file_filter, g_console_files[f]) != 0) continue;
        CfgBinding b[96];
        u32 n = console_bindings(memory, s, g_console_files[f], b, ARRAY_COUNT(b));
        for (u32 i = 0; i < n; ++i) {
            bool match = listing ? (!want[0] || strstr(b[i].key, want) != nullptr) : strcmp(b[i].key, want) == 0;
            if (!match) continue;
            if (!listing && arg[0]) {
                char text[160];
                str_format(text, sizeof(text), "%s = %s\n", b[i].key, arg);
                s->tuning_partial = true;
                on_tuning(memory, g_console_files[f], text, strlen(text));
                s->tuning_partial = false;
                console_print(c, "%s.%s = %g", g_console_files[f], b[i].key, (f64)*b[i].value);
                return;
            }
            if (shown < 40) console_print(c, "%s.%s = %g", g_console_files[f], b[i].key, (f64)*b[i].value);
            shown += 1;
        }
    }
    if (!shown) console_print(c, listing ? "nothing matches '%s'" : "unknown command or value '%s' (try help, list)", want);
    else if (shown > 40) console_print(c, "... %u more (narrow it: list <text>)", shown - 40);
}

// Typing. Returns true if the console consumed this tick's keys (the player then stands still).
static bool console_tick(GameMemory* memory, GameState* s, ConsoleState* c, const TickInput* in) {
    const u32 KEY_TILDE = 0xC0, KEY_BACK = 0x08, KEY_ENTER = 0x0D, KEY_UP = 0x26;
    if (in->key_pressed[KEY_TILDE]) {
        c->open = !c->open;
        return true;
    }
    if (!c->open) return false;
    bool shift = in->key_down[0x10];
    for (u32 vk = 0; vk < 256; ++vk) {
        if (!in->key_pressed[vk]) continue;
        char ch = 0;
        if (vk >= 'A' && vk <= 'Z') ch = (char)(vk - 'A' + 'a');
        else if (vk >= '0' && vk <= '9') ch = (char)vk;
        else if (vk == ' ') ch = ' ';
        else if (vk == 0xBE) ch = '.';                  // VK_OEM_PERIOD
        else if (vk == 0xBD) ch = shift ? '_' : '-';    // VK_OEM_MINUS
        else if (vk == 0x6E) ch = '.';                  // numpad .
        else if (vk >= 0x60 && vk <= 0x69) ch = (char)('0' + vk - 0x60);
        if (ch && c->len + 1 < sizeof(c->input)) {
            c->input[c->len++] = ch;
            c->input[c->len] = 0;
        } else if (vk == KEY_BACK && c->len) {
            c->input[--c->len] = 0;
        } else if (vk == KEY_UP) {
            str_format(c->input, sizeof(c->input), "%s", c->last);
            c->len = (u32)strlen(c->input);
        } else if (vk == KEY_ENTER) {
            str_format(c->last, sizeof(c->last), "%s", c->input);
            console_execute(memory, s, c, c->input);
            c->len = 0;
            c->input[0] = 0;
        }
    }
    return true;
}

static void console_draw(const ConsoleState* c, const EngineApi* e, const FrameInput* in) {
    if (!c->open) return;
    f32 lh = in->text_line_height;
    f32 x = 12.0f * (lh / 16.0f);
    f32 y = in->screen_height * 0.55f;
    for (u32 i = 0; i < c->line_count; ++i) e->draw_text(x, y + lh * (f32)i, V4(0.8f, 0.9f, 1.0f, 0.95f), c->lines[i]);
    char prompt[128];
    str_format(prompt, sizeof(prompt), "] %s_", c->input);
    e->draw_text(x, y + lh * (f32)(c->line_count + 0.5f), V4(1, 1, 0.6f, 1), prompt);
}
