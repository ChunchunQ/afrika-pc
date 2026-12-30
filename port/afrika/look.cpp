// Keyboard and mouse. The mouse turns the view itself, by its own way and not as a stick that is held: through the viewfinder and the binoculars
// it goes in where the game keeps its stick (a number that may be far more than a full stick), on foot it turns the player, in the jeep the
// place the camera looks from. Afrika's cameras follow softly; while the mouse moves they follow at once.
#include "look.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include "libs/input/cellPad.h"
#include "../input/kbm.hpp"
#include "ppu_recomp.h"

extern "C" int g_pad_half_press;                         // cellPad.c

namespace afrika::look {
namespace kbm = nobk::kbm;
namespace {
constexpr float kDegree = 57.29578f;
std::atomic<ULONGLONG> g_finder{0}, g_glasses{0}, g_menu{0}, g_walk{0};     // when the game last did each
std::atomic<float> g_speed{1}, g_up{1};
bool now(const std::atomic<ULONGLONG> &t) { return GetTickCount64() - t < 500; }

float get(std::uint32_t a) { const std::uint32_t b = vm_read32(a); float f; std::memcpy(&f, &b, 4); return f; }
void put(std::uint32_t a, float f) { std::uint32_t b; std::memcpy(&b, &f, 4); vm_write32(a, b); }
double seconds() { LARGE_INTEGER c, f; QueryPerformanceCounter(&c); QueryPerformanceFrequency(&f); return double(c.QuadPart) / double(f.QuadPart); }
float around(float a) { return std::remainder(a, 2 * 3.14159265f); }

// What the mouse did since the last call, in degrees: right and up are more. 0.05 for a step of its own.
void take(float &x, float &y) {
    kbm::take(x, y);
    x *= 0.05f * g_speed; y *= -0.05f * g_speed * g_up;
}

// Any keys do what they always do; the mouse's buttons and wheel do what fits.
void poll(kbm::State &s) {
    const bool finder = now(g_finder), glasses = now(g_glasses), menu = now(g_menu) && !finder && !glasses;
    if (kbm::down(VK_LBUTTON)) s.buttons |= finder ? CELL_PAD_CTRL_R1 : CELL_PAD_CTRL_CROSS;
    if (kbm::down(VK_RBUTTON)) s.buttons |= menu ? CELL_PAD_CTRL_CIRCLE : glasses ? CELL_PAD_CTRL_R1 : CELL_PAD_CTRL_SQUARE;
    const bool shift = kbm::down(VK_SHIFT);
    if (shift && !finder) s.amount = 0.55f;              // slowly, not to scare anything away
    static int held = 0;                                 // the shutter half down: Shift alone, and the whole way with it stays whole
    if (finder && shift && !(s.buttons & (CELL_PAD_CTRL_R1 | CELL_PAD_CTRL_CIRCLE))) { s.buttons |= CELL_PAD_CTRL_R1; held = 1; } else held = 0;
    g_pad_half_press = held;
    static int wheel = 0;                                // in a menu a step of the wheel is a press of up or down
    static ULONGLONG next = 0, end = 0;
    static bool up = false;
    if (finder || glasses) { wheel = 0; return; }        // sticks() has it
    wheel = std::clamp(wheel + kbm::wheel(), -4, 4);
    const ULONGLONG t = GetTickCount64();
    if (!menu) wheel = 0;
    if (wheel && t >= next) { up = wheel > 0; wheel += up ? -1 : 1; end = t + 60; next = t + 120; }
    if (t < end) s.buttons |= up ? CELL_PAD_CTRL_UP : CELL_PAD_CTRL_DOWN;
}
}  // namespace

void start() {
    kbm::Config c;
    c.keys = {{'E', CELL_PAD_CTRL_CROSS}, {VK_SPACE, CELL_PAD_CTRL_CROSS}, {'Q', CELL_PAD_CTRL_CIRCLE}, {VK_BACK, CELL_PAD_CTRL_CIRCLE}, {VK_ESCAPE, CELL_PAD_CTRL_CIRCLE},
              {'R', CELL_PAD_CTRL_SQUARE}, {'F', CELL_PAD_CTRL_TRIANGLE}, {'Z', CELL_PAD_CTRL_L1}, {'C', CELL_PAD_CTRL_R1}, {VK_MBUTTON, CELL_PAD_CTRL_R1},
              {'1', CELL_PAD_CTRL_L2}, {'2', CELL_PAD_CTRL_R2}, {'V', CELL_PAD_CTRL_L3}, {'B', CELL_PAD_CTRL_R3}, {VK_TAB, CELL_PAD_CTRL_SELECT}, {VK_RETURN, CELL_PAD_CTRL_START},
              {VK_UP, CELL_PAD_CTRL_UP}, {VK_DOWN, CELL_PAD_CTRL_DOWN}, {VK_LEFT, CELL_PAD_CTRL_LEFT}, {VK_RIGHT, CELL_PAD_CTRL_RIGHT}};
    c.poll = poll;
    kbm::start(c);
}
void speed(int percent) { g_speed = float(percent) / 100; }
void upside_down(bool on) { g_up = on ? -1.0f : 1.0f; }
}  // namespace afrika::look

