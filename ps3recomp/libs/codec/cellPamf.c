/*
 * ps3recomp - cellPamf HLE implementation
 *
 * A PAMF file's header, as the movies on a disc have it (Afrika's 290, read
 * byte by byte; big-endian):
 *   +0x00  "PAMF", +0x04 the version, "0041"
 *   +0x08  u32 header size and +0x0C u32 stream size, in units of 0x800
 *   +0x50  the sequence: +0x56 u16 and +0x58 u32 presentation start (90 kHz),
 *          +0x5C u16 and +0x5E u32 its end, +0x62 u32 mux rate bound (50 bytes/s)
 *   +0x87  u8 number of streams, then from +0x88 0x30 bytes for each:
 *          +0x00 coding type (CELL_PAMF_CODEC_TYPE_*), +0x04 stream id (E0+n
 *          video, BD private), +0x05 sub stream id, +0x06 u16 buffer size,
 *          +0x08 u32 offset and +0x0C u32 number of its entry points (0xC
 *          bytes each), +0x10 what the codec needs
 */

#include "cellPamf.h"
#include "../../runtime/ppu/ppu_memory.h"
#include <stdio.h>
#include <string.h>

#define EA(p) ((u32)(uintptr_t)(p))
#define PAMF_STREAMS   0x88u
#define PAMF_STREAM_SZ 0x30u

/* The reader's state is kept here, by the address of the title's struct. */
#define PAMF_MAX_READERS 16
static struct { u32 ea, pamf, stream; } s_readers[PAMF_MAX_READERS];
static u32 s_reader_next;

static u32 reader_pamf(CellPamfReader* reader, u32* slot)
{
    const u32 ea = EA(reader);
    for (u32 i = 0; ea && i < PAMF_MAX_READERS; i++)
        if (s_readers[i].ea == ea && s_readers[i].pamf) { *slot = i; return s_readers[i].pamf; }
    return 0;
}

static s32 pamf_check(u32 p)
{
    if (!p) return (s32)CELL_PAMF_ERROR_INVALID_ARG;
    if (vm_read32(p) != CELL_PAMF_MAGIC) return (s32)CELL_PAMF_ERROR_UNKNOWN_TYPE;
    if (!vm_read32(p + 8)) return (s32)CELL_PAMF_ERROR_INVALID_PAMF;
    return CELL_OK;
}

s32 cellPamfGetHeaderSize(const void* pamf, u64 fileSize, void* size)
{
    const s32 rc = pamf_check(EA(pamf));
    (void)fileSize;
    if (rc < 0) return rc;
    if (!size) return (s32)CELL_PAMF_ERROR_INVALID_ARG;
    vm_write64(EA(size), (u64)vm_read32(EA(pamf) + 8) * 0x800u);
    return CELL_OK;
}
s32 cellPamfGetHeaderSize2(const void* pamf, u64 fileSize, u32 attribute, void* size)
{ (void)attribute; return cellPamfGetHeaderSize(pamf, fileSize, size); }

s32 cellPamfGetStreamOffsetAndSize(const void* pamf, u64 fileSize, void* offset, void* size)
{
    const s32 rc = pamf_check(EA(pamf));
    (void)fileSize;
    if (rc < 0) return rc;
    if (offset) vm_write64(EA(offset), (u64)vm_read32(EA(pamf) + 8) * 0x800u);
    if (size)   vm_write64(EA(size),   (u64)vm_read32(EA(pamf) + 0xC) * 0x800u);
    return CELL_OK;
}

s32 cellPamfVerify(const void* pamf, u64 fileSize) { (void)fileSize; return pamf_check(EA(pamf)); }

static u32 stream_header(u32 p, u32 i) { return p + PAMF_STREAMS + i * PAMF_STREAM_SZ; }

