// The player's photographs, as sharp as the game was drawn. The game keeps 672 x 448 pixels of what it saw. The moment it copies
// them out of the drawn picture (the RSX's 2D engine, 672 x 448 to main memory), the same part of that picture is read at the size it was really drawn at
// and saved as a JPEG in the player's own Pictures folder. userdata\photographs.txt says what each of them looks like in 12 x 8 colours: that is how the sharp
// copy of a photograph is found when the game sends its small one to the World Gallery.
#define NOMINMAX
#include <windows.h>
#include <objidl.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <gdiplus.h>
#pragma comment(lib, "gdiplus.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "shlwapi.lib")

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <thread>

#include "../offline/offline.hpp"
#include "photographs.hpp"

extern "C" {
extern void (*g_nobk_fp_seen)(unsigned char *ucode);         // rsx_draw_engine.c
extern void (*g_nobk_gcm_picture)(unsigned out_w, unsigned out_h, unsigned location, unsigned offset, unsigned pitch, unsigned x, unsigned y, unsigned w, unsigned h);
unsigned char *rsx_draw_engine_read_full(unsigned location, unsigned offset, unsigned pitch, unsigned x, unsigned y, unsigned w, unsigned h, unsigned *out_w, unsigned *out_h);
}

namespace afrika::photographs {
namespace {
namespace fs = std::filesystem;
constexpr int kW = 12, kH = 8;
using Look = std::array<unsigned char, kW * kH * 3>;          // the picture in a few colours

std::atomic<bool> g_on{true};
std::string g_index;
std::mutex g_lock;

Look look_of(const unsigned char *rgba, unsigned w, unsigned h) {
    Look l{};
    for (int y = 0; y < kH; ++y)
        for (int x = 0; x < kW; ++x) {
            const unsigned x0 = x * w / kW, x1 = (x + 1) * w / kW, y0 = y * h / kH, y1 = (y + 1) * h / kH;
            unsigned long long s[3] = {}, n = 0;
            for (unsigned j = y0; j < y1; j += 2) for (unsigned i = x0; i < x1; i += 2, ++n) for (int c = 0; c < 3; ++c) s[c] += rgba[(size_t(j) * w + i) * 4 + c];
            for (int c = 0; c < 3; ++c) l[(y * kW + x) * 3 + c] = static_cast<unsigned char>(n ? s[c] / n : 0);
        }
    return l;
}
double apart(const Look &a, const Look &b) {
    double s = 0;
    for (size_t i = 0; i < a.size(); ++i) s += (a[i] - b[i]) * (a[i] - b[i]);
    return s / double(a.size());
}

void gdi() { static const bool once = [] { ULONG_PTR t; Gdiplus::GdiplusStartupInput in; Gdiplus::GdiplusStartup(&t, &in, nullptr); return true; }(); (void)once; }

const CLSID kJpeg = {0x557CF401, 0x1A04, 0x11D3, {0x9A, 0x73, 0x00, 0x00, 0xF8, 0x1E, 0xF3, 0x2E}};
struct Quality {
    ULONG value;
    Gdiplus::EncoderParameters p;
    explicit Quality(ULONG q) : value(q) {
        p.Count = 1;
        p.Parameter[0].Guid = Gdiplus::EncoderQuality;
        p.Parameter[0].Type = Gdiplus::EncoderParameterValueTypeLong;
        p.Parameter[0].NumberOfValues = 1;
        p.Parameter[0].Value = &value;
    }
};

bool save(const fs::path &file, unsigned char *rgba, unsigned w, unsigned h) {
    gdi();
    for (size_t i = 0; i < size_t(w) * h; ++i) { std::swap(rgba[i * 4], rgba[i * 4 + 2]); rgba[i * 4 + 3] = 255; }
    Gdiplus::Bitmap b(int(w), int(h), int(w * 4), PixelFormat32bppRGB, rgba);
    Quality q(94);
    return b.Save(file.c_str(), &kJpeg, &q.p) == Gdiplus::Ok;
}
fs::path folder() {
    if (const char *to = std::getenv("NOBK_PHOTOGRAPHS")) return to;     // tests
    PWSTR p = nullptr;
    fs::path f;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Pictures, 0, nullptr, &p)) && p) f = p;
    CoTaskMemFree(p);
    return f.empty() ? f : f / L"Afrika";
}

