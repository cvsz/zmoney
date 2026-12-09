#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>

#if defined(__AVX2__)
#include <immintrin.h>
#endif

inline float smoothstep_alpha(float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

inline void blend_rgb24_cross_dissolve(const uint8_t* __restrict frame_a,
                                       const uint8_t* __restrict frame_b,
                                       uint8_t* __restrict dst,
                                       size_t num_bytes,
                                       float alpha_b) {
    alpha_b = std::clamp(alpha_b, 0.0f, 1.0f);
    const uint32_t w_b = static_cast<uint32_t>(alpha_b * 256.0f + 0.5f);
    if (w_b == 0) {
        std::memcpy(dst, frame_a, num_bytes);
        return;
    }
    if (w_b >= 256) {
        std::memcpy(dst, frame_b, num_bytes);
        return;
    }
    const uint32_t w_a = 256 - w_b;

    size_t i = 0;
#if defined(__AVX2__)
    const __m256i va_weight = _mm256_set1_epi16(static_cast<short>(w_a));
    const __m256i vb_weight = _mm256_set1_epi16(static_cast<short>(w_b));
    const __m256i vround = _mm256_set1_epi16(128);

    for (; i + 32 <= num_bytes; i += 32) {
        const __m256i va = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(frame_a + i));
        const __m256i vb = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(frame_b + i));

        const __m256i a_lo = _mm256_unpacklo_epi8(va, _mm256_setzero_si256());
        const __m256i a_hi = _mm256_unpackhi_epi8(va, _mm256_setzero_si256());
        const __m256i b_lo = _mm256_unpacklo_epi8(vb, _mm256_setzero_si256());
        const __m256i b_hi = _mm256_unpackhi_epi8(vb, _mm256_setzero_si256());

        __m256i sum_lo = _mm256_add_epi16(_mm256_mullo_epi16(a_lo, va_weight),
                                          _mm256_mullo_epi16(b_lo, vb_weight));
        __m256i sum_hi = _mm256_add_epi16(_mm256_mullo_epi16(a_hi, va_weight),
                                          _mm256_mullo_epi16(b_hi, vb_weight));

        sum_lo = _mm256_srli_epi16(_mm256_add_epi16(sum_lo, vround), 8);
        sum_hi = _mm256_srli_epi16(_mm256_add_epi16(sum_hi, vround), 8);

        const __m256i packed = _mm256_packus_epi16(sum_lo, sum_hi);
        _mm256_storeu_si256(reinterpret_cast<__m256i*>(dst + i), packed);
    }
#endif

    for (; i < num_bytes; ++i) {
        dst[i] = static_cast<uint8_t>((frame_a[i] * w_a + frame_b[i] * w_b + 128) >> 8);
    }
}
