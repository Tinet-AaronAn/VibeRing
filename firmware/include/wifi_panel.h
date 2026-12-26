#pragma once

#include "settings.h"
#include "ui_layout.h"

namespace dial { struct Face; }

namespace wifi_panel {
using dial::Box;
constexpr int pageSize = 3;
constexpr Box tabs[] = {{-110,-131,102,45,20}, {0,-131,106,45,20}, {110,-131,102,45,20}};
constexpr Box rows[] = {{0,-63,350,74,25}, {0,18,350,74,25}, {0,99,348,74,25}};
constexpr Box prev = {-70,168,130,50,25}, next = {70,168,130,50,25};
constexpr Box actions[] = {{0,-72,294,66,27}, {0,1,294,66,27},
                           {0,74,294,66,27}, {0,147,266,66,27}};
constexpr Box submit = {0,164,210,64,30};
constexpr Box keepEditing = {0,0,284,66,30}, discardPassword = {0,84,284,66,30};
constexpr Box tools[] = {{-130,99,80,44,14}, {-44,99,82,44,14},
                         {44,99,82,44,14}, {130,99,80,44,14}};

// The first row fits within the 466 px circle even with the idle pixel shift.
inline Box keyBox(int row, int column, int count) {
    return {(2*column-count+1)*20, -51 + row*50, 38, 46, 11};
}

struct Keyboard {
    enum Control { Shift, Layout, Space, Erase, Back, Connect, Controls };
    enum class Result { Stay, Return, Join };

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

    bool selected(Control control) const { return focus == keyCount() + control; }
    bool canJoin() const { return length >= 8; }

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
        focus = (focus + 1) % (keyCount() + Controls);
    }
    Result commit() {
        // A layout switch can change the number of characters. Keep the
        // same control selected rather than jumping to a neighbouring key.
        switch (focus - keyCount()) {
        case Shift:
            upper = !upper;
            focus = keyCount() + Shift;
            break;
        case Layout:
            symbols = !symbols;
            upper = false;
            focus = keyCount() + Layout;
            break;
        case Space: append(' '); break;
        case Erase: erase(); break;
        case Back: return Result::Return;
        case Connect: return canJoin() ? Result::Join : Result::Stay;
        default:
            if (const char c = keyAt(focus)) append(c);
        }
        return Result::Stay;
    }
    Result tap(int x, int y) {
        for (int i = 0; i < Controls; ++i) {
            if (i == Back) continue;  // Physical focus only; touch uses a right swipe.
            const Box box = i == Connect ? submit : tools[i];
            if (box.contains(x,y)) {
                focus = keyCount() + i;
                return commit();
            }
        }
        int idx = 0;
        for (int i = 0; i < 3; ++i) {
            const int count = strlen(row(i));
            for (int j = 0; j < count; ++j, ++idx) {
                if (keyBox(i,j,count).contains(x,y)) {
                    focus = idx;
                    return commit();
                }
            }
        }
        return Result::Stay;
    }
};

void open();
void close();
bool active();
bool editingPassword();
bool confirmingDelete();
bool tick(uint32_t now);
void input(settings::Event event, int x, int y, uint32_t now);
void draw(dial::Face& face);
}  // namespace wifi_panel
