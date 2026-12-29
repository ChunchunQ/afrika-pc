/*
 * test_pamf_dmux [movie.pam [out prefix]]: cellPamf and cellDmux on guest
 * memory. Without a file a small movie is made here: MPEG-2 pictures and AC-3
 * frames cut over packets at odd places. Every unit must come back whole, in
 * order, with its stamp, while the title releases them late and hands the
 * file over in pieces. With a file its units go to <prefix>.v / <prefix>.a.
 *
 *   cc -std=gnu17 -Iinclude -o t libs/codec/tests/test_pamf_dmux.c -lpthread
 * Run by tools/test_pamf_dmux.py.
 */
#include "../cellPamf.c"
#undef EA
#include "../cellDmux.c"
#include <unistd.h>

uint8_t* vm_base; uint32_t ppu_vm_size; uint32_t ppu_hle_inject_base = 0x0F000000u;
int g_resv_store_active; uint32_t g_ww_lo, g_ww_hi;
void ppu_resv_break_store(uint64_t ea) { (void)ea; }
void ps3_ww_report_inline(uint32_t a, uint64_t v, int w) { (void)a; (void)v; (void)w; }
int spu_coh_is_reserved(uint32_t a) { (void)a; return 0; }
void spu_coh_notify_write(uint32_t a) { (void)a; }
void spu_lockline_lock(void) {}
void spu_lockline_unlock(void) {}

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)
#define P(x) ((void*)(uintptr_t)(x))

static atomic_int done, found[2];
static void caller(uint32_t opd, uint64_t a, uint64_t b, uint64_t c, uint64_t d, uint64_t e, uint64_t f, uint64_t g, uint64_t h)
{
    (void)a; (void)e; (void)f; (void)g; (void)h;
    if (opd == 0x100) { if (vm_read32((u32)b) == CELL_DMUX_MSG_TYPE_DEMUX_DONE) { CHECK(vm_read64((u32)b + 8) == 77 && c == 5, "message"); done++; } }
    else { CHECK(vm_read32((u32)c) == CELL_DMUX_ES_MSG_TYPE_AU_FOUND, "stream message"); found[d]++; }
}
ps3_guest_caller_fn g_ps3_guest_caller = caller;

static u8* file; static u32 file_n;
static void put(const void* p, u32 n) { file = realloc(file, file_n + n); memcpy(file + file_n, p, n); file_n += n; }
static u8 es[2][400000]; static u32 es_n[2]; static u32 unit_at[2][300], units[2]; static u64 unit_pts[2][300];

