/*
 * ps3recomp - cellFont HLE implementation
 *
 * Font system with optional stb_truetype.h backend for actual TTF rendering.
 * Without stb_truetype or without any font file, returns valid (but empty)
 * glyph data so games don't crash.
 *
 * The console's system fonts are not ours to ship. OpenFontset looks for a
 * stand-in: PS3_SYSTEM_FONT=<file>, then font/system.ttf beside the exe, then
 * the console's own file if the player's dev_flash is in the VFS root, then a
 * font the host has installed (see font_system_file).
 */

#include "cellFont.h"
#include "../../runtime/ppu/ppu_memory.h"   /* GUEST_PTR, vm_read/vm_write: guest EA -> host */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "../../runtime/ppu/ppu_context.h"  /* scale, weight and pen position arrive in f1, f2 */

/* Try to include stb_truetype */
#if __has_include("stb_truetype.h")
  #define FONT_HAS_STB 1
  #ifndef STB_TRUETYPE_IMPLEMENTATION
    #define STB_TRUETYPE_IMPLEMENTATION
  #endif
  #include "stb_truetype.h"
#elif defined(PS3RECOMP_HAS_STB_TRUETYPE)
  #define FONT_HAS_STB 1
  #include "stb_truetype.h"
#else
  #define FONT_HAS_STB 0
#endif

/* ---------------------------------------------------------------------------
 * Internal state
 * -----------------------------------------------------------------------*/

/* A font file in host memory, shared by every CellFont opened from it. */
typedef struct FontData {
    int     refs;
    int     owned;          /* 0: bytes borrowed from the guest */
    u8*     bytes;
    u32     size;
#if FONT_HAS_STB
    stbtt_fontinfo stb;
#endif
    int     valid;
} FontData;

typedef struct {
    int       in_use;
    u32       type;
    FontData* data;         /* NULL: no file, empty glyphs */
    float     scale_x, scale_y;       /* em size in pixels */
    float     render_x, render_y;     /* cellFontSetupRender*; 0 = as scale */
    float     dpi_x, dpi_y;
    float     weight, slant;
    float     render_weight, render_slant;
    u32       renderer;     /* guest EA of the bound CellFontRenderer, 0 = none */
} FontSlot;

static int      s_font_initialized = 0;
static u32      s_open_mode = CELL_FONT_OPEN_MODE_DEFAULT;
static FontSlot s_fonts[CELL_FONT_MAX_OPENED];
static FontData* s_system_font;       /* opened once, kept until cellFontEnd */
static int      s_system_font_tried;

/* Guest heap (sysPrxForUser.c): glyph images and glyph objects are handed to
 * the title by address. */
void* _sys_malloc(u32 size);
s32   _sys_free(void* ptr);
extern const char* ppu_vfs_root;

/* ---------------------------------------------------------------------------
 * Guest structures
 *
 * Every pointer argument here is a guest address, every field big-endian.
 * Offsets are the guest ABI, listed explicitly so they cannot drift with a
 * host compiler's padding.
 *
 *   CellFont            0x100 bytes, opaque: our tagged handle, type, scale
 *   CellFontRenderer    0x100 bytes, opaque: tag, glyph image EA, its size
 *   CellFontRenderSurface  buffer, widthByte, pixelSizeByte, width, height,
 *                          scissor x0 y0 x1 y1
 *   CellFontImageTransInfo image, imageWidthByte, imageWidth, imageHeight,
 *                          surface, surfWidthByte
 *   CellFontGlyph          8 bytes, then CellFontGlyphMetrics
 * -----------------------------------------------------------------------*/
enum {
    FONT_O_HANDLE = 0,  FONT_O_TYPE = 4,  FONT_O_SCALEX = 8, FONT_O_SCALEY = 12,
    REND_O_TAG = 0,     REND_O_IMAGE = 4, REND_O_SIZE = 8,
    SURF_O_BUFFER = 0,  SURF_O_WIDTHBYTE = 4, SURF_O_PIXELSIZE = 8,
    SURF_O_WIDTH  = 12, SURF_O_HEIGHT = 16,
    SURF_O_X0 = 20, SURF_O_Y0 = 24, SURF_O_X1 = 28, SURF_O_Y1 = 32,
    TRANS_O_IMAGE = 0,  TRANS_O_IMAGEWIDTHBYTE = 4, TRANS_O_WIDTH = 8,
    TRANS_O_HEIGHT = 12, TRANS_O_SURFACE = 16, TRANS_O_SURFWIDTHBYTE = 20,
    LAY_O_BASELINEY = 0, LAY_O_LINEHEIGHT = 4, LAY_O_EFFECTHEIGHT = 8,
    GLYPH_O_METRICS = 8, GLYPH_SIZE = 0x40
};
/* Tags, so a zeroed or never-opened CellFont is not taken for the first slot. */
#define FONT_TAG 0x464F0000u
#define REND_TAG 0x52454E44u

#define FONT_EA(p) ((u32)(uintptr_t)(p))

