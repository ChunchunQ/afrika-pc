/*
 * ps3recomp - cellJpgEnc HLE implementation
 *
 * Real JPEG encoding via stb_image_write.h.
 * stb_image_write is compiled in cellPngEnc.c (STB_IMAGE_WRITE_IMPLEMENTATION).
 */

#include "cellJpgEnc.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "../../runtime/ppu/ppu_memory.h"   /* vm_write*: guest EA -> host, byte-swapped */
#include "../filesystem/cellFs.h"   /* cellfs_translate_path */
#include "../guest_struct.h"   /* GUEST_EA, guest_struct_load/store */

/* stb_image_write (declarations only — implementation in cellPngEnc.c) */
#include "stb_image_write.h"

/* Internal state */

typedef struct {
    int in_use;
    CellJpgEncParam param;
} JpgEncHandle;

static JpgEncHandle s_handles[CELL_JPGENC_HANDLE_MAX];

/* Write callback */
typedef struct { u8* data; u32 size; u32 capacity; } JpgWriteCtx;

static void jpg_write_cb(void* context, void* data, int size)
{
    JpgWriteCtx* ctx = (JpgWriteCtx*)context;
    if (ctx->size + (u32)size > ctx->capacity) {
        u32 new_cap = (ctx->capacity * 2 > ctx->size + (u32)size)
                      ? ctx->capacity * 2 : ctx->size + (u32)size + 4096;
        u8* p = (u8*)realloc(ctx->data, new_cap);
        if (!p) return;
        ctx->data = p;
        ctx->capacity = new_cap;
    }
    memcpy(ctx->data + ctx->size, data, (size_t)size);
    ctx->size += (u32)size;
}

/* API */

s32 cellJpgEncQueryAttr(const CellJpgEncParam* param, u32* workMemSize)
{
    (void)param;
    if (!workMemSize) return (s32)CELL_JPGENC_ERROR_INVALID_ARGUMENT;
    vm_write32((u32)(uintptr_t)workMemSize, (u32)1024 * 1024);
    return CELL_OK;
}

s32 cellJpgEncCreate(const CellJpgEncParam* param, CellJpgEncHandle* handle)
{
    printf("[cellJpgEnc] Create(%ux%u, quality=%u)\n",
           param ? vm_read32(GUEST_EA(param) + (u32)offsetof(CellJpgEncParam, width)) : 0,
           param ? vm_read32(GUEST_EA(param) + (u32)offsetof(CellJpgEncParam, height)) : 0,
           param ? vm_read32(GUEST_EA(param) + (u32)offsetof(CellJpgEncParam, quality)) : 0);
    if (!param || !handle) return (s32)CELL_JPGENC_ERROR_INVALID_ARGUMENT;

    for (int i = 0; i < CELL_JPGENC_HANDLE_MAX; i++) {
        if (!s_handles[i].in_use) {
            memset(&s_handles[i], 0, sizeof(JpgEncHandle));
            s_handles[i].in_use = 1;
            guest_struct_load(&s_handles[i].param, GUEST_EA(param),
                              (u32)sizeof(s_handles[i].param));
            if (s_handles[i].param.quality == 0) s_handles[i].param.quality = 85;
            vm_write32((u32)(uintptr_t)handle, (u32)i);
            return CELL_OK;
        }
    }
    return (s32)CELL_JPGENC_ERROR_OUT_OF_MEMORY;
}

s32 cellJpgEncDestroy(CellJpgEncHandle handle)
{
    if (handle >= CELL_JPGENC_HANDLE_MAX || !s_handles[handle].in_use)
        return (s32)CELL_JPGENC_ERROR_INVALID_ARGUMENT;
    s_handles[handle].in_use = 0;
    return CELL_OK;
}

s32 cellJpgEncEncode(CellJpgEncHandle handle, const void* inputData,
                       CellJpgEncOutputInfo* outputInfo)
{
    if (handle >= CELL_JPGENC_HANDLE_MAX || !s_handles[handle].in_use)
        return (s32)CELL_JPGENC_ERROR_INVALID_ARGUMENT;
    if (!inputData || !outputInfo) return (s32)CELL_JPGENC_ERROR_INVALID_ARGUMENT;

    JpgEncHandle* h = &s_handles[handle];
    u32 w = h->param.width, hp = h->param.height;
    int ch = 3;
    const u8* src = (const u8*)inputData;
    u8* rgb = NULL;

    if (h->param.colorSpace == CELL_JPGENC_COLOR_SPACE_ARGB) {
        rgb = (u8*)malloc(w * hp * 3);
        if (!rgb) return (s32)CELL_JPGENC_ERROR_OUT_OF_MEMORY;
        for (u32 i = 0; i < w * hp; i++) {
            rgb[i*3] = src[i*4+1]; rgb[i*3+1] = src[i*4+2]; rgb[i*3+2] = src[i*4+3];
        }
        src = rgb;
    } else if (h->param.colorSpace == CELL_JPGENC_COLOR_SPACE_RGBA) {
        rgb = (u8*)malloc(w * hp * 3);
        if (!rgb) return (s32)CELL_JPGENC_ERROR_OUT_OF_MEMORY;
        for (u32 i = 0; i < w * hp; i++) {
            rgb[i*3] = src[i*4]; rgb[i*3+1] = src[i*4+1]; rgb[i*3+2] = src[i*4+2];
        }
        src = rgb;
    } else if (h->param.colorSpace == CELL_JPGENC_COLOR_SPACE_GRAYSCALE) {
        ch = 1;
    }

    JpgWriteCtx ctx = {0};
    ctx.capacity = w * hp * ch;
    ctx.data = (u8*)malloc(ctx.capacity);
    if (!ctx.data) { free(rgb); return (s32)CELL_JPGENC_ERROR_OUT_OF_MEMORY; }

    int ok = stbi_write_jpg_to_func(jpg_write_cb, &ctx, (int)w, (int)hp,
                                     ch, src, (int)h->param.quality);
    free(rgb);
    if (!ok) { free(ctx.data); return (s32)CELL_JPGENC_ERROR_FATAL; }

    /* The encoded bytes have nowhere to go. CellJpgEncOutputInfo.outputData is a
     * pointer the TITLE reads, and what we have is a host malloc -- writing it
     * would hand the guest an address it cannot touch (and the old code leaked
     * the buffer besides). Report the size and a null pointer, which the caller
     * can at least test.
     *
     * ponytail: the real API hands the encoder a destination buffer at open
     * time; wire that through cellJpgEncOpen and the data has somewhere to land.
     */
    u32 out_ea = GUEST_EA(outputInfo);
    vm_write32(out_ea + (u32)offsetof(CellJpgEncOutputInfo, outputData), 0);
    vm_write32(out_ea + (u32)offsetof(CellJpgEncOutputInfo, outputSize), ctx.size);
    free(ctx.data);
    return CELL_OK;
}

