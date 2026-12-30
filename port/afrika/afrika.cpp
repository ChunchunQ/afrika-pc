// Afrika (BLUS-30399) on the shared PS3 base: what this game needs from the runtime, and its settings. 

#define NOMINMAX
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>

#include "../offline/offline.hpp"
#include "port_extension.h"
#include "ppu_recomp.h"
#include "buttons.hpp"
#include "look.hpp"
#include "photographs.hpp"

extern "C" {
extern volatile int g_frame_clock_hz;               // templates/project/main.cpp
void ps3_guest_clock_start(unsigned seconds);       // sys_timer.c
extern void (*g_nobk_guest_exit)(int code);         // ppu_hle.cpp
extern volatile int g_nobk_ab;                      // rsx_draw_engine.c: ways of ours switched off for comparisons
extern volatile int g_rsx_display_reload;           // rsx_draw_engine.c
void rsx_present_set_content_aspect(float aspect);
int cellGcmMapEaIoAddress(unsigned ea, unsigned io, unsigned size);
void rsx_vertex_stream_range(unsigned ea, unsigned bytes);   // rsx_draw_engine.h
void rsx_view_objects_set(int first, unsigned scene_w, unsigned scene_h);   // rsx_draw_engine.h
}

namespace {

std::atomic<float> g_glow{1.0f}, g_shadow_dark{1.0f}, g_shadow_soft{1.0f};   // factors on the game's own shader numbers
std::atomic<float> g_gamma{1.0f}, g_fill{1.0f};
std::atomic<float> g_blur{1.0f};                    // the depth of field: 0 = off
std::atomic<bool> g_fill_screen{false};
float screen_aspect() {                             // of the monitor, never narrower than the game's own
    const float a = float(GetSystemMetrics(SM_CXSCREEN)) / float(GetSystemMetrics(SM_CYSCREEN));
    return a > 16.0f / 9.0f ? a : 16.0f / 9.0f;
}
std::atomic<float> g_wider{1.0f};                   // the FIELD OF VIEW row: how much more fits into the picture, 1 = as made

int g_geometry_spus = 2;                            // SPUs for the geometry jobs

float guest_float(uint32_t at) {
    const uint32_t bits = vm_read32(at);
    float f;
    std::memcpy(&f, &bits, 4);
    return f;
}

void shape() { rsx_present_set_content_aspect(g_fill_screen ? screen_aspect() : 0.0f); }

void need(const char *name, const char *value) {   // a variable set from outside wins (tests)
    if (!std::getenv(name)) _putenv_s(name, value);
}

void prepare(const char *) {
    need("PS3_TITLE", "Afrika");
    need("SPURS_JC_DONE_EVENTS", "0");   // the base's made-up completion events reach the sound queue: wild calls
    need("GCM_SUBCH1_2D", "1");          // its memory copies come on FIFO subchannel 1
    need("NV3089_FROM_GPU", "1");        // a photograph: drawn, then copied to main memory for the SPUs and the save
    need("GCM_FIFO_POLL", "1");          // the draw thread stops for the SPUs geometry many times a frame
    need("SPU_DMA_REPEAT_BACKOFF_MS", "50");   // a geometry job waits for ring space by reading the label again: a millisecond's sleep each time costs the frame
    need("RSX_DLSS_PRESET", "m");        // its model K (Full size, Quality, Balanced) draws combs into the moving clouds
    need("PS3RECOMP_SPURS_WORKER_WAKE", "1");   // only the worker that gets work wakes up: 69 -> 74 pictures a second at the guide
    need("SPURS_IDLE_PROBE", "0");       // else geometry jobs get lost: "Loading..." for ever
    {   // the geometry jobs (Sony's job manager) on more cores than the two SPUs they had: what the savanna waits for
        SYSTEM_INFO si;
        GetSystemInfo(&si);
        need("SPURS_WORKERS", si.dwNumberOfProcessors >= 16 ? "2:6" : si.dwNumberOfProcessors >= 12 ? "2:4" : si.dwNumberOfProcessors >= 8 ? "2:3" : "0");
        int from = 0, to = 0;
        if (std::sscanf(std::getenv("SPURS_WORKERS"), "%d:%d", &from, &to) == 2 && from == 2 && to > 2 && to <= 6) g_geometry_spus = to;
    }
    rsx_view_objects_set(256, 2560, 704);   // the camera for the temporal upscalers
    const char *dir = std::getenv("NOBK_USERDATA");
    nobk::settings::load(std::string(dir && *dir ? dir : "userdata") + "/settings.txt");
    ps3_guest_clock_start(60);           // it keeps the time in seconds as a float (func_00089DF0)
    // The game measures its own frame time, so it runs right at every rate.
    nobk::settings::add_rows({
        {"framerate", 2, "", "Frame rate", "How many pictures a second. Above your screen's own rate only with V-Sync off.",
         {{"30", "30"}, {"60", "60"}, {"120", "120"}, {"144", "144"}, {"165", "165"}, {"180", "180"}, {"240", "240"}}, "60",
         [](const std::string &v) { g_frame_clock_hz = std::atoi(v.c_str()); }, nullptr, false},
        {"button_pictures", 1, "", "Button pictures", "What the game shows for its buttons. Auto: what you play with.",
         {{"auto", "Auto"}, {"xbox", "Xbox"}, {"playstation", "PlayStation"}, {"keyboard", "Keyboard"}}, "auto", [](const std::string &v) { afrika::buttons::set(v); }, nullptr, false},
        {"mouse_speed", 1, "MOUSE", "Mouse speed", "How far the view turns with the mouse, through the camera too.",
         {{"25", "25%"}, {"50", "50%"}, {"75", "75%"}, {"100", "100%"}, {"125", "125%"}, {"150", "150%"}, {"200", "200%"}, {"300", "300%"}}, "100",
         [](const std::string &v) { afrika::look::speed(std::atoi(v.c_str())); }, nullptr, false},
        {"mouse_invert", 1, "", "Mouse up / down", "Turns the mouse's up and down round.", {{"0", "Normal"}, {"1", "Inverted"}}, "0",
         [](const std::string &v) { afrika::look::upside_down(v == "1"); }, nullptr, false},
        {"fov", 2, "THE GAME", "Field of view", "More of the savanna in the picture. The camera's own zoom and the tent stay as they are.",
         {{"100", "As made"}, {"110", "+10%"}, {"120", "+20%"}, {"130", "+30%"}, {"140", "+40%"}}, "100",
         [](const std::string &v) { g_wider = float(std::atoi(v.c_str())) / 100.0f; }, nullptr, false},
        {"picture_shape", 2, "", "Picture shape", "Fills an ultrawide screen with more of the savanna at the sides. Menus are stretched with it.",
         {{"made", "16:9"}, {"screen", "Fill the screen"}}, "made", [](const std::string &v) { g_fill_screen = v == "screen"; shape(); }, nullptr, false},
        {"brightness", 2, "LIGHT", "Brightness", "The whole picture darker or brighter.",
         {{"1.3", "-2"}, {"1.15", "-1"}, {"1", "As made"}, {"0.87", "+1"}, {"0.75", "+2"}, {"0.65", "+3"}}, "1",
         [](const std::string &v) { g_gamma = float(std::atof(v.c_str())); }, nullptr, false},
        {"fill_light", 2, "", "Light in the shade", "How much can be seen on the side away from the sun.",
         {{"0.5", "Dark"}, {"1", "As made"}, {"2.2", "Light"}, {"4", "Lighter"}}, "1",
         [](const std::string &v) { g_fill = float(std::atof(v.c_str())); }, nullptr, false},
        {"shadow_quality", 2, "SHADOWS", "Shadow quality", "The size of the shadow maps, on top of the resolution above. Higher is sharper in the distance.",
         {{"1", "As made"}, {"2", "High"}, {"4", "Very high"}}, "1",
         [](const std::string &v) { _putenv_s("RSX_SHADOW_SCALE", v.c_str()); g_rsx_display_reload = 1; }, nullptr, false},
        {"shadow_dark", 2, "", "Shadow darkness", "How dark the shadows are.", {{"0", "None"}, {"0.6", "Light"}, {"0.8", "Lighter"}, {"1", "As made"}, {"1.1", "Darkest"}}, "1",
         [](const std::string &v) { g_shadow_dark = float(std::atof(v.c_str())); }, nullptr, false},
        {"shadow_soft", 2, "", "Shadow edges", "How soft the edge of a shadow is.", {{"0.4", "Sharp"}, {"1", "As made"}, {"1.8", "Soft"}}, "1",
         [](const std::string &v) { g_shadow_soft = float(std::atof(v.c_str())); }, nullptr, false},
        {"glow", 2, "EFFECTS", "Glow", "The light that spills over from bright places.", {{"0", "Off"}, {"0.5", "Light"}, {"1", "As made"}, {"2", "Strong"}}, "1",
         [](const std::string &v) { g_glow = float(std::atof(v.c_str())); }, nullptr, false},
        {"blur", 2, "", "Depth of field", "The blur in front of and behind what is in focus. The camera in your hands keeps its own.",
         {{"0", "Off"}, {"0.5", "Light"}, {"1", "As made"}}, "1", [](const std::string &v) { g_blur = float(std::atof(v.c_str())); }, nullptr, false},
    });
    afrika::photographs::start(std::string(dir && *dir ? dir : "userdata"));
    afrika::look::start();
    nobk::settings::write();
}

const bool registered = [] {
    nobk::boot::self_start("Afrika");
    PortExtensionCallbacks c{};
    c.prepare = prepare;
    c.frame_poll = nobk::settings::poll;
    return port_extension_register(&c) == 0;
}();

}  // namespace