/* CellFontGlyphMetrics is eight consecutive floats in guest order. */
static void font_metrics_store(u32 ea, const CellFontGlyphMetrics* h)
{
    if (!ea) return;
    vm_write_f32(ea +  0, h->width);
    vm_write_f32(ea +  4, h->height);
    vm_write_f32(ea +  8, h->h_bearing_x);
    vm_write_f32(ea + 12, h->h_bearing_y);
    vm_write_f32(ea + 16, h->h_advance);
    vm_write_f32(ea + 20, h->v_bearing_x);
    vm_write_f32(ea + 24, h->v_bearing_y);
    vm_write_f32(ea + 28, h->v_advance);
}

static FontSlot* font_get_slot(const CellFont* font)
{
    u32 ea = FONT_EA(font);
    if (!ea) return NULL;
    u32 handle = vm_read32(ea + FONT_O_HANDLE);
    if ((handle & 0xFFFF0000u) != FONT_TAG || (handle & 0xFFFFu) >= CELL_FONT_MAX_OPENED)
        return NULL;
    FontSlot* slot = &s_fonts[handle & 0xFFFFu];
    return slot->in_use ? slot : NULL;
}

/* ---------------------------------------------------------------------------
 * Font files
 * -----------------------------------------------------------------------*/

static FontData* font_data_new(u8* bytes, u32 size, int owned, u32 sub)
{
    FontData* d = (FontData*)calloc(1, sizeof *d);
    if (!d) return NULL;
    d->refs = 1; d->owned = owned; d->bytes = bytes; d->size = size;
#if FONT_HAS_STB
    int off = size > 12 ? stbtt_GetFontOffsetForIndex(bytes, (int)sub) : -1;
    d->valid = off >= 0 && stbtt_InitFont(&d->stb, bytes, off);
#else
    (void)sub;
#endif
    return d;
}

static void font_data_release(FontData* d)
{
    if (!d || --d->refs > 0) return;
    if (d->owned) free(d->bytes);
    free(d);
}

static FontData* font_data_from_file(const char* path, u32 sub)
{
    FILE* f = path && *path ? fopen(path, "rb") : NULL;
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    u8* b = size > 0 ? (u8*)malloc((size_t)size) : NULL;
    FontData* d = NULL;
    if (b && fread(b, 1, (size_t)size, f) == (size_t)size)
        d = font_data_new(b, (u32)size, 1, sub);
    fclose(f);
    if (!d) free(b);
    return d;
}

/* The stand-in for the console's system fonts, one file for every fontset. */
static FontData* font_system_file(void)
{
    if (s_system_font_tried) return s_system_font;
    s_system_font_tried = 1;
    char flash[1024];
    snprintf(flash, sizeof flash, "%s/dev_flash/data/font/SCE-PS3-RD-R-LATIN.TTF",
             ppu_vfs_root ? ppu_vfs_root : ".");
    const char* const list[] = {
        getenv("PS3_SYSTEM_FONT"), "font/system.ttf", "font/system.otf", flash,
#ifdef _WIN32
        "C:\\Windows\\Fonts\\segoeui.ttf", "C:\\Windows\\Fonts\\arial.ttf",
#else
        "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
        "/usr/share/fonts/TTF/DejaVuSans.ttf",
        "/System/Library/Fonts/Helvetica.ttc",
#endif
    };
    for (size_t i = 0; i < sizeof list / sizeof list[0]; i++) {
        FontData* d = font_data_from_file(list[i], 0);
        if (d && d->valid) {
            printf("[cellFont] system fontsets use %s\n", list[i]);
            return s_system_font = d;
        }
        font_data_release(d);
    }
    printf("[cellFont] no system font found: text drawn through it stays empty\n");
    return NULL;
}

static s32 font_open(CellFont* font, FontData* d, u32 type)
{
    for (u32 i = 0; i < CELL_FONT_MAX_OPENED; i++) {
        FontSlot* s = &s_fonts[i];
        if (s->in_use) continue;
        memset(s, 0, sizeof *s);
        s->in_use = 1; s->type = type; s->data = d;
        s->scale_x = s->scale_y = 16.0f;
        s->dpi_x = s->dpi_y = 72.0f;
        s->weight = s->render_weight = 1.0f;
        vm_write32(FONT_EA(font) + FONT_O_HANDLE, FONT_TAG | i);
        vm_write32(FONT_EA(font) + FONT_O_TYPE, type);
        vm_write_f32(FONT_EA(font) + FONT_O_SCALEX, s->scale_x);
        vm_write_f32(FONT_EA(font) + FONT_O_SCALEY, s->scale_y);
        return CELL_OK;
    }
    font_data_release(d);
    printf("[cellFont] all %d font slots are open\n", CELL_FONT_MAX_OPENED);
    return CELL_FONT_ERROR_ALLOCATION_FAILED;
}

/* ---------------------------------------------------------------------------
 * Library
 * -----------------------------------------------------------------------*/

