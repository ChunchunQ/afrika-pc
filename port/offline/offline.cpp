// The settings file (userdata\settings.txt) and starting the exe by itself.
#include "offline.hpp"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <io.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>

#include "crash.hpp"
#include "port_extension.h"
#include "libs/video/rsx_draw_engine.h"

extern "C" {
extern volatile int g_rsx_display_reload;   // rsx_draw_engine.c: the window's thread reads RSX_VSYNC / _DISPLAY / _WINDOW / _SCALE / _HDR again
extern int g_pad_deadzone_pct, g_pad_rumble_pct, g_pad_swap_sticks, g_pad_swap_shoulders, g_pad_invert_left_y, g_pad_invert_right_y, g_pad_curve;   // cellPad.c
extern int g_rsx_framegen;                  // -1: read again
extern int g_rsx_aa, g_rsx_aniso;           // -1 / 0: read again
extern void (*g_nobk_after_read)(const char *path, uint64_t at, uint8_t *p, size_t n);   // ppu_fs.cpp
}
namespace fs = std::filesystem;

namespace nobk::settings {
namespace {
std::mutex g_mutex;
std::string g_file;
std::map<std::string, std::string> g_values;
std::vector<Row> g_rows;
fs::file_time_type g_time;

std::string value_of(const std::string &name, const std::string &fallback) {
    const auto i = g_values.find(name);
    return i == g_values.end() || i->second.empty() ? fallback : i->second;
}
// These smooth the edges themselves, over the frames: anti-aliasing has nothing to add.
bool temporal() {
    const std::string u = value_of("upscaling", "off");
    return u == "taa" || u == "fsr3" || u == "dlss" || value_of("framegen", "off") != "off";
}
// The engine's variables behind the settings. One set from outside stays as it is.
void engine(bool first) {
    static const struct { const char *name, *variable, *fallback; } all[] = {
        {"screen", "RSX_DISPLAY", "windowed"}, {"window", "RSX_WINDOW", "1280x720"}, {"vsync", "RSX_VSYNC", "1"}, {"hdr", "RSX_HDR", "0"}, {"resolution", "RSX_SCALE", "1"},
        {"antialiasing", "RSX_AA", "off"}, {"anisotropic", "RSX_ANISO", "16"}, {"upscaling", "RSX_UPSCALE", "off"}, {"upscaling_quality", "RSX_UPSCALE_QUALITY", "quality"},
        {"sharpness", "RSX_UPSCALE_SHARPNESS", "0.3"}, {"framegen", "RSX_FRAMEGEN", "off"}};
    static std::map<std::string, bool> outside;
    for (const auto &a : all) {
        if (first) outside[a.name] = std::getenv(a.variable) != nullptr;
        if (outside[a.name]) continue;
        std::string v = value_of(a.name, a.fallback);
        if (!std::strcmp(a.name, "antialiasing") && temporal()) v = "off";
        if (!std::strcmp(a.name, "upscaling_quality") && value_of("upscaling", "off") == "off") v = "native";    // else the scene would still be drawn smaller
        _putenv_s(a.variable, v.c_str());
    }
    if (first) return;
    g_rsx_framegen = -1; g_rsx_aa = -1; g_rsx_aniso = 0;
    rsx_upscale_reload();
    g_rsx_display_reload = 1;
}
std::vector<Row> engine_rows() {
    return {
        {"screen", 0, "DISPLAY", "Screen", "", {{"windowed", ""}, {"borderless", ""}, {"fullscreen", ""}}, "windowed"},
        {"window", 0, "", "Window size", "", {{"1280x720", ""}, {"1600x900", ""}, {"1920x1080", ""}, {"2560x1440", ""}}, "1280x720"},
        {"vsync", 0, "", "V-Sync", "", {{"1", ""}, {"0", ""}}, "1"},
        {"hdr", 0, "", "HDR", "Needs HDR switched on in Windows.", {{"0", ""}, {"1", ""}}, "0"},
        {"vibration", 1, "CONTROLLER", "Vibration, percent", "", {{"0", ""}, {"50", ""}, {"100", ""}, {"150", ""}}, "100", [](const std::string &v) { g_pad_rumble_pct = std::atoi(v.c_str()); }},
        {"stick_deadzone", 1, "", "Dead zone of the sticks, percent", "", {{"3", ""}, {"8", ""}, {"15", ""}, {"25", ""}}, "8", [](const std::string &v) { g_pad_deadzone_pct = std::atoi(v.c_str()); }},
        {"stick_curve", 1, "", "Fine control near the middle of the stick", "", {{"0", ""}, {"1", ""}}, "0", [](const std::string &v) { g_pad_curve = v == "1"; }},
        {"stick_invert_right", 1, "", "Right stick up / down turned round", "", {{"0", ""}, {"1", ""}}, "0", [](const std::string &v) { g_pad_invert_right_y = v == "1"; }},
        {"stick_swap", 1, "", "Sticks swapped", "", {{"0", ""}, {"1", ""}}, "0", [](const std::string &v) { g_pad_swap_sticks = v == "1"; }},
        {"shoulder_swap", 1, "", "Shoulder buttons and triggers swapped", "", {{"0", ""}, {"1", ""}}, "0", [](const std::string &v) { g_pad_swap_shoulders = v == "1"; }},
        {"resolution", 2, "PICTURE", "Resolution", "1 = 1280 x 720, as the game was made; 1.5 = 1920 x 1080; 3 = 3840 x 2160.", {{"1", ""}, {"1.5", ""}, {"2", ""}, {"3", ""}, {"4", ""}}, "1"},
        {"antialiasing", 2, "", "Anti-aliasing", "", {{"off", ""}, {"fxaa", ""}, {"msaa2", ""}, {"msaa4", ""}, {"msaa8", ""}}, "fxaa"},
        {"anisotropic", 2, "", "Texture filter", "", {{"1", ""}, {"2", ""}, {"4", ""}, {"8", ""}, {"16", ""}}, "16"},
        {"upscaling", 2, "", "Upscaling", "fsr3 and dlss need their libraries beside the exe; dlss an RTX card.", {{"off", ""}, {"fsr", ""}, {"taa", ""}, {"fsr3", ""}, {"dlss", ""}}, "off"},
        {"upscaling_quality", 2, "", "How much smaller the scene is drawn for it", "", {{"native", ""}, {"quality", ""}, {"balanced", ""}, {"performance", ""}, {"ultra", ""}}, "quality"},
        {"sharpness", 2, "", "Sharpness after it, 0 to 1", "", {}, "0.3"},
        {"framegen", 2, "", "Frame generation", "fsr needs AMD's library beside the exe; not in full screen.", {{"off", ""}, {"fsr", ""}}, "off"},
    };
}
bool read() {
    std::ifstream f(fs::u8path(g_file));
    if (!f) return false;
    for (std::string line; std::getline(f, line);) {
        const auto at = line.find('=');
        if (line.empty() || line[0] == '#' || at == std::string::npos) continue;
        const auto trim = [](std::string s) {
            const auto a = s.find_first_not_of(" \t\r"), b = s.find_last_not_of(" \t\r");
            return a == std::string::npos ? std::string() : s.substr(a, b - a + 1);
        };
        g_values[trim(line.substr(0, at))] = trim(line.substr(at + 1));
    }
    return true;
}
}  // namespace

std::string get(const std::string &name, const std::string &fallback) { std::lock_guard<std::mutex> l(g_mutex); return value_of(name, fallback); }
void load(const std::string &file) {
    g_file = file;
    read();
    g_rows = engine_rows();
    if (value_of("antialiasing", "").empty()) g_values["antialiasing"] = "fxaa";
    engine(true);
    for (const Row &r : g_rows) if (r.apply) r.apply(value_of(r.name, r.fallback));
}
void add_rows(const std::vector<Row> &rows) {
    g_rows.insert(g_rows.end(), rows.begin(), rows.end());
    for (const Row &r : rows) if (r.apply) r.apply(get(r.name, r.fallback));
}
void write() {
    std::lock_guard<std::mutex> l(g_mutex);
    std::error_code ec;
    fs::create_directories(fs::u8path(g_file).parent_path(), ec);
    {
        std::ofstream f(fs::u8path(g_file), std::ios::trunc);
        f << "# Save this file while the game runs: a change counts at once.\n";
        for (int tab : {0, 1, 2})
            for (const Row &r : g_rows) {
                if (r.tab != tab) continue;
                if (!r.section.empty()) f << "\n# ---- " << r.section << "\n";
                f << "# " << r.label << (r.hint.empty() ? "" : ". ") << r.hint;
                for (std::size_t i = 0; i < r.values.size(); ++i) f << (i ? ", " : "  [") << r.values[i].stored << (i + 1 == r.values.size() ? "]" : "");
                f << "\n" << r.name << " = " << value_of(r.name, r.fallback) << "\n";
            }
    }
    g_time = fs::last_write_time(fs::u8path(g_file), ec);
}
void poll() {
    static ULONGLONG next = 0;
    if (g_file.empty() || GetTickCount64() < next) return;
    next = GetTickCount64() + 1000;
    std::error_code ec;
    const auto t = fs::last_write_time(fs::u8path(g_file), ec);
    if (ec || t == g_time) return;
    std::vector<const Row *> changed;
    {
        std::lock_guard<std::mutex> l(g_mutex);
        g_time = t;
        const auto before = g_values;
        read();
        for (const Row &r : g_rows) {
            const auto i = before.find(r.name);
            if ((i == before.end() ? r.fallback : i->second) != value_of(r.name, r.fallback)) changed.push_back(&r);
        }
    }
    if (changed.empty()) return;
    engine(false);
    for (const Row *r : changed) {
        const std::string v = get(r->name, r->fallback);
        std::fprintf(stderr, "[settings] %s = %s\n", r->name.c_str(), v.c_str());
        if (r->apply) r->apply(v);
    }
}
}  // namespace nobk::settings