// inserts.json: in the three places where the game's camera builds its projection, right after f1 = 1 / tan(half the vertical angle).
// r31 = the camera: +0x390 vertical angle in degrees, +0x394 width / height, +0x398 near, +0x39C far. The planes the game leaves things out
// with come from the same matrix, so nothing goes missing at the sides.
extern "C" void nobk_afrika_projection(ppu_context *ctx) {
    const uint32_t camera = uint32_t(ctx->gpr[31]);
    const float degrees = guest_float(camera + 0x390), aspect = guest_float(camera + 0x394);
    static const bool log = std::getenv("NOBK_CAMERAS") != nullptr;
    if (log) {
        static std::atomic<unsigned> n{0};
        struct Seen { uint32_t camera; float degrees, near_, far_; };
        static Seen seen[64];
        static std::atomic<int> count{0};
        const float a = guest_float(camera + 0x398), b = guest_float(camera + 0x39C);
        bool known = false;
        const int c = count;
        for (int i = 0; i < c && i < 64; ++i)
            known |= seen[i].camera == camera && std::fabs(seen[i].degrees - degrees) < 2 && seen[i].near_ == a && seen[i].far_ == b;
        ++n;
        if (!known && c < 64) {
            seen[c] = {camera, degrees, a, b};
            count = c + 1;
            std::fprintf(stderr, "[camera] %08X angle %.2f aspect %.4f near %.3f far %.1f (call %u)\n", camera, degrees, aspect, a, b, unsigned(n));
        }
    }
    {   // an ultrawide screen: the camera's own shape follows (the cube maps are 1:1 and stay)
        static std::atomic<float> mine{0.0f};
        const float made = 1280.0f / 704.0f;
        if (std::fabs(aspect - made) < 0.002f || (mine != 0.0f && std::fabs(aspect - mine) < 0.002f)) {
            const float want = g_fill_screen ? made * screen_aspect() / (16.0f / 9.0f) : made;
            if (std::fabs(want - aspect) > 0.002f) {
                uint32_t bits;
                std::memcpy(&bits, &want, 4);
                vm_write32(camera + 0x394, bits);
                mine = want;
            }
        }
    }
    const float wider = g_wider;
    if (wider == 1.0f || guest_float(camera + 0x398) < 0.02f) return;    // the tent (nothing else is as near as 0.01): the names over its things are drawn at fixed places
    float part = (degrees - 25.0f) / 15.0f;         // looking through a long lens: nothing changes; from 40 degrees up: all of it
    part = part < 0 ? 0 : part > 1 ? 1 : part;
    ctx->fpr[1] /= 1.0f + (wider - 1.0f) * part;
}

