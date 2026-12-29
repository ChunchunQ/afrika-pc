/*
 * ps3recomp - cellDmux HLE implementation (see cellDmux.h)
 *
 * The stream is an MPEG-2 program stream in 0x800-byte packs:
 *   00 00 01 BA  pack header, 14 bytes and its stuffing
 *   00 00 01 BB  system header              skipped
 *   00 00 01 BF  private stream 2 (the unit table)   skipped
 *   00 00 01 E0+n  video n: MPEG-2 or H.264
 *   00 00 01 BD  private stream 1: the payload begins with the sub stream's
 *                number (0x0n ATRAC3plus, 0x2n user data, 0x3n AC-3, 0x4n
 *                LPCM) and three bytes more
 *   00 00 01 B9  program end
 * The units are found in the elementary streams themselves, not from the
 * table: a picture with the headers before it, an AC-3 or ATRAC3plus frame.
 *
 * Guest structs (big-endian words):
 *   CellDmuxType      { streamType, reserved[2] }
 *   CellDmuxAttr      { memSize, demuxerVerUpper, demuxerVerLower }
 *   CellDmuxCb        { cbMsg, cbArg }                      and CellDmuxEsCb
 *   CellDmuxMsg       { +0 msgType, +8 u64 supplementalInfo } and CellDmuxEsMsg
 *   CellCodecEsFilterId { filterIdMajor, filterIdMinor, info1, info2 }
 *   CellDmuxEsAttr    { memSize }
 *   CellDmuxEsResource { memAddr, memSize }
 *   CellDmuxAuInfo    { +0 auAddr, +4 auSize, +8 auMaxSize, +0x10 u64 userData,
 *                       +0x18 pts upper, lower, +0x20 dts upper, lower }
 *   CellDmuxAuInfoEx  the same, with +8 reserved, +0xC u8 isRap
 */

#include "cellDmux.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../../runtime/ppu/ppu_memory.h"
#include "../../runtime/memory/vm.h"     /* VM_HLE_INJECT_BASE */
#include "../guest_struct.h"             /* vm_memcpy_to */
#include "ps3emu/guest_call.h"           /* g_ps3_guest_caller */

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
typedef SRWLOCK dmx_lock; typedef CONDITION_VARIABLE dmx_cond; typedef HANDLE dmx_thread;
#define dmx_lock_init(l)  InitializeSRWLock(l)
#define dmx_cond_init(c)  InitializeConditionVariable(c)
#define dmx_acquire(l)    AcquireSRWLockExclusive(l)
#define dmx_release(l)    ReleaseSRWLockExclusive(l)
#define dmx_wait(c, l)    SleepConditionVariableSRW(c, l, INFINITE, 0)
#define dmx_wake(c)       WakeAllConditionVariable(c)
#else
#include <pthread.h>
typedef pthread_mutex_t dmx_lock; typedef pthread_cond_t dmx_cond; typedef pthread_t dmx_thread;
#define dmx_lock_init(l)  pthread_mutex_init(l, NULL)
#define dmx_cond_init(c)  pthread_cond_init(c, NULL)
#define dmx_acquire(l)    pthread_mutex_lock(l)
#define dmx_release(l)    pthread_mutex_unlock(l)
#define dmx_wait(c, l)    pthread_cond_wait(c, l)
#define dmx_wake(c)       pthread_cond_broadcast(c)
#endif

#define DMX_MAX   4u
#define DMX_ES    8u        /* per demuxer */
#define DMX_AUS   64u       /* units found and not yet released, per stream */
#define DMX_NO_TS 0xFFFFFFFFFFFFFFFFull

/* A message's struct: in the HLE inject window, past cellVdec's pic items. */
#define DMX_MSG_EA(d)   (VM_HLE_INJECT_BASE + 0x51000u + (u32)(d) * 0x20u)
/* The unit infos GetAu hands out lie at the start of the stream's own memory. */
#define DMX_INFO_BYTES  0x40u
#define DMX_INFOS       (DMX_AUS * DMX_INFO_BYTES)

enum { ES_VIDEO_M2V, ES_VIDEO_AVC, ES_AC3, ES_ATRACX, ES_RAW };