void nobk::panel::notice(const std::string &text) { std::fprintf(stderr, "[notice] %s\n", text.c_str()); }

namespace nobk::boot {
namespace {
volatile LONG g_pictures = 0;                                      // shown so far
const char *g_title = "";
fs::path exe_path() {
    std::wstring s(32768, L'\0');
    s.resize(GetModuleFileNameW(nullptr, s.data(), DWORD(s.size())));
    return s;
}
fs::path top_path() {                                              // beside the exe, or three folders up (build\afrika\exe)
    std::error_code ec;
    const fs::path here = exe_path().parent_path();
    for (const fs::path &p : {here, here.parent_path().parent_path().parent_path()})
        if (fs::exists(p / "game" / "EBOOT.ELF", ec)) return p;
    return {};
}
void need(const char *name, const std::string &value) { if (!std::getenv(name)) _putenv_s(name, value.c_str()); }

const char *find_program() {
    static std::string elf;
    std::error_code ec;
    const fs::path t = top_path();
    if (t.empty()) {
        MessageBoxA(nullptr, "The game's files are missing: game\\EBOOT.ELF and game\\disc (see BUILDING.md).", g_title, MB_OK | MB_ICONINFORMATION);
        return nullptr;
    }
    CreateMutexA(nullptr, FALSE, (std::string("NOBK.") + g_title).c_str());      // two at once would write the same saves
    if (GetLastError() == ERROR_ALREADY_EXISTS) { MessageBoxA(nullptr, "The game is already running.", g_title, MB_OK | MB_ICONINFORMATION); return nullptr; }
    const fs::path user = t / "userdata", log = user / "log.txt";
    fs::create_directories(user, ec);
    fs::rename(log, user / "log_before.txt", ec);
    std::freopen("NUL", "w", stdout);
    if (std::freopen(log.string().c_str(), "w", stderr)) _dup2(_fileno(stderr), _fileno(stdout));
    std::setvbuf(stderr, nullptr, _IONBF, 0);
    report_system();
    crash_reports(user.wstring(), g_title, true);
    fs::current_path(exe_path().parent_path().parent_path(), ec);  // gamedata (saves), shaders
    need("PS3_VFS_ROOT", (t / "game" / "disc").string());
    need("PS3_VERBOSE", "0");
    need("NOBK_USERDATA", user.string());
    elf = (t / "game" / "EBOOT.ELF").string();
    return elf.c_str();
}
}  // namespace
void self_start(const char *title) {
    g_title = title; port_find_program = find_program;
    rsx_overlay_set([](const rsx_overlay_frame *, void *) { InterlockedIncrement(&g_pictures); }, nullptr);
}
std::string top() { return top_path().string(); }
}  // namespace nobk::boot
extern "C" long nobk_debug_pictures(void) { return nobk::boot::g_pictures; }      // afrika/meshes.cpp

// The archive as it is read from the disc: the button pictures and the names of the buttons are put in here (afrika/buttons.cpp, prompts.cpp).
#include "../afrika/buttons.hpp"
#include "../afrika/prompts.hpp"
static const struct Install {
    Install() {
        g_nobk_after_read = [](const char *path, uint64_t at, uint8_t *p, size_t n) {
            const size_t l = path ? std::strlen(path) : 0;
            if (l >= 5 && !_stricmp(path + l - 5, "a.arc")) afrika::buttons::after_read(at, p, n), afrika::prompts::after_read(p, n);
        };
    }
} install;
