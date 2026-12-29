/*
 * test_font_initialize_with_revision - cellFontInitializeWithRevision.
 *
 * Titles built with a newer SDK start the font library with
 * cellFontInitializeWithRevision(revisionFlags, config) instead of cellFontInit.
 * It must initialise the library: without it every later cellFont call returns
 * CELL_FONT_ERROR_UNINITIALIZED, which a title that ignores the result never
 * notices.
 *
 *   cc -std=gnu17 -I include -o test_font_initialize_with_revision libs/font/tests/test_font_initialize_with_revision.c -lm
 */
#include "../cellFont.c"

#include <assert.h>

uint8_t* vm_base;
uint32_t ppu_vm_size;
int g_resv_store_active = 0;
/* the fork's runtime: no SPU has reserved a line */
int g_spu_coh_armed;
uint32_t g_ww_lo = 0, g_ww_hi = 0;
void ppu_resv_break_store(uint64_t ea) { (void)ea; }
int  spu_coh_is_reserved(uint32_t addr) { (void)addr; return 0; }
void spu_lockline_lock(void) {}
void spu_lockline_unlock(void) {}
void spu_coh_notify_write(uint32_t addr) { (void)addr; }
void ps3_ww_report_inline(uint32_t addr, uint64_t val, int width) { (void)addr; (void)val; (void)width; }

/* the guest heap and the registry, as far as cellFont.c needs them */
const char* ppu_vfs_root;
static u32 s_heap = 0x40000u;
void* _sys_malloc(u32 n) { u32 a = s_heap; s_heap += (n + 15u) & ~15u; return (void*)(uintptr_t)a; }
s32   _sys_free(void* p) { (void)p; return 0; }
void  ps3_hle_register_ctx(uint32_t nid, const char* name, void (*fn)(ppu_context*)) { (void)nid; (void)name; (void)fn; }

#define FONT_TYPE 0x1000u
#define FONT_OUT  0x2000u

int main(void)
{
    static uint8_t mem[0x100000];
    vm_base = mem;
    ppu_vm_size = sizeof mem;

    CellFontType* type = (CellFontType*)(uintptr_t)FONT_TYPE;     /* guest addresses, as the adapter passes them */
    CellFont* font = (CellFont*)(uintptr_t)FONT_OUT;

    /* before any init the library is down */
    assert(cellFontOpenFontset(0, type, font) == CELL_FONT_ERROR_UNINITIALIZED);

    assert(cellFontInitializeWithRevision(1, NULL) == CELL_OK);
    assert(cellFontOpenFontset(0, type, font) != CELL_FONT_ERROR_UNINITIALIZED);

    /* it is the same initialisation as cellFontInit: a second one is refused */
    assert(cellFontInit(NULL) == CELL_FONT_ERROR_ALREADY_INITIALIZED);
    assert(cellFontInitializeWithRevision(1, NULL) == CELL_FONT_ERROR_ALREADY_INITIALIZED);

    /* a zeroed CellFont is not a font */
    assert(cellFontSetScalePixel((CellFont*)(uintptr_t)0x3000u, 8, 8) == CELL_FONT_ERROR_INVALID_PARAMETER);

    /* a glyph is drawn into the renderer's image; the title is told where it goes */
    {
        CellFont* inst = (CellFont*)(uintptr_t)0x3000u;
        CellFontRenderer* rend = (CellFontRenderer*)(uintptr_t)0x4000u;
        CellFontRenderSurface* surf = (CellFontRenderSurface*)(uintptr_t)0x5000u;
        CellFontGlyphMetrics* m = (CellFontGlyphMetrics*)(uintptr_t)0x6000u;
        CellFontImageTransInfo* ti = (CellFontImageTransInfo*)(uintptr_t)0x7000u;
        assert(cellFontOpenFontInstance(font, inst) == CELL_OK);
        assert(cellFontRenderCharGlyphImage(inst, 'A', surf, 0, 0, m, ti) == CELL_FONT_ERROR_RENDERER_UNBIND);
        assert(cellFontCreateRenderer(0, NULL, rend) == CELL_OK);
        assert(cellFontBindRenderer(inst, rend) == CELL_OK);
        assert(cellFontSetupRenderScalePixel(inst, 32, 32) == CELL_OK);
        assert(cellFontRenderSurfaceInit(surf, (void*)(uintptr_t)0x80000u, 512, 2, 256, 64) == CELL_OK);
        assert(cellFontRenderCharGlyphImage(inst, 'A', surf, 10, 6, m, ti) == CELL_OK);
        const u32 img = vm_read32(0x7000), pitch = vm_read32(0x7004), w = vm_read32(0x7008), h = vm_read32(0x700C);
        if (s_system_font) {                       /* the host has a font */
            u32 lit = 0;
            for (u32 y = 0; y < h; y++) for (u32 x = 0; x < w; x++) lit += mem[img + y * pitch + x] > 128;
            printf("'A' at 32 px: %ux%u, %u lit, advance %.1f, surface +0x%X\n", w, h, lit,
                   vm_read_f32(0x6000 + 16), vm_read32(0x7010) - 0x80000u);
            assert(w > 12 && h > 15 && lit > 60);
            /* y is the top of the line: the glyph sits a little under it, and stays on the 64 rows */
            const u32 at = vm_read32(0x7010) - 0x80000u, row = at / 512;
            assert(at % 512 == (10 + (u32)vm_read_f32(0x6008)) * 2);
            assert(row > 6 && row + h < 6 + 32 + 8);
            /* half outside the scissor */
            assert(cellFontRenderSurfaceSetScissor(surf, 0, 0, 20, 64) == CELL_OK);
            assert(cellFontRenderCharGlyphImage(inst, 'A', surf, 10, 6, m, ti) == CELL_OK);
            assert(vm_read32(0x7008) == 20 - 10 - (u32)vm_read_f32(0x6008));
        }
        assert(cellFontGenerateCharGlyph(font, 'A', (u32*)(uintptr_t)0x7100u) == CELL_OK);
        assert(vm_read_f32(vm_read32(0x7100) + 0x18) > 0.0f);
        assert(cellFontDestroyRenderer(rend) == CELL_OK);
    }

    /* and cellFontEnd takes it down again */
    assert(cellFontEnd() == CELL_OK);
    assert(cellFontOpenFontset(0, type, font) == CELL_FONT_ERROR_UNINITIALIZED);

    printf("test_font_initialize_with_revision: all passed\n");
    return 0;
}