typedef struct { u32 off, size; } DmxAu;
typedef struct { u8* p; u32 n, cap; } DmxBuf;
typedef struct { u32 at; u64 pts, dts; } DmxStamp;

typedef struct {
    int in_use, kind;
    u32 gen;
    u32 major, minor;
    u32 cb, cb_arg;
    u32 mem, mem_size;         /* the units' ring, after the infos */
    DmxAu au[DMX_AUS];
    u32 put, get, rel;         /* counts: found, handed out, released */
    u32 wp;                    /* where the next unit goes in the ring */
    DmxBuf es;                 /* elementary stream bytes not yet in a unit */
    u32 scan;                  /* looked at up to here */
    int has_pic, avc_sc;       /* a picture has begun in what is held */
    DmxStamp st[32]; u32 nst;  /* time stamps by where in es they came */
    u64 next_ts;               /* audio: the stamp of the next frame */
} DmxEs;

typedef struct {
    int in_use, quit, reset, busy;
    u32 cb, cb_arg;
    u32 addr, size; u64 user;  /* the stream being worked on */
    int discont;
    dmx_lock lock; dmx_cond cond;
    dmx_thread thread; int has_thread;
#ifdef _WIN32
    DWORD tid;
#endif
    DmxBuf ps;                 /* packets not complete yet */
    DmxEs es[DMX_ES];
} Dmx;

static Dmx s_dmx[DMX_MAX];
static int s_dmx_ready;

static Dmx* dmx_of(u32 handle)
{
    return handle && handle <= DMX_MAX && s_dmx[handle - 1u].in_use ? &s_dmx[handle - 1u] : NULL;
}
/* Stream handles: the demuxer and the stream's place in it, never 0. */
static DmxEs* es_of(u32 h, Dmx** d)
{
    const u32 i = h - 1u;
    if (!h || i >= DMX_MAX * DMX_ES) return NULL;
    *d = &s_dmx[i / DMX_ES];
    if (!(*d)->in_use || !(*d)->es[i % DMX_ES].in_use) return NULL;
    return &(*d)->es[i % DMX_ES];
}
#define ES_HANDLE(d, e) ((u32)((d) - s_dmx) * DMX_ES + (u32)((e) - (d)->es) + 1u)

static int buf_add(DmxBuf* b, const u8* p, u32 n)
{
    if (b->n + n > b->cap) {
        u32 cap = b->cap ? b->cap : 0x10000u;
        while (cap < b->n + n) cap *= 2u;
        u8* np = (u8*)realloc(b->p, cap);
        if (!np) return 0;
        b->p = np; b->cap = cap;
    }
    memcpy(b->p + b->n, p, n);
    b->n += n;
    return 1;
}
static void buf_drop(DmxBuf* b, u32 n)
{
    if (n >= b->n) { b->n = 0; return; }
    memmove(b->p, b->p + n, b->n - n);
    b->n -= n;
}
static void buf_free(DmxBuf* b) { free(b->p); memset(b, 0, sizeof *b); }

/* ---- messages (called without the lock) ---------------------------------- */

static void dmx_msg(Dmx* d, u32 type, u64 info)
{
    if (!d->cb || !g_ps3_guest_caller) return;
    const u32 ea = DMX_MSG_EA(d - s_dmx);
    vm_write32(ea, type); vm_write32(ea + 4, 0); vm_write64(ea + 8, info);
    g_ps3_guest_caller(d->cb, (u64)(d - s_dmx) + 1u, ea, d->cb_arg, 0, 0, 0, 0, 0);
}
static void es_msg(Dmx* d, u32 cb, u32 arg, u32 handle, u32 type, u64 info)
{
    if (!cb || !g_ps3_guest_caller) return;
    const u32 ea = DMX_MSG_EA(d - s_dmx) + 0x10u;
    vm_write32(ea, type); vm_write32(ea + 4, 0); vm_write64(ea + 8, info);
    g_ps3_guest_caller(cb, (u64)(d - s_dmx) + 1u, handle, ea, arg, 0, 0, 0, 0);
}

/* ---- units --------------------------------------------------------------- */