// inserts.json: the start of the job manager's "a frame" set-up (func_0027A1F8, twice): r5 = how many SPUs its output ring is shared
// between, r6 = the first of that many GCM labels. The labels of the second frame follow the first one's two: moved out of the way.
extern "C" void nobk_afrika_geometry_spus(ppu_context *ctx) {
    if (uint32_t(ctx->gpr[5]) != 2 || g_geometry_spus == 2) return;
    ctx->gpr[5] = uint64_t(g_geometry_spus);
    if (uint32_t(ctx->gpr[6]) == 0xCA) ctx->gpr[6] = 0xE0;
    std::fprintf(stderr, "[afrika] geometry jobs on %d SPUs, labels from 0x%X\n", g_geometry_spus, unsigned(ctx->gpr[6]));
}

// ... and where their output goes (func_0027CA3C, r4, r5 bytes; one for each of two frames). The game gives 2 MB of its own heap for two SPUs
// ("SetMeshOutputBuffer(): must be > nSpu * 576KB"). A full one stops the jobs until the RSX has drawn from it, and with 6 MB for six they
// stood still for 7 of every 37 ms in the savanna while everybody else waited for them. The heap has no more, so it is memory the console did not have: 4 MB
// for each SPU at 0x90000000, which the RSX sees from 128 MB on in its window (the game's own mappings end at 42 MB).
extern "C" void nobk_afrika_geometry_output(ppu_context *ctx) {
    static uint32_t frame = 0;
    static const char *mb = std::getenv("NOBK_GEOMETRY_MB");             // tests: for each SPU; 0 = the game's own
    const uint32_t each = uint32_t(g_geometry_spus) * uint32_t(mb ? std::atoi(mb) : 4) << 20;
    if (g_geometry_spus > 2 && each && frame < 2) {
        const uint32_t ea = 0x90000000u + frame * each;
        if (cellGcmMapEaIoAddress(ea, 0x08000000u + frame * each, each) == 0) {
            ctx->gpr[4] = ea;
            ctx->gpr[5] = each;
        }
        ++frame;
    }
    std::fprintf(stderr, "[afrika] geometry output at %08X, %u KB\n", unsigned(ctx->gpr[4]), unsigned(ctx->gpr[5]) >> 10);
    if (std::getenv("NOBK_NO_STREAM")) return;   // what is drawn from there is new in every frame
    rsx_vertex_stream_range(uint32_t(ctx->gpr[4]), uint32_t(ctx->gpr[5]));
}

