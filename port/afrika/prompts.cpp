// The buttons that the game's lines name ("Press the (square) button to point the camera"): in the words of what the player holds, as the button
// pictures are (buttons.cpp), also while the game runs. The lines are in its text tables (.rxtb), which the game reads whole and keeps.
#include "prompts.hpp"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <vector>

#include "prompts_text.hpp"

namespace afrika::prompts {
namespace {
struct Line { std::uint8_t *at; std::string was, now; };
std::mutex g_mutex;
std::vector<Line> g_lines;
int g_kind = 1;

bool there(const std::uint8_t *p) {
    MEMORY_BASIC_INFORMATION m;
    return VirtualQuery(p, &m, sizeof m) && m.State == MEM_COMMIT && !(m.Protect & (PAGE_NOACCESS | PAGE_GUARD));
}
void write(Line &l) {
    const std::string s = say(l.was, g_kind);
    std::memcpy(l.at, s.c_str(), s.size());
    std::memset(l.at + s.size(), 0, l.was.size() - s.size());
    l.now = s;
}
void table(std::uint8_t *p, std::size_t n) {
    std::uint32_t size, first = ~0u;
    std::uint16_t records, places;
    std::memcpy(&records, p + 8, 2); std::memcpy(&places, p + 10, 2); std::memcpy(&size, p + 12, 4);
    const std::size_t list = 16 + std::size_t(records) * 16;
    if (size > n || list + std::size_t(places) * 4 > size) return;
    for (int i = 0; i < places; ++i) {                   // the strings are behind everything else
        std::uint32_t at, to;
        std::memcpy(&at, p + list + std::size_t(i) * 4, 4);
        if (at + 4 > size) return;
        std::memcpy(&to, p + at, 4);
        first = std::min(first, to);
    }
    std::lock_guard<std::mutex> l(g_mutex);
    std::erase_if(g_lines, [&](const Line &x) { return x.at >= p && x.at < p + size; });
    int k = 0;
    for (std::size_t o = first; o < size;) {
        const std::size_t e = std::size_t(std::find(p + o, p + size, std::uint8_t(0)) - p);
        if (e >= size) break;
        std::string s(reinterpret_cast<const char *>(p + o), e - o);
        if (say(s, 2) != s || say(s, 3) != s) { g_lines.push_back({p + o, std::move(s), {}}); write(g_lines.back()); ++k; }
        o = e + 1;
    }
    if (k) std::fprintf(stderr, "[buttons] a text table with %d lines that name buttons\n", k);
}
}  // namespace

// A read may begin before the table (at a sector of the disc).
void after_read(std::uint8_t *p, std::size_t n) {
    for (std::size_t o = 0; o + 32 <= n; o += 16) if (p[o] == '#' && !std::memcmp(p + o, "#bin\1\1\1", 7)) table(p + o, n - o);
}

void show(int kind) {
    std::lock_guard<std::mutex> l(g_mutex);
    if (kind == g_kind) return;
    g_kind = kind;
    std::erase_if(g_lines, [](Line &x) {                 // the game may have put something else there since
        if (!there(x.at) || !there(x.at + x.was.size()) || std::memcmp(x.at, x.now.c_str(), x.now.size() + 1)) return true;
        write(x);
        return false;
    });
}
}  // namespace afrika::prompts