s32 cellFontInit(const CellFontConfig* config)
{
    (void)config;
    printf("[cellFont] Init()\n");

    if (s_font_initialized)
        return CELL_FONT_ERROR_ALREADY_INITIALIZED;

    memset(s_fonts, 0, sizeof(s_fonts));
    s_font_initialized = 1;
    return CELL_OK;
}

/* cellFontInitializeWithRevision(revisionFlags, config): the entry point titles built with a newer SDK use instead of
 * cellFontInit (NID 0xF03DCC29). Without it every later cellFont call returns CELL_FONT_ERROR_UNINITIALIZED, which
 * a title that ignores the result never notices. */
s32 cellFontInitializeWithRevision(u64 revisionFlags, const CellFontConfig* config)
{
    (void)revisionFlags;
    return cellFontInit(config);
}

s32 cellFontEnd(void)
{
    printf("[cellFont] End()\n");

    if (!s_font_initialized)
        return CELL_FONT_ERROR_UNINITIALIZED;

    for (int i = 0; i < CELL_FONT_MAX_OPENED; i++) {
        if (s_fonts[i].in_use) font_data_release(s_fonts[i].data);
        s_fonts[i].in_use = 0;
    }
    font_data_release(s_system_font);
    s_system_font = NULL; s_system_font_tried = 0;

    s_font_initialized = 0;
    return CELL_OK;
}

/* cellFontFT's library: FreeType inside the firmware module. The library is an
 * opaque pointer the title only hands back to us. */
s32 cellFontInitLibraryFreeTypeWithRevision(u64 revisionFlags, const void* config, u32* lib)
{
    (void)revisionFlags; (void)config;
    if (!lib) return CELL_FONT_ERROR_INVALID_PARAMETER;
    u32 ea = FONT_EA(_sys_malloc(0x40));
    if (!ea) return CELL_FONT_ERROR_ALLOCATION_FAILED;
    vm_write32(ea, 0);
    vm_write32(FONT_EA(lib), ea);
    return CELL_OK;
}

s32 cellFontEndLibrary(CellFontLibrary lib)
{
    if (lib) _sys_free((void*)(uintptr_t)lib);
    return CELL_OK;
}

/* ---------------------------------------------------------------------------
 * Opening fonts
 * -----------------------------------------------------------------------*/

s32 cellFontOpenFontFile(CellFont* font, const char* fontPath, u32 subNum, s32 uniqueId)
{
    (void)uniqueId;
    fontPath = GUEST_PTR(fontPath, const char*);
    printf("[cellFont] OpenFontFile(%s)\n", fontPath ? fontPath : "(null)");

    if (!s_font_initialized) return CELL_FONT_ERROR_UNINITIALIZED;
    if (!font || !fontPath)  return CELL_FONT_ERROR_INVALID_PARAMETER;

    FontData* d = font_data_from_file(fontPath, subNum);
    if (!d) {
        printf("[cellFont] Cannot open font file: %s\n", fontPath);
        return CELL_FONT_ERROR_OPEN_FAILED;
    }
    return font_open(font, d, 0);
}

s32 cellFontOpenFontMemory(CellFont* font, const void* data, u32 dataSize, u32 subNum, s32 uniqueId)
{
    (void)uniqueId;
    printf("[cellFont] OpenFontMemory(size=%u)\n", dataSize);

    if (!s_font_initialized) return CELL_FONT_ERROR_UNINITIALIZED;
    if (!font || !data || dataSize == 0) return CELL_FONT_ERROR_INVALID_PARAMETER;

    FontData* d = font_data_new(GUEST_PTR(data, u8*), dataSize, 0, subNum);   /* borrowed guest buffer */
    if (!d) return CELL_FONT_ERROR_ALLOCATION_FAILED;
    return font_open(font, d, 0);
}

s32 cellFontOpenFontset(CellFontLibrary lib, CellFontType* fontType, CellFont* font)
{
    (void)lib;
    u32 want_type = fontType ? vm_read32(FONT_EA(fontType)) : 0;
    printf("[cellFont] OpenFontset(type=0x%X)\n", want_type);

    if (!s_font_initialized) return CELL_FONT_ERROR_UNINITIALIZED;
    if (!font) return CELL_FONT_ERROR_INVALID_PARAMETER;

    FontData* d = font_system_file();
    if (d) d->refs++;
    return font_open(font, d, want_type);
}

/* The same, with the font file read into memory first; ours always is. */
s32 cellFontOpenFontsetOnMemory(CellFontLibrary lib, CellFontType* fontType, CellFont* font)
{
    return cellFontOpenFontset(lib, fontType, font);
}