// The draw thread now and then gets a batch whose +0x28 (what it belongs to) is not a pointer: the freeze while the base camp loads
//. Says what is in it, and whether it becomes one a moment later.
extern "C" void nobk_afrika_batch(ppu_context *ctx) {
    const uint32_t batch = uint32_t(ctx->gpr[3]);
    static const int slow = std::getenv("NOBK_SLOW_DRAW") ? std::atoi(std::getenv("NOBK_SLOW_DRAW")) : 0;   // microseconds for each: a slow card
    if (slow) {
        LARGE_INTEGER f, a, b;
        QueryPerformanceFrequency(&f);
        QueryPerformanceCounter(&a);
        do QueryPerformanceCounter(&b); while ((b.QuadPart - a.QuadPart) * 1000000 / f.QuadPart < slow);
    }
    const auto bad = [&] { const uint32_t v = vm_read32(batch + 0x28); return v < 0x10000000u || !vm_read32(v + 0x10); };
    if (!bad()) return;
    static std::atomic<int> said{0};
    const int n = said++;
    const auto dump = [&](const char *when) {
        std::fprintf(stderr, "[batch] %08X %s:", batch, when);
        for (uint32_t i = 0; i < 0x40; i += 4) std::fprintf(stderr, " %08X", vm_read32(batch + i));
        std::fprintf(stderr, "\n");
    };
    if (n < 8) dump("bad");
    int ms = 0;
    while (bad() && ms < 300) { Sleep(1); ++ms; }
    if (n < 8) { std::fprintf(stderr, "[batch] %08X after %d ms %s\n", batch, ms, bad() ? "still bad" : "good"); dump("now"); }
}