static void es_clear(DmxEs* e)
{
    e->put = e->get = e->rel = e->wp = 0;
    e->es.n = e->scan = 0; e->has_pic = 0; e->nst = 0;
    e->next_ts = DMX_NO_TS;
}

/* Room for n bytes in one piece; the units still held lie from the oldest one
 * to wp, perhaps around the end. */
static int es_room(DmxEs* e, u32 n, u32* off)
{
    if (e->put == e->rel) { e->wp = 0; *off = 0; return n <= e->mem_size; }
    if (e->put - e->rel >= DMX_AUS) return 0;
    const u32 rp = e->au[e->rel % DMX_AUS].off;
    if (e->wp > rp) {
        if (e->mem_size - e->wp >= n) { *off = e->wp; return 1; }
        if (rp > n) { *off = 0; return 1; }
        return 0;
    }
    if (rp - e->wp > n && e->wp < rp) { *off = e->wp; return 1; }
    return 0;
}

/* One unit into the stream's memory, waiting while the title still holds too
 * much of it. The lock is held on entry and on return; 0 when the stream or
 * the demuxer went away meanwhile. */
static int es_emit(Dmx* d, DmxEs* e, const u8* p, u32 n, u64 pts, u64 dts, int rap)
{
    const u32 gen = e->gen;
    u32 off = 0;
    if (((n + 127u) & ~127u) > e->mem_size) {
        fprintf(stderr, "[cellDmux] a unit of %u bytes does not fit in the stream's %u: left out\n", n, e->mem_size);
        return 1;
    }
    while (!es_room(e, (n + 127u) & ~127u, &off)) {
        dmx_wait(&d->cond, &d->lock);
        if (d->quit || d->reset || !e->in_use || e->gen != gen) return 0;
    }
    const u32 k = e->put % DMX_AUS;
    const u32 ea = e->mem + off, it = e->mem - DMX_INFOS + k * DMX_INFO_BYTES;
    vm_memcpy_to(ea, p, n);
    vm_write32(it + 0x00, ea); vm_write32(it + 0x04, n);
    vm_write32(it + 0x08, 0);  vm_write32(it + 0x0C, rap ? 0x01000000u : 0u);
    vm_write64(it + 0x10, d->user);
    vm_write64(it + 0x18, pts); vm_write64(it + 0x20, dts);
    vm_write64(it + 0x28, 0); vm_write64(it + 0x30, 0);
    e->au[k].off = off; e->au[k].size = n;
    e->wp = off + ((n + 127u) & ~127u);
    e->put++;
    const u32 cb = e->cb, arg = e->cb_arg, h = ES_HANDLE(d, e);
    dmx_release(&d->lock);
    es_msg(d, cb, arg, h, CELL_DMUX_ES_MSG_TYPE_AU_FOUND, 0);
    dmx_acquire(&d->lock);
    return !d->quit && !d->reset && e->in_use && e->gen == gen;
}

/* The stamp of a unit that begins at `from` and ends before `to`: the packet
 * it begins in carried it for the first unit that starts there. */
static void es_stamp(DmxEs* e, u32 from, u32 to, u64* pts, u64* dts)
{
    *pts = *dts = DMX_NO_TS;
    u32 k = 0;
    for (u32 i = 0; i < e->nst; i++) {
        if (e->st[i].at <= from) { *pts = e->st[i].pts; *dts = e->st[i].dts; continue; }   /* used up with this unit */
        e->st[k] = e->st[i]; e->st[k].at -= to < e->st[i].at ? to : e->st[i].at; k++;
    }
    e->nst = k;
}

static int es_take(Dmx* d, DmxEs* e, u32 n, int rap)
{
    u64 pts, dts;
    es_stamp(e, 0, n, &pts, &dts);
    const int ok = es_emit(d, e, e->es.p, n, pts, dts, rap);
    if (!ok) return 0;
    buf_drop(&e->es, n);
    e->scan = 0;
    return 1;
}