static void pes(int s, u32 from, u32 n, u64 pts)
{
    u8 h[32] = { 0, 0, 1, s ? 0xBD : 0xE0, 0, 0, 0x81, pts == DMX_NO_TS ? 0 : 0x80, 0 }; u32 k = 9;
    if (pts != DMX_NO_TS) { h[8] = 5; h[9] = 0x21 | (u8)(pts >> 29 & 14); h[10] = (u8)(pts >> 22); h[11] = 1 | (u8)(pts >> 14); h[12] = (u8)(pts >> 7); h[13] = 1 | (u8)(pts << 1); k = 14; }
    if (s) { h[k] = 0x31; k += 4; }
    const u32 len = k - 6 + n; h[4] = (u8)(len >> 8); h[5] = (u8)len;
    put(h, k); put(es[s] + from, n);
}
static void make(void)
{
    u32 r = 1;
    for (int i = 0; i < 200; i++) {
        unit_at[0][i] = es_n[0]; unit_pts[0][i] = 90000 + 3003u * (u32)i;
        u8* p = es[0] + es_n[0]; u32 n = 0;
        if (i % 15 == 0) { static const u8 q[] = { 0, 0, 1, 0xB3, 9, 9, 9, 0, 0, 1, 0xB5, 1, 0, 0, 1, 0xB8, 4 }; memcpy(p, q, sizeof q); n = sizeof q; }
        static const u8 pc[] = { 0, 0, 1, 0x00, 7, 7, 0, 0, 1, 0xB5, 8, 0, 0, 1, 0x01 }; memcpy(p + n, pc, sizeof pc); n += sizeof pc;
        const u32 m = 200 + (r = r * 1103515245u + 12345u) / 65536u % 1500u;
        while (m > 0 && n < m + 32u) { r = r * 1103515245u + 12345u; p[n++] = 1 + (u8)((r >> 16) % 250u); }
        es_n[0] += n;
    }
    units[0] = 200; unit_at[0][200] = es_n[0];
    for (int i = 0; i < 100; i++) {
        unit_at[1][i] = es_n[1]; unit_pts[1][i] = 90000 + 2880u * (u32)i;
        u8* p = es[1] + es_n[1]; memset(p, i + 1, 768); p[0] = 0x0B; p[1] = 0x77; p[4] = 20;   /* 192 kbit/s, 48 kHz: 768 bytes */
        es_n[1] += 768;
    }
    units[1] = 100; unit_at[1][100] = es_n[1];
    u8 h[0x800] = "PAMF0041"; h[11] = 1; h[0x59] = 1; h[0x5A] = 0x5F; h[0x5B] = 0x90; h[0x87] = 2;
    static const u8 v[] = { 2, 0, 0, 0, 0xE0, 0, 0x20, 0x78, 0, 0, 0, 0, 0, 0, 0, 0, 0x44, 0, 0xC4, 1, 0, 0, 0, 0, 0, 0x50, 0, 0x2C, 5, 0, 2, 0xC0, 0, 0, 0, 0, 0xA0, 6, 6, 6 };
    static const u8 a[] = { 0x81, 0, 0, 0, 0xBD, 0x31, 0x20, 0x14, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 2, 1 };
    memcpy(h + 0x88, v, sizeof v); memcpy(h + 0xB8, a, sizeof a); put(h, sizeof h);
    u32 at[2] = { 0, 0 }, un[2] = { 0, 0 };
    while (at[0] < es_n[0] || at[1] < es_n[1]) {
        static const u8 pack[14] = { 0, 0, 1, 0xBA, 0x44, 0, 4, 0, 4, 1, 1, 1, 3, 0xF8 }; put(pack, 14);
        for (int s = 0; s < 2; s++) if (at[s] < es_n[s]) {
            u32 n = s ? 1000 : 1900; if (n > es_n[s] - at[s]) n = es_n[s] - at[s];
            while (un[s] < units[s] && unit_at[s][un[s]] < at[s]) unit_pts[s][un[s]++] = s ? unit_pts[s][un[s]] : DMX_NO_TS;
            pes(s, at[s], n, un[s] < units[s] && unit_at[s][un[s]] < at[s] + n ? unit_pts[s][un[s]] : DMX_NO_TS);
            if (un[s] < units[s] && unit_at[s][un[s]] < at[s] + n) un[s]++;
            at[s] += n;
        }
    }
    static const u8 e[4] = { 0, 0, 1, 0xB9 }; put(e, 4);
}