// Every named number the game gives its shaders. NOBK_PARAMS=1 lists them: each name once, and again when its value has moved by a tenth.
static bool g_log_params = std::getenv("NOBK_PARAMS") != nullptr;
static void param_log(const char *name, const float *v, int n) {
    struct Entry { char name[32]; float v; int times; unsigned calls; };
    static Entry e[256];
    static int count = 0;
    static SRWLOCK lock = SRWLOCK_INIT;
    AcquireSRWLockExclusive(&lock);
    int i = 0;
    while (i < count && std::strncmp(e[i].name, name, 31)) ++i;
    if (i == count && count < 256) { std::strncpy(e[i].name, name, 31); e[i].v = 1e30f; ++count; }
    if (i < 256) ++e[i].calls;
    static ULONGLONG next = GetTickCount64() + 30000;
    if (GetTickCount64() >= next) {   // how often each is set: one that is not set in every frame is not changed by a new factor either
        next = GetTickCount64() + 30000;
        std::string all;
        for (int k = 0; k < count; ++k) { if (e[k].calls) all += std::string(" ") + e[k].name + "=" + std::to_string(e[k].calls); e[k].calls = 0; }
        std::fprintf(stderr, "[param] set in the last 30 s:%s\n", all.c_str());
    }
    if (i < 256 && e[i].times < 6 && std::fabs(e[i].v - v[0]) > 0.1f * std::fabs(e[i].v) + 1e-4f) {
        e[i].v = v[0];
        ++e[i].times;
        std::fprintf(stderr, "[param] %s", name);
        for (int k = 0; k < n && k < 4; ++k) std::fprintf(stderr, " %g", v[k]);
        std::fputc('\n', stderr);
    }
    ReleaseSRWLockExclusive(&lock);
}
// NOBK_PARAM_FILE=<file>, read again every half second, tries shader numbers out while the game runs:
//   <name> <factor>            every number of it times that
//   <name> = <a> [b c d]       these instead
struct Trial { char name[32]; float k; int n; float v[4]; };
static bool param_try(const char *name, Trial *out) {
    static const char *file = std::getenv("NOBK_PARAM_FILE");
    if (!file) return false;
    static Trial e[32];
    static int count = 0;
    static ULONGLONG next = 0;
    static SRWLOCK lock = SRWLOCK_INIT;
    AcquireSRWLockExclusive(&lock);
    if (GetTickCount64() >= next) {
        next = GetTickCount64() + 500;
        if (FILE *f = std::fopen(file, "r")) {
            count = 0;
            for (char line[200]; count < 32 && std::fgets(line, sizeof line, f);) {
                Trial t{};
                t.k = 1.0f;
                const int got = std::sscanf(line, "%31s = %f %f %f %f", t.name, &t.v[0], &t.v[1], &t.v[2], &t.v[3]);
                if (got >= 2) t.n = got - 1;
                else if (std::sscanf(line, "%31s %f", t.name, &t.k) != 2) continue;
                e[count++] = t;
            }
            std::fclose(f);
        }
    }
    bool found = false;
    for (int i = 0; i < count && !found; ++i)
        if (!std::strcmp(e[i].name, name)) { *out = e[i]; found = true; }
    ReleaseSRWLockExclusive(&lock);
    return found;
}
// The settings that are a factor on one of the game's own numbers.
static float param_factor(const char *name) {
    struct Rule { const char *name; const std::atomic<float> *k; };
    static const Rule rules[] = {
        {"GlowScale", &g_glow}, {"shadowMapDensity", &g_shadow_dark}, {"shadowMapSampleSize", &g_shadow_soft},
        {"gamma", &g_gamma}, {"lightMin", &g_fill},
    };
    for (const Rule &r : rules) if (!std::strcmp(r.name, name)) return *r.k;
    return 1.0f;
}
extern "C" void nobk_afrika_shader_number(ppu_context *ctx) {
    const char *name = reinterpret_cast<const char *>(vm_base + uint32_t(ctx->gpr[4]));
    if (g_log_params) { const float v = float(ctx->fpr[1]); param_log(name, &v, 1); }
    const float k = param_factor(name);
    if (k != 1.0f) ctx->fpr[1] *= k;
    Trial t;
    if (param_try(name, &t)) ctx->fpr[1] = t.n ? t.v[0] : ctx->fpr[1] * t.k;
}
// The numbers all shaders share (the sun's shadow), set in every frame: r5 the name, f1 the number.
extern "C" void nobk_afrika_shared_number(ppu_context *ctx) {
    const char *name = reinterpret_cast<const char *>(vm_base + uint32_t(ctx->gpr[5]));
    if (g_log_params) { const float v = float(ctx->fpr[1]); param_log(name, &v, 1); }
    ctx->fpr[1] *= param_factor(name);
    Trial t;
    if (param_try(name, &t)) ctx->fpr[1] = t.n ? t.v[0] : ctx->fpr[1] * t.k;
}
// r5 numbers at r6. Changed ones go into a page of our own (0xDFFF0000, where the game has nothing), and r6 with them: the game keeps some
// of them for the next frame.
extern "C" void nobk_afrika_shader_numbers(ppu_context *ctx) {
    const char *name = reinterpret_cast<const char *>(vm_base + uint32_t(ctx->gpr[4]));
    const uint32_t from = uint32_t(ctx->gpr[6]);
    const int n = int(uint32_t(ctx->gpr[5]) < 4 ? ctx->gpr[5] : 4);
    if (g_log_params) {
        float v[4] = {};
        for (int i = 0; i < n; ++i) v[i] = guest_float(from + 4 * i);
        param_log(name, v, n);
    }
    const float k = param_factor(name);
    Trial t{};
    t.k = 1.0f;
    if (uint32_t(ctx->gpr[5]) > 4 || (!param_try(name, &t) && k == 1.0f)) return;
    static std::atomic<uint32_t> turn{0};
    const uint32_t to = 0xDFFF0000u + (turn++ & 255u) * 16u;
    for (int i = 0; i < n; ++i) {
        const float v = t.n > i ? t.v[i] : guest_float(from + 4 * i) * t.k * k;
        uint32_t bits;
        std::memcpy(&bits, &v, 4);
        vm_write32(to + 4 * i, bits);
    }
    ctx->gpr[6] = to;
}

