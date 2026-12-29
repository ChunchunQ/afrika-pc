// The vector library of a game built without optimisation (Sony's vectormath, every step through the stack): a matrix times a matrix is some
// 400 lifted instructions and 60 trips to memory. Here it is a handful of host instructions with the same arithmetic in the same order, so the
// results are the same to the bit. A game names its copies in inserts.json ("return": true).
#include <immintrin.h>

#include <cstdint>

#include "ppu_recomp.h"

namespace {

inline __m128i swap() { return _mm_setr_epi8(3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12); }
inline __m128i *at(uint64_t ea) { return reinterpret_cast<__m128i *>(vm_base + (uint32_t(ea) & ~15u)); }
inline __m128 get(uint64_t ea) { return _mm_castsi128_ps(_mm_shuffle_epi8(_mm_load_si128(at(ea)), swap())); }
inline void put(uint64_t ea, __m128 v) { _mm_store_si128(at(ea), _mm_shuffle_epi8(_mm_castps_si128(v), swap())); }

struct Matrix { __m128 c[4]; };
inline Matrix matrix(uint64_t ea) { return {{get(ea), get(ea + 16), get(ea + 32), get(ea + 48)}}; }
inline __m128 times(const Matrix &m, __m128 v) {
    const __m128 a = _mm_fmadd_ps(m.c[0], _mm_shuffle_ps(v, v, 0x00), _mm_setzero_ps()), b = _mm_fmadd_ps(m.c[1], _mm_shuffle_ps(v, v, 0x55), _mm_setzero_ps());
    return _mm_add_ps(_mm_fmadd_ps(m.c[2], _mm_shuffle_ps(v, v, 0xAA), a), _mm_fmadd_ps(m.c[3], _mm_shuffle_ps(v, v, 0xFF), b));
}

}  // namespace

// r3 the result, r4 a matrix of four columns, r5 a vector
extern "C" void nobk_ppu_matrix_vector(ppu_context *ctx) { put(ctx->gpr[3], times(matrix(ctx->gpr[4]), get(ctx->gpr[5]))); }

// r3 the result, r4 and r5 the matrices
extern "C" void nobk_ppu_matrix_matrix(ppu_context *ctx) {
    const Matrix m = matrix(ctx->gpr[4]), n = matrix(ctx->gpr[5]);
    __m128 out[4];
    for (int i = 0; i < 4; ++i) out[i] = times(m, n.c[i]);
    for (int i = 0; i < 4; ++i) put(ctx->gpr[3] + 16 * i, out[i]);
    ctx->gpr[3] = uint32_t(ctx->gpr[3] + 0x30);   // what the original leaves there
}

// the same from a copy of the library that gives the result's address back (r3)
extern "C" void nobk_ppu_matrix_product(ppu_context *ctx) {
    const uint64_t to = ctx->gpr[3];
    nobk_ppu_matrix_matrix(ctx);
    ctx->gpr[3] = to;
}

// r3 to, r4 from: one vector / the four columns of a matrix, one after the other
extern "C" void nobk_ppu_vector_copy(ppu_context *ctx) { _mm_store_si128(at(ctx->gpr[3]), _mm_load_si128(at(ctx->gpr[4]))); }
extern "C" void nobk_ppu_matrix_copy(ppu_context *ctx) {
    for (int i = 0; i < 4; ++i) _mm_store_si128(at(ctx->gpr[3] + 16 * i), _mm_load_si128(at(ctx->gpr[4] + 16 * i)));
    ctx->gpr[3] = uint32_t(ctx->gpr[3] + 0x30);
}