/* Video: a unit ends where the next one's first header begins. */
static int es_scan_video(Dmx* d, DmxEs* e)
{
    int rap = 0;
    for (u32 i = e->scan; i + 4u < e->es.n; i++) {
        const u8* p = e->es.p + i;
        if (p[0] || p[1] || p[2] != 1) continue;
        int first, pic, end = 0;
        if (e->kind == ES_VIDEO_M2V) {
            pic = p[3] == 0x00;
            first = pic || p[3] == 0xB3 || p[3] == 0xB8;
            end = p[3] == 0xB7;                      /* sequence end belongs to the unit before it */
            if (p[3] == 0xB3) rap = 1;
        } else {
            const u32 t = p[3] & 31u;
            pic = (t == 1 || t == 5) && (p[4] & 0x80u);   /* first_mb_in_slice 0 */
            first = pic || t == 9 || t == 7 || t == 8 || t == 6;
            if (t == 5) rap = 1;
        }
        if (first && e->has_pic) {
            if (!es_take(d, e, i, e->has_pic & 2)) return 0;
            e->has_pic = 0; i = (u32)-1; rap = 0;
            continue;
        }
        if (pic) e->has_pic = 1 | (rap ? 2 : 0);
        if (end && e->has_pic) {
            if (!es_take(d, e, i + 4u, e->has_pic & 2)) return 0;
            e->has_pic = 0; i = (u32)-1;
            continue;
        }
    }
    /* What was looked at need not be again, but a sequence header seen in the
     * unit being collected counts for it. */
    if (e->has_pic) e->scan = e->es.n > 4u ? e->es.n - 4u : 0;
    return 1;
}

static u32 ac3_frame_bytes(const u8* p)
{
    static const u16 kbps[19] = { 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 384, 448, 512, 576, 640 };
    const u32 fs = p[4] >> 6, code = p[4] & 63u;
    if (code >= 38u) return 0;
    const u32 k = kbps[code >> 1];
    return fs == 0 ? k * 4u : fs == 1 ? 2u * (k * 320u / 147u + (code & 1u)) : fs == 2 ? k * 6u : 0;
}

/* Audio: frames one after another, each with its length in its header. A
 * frame without a stamp of its own follows the one before it. */
static int es_scan_audio(Dmx* d, DmxEs* e)
{
    for (;;) {
        u32 n = 0, skip = 0, ticks = 0;
        const u8* p = e->es.p;
        while (skip + 8u <= e->es.n) {
            const u8* q = p + skip;
            if (e->kind == ES_AC3 && q[0] == 0x0B && q[1] == 0x77 && (n = ac3_frame_bytes(q)) != 0) { ticks = 2880u; break; }
            if (e->kind == ES_ATRACX && q[0] == 0x0F && q[1] == 0xD0) {
                n = ((((u32)q[2] & 3u) << 8) | q[3]) * 8u + 8u + 8u; ticks = 3840u; break; }
            skip++;
        }
        if (skip) {                              /* not a frame: up to the next one */
            u64 a, b; es_stamp(e, 0, skip, &a, &b);
            if (a != DMX_NO_TS) e->next_ts = a;
            buf_drop(&e->es, skip);
        }
        if (!n || e->es.n < n) return 1;
        u64 pts, dts;
        es_stamp(e, 0, n, &pts, &dts);
        if (pts == DMX_NO_TS) pts = e->next_ts;
        e->next_ts = pts == DMX_NO_TS ? pts : pts + ticks;
        if (!es_emit(d, e, e->es.p, n, pts, pts, 1)) return 0;
        buf_drop(&e->es, n);
    }
}

static u64 pes_stamp(const u8* p)
{
    return ((u64)(p[0] >> 1 & 7u) << 30) | ((u64)p[1] << 22) | ((u64)(p[2] >> 1) << 15) | ((u64)p[3] << 7) | (p[4] >> 1);
}