// inserts.json: in the depth of field's own step (func_0014DCF8), after the game has worked out where the picture is sharp from the lens it
// pretends to have: r31 + 0x44 the near limit, + 0x48 the far one, in metres.
extern "C" void nobk_afrika_focus(ppu_context *ctx) {
    const float k = g_blur;
    if (k == 1.0f) return;
    const uint32_t at = uint32_t(ctx->gpr[31]);
    const float near_ = guest_float(at + 0x44) * k, far_ = k > 0 ? guest_float(at + 0x48) / k : 1e6f;
    uint32_t bits;
    std::memcpy(&bits, &near_, 4);
    vm_write32(at + 0x44, bits);
    std::memcpy(&bits, &far_, 4);
    vm_write32(at + 0x48, bits);
}

// inserts.json, first in func_002CEDB8 (Lua 5.1's luaD_throw: r3 = the state, +8 its top; r4 = what kind): a script's error into the log. The game
// catches it itself (lua_pcall) and goes on without that script.
extern "C" void nobk_afrika_script_error(ppu_context *ctx) {
    static std::atomic<int> told{0};
    if (told.fetch_add(1) >= 40) return;
    const uint32_t top = vm_read32(uint32_t(ctx->gpr[3]) + 8), text = top ? vm_read32(top - 8) : 0;
    const bool string = text && vm_read32(top - 4) == 4;            // a value is its 4 bytes and its type; a string's letters come after 16 bytes
    std::fprintf(stderr, "[script] error %d: \"%.300s\"\n", int(ctx->gpr[4]), string ? reinterpret_cast<const char *>(vm_base + text + 16) : "?");
}
// ... and a test of that: NOBK_SCRIPT_FAIL=<seconds> makes a script fail once in as many seconds (below 0: only the report
// crash.cpp writes when the game ends itself; in func_002CED28, after its setjmp).
extern "C" void nobk_afrika_script_test(ppu_context *ctx) {
    static const int every = std::getenv("NOBK_SCRIPT_FAIL") ? std::atoi(std::getenv("NOBK_SCRIPT_FAIL")) : 0;
    if (!every || ctx->gpr[3]) return;
    if (vm_read32(ctx->gpr[1] + 0x2E4) != 0x002CF750) return;       // called by lua_pcall only: a new state that fails here is no state at all
    static std::atomic<uint64_t> next{GetTickCount64() + 1000ull * std::abs(every)};
    if (GetTickCount64() < next) return;
    next = GetTickCount64() + 1000ull * std::abs(every);
    if (every < 0) { std::fprintf(stderr, "[script] test: the report of a game that ends itself\n"); if (g_nobk_guest_exit) g_nobk_guest_exit(1); return; }
    ctx->gpr[3] = vm_read32(ctx->gpr[1] + 0x2A0);
    ctx->gpr[4] = 1;
    std::fprintf(stderr, "[script] test: this one fails\n");
    func_002CEDB8(ctx);
}

// inserts.json, instead of func_0028FE58: the draw thread waits until the geometry jobs have come to a ticket (r3 = the queue: +4 its counters, seven
// halfwords from +0x12; +0x26 the ticket). The game looks again and again without a pause; on a PC that takes the core's other thread away from
// the very jobs it waits for.
extern "C" void nobk_afrika_geometry_wait(ppu_context *ctx) {
    const uint32_t queue = uint32_t(ctx->gpr[3]);
    const uint16_t ticket = vm_read16(queue + 0x26);
    for (unsigned n = 1;; ++n) {
        const uint32_t counters = vm_read32(queue + 4);
        std::atomic_thread_fence(std::memory_order_seq_cst);
        uint16_t least = vm_read16(counters + 0x12);
        for (int i = 0; i < 6; ++i) least = std::min<uint16_t>(least, vm_read16(counters + 0x14 + 2 * i));
        if (ticket <= least) return;
        for (int k = g_nobk_ab & 16 ? 32 : 0; k < 32; ++k) YieldProcessor();
        if (!(n & 63) && !(g_nobk_ab & 16)) SwitchToThread();
    }
}