/* A second CellFont over the same font, with its own scale and effects. */
s32 cellFontOpenFontInstance(CellFont* openedFont, CellFont* font)
{
    if (!s_font_initialized) return CELL_FONT_ERROR_UNINITIALIZED;
    const FontSlot* from = font_get_slot(openedFont);
    if (!from || !font) return CELL_FONT_ERROR_INVALID_PARAMETER;
    if (from->data) from->data->refs++;
    const FontSlot was = *from;
    s32 rc = font_open(font, was.data, was.type);
    if (rc != (s32)CELL_OK) return rc;
    FontSlot* slot = font_get_slot(font);
    *slot = was;
    slot->renderer = 0;
    vm_write_f32(FONT_EA(font) + FONT_O_SCALEX, slot->scale_x);
    vm_write_f32(FONT_EA(font) + FONT_O_SCALEY, slot->scale_y);
    return CELL_OK;
}

s32 cellFontCloseFont(CellFont* font)
{
    if (!s_font_initialized) return CELL_FONT_ERROR_UNINITIALIZED;

    FontSlot* slot = font_get_slot(font);
    if (!slot) return CELL_FONT_ERROR_INVALID_PARAMETER;

    font_data_release(slot->data);
    slot->data = NULL;
    slot->in_use = 0;
    vm_write32(FONT_EA(font) + FONT_O_HANDLE, 0);
    return CELL_OK;
}

s32 cellFontSetFontOpenMode(u32 openMode)
{
    s_open_mode = openMode;
    return CELL_OK;
}

/* Which font of a fontset has the character. One file stands in for the whole
 * set, so there is one id. */
s32 cellFontGetFontIdCode(CellFont* font, u32 code, u32* fontId, u32* fontCode)
{
    if (!s_font_initialized) return CELL_FONT_ERROR_UNINITIALIZED;
    if (!font_get_slot(font)) return CELL_FONT_ERROR_INVALID_PARAMETER;
    if (fontId)   vm_write32(FONT_EA(fontId), 0);
    if (fontCode) vm_write32(FONT_EA(fontCode), code);
    return CELL_OK;
}

/* ---------------------------------------------------------------------------
 * Renderers. The renderer owns the buffer a glyph image is drawn into.
 * -----------------------------------------------------------------------*/

s32 cellFontCreateRenderer(CellFontLibrary lib, const void* config, CellFontRenderer* renderer)
{
    (void)lib; (void)config;
    if (!s_font_initialized) return CELL_FONT_ERROR_UNINITIALIZED;
    if (!renderer) return CELL_FONT_ERROR_INVALID_PARAMETER;
    vm_write32(FONT_EA(renderer) + REND_O_TAG, REND_TAG);
    vm_write32(FONT_EA(renderer) + REND_O_IMAGE, 0);
    vm_write32(FONT_EA(renderer) + REND_O_SIZE, 0);
    return CELL_OK;
}

static int font_is_renderer(u32 ea) { return ea && vm_read32(ea + REND_O_TAG) == REND_TAG; }

/* Room for a glyph image, kept from one character to the next. */
static u32 font_renderer_image(u32 ea, u32 bytes)
{
    u32 img = vm_read32(ea + REND_O_IMAGE);
    if (img && vm_read32(ea + REND_O_SIZE) >= bytes) return img;
    if (img) _sys_free((void*)(uintptr_t)img);
    bytes = (bytes + 0xFFFu) & ~0xFFFu;
    img = FONT_EA(_sys_malloc(bytes));
    vm_write32(ea + REND_O_IMAGE, img);
    vm_write32(ea + REND_O_SIZE, img ? bytes : 0);
    return img;
}

s32 cellFontDestroyRenderer(CellFontRenderer* renderer)
{
    u32 ea = FONT_EA(renderer);
    if (!s_font_initialized) return CELL_FONT_ERROR_UNINITIALIZED;
    if (!font_is_renderer(ea)) return CELL_FONT_ERROR_INVALID_PARAMETER;
    u32 img = vm_read32(ea + REND_O_IMAGE);
    if (img) _sys_free((void*)(uintptr_t)img);
    vm_write32(ea + REND_O_TAG, 0);
    for (int i = 0; i < CELL_FONT_MAX_OPENED; i++)
        if (s_fonts[i].renderer == ea) s_fonts[i].renderer = 0;
    return CELL_OK;
}

s32 cellFontBindRenderer(CellFont* font, CellFontRenderer* renderer)
{
    if (!s_font_initialized) return CELL_FONT_ERROR_UNINITIALIZED;

    FontSlot* slot = font_get_slot(font);
    if (!slot || !font_is_renderer(FONT_EA(renderer))) return CELL_FONT_ERROR_INVALID_PARAMETER;
    if (slot->renderer) return CELL_FONT_ERROR_RENDERER_ALREADY_BIND;
    slot->renderer = FONT_EA(renderer);
    return CELL_OK;
}

s32 cellFontUnbindRenderer(CellFont* font)
{
    if (!s_font_initialized) return CELL_FONT_ERROR_UNINITIALIZED;

    FontSlot* slot = font_get_slot(font);
    if (!slot) return CELL_FONT_ERROR_INVALID_PARAMETER;
    if (!slot->renderer) return CELL_FONT_ERROR_RENDERER_UNBIND;
    slot->renderer = 0;
    return CELL_OK;
}