void keep(unsigned char *rgba, unsigned w, unsigned h) {      // on a thread of its own
    const Look l = look_of(rgba, w, h);
    const fs::path to = folder();
    std::error_code e;
    fs::create_directories(to, e);
    SYSTEMTIME t;
    GetLocalTime(&t);
    wchar_t name[64];
    std::swprintf(name, 64, L"Afrika %04d-%02d-%02d %02d.%02d.%02d.jpg", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
    const std::lock_guard<std::mutex> only(g_lock);
    const bool ok = !to.empty() && save(to / name, rgba, w, h);
    std::free(rgba);
    std::fprintf(stderr, "[photographs] %u x %u %s\n", w, h, ok ? "saved" : "NOT saved");
    if (!ok) return;
    std::ofstream f(g_index, std::ios::app | std::ios::binary);
    for (const unsigned char c : l) { char x[3]; std::snprintf(x, 3, "%02x", c); f << x; }
    const auto path = (to / name).u8string();
    f << ' ' << std::string(path.begin(), path.end()) << '\n';
    static std::atomic<bool> told{false};
    if (!told.exchange(true)) nobk::panel::notice("Your photographs are saved in Pictures \\ Afrika too, as sharp as you see them.");
}

// The game makes a photograph softer on purpose: the last step, a fragment program, mixes each point with its eight neighbours, one 1280th and one 704th away.
// Drawn at 1.5x or 3x those neighbours are not next to each other any more, and everything gets ghosts. Its two numbers become those of the size it is drawn at.
// It starts with RCP, its numbers (1280, 704, 0, 0), MOV, RCP, the same numbers again; the halves of each are swapped.
std::atomic<float> g_scale{1.0f};
void program(unsigned char *p) {                              // each fragment program before a draw, on the RSX thread
    static unsigned char *known = nullptr;
    const auto number = [](float f) {
        unsigned v;
        std::memcpy(&v, &f, 4);
        return (v >> 8 & 255) | (v & 255) << 8 | (v >> 24) << 16 | (v >> 16 & 255) << 24;
    };
    static const unsigned made[2] = {number(1280.0f), number(704.0f)};
    if (std::memcmp(p + 16, made, 8)) {
        if (p != known) return;
    } else if (!std::memcmp(p + 64, made, 8)) known = p;
    else return;
    const unsigned want[2] = {number(1280.0f * g_scale), number(704.0f * g_scale)};
    if (!std::memcmp(p + 16, want, 8)) return;
    std::memcpy(p + 16, want, 8);
    std::memcpy(p + 64, want, 8);
}

void picture(unsigned out_w, unsigned out_h, unsigned location, unsigned offset, unsigned pitch, unsigned x, unsigned y, unsigned w, unsigned h) {
    static const bool log = std::getenv("NOBK_PHOTO_LOG") != nullptr;
    if (log) std::fprintf(stderr, "[photographs] %llu: %u x %u from %u:%08X pitch %u, %u,%u %u x %u\n", GetTickCount64(), out_w, out_h, location, offset, pitch, x, y, w, h);
    if (out_w == 128 && out_h == 128) {                             // the camera comes up, or the shutter button is pressed: a photograph is near
        const char *s = std::getenv("RSX_SCALE");
        g_scale = std::max(1.0f, s && *s ? float(std::atof(s)) : 1.0f);
    }
    if (out_w != 672 || out_h != 448 || !g_on) return;
    unsigned fw = 0, fh = 0;
    if (unsigned char *p = rsx_draw_engine_read_full(location, offset, pitch, x, y, w, h, &fw, &fh)) std::thread(keep, p, fw, fh).detach();
}
}  // namespace

