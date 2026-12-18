#pragma once

#include "settings.h"
#include "ui_layout.h"

namespace dial { struct Face; }

namespace wifi_panel {
using dial::Box;
constexpr int pageSize = 3;
constexpr Box tabs[] = {{-110,-131,102,45,20}, {0,-131,106,45,20}, {110,-131,102,45,20}};
constexpr Box rows[] = {{0,-67,350,62,21}, {0,1,350,62,21}, {0,69,350,62,21}};
constexpr Box listBack = {0,151,110,50,24};
constexpr Box prev = {-104,142,82,48,21}, next = {104,142,82,48,21};
constexpr Box actions[] = {{0,-80,286,50,22}, {0,-23,286,50,22},
                           {0,34,286,50,22}, {0,91,286,50,22}};
constexpr Box back = {0,157,152,52,24};
constexpr Box cancel = {-71,159,130,48,20}, submit = {71,159,130,48,20};
constexpr Box tools[] = {{-130,99,80,44,14}, {-44,99,82,44,14},
                         {44,99,82,44,14}, {130,99,80,44,14}};

// The first row fits within the 466 px circle even with the idle pixel shift.
inline Box keyBox(int row, int column, int count) {
    return {(2*column-count+1)*20, -51 + row*50, 38, 46, 11};
}

struct Keyboard {
    char text[64] = {};
    unsigned length = 0;
    bool upper = false, symbols = false;
    int focus = 0;

    const char* row(int i) const {
        static const char* const keys[][3] = {
            {"qwertyuiop", "asdfghjkl", "zxcvbnm"},
            {"QWERTYUIOP", "ASDFGHJKL", "ZXCVBNM"},
            {"1234567890", "!@#$%^&*()", "-_+=:;?"},
            {"1234567890", "[]{}<>/\\|", "~`'\",."}
        };
        return keys[(symbols ? 2 : 0) + upper][i];
    }

    int keyCount() const {
        return strlen(row(0)) + strlen(row(1)) + strlen(row(2));
    }

    char keyAt(int index) const {
        if (index < 0) return 0;
        for (int i = 0; i < 3; ++i) {
            const char* line = row(i);
            const int count = strlen(line);
            if (index < count) return line[index];
            index -= count;
        }
        return 0;
    }

    void clampFocus() {
        const int total = keyCount();
        if (!total || focus < 0 || focus >= total) focus = 0;
    }

    void clear() {
        volatile char* p = text;
        for (unsigned i = 0; i < sizeof(text); ++i) p[i] = 0;
        upper = symbols = false;
        length = 0;
        focus = 0;
    }
    void append(char c) {
        if (length < sizeof(text)-1) text[length++] = c;
    }
    void erase() {
        if (length) text[--length] = 0;
    }
    void nextKey() {
        const int total = keyCount();
        if (total) focus = (focus + 1) % total;
    }
    void commit() {
        const char c = keyAt(focus);
        if (c) append(c);
    }
    void tap(int x, int y, uint32_t) {
        if (tools[0].contains(x,y)) {
            upper = !upper;
            clampFocus();
        } else if (tools[1].contains(x,y)) {
            symbols = !symbols;
            upper = false;
            clampFocus();
        } else if (tools[2].contains(x,y)) append(' ');
        else if (tools[3].contains(x,y)) erase();
        else {
            int idx = 0;
            for (int i = 0; i < 3; ++i) {
                const char* line = row(i);
                const int count = strlen(line);
                for (int j = 0; j < count; ++j, ++idx) {
                    if (keyBox(i,j,count).contains(x,y)) {
                        focus = idx;
                        return append(line[j]);
                    }
                }
            }
        }
    }
};

void open();
void close();
bool active();
bool tick(uint32_t now);
void input(settings::Event event, int x, int y, uint32_t now);
void draw(dial::Face& face);
}  // namespace wifi_panel