int main(int argc, char** argv)
{
    vm_base = calloc(1, 0x10000000u);
    FILE* o[2] = { 0, 0 };
    if (argc > 1) {
        FILE* f = fopen(argv[1], "rb"); static u8 b[1 << 20]; size_t n;
        if (!f) return 2;
        while ((n = fread(b, 1, sizeof b, f)) > 0 && file_n < 400u << 20) put(b, (u32)n);
        if (argc > 2) for (int s = 0; s < 2; s++) { char t[512]; snprintf(t, sizeof t, "%s.%c", argv[2], "va"[s]); o[s] = fopen(t, "wb"); }
    } else make();

    /* the header */
    const u32 H = 0x20000, R = 0x1000, T = 0x2000;
    CHECK((u32)cellPamfReaderGetNumberOfStreams(P(0x3000)) == CELL_PAMF_ERROR_INVALID_ARG, "a reader never set up");
    memcpy(vm_base + H, file, 0x800);
    CHECK(cellPamfGetHeaderSize(P(H), 0, P(T)) == 0 && vm_read64(T) == 0x800, "header size");
    CHECK(cellPamfReaderInitialize(P(R), P(H), 0, 0) == 0, "initialize");
    CHECK(cellPamfReaderSetStreamWithTypeAndIndex(P(R), 20, 0) == 0, "the video");
    CHECK(cellPamfReaderGetStreamInfo(P(R), P(T), 0x18) == 0, "video info");
    printf("%u x %u, level %u, rate %u\n", vm_read16(T + 0xA), vm_read16(T + 0xC), vm_read8(T), vm_read8(T + 3));
    if (argc < 2) CHECK(vm_read16(T + 0xA) == 1280 && vm_read16(T + 0xC) == 704 && vm_read8(T) == 3 && vm_read8(T + 3) == 4, "video info");
    const int audio = cellPamfReaderGetNumberOfSpecificStreams(P(R), 21);

    /* the streams */
    vm_write32(0x200, 0x100); vm_write32(0x204, 5);
    CHECK(cellDmuxOpen(P(T), P(T), P(0x200), P(0x210)) == 0, "open");
    const u32 d = vm_read32(0x210); u32 h[2] = { 0, 0 };
    for (int s = 0; s < 1 + (audio > 0); s++) {
        cellPamfReaderSetStreamWithTypeAndIndex(P(R), 20 + (u32)s, 0);
        cellPamfReaderGetEsFilterId(P(R), P(0x220));
        vm_write32(0x240, 0x100000u + 0x400000u * (u32)s); vm_write32(0x244, argc > 1 ? 0x300000 : 0x8000);
        vm_write32(0x250, 0x104); vm_write32(0x254, (u32)s);
        CHECK(cellDmuxEnableEs(d, P(0x220), P(0x240), P(0x250), P(0), P(0x260)) == 0, "stream %d on", s);
        h[s] = vm_read32(0x260);
    }
    u32 pos = 0x800, n[2] = { 0, 0 }; int sent = 0; u32 held[2] = { 0, 0 }; int idle = 0;
    while (idle < 2000) {
        if (pos < file_n && done == sent) {
            const u32 k = file_n - pos < 0x9000 ? file_n - pos : argc > 1 ? (file_n - pos < 0x40000 ? file_n - pos : 0x40000) : 0x9000;
            memcpy(vm_base + 0xA00000, file + pos, k);
            if (cellDmuxSetStream(d, 0xA00000, k, sent == 0, 77) == 0) { pos += k; sent++; }
        }
        int got = 0;
        for (int s = 0; s < 2; s++) {
            if (!h[s]) continue;
            if (cellDmuxGetAu(h[s], P(0x270), P(0x274)) == 0) {
                const u32 it = vm_read32(0x270), ea = vm_read32(it), z = vm_read32(it + 4); const u64 pts = vm_read64(it + 0x18);
                if (o[s]) fwrite(vm_base + ea, 1, z, o[s]);
                if (argc < 2) {
                    CHECK(n[s] < units[s] && z == unit_at[s][n[s] + 1] - unit_at[s][n[s]] && !memcmp(vm_base + ea, es[s] + unit_at[s][n[s]], z), "unit %d.%u of %u bytes", s, n[s], z);
                    CHECK(pts == unit_pts[s][n[s]], "unit %d.%u: stamp %llx, not %llx", s, n[s], (unsigned long long)pts, (unsigned long long)unit_pts[s][n[s]]);
                }
                n[s]++; held[s]++; got = 1;
            }
            if (held[s] > 3 || (held[s] && !got)) { CHECK(cellDmuxReleaseAu(h[s]) == 0, "release"); held[s]--; got = 1; }
        }
        if (got) idle = 0; else { usleep(200); if (pos >= file_n) idle++; }
    }
    printf("%u video units, %u audio units, %d buffers\n", n[0], n[1], sent);
    if (argc < 2) CHECK(n[0] == units[0] && n[1] == units[1], "all of them");
    CHECK(done == sent && found[0] == (int)n[0] && found[1] == (int)n[1], "messages: %d done, %d + %d found", done, found[0], found[1]);
    CHECK(cellDmuxClose(d) == 0, "close");
    printf("test_pamf_dmux: %d failure(s)\n", fails);
    return fails != 0;
}
