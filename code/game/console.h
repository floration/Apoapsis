#pragma once
// Debug console state (game/console.cpp).

#define CONSOLE_LINES 10

struct ConsoleState {
    bool open;
    char input[96];
    u32 len;
    char last[96];
    char lines[CONSOLE_LINES][120];
    u32 line_count;
};