static u32 stream_type(u32 p, u32 i)
{
    switch (vm_read8(stream_header(p, i))) {
    case CELL_PAMF_CODEC_TYPE_AVC:        return CELL_PAMF_STREAM_TYPE_AVC;
    case CELL_PAMF_CODEC_TYPE_M2V:        return CELL_PAMF_STREAM_TYPE_M2V;
    case CELL_PAMF_CODEC_TYPE_ATRAC3PLUS: return CELL_PAMF_STREAM_TYPE_ATRAC3PLUS;
    case CELL_PAMF_CODEC_TYPE_LPCM:       return CELL_PAMF_STREAM_TYPE_PAMF_LPCM;
    case CELL_PAMF_CODEC_TYPE_AC3:        return CELL_PAMF_STREAM_TYPE_AC3;
    case CELL_PAMF_CODEC_TYPE_USER_DATA:  return CELL_PAMF_STREAM_TYPE_USER_DATA;
    default:                              return CELL_PAMF_STREAM_TYPE_UNK;
    }
}
static u32 stream_channel(u32 p, u32 i)
{
    const u32 h = stream_header(p, i), major = vm_read8(h + 4);
    return major == 0xBDu ? vm_read8(h + 5) & 0xFu : major & 0xFu;
}
static int type_is(u32 type, u32 want)
{
    if (want == CELL_PAMF_STREAM_TYPE_VIDEO) return type <= CELL_PAMF_STREAM_TYPE_M2V;
    if (want == CELL_PAMF_STREAM_TYPE_AUDIO) return type >= CELL_PAMF_STREAM_TYPE_ATRAC3PLUS && type <= CELL_PAMF_STREAM_TYPE_AC3;
    return type == want;
}

s32 cellPamfReaderInitialize(CellPamfReader* reader, const void* pamf, u64 fileSize, u32 attribute)
{
    const u32 p = EA(pamf), ea = EA(reader);
    (void)fileSize; (void)attribute;
    if (!ea) return (s32)CELL_PAMF_ERROR_INVALID_ARG;
    u32 slot = PAMF_MAX_READERS;
    for (u32 i = 0; i < PAMF_MAX_READERS; i++) if (s_readers[i].ea == ea) { slot = i; break; }
    if (slot == PAMF_MAX_READERS) slot = s_reader_next++ % PAMF_MAX_READERS;
    s_readers[slot].ea = ea; s_readers[slot].pamf = 0; s_readers[slot].stream = 0;
    const s32 rc = pamf_check(p);
    if (rc < 0) return rc;
    s_readers[slot].pamf = p;
    fprintf(stderr, "[cellPamf] a movie of %.1f s, %u stream(s):", (double)(vm_read32(p + 0x5E) - vm_read32(p + 0x58)) / 90000.0, vm_read8(p + 0x87));
    for (u32 i = 0; i < vm_read8(p + 0x87); i++)
        fprintf(stderr, " %02X/%02X.%02X", vm_read8(stream_header(p, i)), vm_read8(stream_header(p, i) + 4), vm_read8(stream_header(p, i) + 5));
    fputc('\n', stderr);
    return CELL_OK;
}

static s32 reader_time(CellPamfReader* reader, void* ts, u32 at)
{
    u32 slot; const u32 p = reader_pamf(reader, &slot);
    if (!p || !ts) return (s32)CELL_PAMF_ERROR_INVALID_ARG;
    vm_write32(EA(ts), vm_read16(p + at)); vm_write32(EA(ts) + 4, vm_read32(p + at + 2));
    return CELL_OK;
}
s32 cellPamfReaderGetPresentationStartTime(CellPamfReader* reader, void* ts) { return reader_time(reader, ts, 0x56); }
s32 cellPamfReaderGetPresentationEndTime(CellPamfReader* reader, void* ts)   { return reader_time(reader, ts, 0x5C); }
u32 cellPamfReaderGetMuxRateBound(CellPamfReader* reader)
{
    u32 slot; const u32 p = reader_pamf(reader, &slot);
    return p ? vm_read32(p + 0x62) & 0x3FFFFFu : 0;
}

s32 cellPamfReaderGetNumberOfStreams(CellPamfReader* reader)
{
    u32 slot; const u32 p = reader_pamf(reader, &slot);
    return p ? (s32)vm_read8(p + 0x87) : (s32)CELL_PAMF_ERROR_INVALID_ARG;
}
s32 cellPamfReaderGetNumberOfSpecificStreams(CellPamfReader* reader, u32 streamType)
{
    u32 slot; const u32 p = reader_pamf(reader, &slot);
    if (!p) return (s32)CELL_PAMF_ERROR_INVALID_ARG;
    s32 n = 0;
    for (u32 i = 0; i < vm_read8(p + 0x87); i++) n += type_is(stream_type(p, i), streamType & 0xFFu);
    return n;
}

