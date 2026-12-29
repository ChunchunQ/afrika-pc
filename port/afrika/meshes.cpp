// Meshes that never change, kept instead of made again in every frame.
//
// For each piece of a mesh the draw thread calls func_00282F9C / func_002854C0: they write the draw's commands with a hole in them and give a job to
// the SPUs, which unpacks the vertices into a ring and fills in where they are. Two of three pieces in the savanna come out the same, byte for byte,
// in every frame. Here: r3 = the piece, r4 = its skin or 0, r5 = how it is drawn, r6 = where to: +8 the memory for jobs, +0xC the command buffer.
//
// A piece is kept when two frames, one after the other, gave the same commands and the same vertices and none of the job's inputs was made for that frame.
// From then on its commands are written with the kept vertices' address in them, no job is given out, and nobody has to wait for one. Each time the
// piece, how it is drawn and the job's inputs are looked at again (small ones whole, large ones in samples): anything new and it is made as before.
#define NOMINMAX
#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "ppu_recomp.h"

extern "C" {
long nobk_debug_pictures(void);                                     // how many were shown (offline.cpp)
extern volatile int g_nobk_ab;                                      // 64: as if this file was not there; 128: see mesh()
int cellGcmMapEaIoAddress(unsigned ea, unsigned io, unsigned size);
}