s32 cellFontRenderSurfaceInit(CellFontRenderSurface* surface, void* buffer, s32 widthByte,
                              s32 pixelSizeByte, s32 w, s32 h)
{
    u32 ea = FONT_EA(surface);
    if (!ea) return CELL_FONT_ERROR_INVALID_PARAMETER;
    vm_write32(ea + SURF_O_BUFFER, FONT_EA(buffer));
    vm_write32(ea + SURF_O_WIDTHBYTE, (u32)widthByte);
    vm_write32(ea + SURF_O_PIXELSIZE, (u32)pixelSizeByte);
    vm_write32(ea + SURF_O_WIDTH, (u32)w);
    vm_write32(ea + SURF_O_HEIGHT, (u32)h);
    vm_write32(ea + SURF_O_X0, 0);
    vm_write32(ea + SURF_O_Y0, 0);
    vm_write32(ea + SURF_O_X1, (u32)w);
    vm_write32(ea + SURF_O_Y1, (u32)h);
    return CELL_OK;
}

s32 cellFontRenderSurfaceSetScissor(CellFontRenderSurface* surface, s32 x0, s32 y0, u32 w, u32 h)
{
    u32 ea = FONT_EA(surface);
    if (!ea) return CELL_FONT_ERROR_INVALID_PARAMETER;
    const s64 sw = (s32)vm_read32(ea + SURF_O_WIDTH), sh = (s32)vm_read32(ea + SURF_O_HEIGHT);
    s64 x1 = (s64)x0 + w, y1 = (s64)y0 + h;
    vm_write32(ea + SURF_O_X0, (u32)(x0 < 0 ? 0 : x0 > sw ? sw : x0));
    vm_write32(ea + SURF_O_Y0, (u32)(y0 < 0 ? 0 : y0 > sh ? sh : y0));
    vm_write32(ea + SURF_O_X1, (u32)(x1 < 0 ? 0 : x1 > sw ? sw : x1));
    vm_write32(ea + SURF_O_Y1, (u32)(y1 < 0 ? 0 : y1 > sh ? sh : y1));
    return CELL_OK;
}

/* ---------------------------------------------------------------------------
 * Scale and effects. The floats arrive in f1, f2, which the generic import
 * adapter does not pass: font_register_ctx registers these.
 * -----------------------------------------------------------------------*/

s32 cellFontSetScalePixel(CellFont* font, float w, float h)
{
    if (!s_font_initialized) return CELL_FONT_ERROR_UNINITIALIZED;

    FontSlot* slot = font_get_slot(font);
    if (!slot) return CELL_FONT_ERROR_INVALID_PARAMETER;

    slot->scale_x = w;
    slot->scale_y = h;
    vm_write_f32(FONT_EA(font) + FONT_O_SCALEX, w);
    vm_write_f32(FONT_EA(font) + FONT_O_SCALEY, h);
    return CELL_OK;
}

s32 cellFontSetScalePoint(CellFont* font, float w, float h)
{
    const FontSlot* slot = font_get_slot(font);
    if (!slot) return CELL_FONT_ERROR_INVALID_PARAMETER;
    return cellFontSetScalePixel(font, w * slot->dpi_x / 72.0f, h * slot->dpi_y / 72.0f);
}

s32 cellFontSetResolutionDpi(CellFont* font, u32 hDpi, u32 vDpi)
{
    FontSlot* slot = font_get_slot(font);
    if (!slot) return CELL_FONT_ERROR_INVALID_PARAMETER;
    slot->dpi_x = hDpi ? (float)hDpi : 72.0f;
    slot->dpi_y = vDpi ? (float)vDpi : 72.0f;
    return CELL_OK;
}

s32 cellFontSetEffectWeight(CellFont* font, float weight)
{
    FontSlot* slot = font_get_slot(font);
    if (!slot) return CELL_FONT_ERROR_INVALID_PARAMETER;
    slot->weight = weight;
    return CELL_OK;
}

s32 cellFontSetEffectSlant(CellFont* font, float slant)
{
    FontSlot* slot = font_get_slot(font);
    if (!slot) return CELL_FONT_ERROR_INVALID_PARAMETER;
    slot->slant = slant;
    return CELL_OK;
}

s32 cellFontSetupRenderScalePixel(CellFont* font, float w, float h)
{
    FontSlot* slot = font_get_slot(font);
    if (!slot) return CELL_FONT_ERROR_INVALID_PARAMETER;
    if (!slot->renderer) return CELL_FONT_ERROR_RENDERER_UNBIND;
    slot->render_x = w;
    slot->render_y = h;
    return CELL_OK;
}

s32 cellFontSetupRenderEffectWeight(CellFont* font, float weight)
{
    FontSlot* slot = font_get_slot(font);
    if (!slot) return CELL_FONT_ERROR_INVALID_PARAMETER;
    if (!slot->renderer) return CELL_FONT_ERROR_RENDERER_UNBIND;
    slot->render_weight = weight;
    return CELL_OK;
}

