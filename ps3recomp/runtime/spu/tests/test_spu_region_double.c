/* frds, dfa, dfm of spu_region.h (exact or by hand, without touching MXCSR) against the plain ones in the default rounding: bit for bit.
 * cc -O2 -mavx2 -mfma -frounding-math -I../../../include -I.. test_spu_region_double.c -lm */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "spu_region.h"
void spu_halt(spu_context* c) { (void)c; }
static uint64_t s = 88172645463325252ull;
static uint64_t rnd(void) { s ^= s << 13; s ^= s >> 7; s ^= s << 17; return s * 2685821657736338717ull; }
static uint64_t dbl(void) {
    uint64_t r = rnd(), k = rnd() % 12; double d; uint64_t u;
    static const uint64_t odd[] = { 0, 1ull << 63, 0x7FF0000000000000ull, 0xFFF0000000000000ull, 0x7FF8000000000000ull, 0x7FF0000000000001ull, 1, 0x000FFFFFFFFFFFFFull, 0x0010000000000000ull, 0x7FEFFFFFFFFFFFFFull, 0x3FF0000000000000ull, 0xC000000000000000ull };
    switch (k) {
    case 0: return r;                                                     /* any bits */
    case 1: return odd[r % 12];
    case 2: d = (double)(int32_t)(r >> 40) / 4096.0; break;               /* the noise's own kind */
    case 3: d = (double)(int64_t)(r >> 20) / 1e6; break;
    case 4: d = (double)(int32_t)r * 0x1p-31; break;
    case 5: { float f = (float)((double)(int32_t)r * 0x1p-20); d = (double)f; u = (uint64_t)1 << 28; memcpy(&r, &d, 8); r |= (rnd() & 1) ? u : u + (rnd() % 3) - 1; return r; }   /* near a tie between two singles */
    case 6: return (r & 0x800FFFFFFFFFFFFFull) | (uint64_t)(1023 - 130 + rnd() % 260) << 52;
    case 7: return (r & 0x800FFFFFFFFFFFFFull) | (uint64_t)(500 + rnd() % 40) << 52;
    case 8: return (r & 0x800FFFFFFFFFFFFFull) | (uint64_t)(1500 + rnd() % 60) << 52;
    default: return (r & 0x800FFFFFFFF00000ull) | (uint64_t)(1010 + rnd() % 26) << 52;
    }
    memcpy(&u, &d, 8); return u;
}
static u128 reg(uint64_t a, uint64_t b) { u128 r; r._u32[0] = (uint32_t)(a >> 32); r._u32[1] = (uint32_t)a; r._u32[2] = (uint32_t)(b >> 32); r._u32[3] = (uint32_t)b; return r; }
#define N 4096
int main(int argc, char** argv) {
    const long n = argc > 1 ? atol(argv[1]) : 40000000; long bad = 0; const uint32_t csr = _mm_getcsr();
    for (long i = 0; i < n && bad < 10; i++) {
        uint64_t p = dbl(), q = dbl(), v = (i & 7) == 1 ? p ^ 1ull << 63 : dbl(), w = dbl();
        const u128 a = reg(p, q), b = reg(v, w), r1 = spu_dfm(a, b), r2 = spu_dfa(a, b), r3 = spu_frds(a);
        spr_csr(SPR_CSR_RZ);
        const u128 t1 = spr_u(spr_dfm(csr, spr_v(a), spr_v(b))), t2 = spr_u(spr_dfa(csr, spr_v(a), spr_v(b))), t3 = spr_u(spr_frds(csr, spr_v(a)));
        spr_csr(csr);
        if (memcmp(&r1, &t1, 16)) { bad++; printf("dfm  %016llx %016llx * %016llx %016llx\n", (unsigned long long)p, (unsigned long long)q, (unsigned long long)v, (unsigned long long)w); }
        if (memcmp(&r2, &t2, 16)) { bad++; printf("dfa  %016llx %016llx + %016llx %016llx\n", (unsigned long long)p, (unsigned long long)q, (unsigned long long)v, (unsigned long long)w); }
        if (memcmp(&r3, &t3, 16)) { bad++; printf("frds %016llx %016llx: %08x %08x for %08x %08x\n", (unsigned long long)p, (unsigned long long)q, t3._u32[0], t3._u32[2], r3._u32[0], r3._u32[2]); }
    }
    printf(bad ? "FAILED\n" : "OK: %ld pairs\n", n);
    return bad != 0;
}