/* A whole PES packet (start code included). */
static int dmx_packet(Dmx* d, const u8* p, u32 n)
{
    const u32 id = p[3];
    if (!(id == 0xBD || (id & 0xF0u) == 0xE0u) || n < 9u) return 1;
    const u32 flags = p[7], head = 9u + p[8];
    u64 pts = DMX_NO_TS, dts = DMX_NO_TS;
    if (head > n) return 1;
    if ((flags & 0x80u) && p[8] >= 5u) pts = dts = pes_stamp(p + 9);
    if ((flags & 0xC0u) == 0xC0u && p[8] >= 10u) dts = pes_stamp(p + 14);
    const u8* q = p + head;
    u32 len = n - head, minor = 0;
    if (id == 0xBD) {
        if (len < 4u) return 1;
        minor = q[0]; q += 4; len -= 4;
    }
    for (u32 i = 0; i < DMX_ES; i++) {
        DmxEs* e = &d->es[i];
        if (!e->in_use || e->major != id || (id == 0xBD && e->minor != minor)) continue;
        if (pts != DMX_NO_TS && e->nst < 32u) {
            e->st[e->nst].at = e->es.n; e->st[e->nst].pts = pts; e->st[e->nst].dts = dts; e->nst++;
        }
        if (e->kind == ES_RAW) return es_emit(d, e, q, len, pts, dts, 1) || !(d->quit || d->reset);
        if (!buf_add(&e->es, q, len)) return 1;
        const int ok = e->kind <= ES_VIDEO_AVC ? es_scan_video(d, e) : es_scan_audio(d, e);
        return ok || !(d->quit || d->reset);
    }
    return 1;
}

/* What is left of a stream's last unit. */
static void es_flush(Dmx* d, DmxEs* e)
{
    if (e->kind <= ES_VIDEO_AVC && e->has_pic && e->es.n) es_take(d, e, e->es.n, e->has_pic & 2);
    e->es.n = e->scan = 0; e->has_pic = 0; e->nst = 0;
}

/* The buffer SetStream named. The lock is held; it is let go for callbacks. */
static void dmx_work(Dmx* d)
{
    int prog_end = 0;
    if (d->discont) {
        d->ps.n = 0;
        for (u32 i = 0; i < DMX_ES; i++)
            if (d->es[i].in_use) { DmxEs* e = &d->es[i]; e->es.n = e->scan = 0; e->has_pic = 0; e->nst = 0; e->next_ts = DMX_NO_TS; }
    }
    u32 done = 0;
    while (done < d->size && !d->quit && !d->reset) {
        const u32 step = d->size - done < 0x8000u ? d->size - done : 0x8000u;
        if (!buf_add(&d->ps, vm_ptr8(d->addr + done), step)) break;
        done += step;
        u32 at = 0;
        while (at + 4u <= d->ps.n && !d->quit && !d->reset) {
            const u8* p = d->ps.p + at;
            if (p[0] || p[1] || p[2] != 1 || p[3] < 0xB9) { at++; continue; }
            const u32 left = d->ps.n - at;
            if (p[3] == 0xB9) { prog_end = 1; at += 4; continue; }
            if (p[3] == 0xBA) {
                if (left < 14u) break;
                const u32 n = (p[4] & 0xC0u) == 0x40u ? 14u + (p[13] & 7u) : 12u;
                if (left < n) break;
                at += n; continue;
            }
            if (left < 6u) break;
            const u32 n = 6u + (((u32)p[4] << 8) | p[5]);
            if (left < n) break;
            if (!dmx_packet(d, p, n)) break;     /* (the buffer does not move while a callback runs: only this thread adds to it) */
            at += n;
        }
        buf_drop(&d->ps, at);
    }
    if (prog_end && !d->quit && !d->reset) {
        for (u32 i = 0; i < DMX_ES; i++) if (d->es[i].in_use) es_flush(d, &d->es[i]);
        const u64 user = d->user;
        dmx_release(&d->lock);
        dmx_msg(d, CELL_DMUX_MSG_TYPE_PROG_END_CODE, user);
        dmx_acquire(&d->lock);
    }
}

static void dmx_run(Dmx* d)
{
#ifdef _WIN32
    d->tid = GetCurrentThreadId();
#endif
    dmx_acquire(&d->lock);
    while (!d->quit) {
        if (!d->busy && !d->reset) { dmx_wait(&d->cond, &d->lock); continue; }
        if (!d->reset) dmx_work(d);
        if (d->quit) break;
        /* A reset is answered with DEMUX_DONE as well, stream or none: a
         * player that closes its movie resets and waits for the message. */
        const int was = d->reset;
        const u64 user = d->user;
        if (was) d->ps.n = 0;
        d->busy = 0;
        dmx_release(&d->lock);
        dmx_msg(d, CELL_DMUX_MSG_TYPE_DEMUX_DONE, user);
        dmx_acquire(&d->lock);
        if (was) { d->reset = 0; dmx_wake(&d->cond); }
    }
    dmx_release(&d->lock);
}
#ifdef _WIN32
static DWORD WINAPI dmx_main(LPVOID a) { SetThreadDescription(GetCurrentThread(), L"cellDmux"); dmx_run((Dmx*)a); return 0; }
#else
static void* dmx_main(void* a) { dmx_run((Dmx*)a); return NULL; }
#endif