s32 cellFontSetupRenderEffectSlant(CellFont* font, float slant)
{
    FontSlot* slot = font_get_slot(font);
    if (!slot) return CELL_FONT_ERROR_INVALID_PARAMETER;
    if (!slot->renderer) return CELL_FONT_ERROR_RENDERER_UNBIND;
    slot->render_slant = slant;
    return CELL_OK;
}

/* ---------------------------------------------------------------------------
 * Layout and metrics
 * -----------------------------------------------------------------------*/

s32 cellFontGetHorizontalLayout(CellFont* font, CellFontHorizontalLayout* layout)
{
    if (!s_font_initialized) return CELL_FONT_ERROR_UNINITIALIZED;
    if (!layout) return CELL_FONT_ERROR_INVALID_PARAMETER;

    FontSlot* slot = font_get_slot(font);
    if (!slot) return CELL_FONT_ERROR_INVALID_PARAMETER;

    float base = slot->scale_y * 0.8f, line = slot->scale_y * 1.2f, effect = slot->scale_y;
#if FONT_HAS_STB
    if (slot->data && slot->data->valid) {
        const float k = stbtt_ScaleForMappingEmToPixels(&slot->data->stb, slot->scale_y);
        int ascent, descent, gap;
        stbtt_GetFontVMetrics(&slot->data->stb, &ascent, &descent, &gap);
        base = (float)ascent * k;
        line = (float)(ascent - descent + gap) * k;
        effect = (float)(ascent - descent) * k;
    }
#endif
    vm_write_f32(FONT_EA(layout) + LAY_O_BASELINEY, base);
    vm_write_f32(FONT_EA(layout) + LAY_O_LINEHEIGHT, line);
    vm_write_f32(FONT_EA(layout) + LAY_O_EFFECTHEIGHT, effect);
    return CELL_OK;
}

/* Metrics at an em size of sx by sy pixels, in the bitmap's whole pixels. */
static void font_metrics_host(const FontSlot* slot, u32 code, float sx, float sy,
                              CellFontGlyphMetrics* m)
{
    memset(m, 0, sizeof *m);
    m->h_advance = sx * 0.5f;           /* a character the font lacks */
    m->v_advance = sy;
#if FONT_HAS_STB
    if (slot->data && slot->data->valid) {
        const stbtt_fontinfo* f = &slot->data->stb;
        const float kx = stbtt_ScaleForMappingEmToPixels(f, sx);
        const float ky = stbtt_ScaleForMappingEmToPixels(f, sy);
        const int glyph = stbtt_FindGlyphIndex(f, (int)code);
        if (!glyph) return;
        int adv, lsb, x0, y0, x1, y1;
        stbtt_GetGlyphHMetrics(f, glyph, &adv, &lsb);
        stbtt_GetGlyphBitmapBox(f, glyph, kx, ky, &x0, &y0, &x1, &y1);
        /* [NOBK] Titles copy each glyph's rectangle over the one before it (Sony's system fonts have no glyph that reaches back): a letter
         * with a negative left bearing, like j, cut the letter before it in half. It starts at the pen instead. */
        const int back = x0 < 0 ? -x0 : 0;
        m->width       = (float)(x1 - x0);
        m->height      = (float)(y1 - y0);
        m->h_bearing_x = (float)(x0 + back);
        m->h_bearing_y = (float)-y0;
        m->h_advance   = (float)adv * kx + (float)back;
        m->v_bearing_x = -m->width * 0.5f;
        m->v_bearing_y = (sy - m->height) * 0.5f;
    }
#else
    (void)slot; (void)code;
#endif
}

static s32 font_metrics_call(CellFont* font, u32 code, CellFontGlyphMetrics* metrics, int render)
{
    if (!s_font_initialized) return CELL_FONT_ERROR_UNINITIALIZED;
    const FontSlot* slot = font_get_slot(font);
    if (!slot || !metrics) return CELL_FONT_ERROR_INVALID_PARAMETER;
    if (render && !slot->renderer) return CELL_FONT_ERROR_RENDERER_UNBIND;
    const int own = render && slot->render_y > 0.0f;
    CellFontGlyphMetrics h;
    font_metrics_host(slot, code, own ? slot->render_x : slot->scale_x,
                      own ? slot->render_y : slot->scale_y, &h);
    font_metrics_store(FONT_EA(metrics), &h);
    return CELL_OK;
}

s32 cellFontGetCharGlyphMetrics(CellFont* font, u32 code, CellFontGlyphMetrics* metrics)
{
    return font_metrics_call(font, code, metrics, 0);
}

/* The struct has horizontal and vertical bearings both, so the same call. */
s32 cellFontGetCharGlyphMetricsVertical(CellFont* font, u32 code, CellFontGlyphMetrics* metrics)
{
    return font_metrics_call(font, code, metrics, 0);
}

s32 cellFontGetRenderCharGlyphMetrics(CellFont* font, u32 code, CellFontGlyphMetrics* metrics)
{
    return font_metrics_call(font, code, metrics, 1);
}

