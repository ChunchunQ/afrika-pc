/* The vertex fetch and the index remap with AVX2, for a processor that has it
 * (asked once, at run time). The scalar code in rsx_vertex_compact.c is the
 * reference: every byte written here is what it writes (the test compares
 * them). After a title whose geometry comes out of SPU jobs (Afrika): each
 * frame's meshes are new, no cache helps, and the two were a fifth of the
 * thread that draws.
 *
 * Included by rsx_vertex_compact.c only. */
#if defined(__x86_64__) || defined(_M_X64)
#include <immintrin.h>
#ifdef _WIN32
#include <windows.h>
#endif
#define RSX_AVX2 __attribute__((target("avx2")))

static int rsx_avx2_on(void)
{
    static int on = -1;
    if (on < 0) {
        const char* e = getenv("RSX_VERTEX_AVX2");   /* 0: the scalar code */
#ifdef _WIN32
        on = IsProcessorFeaturePresent(40 /* PF_AVX2_INSTRUCTIONS_AVAILABLE */) && !(e && *e == '0');
#else
        on = __builtin_cpu_supports("avx2") && !(e && *e == '0');
#endif
    }
    return on;
}

/* The bytes of one element, low lane = component 0: which source bytes make it
 * (0x80 = zero). */
static const u8 rsx_fv_be32[16] = { 3,2,1,0, 7,6,5,4, 11,10,9,8, 15,14,13,12 };
static const u8 rsx_fv_be16[16] = { 1,0,0x80,0x80, 3,2,0x80,0x80, 5,4,0x80,0x80, 7,6,0x80,0x80 };   /* zero-extended */
static const u8 rsx_fv_se16[16] = { 0x80,0x80,1,0, 0x80,0x80,3,2, 0x80,0x80,5,4, 0x80,0x80,7,6 };   /* in the high half */
static const u8 rsx_fv_u8[16]   = { 0,0x80,0x80,0x80, 1,0x80,0x80,0x80, 2,0x80,0x80,0x80, 3,0x80,0x80,0x80 };

/* One loop over the references; WORK turns the 16 source bytes x into the
 * finished vector r. base + rel * stride may have fewer than 16 readable bytes
 * after it near the end of the span: those elements go through a copy. */
#define RSX_FV_LOOP(WORK)                                                      \
    for (; i < count; i++) {                                                   \
        const u32 rel = seq ? rel0 + i                                         \
            : ((refs[i].vertex_id + refs[i].base_index) & 0x000FFFFFu) - first; \
        if (rel > span) break;                                                 \
        const u8* s = base + (size_t)rel * stride;                             \
        __m128i x;                                                             \
        if (s + 16 <= end) x = _mm_loadu_si128((const __m128i*)(const void*)s); \
        else { u8 t[16] = { 0 }; memcpy(t, s, esize); x = _mm_loadu_si128((const __m128i*)(const void*)t); } \
        __m128 r;                                                              \
        WORK                                                                   \
        _mm_storeu_ps((float*)(void*)(col + (size_t)i * ostride), r);          \
    }                                                                          \
    break;

/* refs[from..to) of one attribute, vertex i to col + i * ostride; where it
 * stopped. seq: the references count up by one from refs[0]. */
