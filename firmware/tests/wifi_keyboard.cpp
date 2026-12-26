#include "wifi_panel.h"
#include <cassert>
#include <vector>

using namespace wifi_panel;

static void checkButtons(const std::vector<Box>& controls) {
    for (int y = -233; y <= 233; ++y) {
        for (int x = -233; x <= 233; ++x) {
            int hits = 0;
            for (const auto& b : controls) hits += b.contains(x,y);
            assert(hits <= 1);
            if (hits) assert(x*x+y*y < 226*226);
        }
    }
}

int main() {
    checkButtons({tabs[0], tabs[1], tabs[2], rows[0], rows[1], rows[2], prev, next});
    checkButtons({actions[0], actions[1], actions[2], actions[3]});
    checkButtons({keepEditing, discardPassword});
    assert(rows[2].h >= 74 && actions[3].h >= 66 && submit.w >= 210);
    Keyboard keyboard;
    assert(keyboard.tap(-74, 132) == Keyboard::Result::Stay);
    keyboard.clear();
    auto tap = [&](Box b) { return keyboard.tap(b.x, b.y); };
    bool seen[128] = {};
    for (int layout = 0; layout < 4; ++layout) {
        std::vector<Box> controls = {submit, tools[0], tools[1], tools[2], tools[3]};
        assert(keyboard.upper == bool(layout&1) && keyboard.symbols == bool(layout&2));
        for (int i = 0; i < 3; ++i) {
            const char* keys = keyboard.row(i);
            const int n = strlen(keys);
            for (int j = 0; j < n; ++j) {
                controls.push_back(keyBox(i,j,n));
                tap(controls.back());
                assert(keyboard.length == 1 && keyboard.text[0] == keys[j]);
                seen[unsigned(keys[j])] = true;
                tap(tools[3]);
                assert(!keyboard.length && !keyboard.text[0]);
            }
        }
        checkButtons(controls);
        // All four layouts traverse every character and all six controls.
        keyboard.focus = 0;
        for (int i = 0; i < keyboard.keyCount() + Keyboard::Controls; ++i) {
            assert(keyboard.focus == i);
            keyboard.nextKey();
        }
        assert(keyboard.focus == 0);
        tap(tools[layout & 1 ? 1 : 0]);
    }
    for (int c = 33; c <= 126; ++c) assert(seen[c]);
    for (int i = 0; i < 70; ++i) tap(tools[2]);
    assert(keyboard.length == 63 && keyboard.text[62] == ' ' && keyboard.text[63] == 0);
    keyboard.clear();
    for (char c : keyboard.text) assert(!c);
    assert(!keyboard.length && !keyboard.symbols && !keyboard.upper && !keyboard.focus);

    // A/B key stepping and committing across rows and wrap-around.
    keyboard.commit();
    assert(keyboard.length == 1 && keyboard.text[0] == 'q');
    keyboard.nextKey();
    keyboard.commit();
    assert(keyboard.length == 2 && keyboard.text[1] == 'w');
    for (int i = 0; i < 9; ++i) keyboard.nextKey();
    keyboard.commit();
    assert(keyboard.length == 3 && keyboard.text[2] == 'a');
    for (int i = 0; i < 16; ++i) keyboard.nextKey();
    assert(keyboard.selected(Keyboard::Shift));
    keyboard.commit();
    assert(keyboard.upper && keyboard.selected(Keyboard::Shift));
    keyboard.nextKey();
    assert(keyboard.selected(Keyboard::Layout));
    keyboard.commit();
    assert(keyboard.symbols && !keyboard.upper && keyboard.selected(Keyboard::Layout));
    keyboard.nextKey();
    assert(keyboard.selected(Keyboard::Space));
    keyboard.commit();
    assert(!strcmp(keyboard.text, "qwa "));
    keyboard.nextKey();
    assert(keyboard.selected(Keyboard::Erase));
    keyboard.commit();
    assert(!strcmp(keyboard.text, "qwa"));
    keyboard.nextKey();
    assert(keyboard.commit() == Keyboard::Result::Return);
    keyboard.nextKey();
    assert(keyboard.selected(Keyboard::Connect));
    assert(keyboard.commit() == Keyboard::Result::Stay);
    keyboard.nextKey();
    assert(keyboard.focus == 0);
    for (int i = 0; i < 5; ++i) keyboard.commit();
    assert(tap(submit) == Keyboard::Result::Join && keyboard.selected(Keyboard::Connect));
    assert(keyboard.tap(-74, 159) == Keyboard::Result::Join && keyboard.selected(Keyboard::Connect));

    // Page switches between the 27- and 25-character symbol layouts.
    assert(keyboard.keyCount() == 27);
    tap(tools[0]);
    assert(keyboard.keyCount() == 25 && keyboard.selected(Keyboard::Shift));
    keyboard.commit();
    assert(keyboard.keyCount() == 27 && keyboard.selected(Keyboard::Shift));
}