s32 cellFontGetRenderCharGlyphMetricsVertical(CellFont* font, u32 code, CellFontGlyphMetrics* metrics)
{
    return font_metrics_call(font, code, metrics, 1);
}

/* A glyph object: here only its metrics. No title seen so far reads the outline. */
s32 cellFontGenerateCharGlyph(CellFont* font, u32 code, u32* glyph)
{
    if (!s_font_initialized) return CELL_FONT_ERROR_UNINITIALIZED;
    if (!font_get_slot(font) || !glyph) return CELL_FONT_ERROR_INVALID_PARAMETER;
    u32 ea = FONT_EA(_sys_malloc(GLYPH_SIZE));
    if (!ea) return CELL_FONT_ERROR_ALLOCATION_FAILED;
    for (u32 i = 0; i < GLYPH_SIZE; i += 4) vm_write32(ea + i, 0);
    font_metrics_call(font, code, (CellFontGlyphMetrics*)(uintptr_t)(ea + GLYPH_O_METRICS), 0);
    vm_write32(FONT_EA(glyph), ea);
    return CELL_OK;
}

s32 cellFontDeleteGlyph(CellFont* font, void* glyph)
{
    (void)font;
    if (!glyph) return CELL_FONT_ERROR_INVALID_PARAMETER;
    _sys_free(glyph);
    return CELL_OK;
}

/* ---------------------------------------------------------------------------
 * Drawing. The library draws the glyph into the renderer's own 8-bit coverage
 * image and says where on the surface it belongs; the TITLE copies it there in
 * its own pixel format. (x, y) is the pen at the top of the line.
 * -----------------------------------------------------------------------*/

s32 cellFontRenderCharGlyphImage(CellFont* font, u32 code,
                                  CellFontRenderSurface* surface,
                                  float x, float y,
                                  CellFontGlyphMetrics* metrics,
                                  CellFontImageTransInfo* transInfo)
{
    if (!s_font_initialized) return CELL_FONT_ERROR_UNINITIALIZED;

    const FontSlot* slot = font_get_slot(font);
    const u32 surf = FONT_EA(surface), out = FONT_EA(transInfo);
    if (!slot || !surf || !out) return CELL_FONT_ERROR_INVALID_PARAMETER;
    if (!slot->renderer) return CELL_FONT_ERROR_RENDERER_UNBIND;

    const float sx = slot->render_y > 0.0f ? slot->render_x : slot->scale_x;
    const float sy = slot->render_y > 0.0f ? slot->render_y : slot->scale_y;
    CellFontGlyphMetrics hm;
    font_metrics_host(slot, code, sx, sy, &hm);
    font_metrics_store(FONT_EA(metrics), &hm);

    { static int log = -1;                /* FONT_LOG=<n>: the first n glyphs drawn, where and how large */
      if (log < 0) { const char* e = getenv("FONT_LOG"); log = e ? atoi(e) : 0; }
      if (log > 0) { log--;
          fprintf(stderr, "[font] '%c' %04X at %.1f,%.1f size %.1fx%.1f surface %08X %ux%u box %.0fx%.0f bearing %.0f,%.0f\n", code >= 32 && code < 127 ? (int)code : '?',
                  code, x, y, sx, sy, vm_read32(surf + SURF_O_BUFFER), vm_read32(surf + SURF_O_X1), vm_read32(surf + SURF_O_Y1), hm.width, hm.height, hm.h_bearing_x, hm.h_bearing_y); } }
    const u32 pitch = vm_read32(surf + SURF_O_WIDTHBYTE);
    vm_write32(out + TRANS_O_IMAGE, 0);
    vm_write32(out + TRANS_O_IMAGEWIDTHBYTE, 0);
    vm_write32(out + TRANS_O_WIDTH, 0);
    vm_write32(out + TRANS_O_HEIGHT, 0);
    vm_write32(out + TRANS_O_SURFACE, vm_read32(surf + SURF_O_BUFFER));
    vm_write32(out + TRANS_O_SURFWIDTHBYTE, pitch);

#if FONT_HAS_STB
    const int w = (int)hm.width, h = (int)hm.height;
    if (!slot->data || !slot->data->valid || w <= 0 || h <= 0 || w > 4096 || h > 4096) return CELL_OK;

    const u32 stride = ((u32)w + 15u) & ~15u;
    const u32 img = font_renderer_image(slot->renderer, stride * (u32)h);
    if (!img) return CELL_FONT_ERROR_ALLOCATION_FAILED;
    const stbtt_fontinfo* f = &slot->data->stb;
    memset(vm_base + img, 0, stride * (u32)h);
    stbtt_MakeGlyphBitmap(f, vm_base + img, w, h, (int)stride,
                          stbtt_ScaleForMappingEmToPixels(f, sx),
                          stbtt_ScaleForMappingEmToPixels(f, sy),
                          stbtt_FindGlyphIndex(f, (int)code));

    /* y is the top of the line, not the baseline (RPCS3 adds the font's baseline too). Afrika's help line gives 542 for a bar from 550 to 582, and
     * every text at the top of a surface of its own, the questions and Anna's words, was cut away above it. */
    int ascent, descent, gap;
    stbtt_GetFontVMetrics(f, &ascent, &descent, &gap);
    const float base = (float)ascent * stbtt_ScaleForMappingEmToPixels(f, sy);

    /* Clip to the scissor: the title copies the rectangle without looking. */
    const int px = (int)floorf(x + hm.h_bearing_x + 0.5f), py = (int)floorf(y + base - hm.h_bearing_y + 0.5f);
    const int cx0 = (s32)vm_read32(surf + SURF_O_X0), cy0 = (s32)vm_read32(surf + SURF_O_Y0);
    const int cx1 = (s32)vm_read32(surf + SURF_O_X1), cy1 = (s32)vm_read32(surf + SURF_O_Y1);
    const int l = px < cx0 ? cx0 : px, t = py < cy0 ? cy0 : py;
    const int r = px + w > cx1 ? cx1 : px + w, b = py + h > cy1 ? cy1 : py + h;
    if (l >= r || t >= b) return CELL_OK;

    vm_write32(out + TRANS_O_IMAGE, img + (u32)(t - py) * stride + (u32)(l - px));
    vm_write32(out + TRANS_O_IMAGEWIDTHBYTE, stride);
    vm_write32(out + TRANS_O_WIDTH, (u32)(r - l));
    vm_write32(out + TRANS_O_HEIGHT, (u32)(b - t));
    vm_write32(out + TRANS_O_SURFACE, vm_read32(surf + SURF_O_BUFFER) + (u32)t * pitch
                                      + (u32)l * vm_read32(surf + SURF_O_PIXELSIZE));
#endif
    return CELL_OK;
}

