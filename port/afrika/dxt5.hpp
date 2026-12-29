#pragma once
// DXT5 blocks to colours and back (buttons.cpp).
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <utility>

namespace afrika::dxt5 {
struct Rgba { float c[4]; };
inline void colours(std::uint16_t a, std::uint16_t b, float (&p)[4][3]) {
    const std::uint16_t v[2] = {a, b};
    for (int i = 0; i < 2; ++i) p[i][0] = (v[i] >> 11) * 255.0f / 31, p[i][1] = (v[i] >> 5 & 63) * 255.0f / 63, p[i][2] = (v[i] & 31) * 255.0f / 31;
    for (int c = 0; c < 3; ++c) p[2][c] = (2 * p[0][c] + p[1][c]) / 3, p[3][c] = (p[0][c] + 2 * p[1][c]) / 3;
}
inline void alphas(int a, int b, float (&p)[8]) {
    p[0] = float(a); p[1] = float(b);
    if (a > b) for (int i = 1; i < 7; ++i) p[i + 1] = float((7 - i) * a + i * b) / 7;
    else { for (int i = 1; i < 5; ++i) p[i + 1] = float((5 - i) * a + i * b) / 5; p[6] = 0; p[7] = 255; }
}
inline void unpack(const std::uint8_t *b, Rgba (&o)[16]) {
    float al[8], co[4][3];
    std::uint64_t ai = 0;
    std::uint32_t ci;
    std::uint16_t c[2];
    std::memcpy(&ai, b + 2, 6); std::memcpy(c, b + 8, 4); std::memcpy(&ci, b + 12, 4);
    alphas(b[0], b[1], al); colours(c[0], c[1], co);
    for (int i = 0; i < 16; ++i) { const float *k = co[ci >> 2 * i & 3]; o[i] = {{k[0], k[1], k[2], al[ai >> 3 * i & 7]}}; }
}
// The two ends: the darkest and the brightest of what can be seen (our pictures and their black ground have one colour each block, near enough).
inline void pack(const Rgba (&in)[16], std::uint8_t *b) {
    float hi = 0, lo = 255, low = 1e9f, high = -1.0f;
    int l = 0, h = 0;
    for (int i = 0; i < 16; ++i) {
        const float *c = in[i].c, y = c[0] * 0.3f + c[1] * 0.6f + c[2] * 0.1f;
        hi = std::max(hi, c[3]); lo = std::min(lo, c[3]);
        if (c[3] < 8) continue;
        if (y < low) low = y, l = i;
        if (y > high) high = y, h = i;
    }
    const auto q = [](const float *c) { return std::uint16_t(std::lround(c[0] * 31 / 255) << 11 | std::lround(c[1] * 63 / 255) << 5 | std::lround(c[2] * 31 / 255)); };
    std::uint16_t c[2] = {q(in[h].c), q(in[l].c)};
    if (c[0] < c[1]) std::swap(c[0], c[1]);
    b[0] = std::uint8_t(std::lround(hi)); b[1] = std::uint8_t(std::lround(lo));
    float al[8], co[4][3];
    alphas(b[0], b[1], al); colours(c[0], c[1], co);
    std::uint64_t ai = 0;
    std::uint32_t ci = 0;
    for (int i = 0; i < 16; ++i) {
        int ba = 0, bc = 0;
        float da = 1e9f, dc = 1e9f;
        for (int k = 0; k < (b[0] > b[1] ? 8 : 1); ++k) if (const float d = std::fabs(al[k] - in[i].c[3]); d < da) da = d, ba = k;
        for (int k = 0; k < (c[0] == c[1] ? 1 : 4); ++k) {
            float d = 0;
            for (int j = 0; j < 3; ++j) d += (co[k][j] - in[i].c[j]) * (co[k][j] - in[i].c[j]);
            if (d < dc) dc = d, bc = k;
        }
        ai |= std::uint64_t(ba) << 3 * i; ci |= std::uint32_t(bc) << 2 * i;
    }
    std::memcpy(b + 2, &ai, 6); std::memcpy(b + 8, c, 4); std::memcpy(b + 12, &ci, 4);
}
}  // namespace afrika::dxt5