/* ---- the demuxer --------------------------------------------------------- */

s32 cellDmuxQueryAttr(const void* type, void* attr)
{
    const u32 ea = (u32)(uintptr_t)attr;
    if (!type || !ea) return (s32)CELL_DMUX_ERROR_ARG;
    vm_write32(ea + 0, 0x10000);          /* memSize: nothing of the title's memory is used */
    vm_write32(ea + 4, 0x280000);         /* demuxerVerUpper */
    vm_write32(ea + 8, 0x260000);
    return CELL_OK;
}
s32 cellDmuxQueryAttr2(const void* type2, void* attr) { return cellDmuxQueryAttr(type2, attr); }

s32 cellDmuxOpen(const void* type, const void* res, const void* cb, void* handle)
{
    const u32 cb_ea = (u32)(uintptr_t)cb;
    (void)res;
    if (!type || !cb_ea || !handle) return (s32)CELL_DMUX_ERROR_ARG;
    if (!s_dmx_ready) {
        for (u32 i = 0; i < DMX_MAX; i++) { dmx_lock_init(&s_dmx[i].lock); dmx_cond_init(&s_dmx[i].cond); }
        s_dmx_ready = 1;
    }
    for (u32 i = 0; i < DMX_MAX; i++) {
        Dmx* d = &s_dmx[i];
        if (d->in_use) continue;
        d->quit = d->reset = d->busy = 0;
        d->ps.n = 0;
        d->cb = vm_read32(cb_ea); d->cb_arg = vm_read32(cb_ea + 4);
        d->in_use = 1;
#ifdef _WIN32
        d->thread = CreateThread(NULL, 1u << 20, dmx_main, d, 0, NULL);
        d->has_thread = d->thread != NULL;
#else
        d->has_thread = pthread_create(&d->thread, NULL, dmx_main, d) == 0;
#endif
        if (!d->has_thread) { d->in_use = 0; return (s32)CELL_DMUX_ERROR_FATAL; }
        vm_write32((u32)(uintptr_t)handle, i + 1u);
        fprintf(stderr, "[cellDmux] open: handle %u\n", i + 1u);
        return CELL_OK;
    }
    return (s32)CELL_DMUX_ERROR_FATAL;
}
s32 cellDmuxOpenEx(const void* type, const void* resEx, const void* cb, void* handle) { return cellDmuxOpen(type, resEx, cb, handle); }
s32 cellDmuxOpen2(const void* type2, const void* res2, const void* cb, void* handle) { return cellDmuxOpen(type2, res2, cb, handle); }

s32 cellDmuxClose(CellDmuxHandle handle)
{
    Dmx* d = dmx_of(handle);
    if (!d) return (s32)CELL_DMUX_ERROR_ARG;
    dmx_acquire(&d->lock);
    d->quit = 1;
    dmx_wake(&d->cond);
    dmx_release(&d->lock);
#ifdef _WIN32
    if (GetCurrentThreadId() != d->tid) WaitForSingleObject(d->thread, INFINITE);
    CloseHandle(d->thread);
#else
    if (!pthread_equal(pthread_self(), d->thread)) pthread_join(d->thread, NULL);
    else pthread_detach(d->thread);
#endif
    for (u32 i = 0; i < DMX_ES; i++) { d->es[i].in_use = 0; buf_free(&d->es[i].es); }
    buf_free(&d->ps);
    d->in_use = 0;
    return CELL_OK;
}