static RSX_AVX2 u32 rsx_fv_run(const rsx_vertex_fetch_attr* fetch, const rsx_vertex_ref* refs,
                               u32 from, u32 to, u8* col, u32 ostride, u32 type, u32 n, int seq)
{
    const u8* const base = fetch->stable_base;
    const u32 first = fetch->stable_first, span = fetch->stable_last - first;
    const u32 stride = fetch->stride, count = to;
    const u32 rel0 = ((refs[0].vertex_id + refs[0].base_index) & 0x000FFFFFu) - first;
    const u32 esize = fetch->elem_size < 16u ? fetch->elem_size : 16u;
    const u8* const end = base + (size_t)span * stride + fetch->elem_size;
    u32 i = from;
    if (!n || n > 4) return i;
    /* What a missing component gets: 0, 0, 0, 1. */
    u32 have[4], fill[4];
    for (u32 c = 0; c < 4; c++) { have[c] = c < n ? ~0u : 0u; fill[c] = c < n || c < 3 ? 0u : 0x3F800000u; }
    const __m128 vhave = _mm_loadu_ps((const float*)(const void*)have);
    const __m128 vfill = _mm_loadu_ps((const float*)(const void*)fill);
#define RSX_FV_FILL(v) _mm_or_ps(_mm_and_ps((v), vhave), vfill)
    switch (type) {
    case RSX_VTX_TYPE_FLOAT: {
        const __m128i m = _mm_loadu_si128((const __m128i*)(const void*)rsx_fv_be32);
        RSX_FV_LOOP(r = RSX_FV_FILL(_mm_castsi128_ps(_mm_shuffle_epi8(x, m)));)
    }
    case RSX_VTX_TYPE_HALF: {
        /* As rsx_compact_be_f16: a denormal is a signed zero, infinities and
         * NaNs keep their bits. */
        const __m128i m = _mm_loadu_si128((const __m128i*)(const void*)rsx_fv_be16);
        const __m128i sgn = _mm_set1_epi32(0x8000), mag = _mm_set1_epi32(0x7FFF), min_n = _mm_set1_epi32(0x3FF),
                      max_n = _mm_set1_epi32(0x7BFF), bias = _mm_set1_epi32(112 << 23), inf = _mm_set1_epi32(0x7F800000);
        RSX_FV_LOOP(
            const __m128i h = _mm_shuffle_epi8(x, m);
            const __m128i a = _mm_and_si128(h, mag);
            __m128i v = _mm_add_epi32(_mm_slli_epi32(a, 13), bias);
            v = _mm_and_si128(v, _mm_cmpgt_epi32(a, min_n));
            v = _mm_or_si128(v, _mm_and_si128(_mm_cmpgt_epi32(a, max_n), inf));
            v = _mm_or_si128(v, _mm_slli_epi32(_mm_and_si128(h, sgn), 16));
            r = RSX_FV_FILL(_mm_castsi128_ps(v));)
    }
    case RSX_VTX_TYPE_UNORM8: {
        const __m128i m = _mm_loadu_si128((const __m128i*)(const void*)rsx_fv_u8);
        const __m128 d = _mm_set1_ps(255.0f);
        RSX_FV_LOOP(r = RSX_FV_FILL(_mm_div_ps(_mm_cvtepi32_ps(_mm_shuffle_epi8(x, m)), d));)
    }
    case RSX_VTX_TYPE_UINT8: {
        const __m128i m = _mm_loadu_si128((const __m128i*)(const void*)rsx_fv_u8);
        RSX_FV_LOOP(r = RSX_FV_FILL(_mm_cvtepi32_ps(_mm_shuffle_epi8(x, m)));)
    }
    case RSX_VTX_TYPE_SNORM16: {
        const __m128i m = _mm_loadu_si128((const __m128i*)(const void*)rsx_fv_se16);
        const __m128 d = _mm_set1_ps(32767.0f);
        RSX_FV_LOOP(r = RSX_FV_FILL(_mm_div_ps(_mm_cvtepi32_ps(_mm_srai_epi32(_mm_shuffle_epi8(x, m), 16)), d));)
    }
    case RSX_VTX_TYPE_SINT16: {
        const __m128i m = _mm_loadu_si128((const __m128i*)(const void*)rsx_fv_se16);
        RSX_FV_LOOP(r = RSX_FV_FILL(_mm_cvtepi32_ps(_mm_srai_epi32(_mm_shuffle_epi8(x, m), 16)));)
    }
    case RSX_VTX_TYPE_CMP32: {
        const __m128i m = _mm_setr_epi8(3,2,1,0, 3,2,1,0, 3,2,1,0, -128,-128,-128,-128);
        const __m128i sl = _mm_setr_epi32(21, 10, 0, 0), sr = _mm_setr_epi32(21, 21, 22, 0);
        const __m128 d = _mm_setr_ps(1023.0f, 1023.0f, 511.0f, 1.0f), one = _mm_setr_ps(0.0f, 0.0f, 0.0f, 1.0f);
        RSX_FV_LOOP(r = _mm_add_ps(_mm_div_ps(_mm_cvtepi32_ps(
                        _mm_srav_epi32(_mm_sllv_epi32(_mm_shuffle_epi8(x, m), sl), sr)), d), one);)
    }
    default: break;
    }
#undef RSX_FV_FILL
    return i;
}
#undef RSX_FV_LOOP