namespace {

constexpr uint32_t kRing = 0x90000000u, kRingSize = 48u << 20, kToIo = 0x08000000u;   // nobk_afrika_geometry_output
constexpr uint32_t kKept = 0x93000000u, kHalf = 38u << 20;                            // ours: two halves
constexpr float kSteps = 16;                                                           // see mesh()
constexpr uint32_t kMain = 0x80000000u;                                               // an offset's bit for main memory

struct Input { uint32_t ea, size; };
struct Entry {
    enum { empty, seen, learned, kept, never } state = empty;
    uint32_t commands = 0, words = 0;                                // where the last frame's commands of this piece are
    LONG at = 0;                                                     // the picture it was then
    uint32_t vertices = 0, bytes = 0;                                // kept: their address here
    uint64_t inputs_hash = 0;
    std::vector<Input> inputs;
    std::vector<uint32_t> text;                                      // the commands, big-endian as they are; addresses as offsets into the vertices
    std::vector<uint16_t> holes;                                     // which words are such addresses
    std::vector<uint8_t> copy;
};
std::unordered_map<uint64_t, Entry> g_entries;
std::unordered_set<uint64_t> g_proven;                              // families one of which came out the same twice: the next needs to be seen once
uint32_t g_top = 0;
int g_half = 0;
LONG g_turned = -1000;
DWORD g_thread = 0;
unsigned g_hits = 0, g_calls = 0, g_dynamic = 0, g_differ = 0, g_changed = 0, g_odd = 0;
LONG g_told = 0;

uint8_t g_there[65536 / 8];                                          // 64 KB pages of guest memory known to exist
bool page(uint32_t p) {
    if ((g_there[p >> 3] >> (p & 7)) & 1) return true;
    MEMORY_BASIC_INFORMATION m{};
    const uint8_t *at = vm_base + (uint64_t(p) << 16);
    if (!VirtualQuery(at, &m, sizeof m) || m.State != MEM_COMMIT || (m.Protect & (PAGE_NOACCESS | PAGE_GUARD)) ||
        static_cast<const uint8_t *>(m.BaseAddress) + m.RegionSize < at + 65536) return false;
    g_there[p >> 3] |= uint8_t(1u << (p & 7));
    return true;
}
bool there(uint32_t ea, uint32_t n) {
    if (ea < 0x10000u || n > 0x100000u || ea > 0xC0000000u) return false;
    const uint32_t a = ea >> 16, b = (ea + n - 1) >> 16;
    return page(a) && (a == b || page(b));
}
uint64_t mix(uint64_t a, uint64_t b) { uint64_t h; const uint64_t l = _umul128(a, b, &h); return l ^ h; }
uint64_t hash(uint64_t h, uint32_t ea, uint32_t n) {                 // of guest memory
    if (!there(ea, n)) return mix(h ^ ea, 0x9E3779B97F4A7C15ull);
    const uint8_t *p = vm_base + ea;
    uint64_t a, b;
    for (; n >= 16; n -= 16, p += 16) { std::memcpy(&a, p, 8); std::memcpy(&b, p + 8, 8); h = mix(a ^ 0xA0761D6478BD642Full ^ h, b ^ 0xE7037ED1A0B428DBull); }
    if (n) { uint8_t t[16] = {}; std::memcpy(t, p, n); std::memcpy(&a, t, 8); std::memcpy(&b, t + 8, 8); h = mix(a ^ 0xA0761D6478BD642Full ^ h, b ^ n); }
    return h;
}
uint64_t hash_inputs(const std::vector<Input> &inputs) {
    uint64_t h = 0x2D358DCCAA6C78A5ull;
    for (const auto &i : inputs) {
        if (i.size <= 0x200) { h = hash(h, i.ea, i.size); continue; }
        const uint32_t step = ((i.size - 32) / 11) & ~15u;           // twelve places of 32 bytes, the first and the last among them
        for (int k = 0; k < 11; ++k) h = hash(h, i.ea + k * step, 32);
        h = hash(h, i.ea + ((i.size - 32) & ~15u), 32);
    }
    return h;
}

uint64_t key_of(const ppu_context *ctx, int which, uint64_t &family) {   // family: the same without the detail

    const uint32_t piece = uint32_t(ctx->gpr[3]), how = uint32_t(ctx->gpr[5]);
    uint64_t h = mix(uint64_t(piece) << 32 | uint32_t(ctx->gpr[4]), uint64_t(which) ^ 0x589965CC75374CC3ull);
    h = hash(h, piece, 0x30);
    h = hash(h, how, 0x14);                                          // +0x14 to +0x1C: this frame's matrices and distances; a job that reads them has them in its list
    h = hash(h, how + 0x20, 4);                                      // +0x24: where the matrices are
    h = hash(h, how + 0x28, 0x14);
    h = hash(h, how + 0x40, 0x10);
    const uint32_t in = vm_read32(how + 8), constants = vm_read32(how + 0xC), out = vm_read32(how + 0x10);
    h = hash(h, in, 0x10);
    if (there(in, 16)) h = hash(h, vm_read32(in + 8), 0x40);
    h = hash(h, constants, 0x10);
    h = hash(h, out, 0x40);
    h = hash(h, vm_read32(piece + 8), 0x40);
    const uint32_t streams = vm_read32(piece + 0xC);
    h = hash(h, streams, 0x40);
    family = mix(h ^ vm_read32(uint32_t(ctx->gpr[6]) + 0x10), 0x1D8E4E27C47D124Full);
    return which == 2 ? mix(family ^ vm_read32(how + 0x3C), 0xEB44ACCAB455D165ull) : family;
}

uint32_t bits(float f) { uint32_t v; std::memcpy(&v, &f, 4); return v; }

struct Frame { uint32_t commands, jobs; };                           // the two contexts, r6's
Frame frame(const ppu_context *ctx) {
    const uint32_t to = uint32_t(ctx->gpr[6]);
    Frame f{vm_read32(to + 0xC), vm_read32(to + 8)};
    if (!f.commands) f.commands = vm_read32(vm_read32(uint32_t(ctx->gpr[2]) + 0x453C));
    return f;
}

// The commands of an earlier frame, now that its job is done: into text and holes; where the vertices are and how many bytes. 0: not (yet) as expected.
int read_back(const Entry &e, std::vector<uint32_t> &text, std::vector<uint16_t> &holes, uint32_t &from, uint32_t &bytes) {
    if (!there(e.commands, e.words * 4)) return 0;
    text.resize(e.words);
    std::memcpy(text.data(), vm_base + e.commands, e.words * 4);
    MemoryBarrier();
    const auto w = [&](uint32_t i) { return _byteswap_ulong(text[i]); };
    uint32_t end = 0, low = ~0u;
    holes.clear();
    for (uint32_t i = 0; i + 1 < e.words; ++i) {
        const uint32_t m = w(i), v = w(i + 1);
        if (m == 0x00041D74 && v - kRing <= kRingSize) {             // "the RSX has read as far as here"
            if (i < 2 || w(i - 2) != 0x00041D6C) return 0;
            end = v;
            text[i - 2] = text[i - 1] = text[i] = text[i + 1] = 0;
        }
        if ((v & kMain) && (v & ~kMain) - kToIo < kRingSize && (v >> 28) == 8) {
            if (m >= 0x00041680 && m <= 0x000416BC) { holes.push_back(uint16_t(i + 1)); low = std::min(low, (v & ~kMain) - kToIo + kRing); }
            else if (m != 0x00041D74) return -1;                      // something else points into the ring: not understood, so not kept
        }
    }
    if (!end) return 0;
    if (holes.empty()) return -1;
    if (end <= low || end - low > 0x20000) return 0;
    from = low & ~127u;
    bytes = end - from;
    for (const uint16_t i : holes) text[i] = _byteswap_ulong((w(i) & ~kMain) - kToIo + kRing - from);
    return 1;
}

bool keep(Entry &e) {
    const uint32_t n = (e.bytes + 4095) & ~4095u;                    // whole pages: the RSX side watches pages for changes
    const LONG now = nobk_debug_pictures();
    static const uint32_t half = std::getenv("NOBK_MESH_HALF") ? (uint32_t)std::atoi(std::getenv("NOBK_MESH_HALF")) << 20 : kHalf;   // test: small halves turn over all the time
    if (g_top + n > half) {                                        // full: the other half, with everything in it forgotten; what is drawn from it now is let go first
        if (now - g_turned < 600) return false;
        g_half ^= 1; g_top = 0; g_turned = now;
        const uint32_t from = kKept + g_half * kHalf;
        for (auto it = g_entries.begin(); it != g_entries.end();) it = it->second.vertices - from < kHalf ? g_entries.erase(it) : std::next(it);
        std::fprintf(stderr, "[mesh] half %d of the memory for kept meshes is used again\n", g_half);
        return false;                                               // e may be gone
    }
    if (now - g_turned < 8) return false;
    e.vertices = kKept + g_half * kHalf + g_top;
    g_top += n;
    std::memcpy(vm_base + e.vertices, e.copy.data(), e.bytes);
    std::vector<uint8_t>().swap(e.copy);
    for (const uint16_t i : e.holes) e.text[i] = _byteswap_ulong(kMain | (_byteswap_ulong(e.text[i]) + e.vertices - kRing + kToIo));
    e.state = Entry::kept;
    return true;
}

bool draw(const Entry &e, const Frame &f) {                          // the kept commands into the command buffer
    uint32_t at = vm_read32(f.commands + 8);
    const uint32_t end = vm_read32(f.commands + 4);
    if (((at + 15) & ~15u) + e.words * 4 + 64 >= end) return false;  // the function knows what to do when it is full
    for (; at & 15; at += 4) vm_write32(at, 0);
    std::memcpy(vm_base + at, e.text.data(), e.words * 4);
    vm_write32(f.commands + 8, at + e.words * 4);
    return true;
}

int mesh(ppu_context *ctx, int which, void (*make)(ppu_context *)) {
    static thread_local bool inside = false;
    static const bool off = std::getenv("NOBK_NO_MESH_CACHE") != nullptr;
    if (inside || off || (g_nobk_ab & 64)) return 0;
    if (!g_thread) {
        g_thread = GetCurrentThreadId();
        if (cellGcmMapEaIoAddress(kKept, kKept - kRing + kToIo, 2 * kHalf) != 0) g_thread = 1;
        else VirtualAlloc(vm_base + kKept, 2 * kHalf, MEM_COMMIT, PAGE_READWRITE);
        g_entries.reserve(16384);
        if (g_thread != 1) std::fprintf(stderr, "[mesh] meshes that do not change are kept, %u MB\n", 2 * kHalf >> 20);
    }
    if (GetCurrentThreadId() != g_thread) return 0;
    const LONG now = nobk_debug_pictures();
    ++g_calls;
    if (now - g_told >= 600) {
        unsigned n[5] = {};
        for (const auto &e : g_entries) ++n[e.second.state];
        std::fprintf(stderr, "[mesh] %.0f of %.0f pieces a picture kept; %u kept (%u KB), %u made for the frame, %u other; differed %u, inputs changed %u, odd %u\n",
                     g_hits / float(now - g_told), g_calls / float(now - g_told), n[Entry::kept], g_top >> 10, n[Entry::never], n[Entry::seen] + n[Entry::learned] + n[Entry::empty],
                     g_differ, g_changed, g_odd);
        g_told = now;
        g_hits = g_calls = 0;
        if (g_entries.size() > 6000)                               // pieces of places left long ago
            for (auto it = g_entries.begin(); it != g_entries.end();) it = it->second.state != Entry::kept && now - it->second.at > 300 ? g_entries.erase(it) : std::next(it);
    }

    // Trees and bushes (the second function) have a detail that slides with their distance, +0x3C: 1 is one step of detail. In sixteenths of a step nobody sees a
    // difference, and the same bush at the same sixteenth is the same vertices.
    float lod = 0;
    const uint32_t how = uint32_t(ctx->gpr[5]);
    if (which == 2) {
        const uint32_t v = vm_read32(how + 0x3C);
        std::memcpy(&lod, &v, 4);
        if (lod > -64.0f && lod < 64.0f) { lod = std::floor(lod * kSteps + 0.5f) / kSteps + 0.0f; vm_write32(how + 0x3C, bits(lod)); }
    }
    uint64_t family = 0;
    const uint64_t key = key_of(ctx, which, family);
    const Frame f = frame(ctx);
    Entry *e = &g_entries[key];
    static const bool look = std::getenv("NOBK_MESH_LOOK") != nullptr;
    if (look) {
        static unsigned n[8]; static LONG t0 = 0;
        ++n[e->state == Entry::empty ? 0 : e->state == Entry::never ? 1 : e->state == Entry::kept ? 2 : now == e->at ? 3 : now - e->at > 3 ? 4 : e->state == Entry::seen ? 5 : 6];
        if (now - t0 >= 600) { std::fprintf(stderr, "[look] new %u never %u kept %u again %u late %u seen %u learned %u\n", n[0], n[1], n[2], n[3], n[4], n[5], n[6]); std::memset(n, 0, sizeof n); t0 = now; }
    }
    if (e->state == Entry::kept) {
        if (hash_inputs(e->inputs) == e->inputs_hash) {
            if (!draw(*e, f)) return 0;
            ++g_hits;
            return 1;
        }
        ++g_changed;
        *e = Entry();
    }
    if (e->state == Entry::never && (g_nobk_ab & 128)) return 1;     // measuring only: what the rest of the jobs costs (the piece is not drawn)
    if (e->state == Entry::never) {
        if (now - e->at < 900) return 0;
        *e = Entry();
    }
    if ((e->state == Entry::seen || e->state == Entry::learned) && now == e->at) return 0;       // drawn more than once in this picture
    if (e->state != Entry::empty && now - e->at > 3) *e = Entry();
    if (e->state != Entry::empty) {
        std::vector<uint32_t> text;
        std::vector<uint16_t> holes;
        uint32_t from = 0, bytes = 0;
        const int r = read_back(*e, text, holes, from, bytes);
        if (r < 0) { ++g_odd; *e = Entry(); e->state = Entry::never; e->at = now; return 0; }
        if (r == 0) return 0;                                       // its job is not done yet; looked at again in the next picture
        const bool same = e->state == Entry::learned && text == e->text && holes == e->holes && bytes == e->bytes &&
                          !std::memcmp(e->copy.data(), vm_base + from, bytes - std::min(bytes, 112u));   // up to 112 bytes behind the last vertex are anything
        if ((same || (which == 2 && g_proven.count(family))) && hash_inputs(e->inputs) == e->inputs_hash) {
            if (same) g_proven.insert(family);
            else { e->text.swap(text); e->holes.swap(holes); e->bytes = bytes; e->copy.assign(vm_base + from, vm_base + from + bytes); }
            if (!keep(*e)) return 0;
            if (draw(*e, f)) { ++g_hits; return 1; }
            return 0;
        }
        if (e->state == Entry::learned) ++g_differ;
        e->text.swap(text); e->holes.swap(holes);
        e->bytes = bytes;
        e->copy.assign(vm_base + from, vm_base + from + bytes);
        e->state = Entry::learned;
    }

    const uint32_t job = vm_read32(f.jobs), start = (vm_read32(f.commands + 8) + 15) & ~15u;
    inside = true;
    make(ctx);
    inside = false;
    const uint32_t stop = vm_read32(f.commands + 8), job_end = vm_read32(f.jobs);
    e->at = now;
    if (stop <= start || stop - start > 0x800 || (stop & 3) || job_end <= job || job_end - job > 0x4000) { *e = Entry(); return 1; }   // a new buffer was begun, or nothing drawn
    std::vector<Input> inputs;                                      // the job starts with its list: {bytes, address}, up to the first of them, the job's own description
    const uint32_t first = vm_read32(job + 4);
    if (vm_read32(job) != 0x100 || first <= job || first - job > 0x100) { ++g_odd; *e = Entry(); e->state = Entry::never; e->at = now; return 1; }
    for (uint32_t at = job + 16; at < first; at += 8) {
        const Input i{vm_read32(at + 4), vm_read32(at) & 0xFFFFu};
        if (!i.size || !i.ea) continue;
        if (which == 2 && i.size == 0x10 && i.ea - job + 0x400000u < 0x800000u && vm_read32(i.ea) == bits(1.0f - lod)) continue;   // the detail, in the key
        if (i.ea - job + 0x400000u < 0x800000u) { ++g_dynamic; *e = Entry(); e->state = Entry::never; e->at = now; return 1; }   // made for this frame: a skin, a distance
        inputs.push_back(i);
    }
    const uint64_t h = hash_inputs(inputs);
    if (e->state == Entry::learned && (h != e->inputs_hash || inputs.size() != e->inputs.size() || std::memcmp(inputs.data(), e->inputs.data(), inputs.size() * sizeof(Input))))
        e->state = Entry::seen;
    if (e->state == Entry::empty) e->state = Entry::seen;
    e->inputs.swap(inputs);
    e->inputs_hash = h;
    e->commands = start;
    e->words = (stop - start) / 4;
    static int said = 0;
    if (std::getenv("NOBK_MESH_LOG") && said < 6 && ++said) {
        std::fprintf(stderr, "[mesh] piece %08X job %08X:", unsigned(ctx->gpr[3]), job);
        for (const auto &i : e->inputs) std::fprintf(stderr, " %08X+%X", i.ea, i.size);
        std::fprintf(stderr, "\n[mesh]  commands %08X:", start);
        for (uint32_t i = 0; i < e->words; ++i) std::fprintf(stderr, " %08X", vm_read32(start + 4 * i));
        std::fprintf(stderr, "\n");
    }
    return 1;
}

}  // namespace

extern "C" int nobk_afrika_mesh_a(ppu_context *ctx) { return mesh(ctx, 1, func_00282F9C); }
extern "C" int nobk_afrika_mesh_b(ppu_context *ctx) { return mesh(ctx, 2, func_002854C0); }