s32 cellDmuxSetStream(CellDmuxHandle handle, u32 streamAddr, u32 streamSize, u32 discontinuity, u64 userData)
{
    Dmx* d = dmx_of(handle);
    if (!d || !streamAddr || !streamSize) return (s32)CELL_DMUX_ERROR_ARG;
    dmx_acquire(&d->lock);
    if (d->busy || d->reset) { dmx_release(&d->lock); return (s32)CELL_DMUX_ERROR_BUSY; }
    d->addr = streamAddr; d->size = streamSize; d->user = userData;
    d->discont = (discontinuity & 0xFFu) != 0;
    d->busy = 1;
    dmx_wake(&d->cond);
    dmx_release(&d->lock);
    return CELL_OK;
}

/* The buffer being worked on is given up (with its DEMUX_DONE), and what the
 * streams hold of it. */
static s32 dmx_reset(CellDmuxHandle handle, int wait)
{
    Dmx* d = dmx_of(handle);
    if (!d) return (s32)CELL_DMUX_ERROR_ARG;
    dmx_acquire(&d->lock);
    d->reset = 1;
    d->ps.n = d->busy ? d->ps.n : 0;
    for (u32 i = 0; i < DMX_ES; i++) if (d->es[i].in_use) { es_clear(&d->es[i]); d->es[i].gen++; }
    dmx_wake(&d->cond);
#ifdef _WIN32
    if (GetCurrentThreadId() == d->tid) wait = 0;
#else
    if (pthread_equal(pthread_self(), d->thread)) wait = 0;
#endif
    while (wait && d->reset && !d->quit) dmx_wait(&d->cond, &d->lock);
    dmx_release(&d->lock);
    return CELL_OK;
}
s32 cellDmuxResetStream(CellDmuxHandle handle) { return dmx_reset(handle, 0); }
s32 cellDmuxResetStreamAndWaitDone(CellDmuxHandle handle) { return dmx_reset(handle, 1); }

/* ---- elementary streams -------------------------------------------------- */

static int es_kind(u32 major, u32 minor, u32 info1)
{
    if ((major & 0xF0u) == 0xE0u) return info1 ? ES_VIDEO_AVC : ES_VIDEO_M2V;
    switch (minor & 0xF0u) {
    case 0x00: return ES_ATRACX;
    case 0x30: return ES_AC3;
    default:   return ES_RAW;
    }
}

s32 cellDmuxQueryEsAttr(const void* type, const void* esFilterId, const void* esSpecificInfo, void* attr)
{
    const u32 f = (u32)(uintptr_t)esFilterId, ea = (u32)(uintptr_t)attr;
    (void)esSpecificInfo;
    if (!type || !f || !ea) return (s32)CELL_DMUX_ERROR_ARG;
    vm_write32(ea, (vm_read32(f) & 0xF0u) == 0xE0u ? 0x300000u : 0x40000u);
    return CELL_OK;
}
s32 cellDmuxQueryEsAttr2(const void* type2, const void* esFilterId, const void* esSpecificInfo, void* attr)
{ return cellDmuxQueryEsAttr(type2, esFilterId, esSpecificInfo, attr); }

s32 cellDmuxEnableEs(CellDmuxHandle handle, const void* esFilterId, const void* esRes, const void* esCb,
                     const void* esSpecificInfo, void* esHandle)
{
    Dmx* d = dmx_of(handle);
    const u32 f = (u32)(uintptr_t)esFilterId, r = (u32)(uintptr_t)esRes, c = (u32)(uintptr_t)esCb;
    (void)esSpecificInfo;
    if (!d || !f || !r || !c || !esHandle) return (s32)CELL_DMUX_ERROR_ARG;
    const u32 major = vm_read32(f), minor = vm_read32(f + 4), info1 = vm_read32(f + 8);
    const u32 mem = (vm_read32(r) + 127u) & ~127u, end = vm_read32(r) + vm_read32(r + 4);
    if (end < mem + DMX_INFOS + 0x1000u) return (s32)CELL_DMUX_ERROR_ARG;
    dmx_acquire(&d->lock);
    for (u32 i = 0; i < DMX_ES; i++) {
        DmxEs* e = &d->es[i];
        if (e->in_use) continue;
        es_clear(e);
        e->kind = es_kind(major, minor, info1);
        e->major = major; e->minor = minor;
        e->cb = vm_read32(c); e->cb_arg = vm_read32(c + 4);
        e->mem = mem + DMX_INFOS; e->mem_size = (end - e->mem) & ~127u;
        e->gen++;
        e->in_use = 1;
        dmx_release(&d->lock);
        vm_write32((u32)(uintptr_t)esHandle, ES_HANDLE(d, e));
        fprintf(stderr, "[cellDmux] stream %02X.%02X (%s) on, %u KB\n", major, minor,
                e->kind == ES_VIDEO_M2V ? "MPEG-2" : e->kind == ES_VIDEO_AVC ? "H.264" : e->kind == ES_AC3 ? "AC-3" :
                e->kind == ES_ATRACX ? "ATRAC3plus" : "raw", e->mem_size >> 10);
        return CELL_OK;
    }
    dmx_release(&d->lock);
    return (s32)CELL_DMUX_ERROR_FATAL;
}