/* Whether the references count up by one, with one base index. */
static RSX_AVX2 int rsx_fv_sequential(const rsx_vertex_ref* refs, u32 count)
{
    if (!count) return 0;
    const u32 v0 = refs[0].vertex_id, b0 = refs[0].base_index;
    if (((u64)v0 + b0 + count) > 0x00100000ull) return 0;            /* the element index wraps there */
    if (refs[count - 1].vertex_id != v0 + count - 1u) return 0;
    __m256i want = _mm256_setr_epi32((int)v0, (int)b0, (int)(v0 + 1), (int)b0, (int)(v0 + 2), (int)b0, (int)(v0 + 3), (int)b0);
    const __m256i step = _mm256_setr_epi32(4, 0, 4, 0, 4, 0, 4, 0);
    __m256i bad = _mm256_setzero_si256();
    u32 i = 0;
    for (; i + 4 <= count; i += 4) {
        bad = _mm256_or_si256(bad, _mm256_xor_si256(want, _mm256_loadu_si256((const __m256i*)(const void*)(refs + i))));
        want = _mm256_add_epi32(want, step);
    }
    if (!_mm256_testz_si256(bad, bad)) return 0;
    for (; i < count; i++) if (refs[i].vertex_id != v0 + i || refs[i].base_index != b0) return 0;
    return 1;
}

/* Lowest and highest vertex id; 0 when the base indices differ. */
static RSX_AVX2 int rsx_fv_range(const rsx_vertex_ref* refs, u32 count, u32* lo_out, u32* hi_out)
{
    const __m256i r0 = _mm256_set1_epi64x((long long)(((u64)refs[0].base_index << 32) | refs[0].vertex_id));
    __m256i lo = r0, hi = r0;
    u32 i = 0;
    /* Over both words of a reference: the upper ones stay equal to r0's while
     * every base index is the same. */
    for (; i + 4 <= count; i += 4) {
        const __m256i v = _mm256_loadu_si256((const __m256i*)(const void*)(refs + i));
        lo = _mm256_min_epu32(lo, v); hi = _mm256_max_epu32(hi, v);
    }
    u32 a[8], b[8];
    _mm256_storeu_si256((__m256i*)(void*)a, lo); _mm256_storeu_si256((__m256i*)(void*)b, hi);
    u32 l = a[0], h = b[0];
    for (u32 k = 0; k < 8; k += 2) {
        if (a[k + 1] != refs[0].base_index || b[k + 1] != refs[0].base_index) return 0;
        if (a[k] < l) l = a[k];
        if (b[k] > h) h = b[k];
    }
    for (; i < count; i++) {
        if (refs[i].base_index != refs[0].base_index) return 0;
        if (refs[i].vertex_id < l) l = refs[i].vertex_id;
        if (refs[i].vertex_id > h) h = refs[i].vertex_id;
    }
    *lo_out = l; *hi_out = h;
    return 1;
}

/* A draw that uses most of a run of vertices -- fewer vertices from its lowest
 * to its highest id than references -- takes the run as it lies: vertex id
 * minus the lowest is the index, and nothing has to be looked up. The few it
 * does not use are fetched with the rest. */
static RSX_AVX2 void rsx_fv_remap_run(rsx_vertex_ref* refs, u32 count, u32 lo, u32 range, u32* occ)
{
    const __m256i vlo = _mm256_set1_epi32((int)lo);
    const __m256i even = _mm256_setr_epi32(0, 2, 4, 6, 0, 2, 4, 6);
    u32 i = 0;
    for (; i + 8 <= count; i += 8) {
        const __m256i a = _mm256_permutevar8x32_epi32(_mm256_loadu_si256((const __m256i*)(const void*)(refs + i)), even);
        const __m256i b = _mm256_permutevar8x32_epi32(_mm256_loadu_si256((const __m256i*)(const void*)(refs + i + 4)), even);
        _mm256_storeu_si256((__m256i*)(void*)(occ + i), _mm256_sub_epi32(_mm256_permute2x128_si256(a, b, 0x20), vlo));
    }
    for (; i < count; i++) occ[i] = refs[i].vertex_id - lo;
    const u32 base = refs[0].base_index;
    __m256i v = _mm256_setr_epi32((int)lo, (int)base, (int)(lo + 1), (int)base, (int)(lo + 2), (int)base, (int)(lo + 3), (int)base);
    const __m256i step = _mm256_setr_epi32(4, 0, 4, 0, 4, 0, 4, 0);
    for (i = 0; i + 4 <= range; i += 4) {
        _mm256_storeu_si256((__m256i*)(void*)(refs + i), v);
        v = _mm256_add_epi32(v, step);
    }
    for (; i < range; i++) { refs[i].vertex_id = lo + i; refs[i].base_index = base; }
}
#endif
