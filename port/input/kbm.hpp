// Keyboard and mouse for a PS3 game, in place of cellPad's few keys: the port says which key or mouse button is which button of the pad, asks
// for the mouse's way as numbers (raw input: no pointer speed, no edge of the screen), and gives them to the game where it reads its sticks.
#pragma once
#include <cstdint>
#include <vector>

namespace nobk::kbm {
struct Key { int vk; std::uint16_t button; };            // CELL_PAD_CTRL_*; the mouse's buttons are keys too (VK_LBUTTON ...)
struct State {                                           // what goes to the pad: the port may change it
    std::uint16_t buttons = 0;
    bool forward = false, back = false, left = false, right = false;      // the left stick
    float amount = 1;                                    // how far
};
struct Config {
    std::vector<Key> keys;
    int forward = 'W', back = 'S', left = 'A', right = 'D';
    void (*poll)(State &) = nullptr;                     // every few ms while the window has the focus
};
void start(const Config &c);
void block(bool on);                                     // a panel is open: the pointer is its own
bool active();                                           // the window has the focus and nothing blocks
bool down(int vk);
void take(float &dx, float &dy);                         // the way since the last call, in the mouse's own steps
int wheel();                                             // whole notches since the last call; up is more
}  // namespace nobk::kbm