std::vector<unsigned char> sharp(const unsigned char *jpeg, size_t bytes) {
    gdi();
    IStream *s = SHCreateMemStream(jpeg, UINT(bytes));
    if (!s) return {};
    Look l{};
    {
        Gdiplus::Bitmap b(s);
        const unsigned w = b.GetWidth(), h = b.GetHeight();
        Gdiplus::BitmapData d;
        Gdiplus::Rect r(0, 0, int(w), int(h));
        if (b.GetLastStatus() != Gdiplus::Ok || !w || !h || b.LockBits(&r, Gdiplus::ImageLockModeRead, PixelFormat32bppRGB, &d) != Gdiplus::Ok) { s->Release(); return {}; }
        std::vector<unsigned char> p(size_t(w) * h * 4);
        for (unsigned y = 0; y < h; ++y) std::memcpy(&p[size_t(y) * w * 4], static_cast<unsigned char *>(d.Scan0) + ptrdiff_t(y) * d.Stride, size_t(w) * 4);
        b.UnlockBits(&d);
        for (size_t i = 0; i < p.size(); i += 4) std::swap(p[i], p[i + 2]);
        l = look_of(p.data(), w, h);
    }
    s->Release();
    const std::lock_guard<std::mutex> only(g_lock);
    std::ifstream f(g_index, std::ios::binary);
    std::string line, best;
    double least = 60;                                        // of 255 x 255; the same picture is far below, the next one of a burst far above
    while (std::getline(f, line)) {
        if (line.size() < kW * kH * 6 + 2) continue;
        Look k;
        for (size_t i = 0; i < k.size(); ++i) k[i] = static_cast<unsigned char>(std::strtoul(line.substr(i * 2, 2).c_str(), nullptr, 16));
        if (const double a = apart(k, l); a <= least) { least = a; best = line.substr(kW * kH * 6 + 1); }
    }
    std::fprintf(stderr, "[photographs] the sharp copy: %s, %.1f apart\n", best.empty() ? "none" : best.c_str(), least);
    if (best.empty()) return {};
    std::ifstream j(fs::path(std::u8string(best.begin(), best.end())), std::ios::binary);
    std::vector<unsigned char> file{std::istreambuf_iterator<char>(j), std::istreambuf_iterator<char>()};
    for (const ULONG q : {88u, 78u, 66u}) {                   // the server takes up to 2 MB
        if (file.size() <= 1900000) break;
        IStream *in = SHCreateMemStream(file.data(), UINT(file.size())), *to = SHCreateMemStream(nullptr, 0);
        if (in && to) {
            Gdiplus::Bitmap b(in);
            Quality quality(q);
            STATSTG s{};
            if (b.Save(to, &kJpeg, &quality.p) == Gdiplus::Ok && SUCCEEDED(to->Stat(&s, STATFLAG_NONAME))) {
                std::vector<unsigned char> less(size_t(s.cbSize.QuadPart));
                ULONG got = 0;
                to->Seek({}, STREAM_SEEK_SET, nullptr);
                if (SUCCEEDED(to->Read(less.data(), ULONG(less.size()), &got)) && got == less.size()) file.swap(less);
            }
        }
        if (in) in->Release();
        if (to) to->Release();
    }
    return file.size() <= 1900000 ? file : std::vector<unsigned char>{};
}

void start(const std::string &userdata) {
    g_index = userdata + "/photographs.txt";
    nobk::settings::add_rows({{"sharp_photographs", 2, "PHOTOGRAPHS", "Save on this PC", "Every photograph you take is saved in Pictures \\ Afrika too, as sharp as the resolution above: 3x is 2016 x 1344.",
        {{"0", "Off"}, {"1", "On"}}, "1", [](const std::string &v) { g_on = v != "0"; }, nullptr, false}});
    g_nobk_gcm_picture = picture;
    g_nobk_fp_seen = program;
}

}  // namespace afrika::photographs