/* ---------------------------------------------------------------------------
 * The calls with float arguments (see cellAudio.c's SetPortLevel). A float
 * argument also uses up its general register, so RenderCharGlyphImage's
 * metrics and transInfo are in r8, r9.
 * -----------------------------------------------------------------------*/
#define FONT_CTX_F1(name) static void hle_##name(ppu_context* c) \
    { c->gpr[3] = (u64)(s64)name((CellFont*)(uintptr_t)(u32)c->gpr[3], (float)c->fpr[1]); }
#define FONT_CTX_F2(name) static void hle_##name(ppu_context* c) \
    { c->gpr[3] = (u64)(s64)name((CellFont*)(uintptr_t)(u32)c->gpr[3], (float)c->fpr[1], (float)c->fpr[2]); }
FONT_CTX_F2(cellFontSetScalePixel)
FONT_CTX_F2(cellFontSetScalePoint)
FONT_CTX_F2(cellFontSetupRenderScalePixel)
FONT_CTX_F1(cellFontSetEffectWeight)
FONT_CTX_F1(cellFontSetEffectSlant)
FONT_CTX_F1(cellFontSetupRenderEffectWeight)
FONT_CTX_F1(cellFontSetupRenderEffectSlant)
static void hle_cellFontRenderCharGlyphImage(ppu_context* c)
{
    c->gpr[3] = (u64)(s64)cellFontRenderCharGlyphImage(
        (CellFont*)(uintptr_t)(u32)c->gpr[3], (u32)c->gpr[4],
        (CellFontRenderSurface*)(uintptr_t)(u32)c->gpr[5], (float)c->fpr[1], (float)c->fpr[2],
        (CellFontGlyphMetrics*)(uintptr_t)(u32)c->gpr[8],
        (CellFontImageTransInfo*)(uintptr_t)(u32)c->gpr[9]);
}

void font_register_ctx(void)
{
    extern void ps3_hle_register_ctx(uint32_t nid, const char* name, void (*fn)(ppu_context*));
    ps3_hle_register_ctx(0x297F0E93u, "cellFontSetScalePixel", hle_cellFontSetScalePixel);
    ps3_hle_register_ctx(0x70F3E728u, "cellFontSetScalePoint", hle_cellFontSetScalePoint);
    ps3_hle_register_ctx(0x227E1E3Cu, "cellFontSetupRenderScalePixel", hle_cellFontSetupRenderScalePixel);
    ps3_hle_register_ctx(0x25253FE4u, "cellFontSetEffectWeight", hle_cellFontSetEffectWeight);
    ps3_hle_register_ctx(0x8657C8F5u, "cellFontSetEffectSlant", hle_cellFontSetEffectSlant);
    ps3_hle_register_ctx(0xA6DC25D1u, "cellFontSetupRenderEffectWeight", hle_cellFontSetupRenderEffectWeight);
    ps3_hle_register_ctx(0x78D05E08u, "cellFontSetupRenderEffectSlant", hle_cellFontSetupRenderEffectSlant);
    ps3_hle_register_ctx(0x88BE4799u, "cellFontRenderCharGlyphImage", hle_cellFontRenderCharGlyphImage);
}