s32 cellJpgEncReset(CellJpgEncHandle handle)
{
    if (handle >= CELL_JPGENC_HANDLE_MAX || !s_handles[handle].in_use)
        return (s32)CELL_JPGENC_ERROR_INVALID_ARGUMENT;
    return CELL_OK;
}

/* [NOBK] the SDK's own calls (cellJpgEnc.h) */
static u32 s_open, s_stream_at, s_stream_size, s_stream_ready;
s32 cellJpgEncOpen(const void* config, const void* resource, u32* handle)
{
    (void)resource;
    if (!config || !handle) return (s32)CELL_JPGENC_ERROR_INVALID_ARGUMENT;
    vm_write32((u32)(uintptr_t)handle, ++s_open);
    s_stream_size = s_stream_ready = 0;
    return CELL_OK;
}
s32 cellJpgEncClose(u32 handle) { (void)handle; return CELL_OK; }
s32 cellJpgEncWaitForInput(u32 handle, u32 block) { (void)handle; (void)block; return CELL_OK; }
s32 cellJpgEncEncodePicture(u32 handle, const void* picture, const void* param, const void* output)
{
    (void)handle;
    if (!picture || !param || !output) return (s32)CELL_JPGENC_ERROR_INVALID_ARGUMENT;
    const u32 pic = (u32)(uintptr_t)picture, par = (u32)(uintptr_t)param, out = (u32)(uintptr_t)output;
    const u32 w = vm_read32(pic), h = vm_read32(pic + 4), space = vm_read32(pic + 8), from = vm_read32(pic + 12);
    u32 quality = vm_read32(par + 16);
    const u32 location = vm_read32(out), name = vm_read32(out + 4), to = vm_read32(out + 8), limit = vm_read32(out + 12);   /* location 0 = a file, 1 = memory */
    printf("[cellJpgEnc] EncodePicture(%ux%u, colours %u, quality %u) -> %s 0x%08X, limit %u\n", w, h, space, quality, location ? "memory" : "file", location ? to : name, limit);
    if (!w || !h || w > 8192 || h > 8192 || !from || (location ? !to : !name)) return (s32)CELL_JPGENC_ERROR_NOT_SUPPORTED;
    if (quality < 1 || quality > 100) quality = 90;
    JpgWriteCtx ctx = {0};
    ctx.capacity = w * h; ctx.data = (u8*)malloc(ctx.capacity);
    if (!ctx.data) return (s32)CELL_JPGENC_ERROR_OUT_OF_MEMORY;
    if (!stbi_write_jpg_to_func(jpg_write_cb, &ctx, (int)w, (int)h, 3, vm_base + from, (int)quality) || (limit && ctx.size > limit)) {
        free(ctx.data);
        return (s32)CELL_JPGENC_ERROR_FATAL;
    }
    if (location) memcpy(vm_base + to, ctx.data, ctx.size);
    else {
        char host[1024];
        FILE* f = cellfs_translate_path((const char*)vm_base + name, host, sizeof host) == 0 ? fopen(host, "wb") : NULL;
        const int written = f && fwrite(ctx.data, 1, ctx.size, f) == ctx.size;
        if (f) fclose(f);
        if (!written) { free(ctx.data); return (s32)CELL_JPGENC_ERROR_FATAL; }
    }
    free(ctx.data);
    s_stream_at = location ? to : 0; s_stream_size = ctx.size; s_stream_ready = 1;
    return CELL_OK;
}
s32 cellJpgEncWaitForOutput(u32 handle, u32* streamInfoNum, u32 block)
{
    (void)handle; (void)block;
    if (streamInfoNum) vm_write32((u32)(uintptr_t)streamInfoNum, s_stream_ready);
    return CELL_OK;
}
s32 cellJpgEncGetStreamInfo(u32 handle, void* info)
{
    (void)handle;
    if (!info) return (s32)CELL_JPGENC_ERROR_INVALID_ARGUMENT;
    const u32 ea = (u32)(uintptr_t)info;
    vm_write32(ea + 0x10, s_stream_at);
    vm_write32(ea + 0x14, s_stream_size);
    s_stream_ready = 0;
    return CELL_OK;
}
