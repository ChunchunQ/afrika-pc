// Button pictures. The game has them in four textures: help_button.dds (16 cells of 32 in its top left corner) and action01 to 03.dds, where each line
// is a picture and its words together ("(o) Get in car"). With an Xbox controller or the keyboard our own pictures (buttons.py) take their place there,
// also while the game runs. The textures come from the player's disc; ours go into the copies in the game's memory.
#include "buttons.hpp"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>

#include "libs/input/cellPad.h"
#include "buttons_art.h"
#include "prompts.hpp"
#include "dxt5.hpp"

extern "C" unsigned char *vm_base;

namespace afrika::buttons {
namespace {
using namespace dxt5;
using Bytes = std::vector<std::uint8_t>;
enum { circle, cross, triangle, square, up, down, left, right, L1, L2, R1, R2, select, start };
struct Place { short x, y; unsigned char button; };      // the middle of the picture
struct Texture {
    std::uint64_t file;                                  // in A.ARC (BLUS-30399), data/lang/eg/dds
    int w, h;                                            // DXT5, one level
    std::vector<Place> lines;                            // none: help_button.dds
    Bytes made[3];                                       // the game's own, Xbox, keyboard
    std::size_t sign = 0;                                // where the 64 bytes are that it is known by
};
std::vector<Place> lines(std::initializer_list<std::pair<int, int>> l, int row = 0) {
    std::vector<Place> v;
    for (const auto &[x, b] : l) v.push_back({short(x), short(15 + 32 * row++), static_cast<unsigned char>(b)});
    return v;
}
Texture g_all[] = {
    {0x3e54e690, 512, 256, {}},
    {0x3bb70010, 512, 512, lines({{292, circle}, {358, circle}, {394, circle}, {390, circle}, {365, cross}, {400, circle}, {370, circle}, {378, circle}, {378, circle}, {398, circle}, {386, circle}, {399, L2}, {350, R2}})},
    {0x3bbb0090, 512, 256, lines({{298, circle}, {342, circle}, {286, circle}, {330, circle}, {292, circle}, {332, circle}, {394, circle}, {406, cross}})},
    {0x3bbd0110, 512, 256, lines({{362, cross}, {330, square}, {314, R1}, {342, triangle}}, 1)},
};
std::mutex g_mutex;
std::atomic<int> g_want{0};                              // 0 auto, 1 PlayStation, 2 Xbox, 3 keyboard
std::atomic<bool> g_new{false};                          // read again: a new copy somewhere

int kind() {
    if (g_want) return g_want;
    const int k = cellPad_host_kind(0);
    return k == CELL_PAD_HOST_NONE ? 3 : k == CELL_PAD_HOST_XBOX ? 2 : 1;
}
int which() { return kind() - 1; }

// One of our 32 x 32 pictures instead of the one around (x, y): what is behind it comes from its left and right side in the same line.
constexpr int kHalf = 14;
constexpr float kScale = 0.88f;
void replace(Bytes &t, int w, const Place &p, const std::vector<Rgba> &art) {
    const auto block = [&](int bx, int by) { return t.data() + (std::size_t(by) * (w / 4) + bx) * 16; };
    const auto pixel = [&](int x, int y) { Rgba b[16]; unpack(block(x / 4, y / 4), b); return b[y % 4 * 4 + x % 4]; };
    const int x0 = p.x - kHalf - 1, x1 = p.x + kHalf + 1, y0 = p.y - kHalf + 1, y1 = p.y + kHalf - 1;
    std::vector<Rgba> side;
    for (int y = y0; y <= y1; ++y) side.push_back(pixel(x0, y)), side.push_back(pixel(x1, y));
    const auto ours = [&](int x, int y) {                // its colour here, 4 x 4 looks
        float s[4] = {};
        for (int k = 0; k < 16; ++k) {
            const float u = 16 + (x - p.x + (k % 4 + 0.5f) / 4) / kScale, v = 16 + (y - p.y + (k / 4 + 0.5f) / 4) / kScale;
            if (u < 0 || v < 0 || u >= 32 || v >= 32) continue;
            const float *c = art[(p.button / 4 * 32 + int(v)) * 128 + p.button % 4 * 32 + int(u)].c;
            for (int j = 0; j < 3; ++j) s[j] += c[j] * c[3];
            s[3] += c[3];
        }
        for (int j = 0; j < 3; ++j) s[j] = s[3] > 0 ? s[j] / s[3] : 0;
        return Rgba{{s[0], s[1], s[2], s[3] / 16}};
    };
    for (int by = y0 / 4; by <= y1 / 4; ++by) for (int bx = (x0 + 1) / 4; bx <= (x1 - 1) / 4; ++bx) {
        Rgba b[16];
        unpack(block(bx, by), b);
        for (int i = 0; i < 16; ++i) {
            const int x = bx * 4 + i % 4, y = by * 4 + i / 4;
            if (x <= x0 || x >= x1 || y < y0 || y > y1) continue;
            const Rgba &l = side[(y - y0) * 2], &r = side[(y - y0) * 2 + 1], o = ours(x, y);
            const float g = float(x - x0) / float(x1 - x0), back = l.c[3] + (r.c[3] - l.c[3]) * g, a = o.c[3] / 255, all = a + back / 255 * (1 - a);
            for (int j = 0; j < 3; ++j) b[i].c[j] = all > 0 ? o.c[j] * a / all : 0;      // the ground is black
            b[i].c[3] = all * 255;
        }
        pack(b, block(bx, by));
    }
}
const std::vector<Rgba> &art(int k) {
    static std::vector<Rgba> v[2];
    std::vector<Rgba> &a = v[k - 2];
    if (a.empty()) {
        a.resize(128 * 128);
        const auto *d = reinterpret_cast<const std::uint8_t *>(k == 2 ? kXbox : kKeyboard);
        for (int i = 0; i < 32 * 32; ++i) {
            Rgba b[16];
            unpack(d + i * 16, b);
            for (int j = 0; j < 16; ++j) a[(i / 32 * 4 + j / 4) * 128 + i % 32 * 4 + j % 4] = b[j];
        }
    }
    return a;
}
void make(Texture &t) {                                  // from made[0]
    for (int k = 2; k <= 3; ++k) {
        Bytes &m = t.made[k - 1] = t.made[0];
        if (t.lines.empty())
            for (int y = 0; y < 32; ++y) std::memcpy(m.data() + std::size_t(y) * t.w * 4, reinterpret_cast<const std::uint8_t *>(k == 2 ? kXbox : kKeyboard) + y * 512, 512);
        for (const Place &p : t.lines) replace(m, t.w, p, art(k));
    }
    int best = 0;                                        // the place with the most different bytes in each of them
    for (std::size_t o = 0; o + 64 <= t.made[0].size(); o += 64) {
        int least = 64;
        for (const Bytes &m : t.made) {
            bool seen[256] = {};
            int n = 0;
            for (int i = 0; i < 64; ++i) n += !std::exchange(seen[m[o + i]], true);
            least = std::min(least, n);
        }
        if (least > best) best = least, t.sign = o;
    }
}

// Every copy in the game's memory, main and the RSX's.
int put_all(int k) {
    int n = 0;
    for (const auto &[from, to] : {std::pair<std::uint64_t, std::uint64_t>{0x10000000, 0x50000000}, {0xC0000000, 0xD0000000}}) {
        for (std::uint64_t a = from; a < to;) {
            MEMORY_BASIC_INFORMATION m;
            if (!VirtualQuery(vm_base + a, &m, sizeof m)) break;
            const std::uint64_t end = std::min<std::uint64_t>(to, std::uint64_t(static_cast<std::uint8_t *>(m.BaseAddress) - vm_base) + m.RegionSize);
            if (m.State == MEM_COMMIT && !(m.Protect & (PAGE_NOACCESS | PAGE_GUARD)))
                for (std::uint64_t p = (a + 15) & ~15ull; p + 64 <= end; p += 16) {
                    std::uint64_t v;
                    std::memcpy(&v, vm_base + p, 8);
                    for (const Texture &t : g_all) {
                        if (t.made[0].empty()) continue;
                        bool sign = false;
                        for (const Bytes &b : t.made) sign |= !std::memcmp(&v, &b[t.sign], 8) && !std::memcmp(vm_base + p, &b[t.sign], 64);
                        if (!sign) continue;
                        const std::size_t size = t.made[0].size();
                        if (p < from + t.sign || p - t.sign + size > to) continue;
                        std::uint8_t *d = vm_base + p - t.sign;
                        bool one = false;                // whole, and one of ours
                        for (const Bytes &b : t.made) one |= !std::memcmp(d, b.data(), size);
                        if (!one) continue;
                        const Bytes &b = t.made[k];
                        for (std::size_t i = 0; i < size; i += 4096)     // only pages that change: each one written is sent to the card again
                            if (std::memcmp(d + i, &b[i], std::min<std::size_t>(4096, size - i))) std::memcpy(d + i, &b[i], std::min<std::size_t>(4096, size - i));
                        ++n;
                    }
                }
            a = end;
        }
    }
    return n;
}
void watch() {
    int now = -1, again = 0;
    for (;; Sleep(400)) {
        const int k = which();
        prompts::show(kind());
        if (g_new.exchange(false)) again = 12;             // it goes from the reader's buffer to its place a little later
        if (k == now && !again) continue;
        std::lock_guard<std::mutex> l(g_mutex);
        const int n = put_all(k);
        if (again) --again;
        if (k != now && n) { std::fprintf(stderr, "[buttons] %s in %d places\n", k % 3 == 0 ? "PlayStation" : k % 3 == 1 ? "Xbox" : "keyboard", n); now = k; }
    }
}
}  // namespace

bool has(std::uint64_t file) {
    for (const Texture &t : g_all) if (t.file == file) return true;
    return false;
}
void set(const std::string &v) { g_want = v == "playstation" ? 1 : v == "xbox" ? 2 : v == "keyboard" ? 3 : 0; }

// words.cpp hands over each piece that was read: `at` in the archive. The game reads a texture whole.
void after_read(std::uint64_t at, std::uint8_t *p, std::size_t n) {
    for (Texture &t : g_all) {
        const std::size_t size = std::size_t(t.w) * t.h;
        if (at > t.file || at + n < t.file + 128 + size) continue;
        std::uint8_t *d = p + (t.file - at);
        std::uint32_t wh[2];
        std::memcpy(wh, d + 12, 8);
        if (std::memcmp(d, "DDS ", 4) || std::memcmp(d + 84, "DXT5", 4) || int(wh[0]) != t.h || int(wh[1]) != t.w) continue;
        std::lock_guard<std::mutex> l(g_mutex);
        Bytes own;
        own.assign(d + 128, d + 128 + size);
        if (t.made[0] != own) { t.made[0] = std::move(own); make(t); }
        std::memcpy(d + 128, t.made[which()].data(), size);
        g_new = true;
        static const bool once = [] { std::thread(watch).detach(); return true; }();
        (void)once;
    }
}
}  // namespace afrika::buttons