using namespace afrika::look;

extern "C" void nobk_afrika_finder(ppu_context *) { g_finder = GetTickCount64(); }         // the script draws the viewfinder, the binoculars
extern "C" void nobk_afrika_binoculars(ppu_context *) { g_glasses = GetTickCount64(); }

extern "C" void nobk_afrika_menu(ppu_context *) { g_menu = GetTickCount64(); }             // PadOK() of the menus' script

// The game has made numbers of the pad's sticks, once for each picture: -1 to 1 at +0x24 (left, right, then up and down of each). A full left stick
// turns the viewfinder by 48 degrees a second at its widest (56 degrees high) and by less the closer it is, so the mouse feels the same at every zoom.
extern "C" void nobk_afrika_sticks(ppu_context *ctx) {
    const std::uint32_t pad = vm_read32(std::uint32_t(ctx->gpr[31]) + 0xD0);
    static double last = 0;
    const double t = seconds();
    const float dt = float(std::clamp(t - last, 0.002, 0.1));
    last = t;
    if (!now(g_finder) && !now(g_glasses)) {
        if (!now(g_walk)) { float x, y; take(x, y); }      // a menu, a film: gone
        return;
    }
    float x, y;
    take(x, y);
    if (x || y) { put(pad + 0x24, get(pad + 0x24) + x / (48 * dt)); put(pad + 0x28, get(pad + 0x28) - y / (48 * dt)); }
    static float zoom = 0;                               // seconds of the right stick to go: up is closer
    if (const int n = nobk::kbm::wheel()) zoom = std::clamp((n > 0) == (zoom >= 0) ? zoom + n * 0.25f : n * 0.25f, -1.5f, 1.5f);
    if (zoom) {
        put(pad + 0x30, zoom > 0 ? -1.0f : 1.0f);
        zoom = std::fabs(zoom) <= dt ? 0 : zoom - std::copysign(dt, zoom);
    }
}

// The two outside cameras (on foot, in the jeep), before they take the right stick: r3 the camera, f3 its up and down.
extern "C" void nobk_afrika_turn(ppu_context *ctx) {
    const std::uint32_t c = std::uint32_t(ctx->gpr[3]);
    const float dt = std::clamp(float(ctx->fpr[1]), 0.001f, 0.1f);
    static std::uint32_t camera = 0;
    static float soft = 0, ours = 0, high = 0, since = 9;  // the camera's own softness, what we made of it, up and down on foot, seconds without the mouse
    if (c != camera) { camera = c; soft = get(c + 0x170); ours = soft; high = 0; since = 9; }
    g_walk = GetTickCount64();
    float x, y;
    take(x, y);
    since = x || y ? 0 : since + dt;
    if (const float s = get(c + 0x170); s != ours) soft = s;
    const float fast = std::max(soft, std::min(18.0f, 0.3f / dt)), w = std::clamp(1.3f - since * 2, 0.0f, 1.0f);
    ours = soft + (fast - soft) * w;
    put(c + 0x170, ours);
    const bool jeep = vm_read8(c + 0x31C) != 0;
    if (jeep) {
        if (x) put(c + 0x148, around(get(c + 0x148) - x / kDegree));
        const float p = get(c + 0x144);
        if (y) put(c + 0x144, std::clamp(p + y / kDegree, -25 / kDegree, 25 / kDegree));
        else if (since > 1 && std::fabs(float(ctx->fpr[2])) > 0.05f) put(c + 0x144, p * std::exp(-3 * dt));      // the pad is back: so is its height
        return;
    }
    const std::uint32_t player = std::uint32_t(ctx->gpr[31]);
    if (x) for (const std::uint32_t a : {player + 0x30, player + 0x288}) put(a, around(get(a) - x / kDegree));
    high = std::clamp(high + y, -25.0f, 14.0f);         // lower and the camera is in the grass
    if (since > 1 && std::fabs(float(ctx->fpr[3])) > 0.05f) high *= std::exp(-3 * dt);
    put(c + 0x144, high / kDegree);
}