s32 cellPamfReaderSetStreamWithIndex(CellPamfReader* reader, u32 streamIndex)
{
    u32 slot; const u32 p = reader_pamf(reader, &slot);
    streamIndex &= 0xFFu;
    if (!p) return (s32)CELL_PAMF_ERROR_INVALID_ARG;
    if (streamIndex >= vm_read8(p + 0x87)) return (s32)CELL_PAMF_ERROR_INVALID_ARG;
    s_readers[slot].stream = streamIndex;
    return CELL_OK;
}
s32 cellPamfReaderSetStreamWithTypeAndChannel(CellPamfReader* reader, u32 streamType, u32 ch)
{
    u32 slot; const u32 p = reader_pamf(reader, &slot);
    if (!p) return (s32)CELL_PAMF_ERROR_INVALID_ARG;
    for (u32 i = 0; i < vm_read8(p + 0x87); i++)
        if (type_is(stream_type(p, i), streamType & 0xFFu) && stream_channel(p, i) == (ch & 0xFFu)) { s_readers[slot].stream = i; return (s32)i; }
    return (s32)CELL_PAMF_ERROR_STREAM_NOT_FOUND;
}
/* The n-th stream of the type; its place among all of them comes back. */
s32 cellPamfReaderSetStreamWithTypeAndIndex(CellPamfReader* reader, u32 streamType, u32 streamIndex)
{
    u32 slot; const u32 p = reader_pamf(reader, &slot);
    if (!p) return (s32)CELL_PAMF_ERROR_INVALID_ARG;
    u32 n = 0;
    for (u32 i = 0; i < vm_read8(p + 0x87); i++)
        if (type_is(stream_type(p, i), streamType & 0xFFu) && n++ == (streamIndex & 0xFFu)) { s_readers[slot].stream = i; return (s32)i; }
    return (s32)CELL_PAMF_ERROR_STREAM_NOT_FOUND;
}
s32 cellPamfReaderGetStreamIndex(CellPamfReader* reader)
{
    u32 slot; const u32 p = reader_pamf(reader, &slot);
    return p ? (s32)s_readers[slot].stream : (s32)CELL_PAMF_ERROR_INVALID_ARG;
}
s32 cellPamfReaderGetStreamTypeAndChannel(CellPamfReader* reader, void* streamType, void* ch)
{
    u32 slot; const u32 p = reader_pamf(reader, &slot);
    if (!p || !streamType || !ch) return (s32)CELL_PAMF_ERROR_INVALID_ARG;
    vm_write8(EA(streamType), (u8)stream_type(p, s_readers[slot].stream));
    vm_write8(EA(ch), (u8)stream_channel(p, s_readers[slot].stream));
    return CELL_OK;
}

/* CellCodecEsFilterId: stream id, sub stream id, 1 for H.264, 0. */
s32 cellPamfStreamTypeToEsFilterId(u32 streamType, u32 ch, void* esFilterId)
{
    u32 major = 0xBDu, minor = 0, info = 0;
    ch &= 0xFFu;
    if (!esFilterId || ch >= 16u) return (s32)CELL_PAMF_ERROR_INVALID_ARG;
    switch (streamType & 0xFFu) {
    case CELL_PAMF_STREAM_TYPE_AVC:        major = 0xE0u | ch; info = 1; break;
    case CELL_PAMF_STREAM_TYPE_M2V:        major = 0xE0u | ch; break;
    case CELL_PAMF_STREAM_TYPE_ATRAC3PLUS: minor = ch; break;
    case CELL_PAMF_STREAM_TYPE_PAMF_LPCM:  minor = 0x40u | ch; break;
    case CELL_PAMF_STREAM_TYPE_AC3:        minor = 0x30u | ch; break;
    case CELL_PAMF_STREAM_TYPE_USER_DATA:  minor = 0x20u | ch; break;
    default: return (s32)CELL_PAMF_ERROR_INVALID_ARG;
    }
    vm_write32(EA(esFilterId), major); vm_write32(EA(esFilterId) + 4, minor);
    vm_write32(EA(esFilterId) + 8, info); vm_write32(EA(esFilterId) + 12, 0);
    return CELL_OK;
}
s32 cellPamfReaderGetEsFilterId(CellPamfReader* reader, void* esFilterId)
{
    u32 slot; const u32 p = reader_pamf(reader, &slot);
    if (!p) return (s32)CELL_PAMF_ERROR_INVALID_ARG;
    return cellPamfStreamTypeToEsFilterId(stream_type(p, s_readers[slot].stream), stream_channel(p, s_readers[slot].stream), esFilterId);
}