s32 cellDmuxDisableEs(CellDmuxEsHandle esHandle)
{
    Dmx* d; DmxEs* e = es_of(esHandle, &d);
    if (!e) return (s32)CELL_DMUX_ERROR_ARG;
    dmx_acquire(&d->lock);
    e->in_use = 0; e->gen++;
    es_clear(e);
    dmx_wake(&d->cond);
    dmx_release(&d->lock);
    return CELL_OK;
}

s32 cellDmuxResetEs(CellDmuxEsHandle esHandle)
{
    Dmx* d; DmxEs* e = es_of(esHandle, &d);
    if (!e) return (s32)CELL_DMUX_ERROR_ARG;
    dmx_acquire(&d->lock);
    es_clear(e); e->gen++;
    dmx_wake(&d->cond);
    dmx_release(&d->lock);
    return CELL_OK;
}

s32 cellDmuxFlushEs(CellDmuxEsHandle esHandle)
{
    Dmx* d; DmxEs* e = es_of(esHandle, &d);
    if (!e) return (s32)CELL_DMUX_ERROR_ARG;
    dmx_acquire(&d->lock);
    if (!d->busy) es_flush(d, e);
    const u32 cb = e->cb, arg = e->cb_arg;
    dmx_release(&d->lock);
    es_msg(d, cb, arg, esHandle, CELL_DMUX_ES_MSG_TYPE_FLUSH_DONE, 0);
    return CELL_OK;
}

/* ---- units handed out ---------------------------------------------------- */

static s32 es_get(CellDmuxEsHandle esHandle, void* info, void* specific, int take)
{
    Dmx* d; DmxEs* e = es_of(esHandle, &d);
    if (!e) return (s32)CELL_DMUX_ERROR_ARG;
    dmx_acquire(&d->lock);
    if (e->get == e->put) { dmx_release(&d->lock); return (s32)CELL_DMUX_ERROR_EMPTY; }
    const u32 it = e->mem - DMX_INFOS + (e->get % DMX_AUS) * DMX_INFO_BYTES;
    if (take) e->get++;
    dmx_release(&d->lock);
    if (info) vm_write32((u32)(uintptr_t)info, it);
    if (specific) vm_write32((u32)(uintptr_t)specific, it + 0x28u);
    return CELL_OK;
}
s32 cellDmuxGetAu(CellDmuxEsHandle h, void* i, void* s)    { return es_get(h, i, s, 1); }
s32 cellDmuxPeekAu(CellDmuxEsHandle h, void* i, void* s)   { return es_get(h, i, s, 0); }
s32 cellDmuxGetAuEx(CellDmuxEsHandle h, void* i, void* s)  { return es_get(h, i, s, 1); }
s32 cellDmuxPeekAuEx(CellDmuxEsHandle h, void* i, void* s) { return es_get(h, i, s, 0); }

s32 cellDmuxReleaseAu(CellDmuxEsHandle esHandle)
{
    Dmx* d; DmxEs* e = es_of(esHandle, &d);
    if (!e) return (s32)CELL_DMUX_ERROR_ARG;
    dmx_acquire(&d->lock);
    const int ok = e->rel != e->get;
    if (ok) { e->rel++; dmx_wake(&d->cond); }
    dmx_release(&d->lock);
    return ok ? CELL_OK : (s32)CELL_DMUX_ERROR_SEQ;
}