s32 cellPamfReaderGetStreamInfo(CellPamfReader* reader, void* info, u32 infoSize)
{
    u32 slot; const u32 p = reader_pamf(reader, &slot), o = EA(info);
    if (!p || !o) return (s32)CELL_PAMF_ERROR_INVALID_ARG;
    const u32 type = stream_type(p, s_readers[slot].stream), c = stream_header(p, s_readers[slot].stream) + 0x10u;
    const u32 need = type == CELL_PAMF_STREAM_TYPE_AVC ? 0x20u : type == CELL_PAMF_STREAM_TYPE_M2V ? 0x18u : 8u;
    if (type > CELL_PAMF_STREAM_TYPE_AC3) return (s32)CELL_PAMF_ERROR_UNKNOWN_STREAM;
    if (infoSize < need) return (s32)CELL_PAMF_ERROR_INVALID_ARG;
    for (u32 i = 0; i < need; i++) vm_write8(o + i, 0);
    if (type <= CELL_PAMF_STREAM_TYPE_M2V) {
        /* Both: +2 flags and the rate's code, +3 aspect, +8 and +9 (u16 pairs) the size in blocks of 16, +0xC.. the size shown */
        const u32 avc = type == CELL_PAMF_STREAM_TYPE_AVC, f = vm_read8(c + 2);
        const u32 w = (u32)vm_read16(c + 8) * 16u, h = (u32)vm_read16(c + 0xA) * 16u;
        if (avc) { vm_write8(o, vm_read8(c)); vm_write8(o + 1, vm_read8(c + 1)); vm_write8(o + 2, (u8)(f >> 7)); vm_write8(o + 3, (u8)(f >> 6 & 1u)); }
        else {
            vm_write8(o, vm_read8(c) == 0x48u ? 1 : 3);
            vm_write8(o + 1, (u8)(f >> 7)); vm_write8(o + 2, (u8)(f >> 6 & 1u));
        }
        vm_write8(o + (avc ? 4 : 3), (u8)(f & 0xFu));
        vm_write8(o + (avc ? 5 : 4), vm_read8(c + 3));
        if (vm_read8(c + 3) == 0xFFu) { vm_write16(o + 6, vm_read16(c + 4)); vm_write16(o + 8, vm_read16(c + 6)); }
        vm_write16(o + 0xA, (u16)w); vm_write16(o + 0xC, (u16)h);
        const u32 at = avc ? 0x16u : 0x12u;
        if (avc) for (u32 i = 0; i < 4; i++) vm_write16(o + 0xE + i * 2u, vm_read16(c + 0xC + i * 2u));
        else { vm_write16(o + 0xE, vm_read16(c + 0xC)); vm_write16(o + 0x10, vm_read16(c + 0xE)); }
        const u32 v = c + 0x14u;                 /* video format and range, primaries, transfer, matrix */
        if (f >> 6 & 1u) {
            vm_write8(o + at, vm_read8(v) >> 5); vm_write8(o + at + 1, vm_read8(v) >> 4 & 1u);
            for (u32 i = 0; i < 3; i++) vm_write8(o + at + 2 + i, vm_read8(v + 1 + i));
        }
    } else {
        /* +2 channels, +3 the rate (1: 48 kHz), LPCM +4 bits */
        vm_write32(o, vm_read8(c + 3) & 0xFu); vm_write8(o + 4, vm_read8(c + 2));
        if (type == CELL_PAMF_STREAM_TYPE_PAMF_LPCM) vm_write16(o + 6, (u16)(vm_read8(c + 4) >> 6));
    }
    return CELL_OK;
}

s32 cellPamfReaderGetNumberOfEp(CellPamfReader* reader)
{
    u32 slot; const u32 p = reader_pamf(reader, &slot);
    return p ? (s32)vm_read32(stream_header(p, s_readers[slot].stream) + 0xC) : (s32)CELL_PAMF_ERROR_INVALID_ARG;
}
/* CellPamfEp { u32 indexN, u32 nThRefPictureOffset, u32 pts upper, lower, +0x10 u64 rpnOffset } */
s32 cellPamfReaderGetEpWithIndex(CellPamfReader* reader, u32 epIndex, void* ep)
{
    u32 slot; const u32 p = reader_pamf(reader, &slot), o = EA(ep);
    if (!p || !o) return (s32)CELL_PAMF_ERROR_INVALID_ARG;
    const u32 h = stream_header(p, s_readers[slot].stream);
    if (epIndex >= vm_read32(h + 0xC)) return (s32)CELL_PAMF_ERROR_EP_NOT_FOUND;
    const u32 e = p + vm_read32(h + 8) + epIndex * 0xCu, w = vm_read16(e);
    vm_write32(o, w >> 14 & 3u); vm_write32(o + 4, (w & 0x1FFFu) * 0x800u);
    vm_write32(o + 8, vm_read16(e + 2)); vm_write32(o + 12, vm_read32(e + 4));
    vm_write64(o + 16, (u64)vm_read32(e + 8) * 0x800u);
    return CELL_OK;
}
