#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

struct KenBurnsKey {
    float zoom = 1.0f;
    float pan_x = 0.0f;
    float pan_y = 0.0f;
};

struct KenBurnsSpec {
    KenBurnsKey start{1.0f, 0.0f, 0.0f};
    KenBurnsKey end{1.12f, 0.0f, 0.0f};
    double duration_sec = 5.0;
    bool ease_in_out = true;
};

struct FloatRect {
    float x = 0.0f;
    float y = 0.0f;
    float w = 0.0f;
    float h = 0.0f;
};

inline float ken_burns_ease(float t, bool ease_in_out) {
    t = std::clamp(t, 0.0f, 1.0f);
    if (!ease_in_out) return t;
    return t * t * (3.0f - 2.0f * t);
}

inline FloatRect compute_ken_burns_rect(int src_w,
                                        int src_h,
                                        int dst_w,
                                        int dst_h,
                                        const KenBurnsSpec& spec,
                                        double elapsed_sec) {
    const float raw_t = (spec.duration_sec > 0.0)
        ? static_cast<float>(elapsed_sec / spec.duration_sec)
        : 0.0f;
    const float u = ken_burns_ease(raw_t, spec.ease_in_out);

    const float zoom = std::max(1.0f, spec.start.zoom + (spec.end.zoom - spec.start.zoom) * u);
    const float pan_x = std::clamp(spec.start.pan_x + (spec.end.pan_x - spec.start.pan_x) * u, -1.0f, 1.0f);
    const float pan_y = std::clamp(spec.start.pan_y + (spec.end.pan_y - spec.start.pan_y) * u, -1.0f, 1.0f);

    const float src_aspect = static_cast<float>(src_w) / static_cast<float>(src_h);
    const float dst_aspect = static_cast<float>(dst_w) / static_cast<float>(dst_h);

    float base_w = static_cast<float>(src_w);
    float base_h = static_cast<float>(src_h);
    if (src_aspect > dst_aspect) {
        base_w = base_h * dst_aspect;
    } else {
        base_h = base_w / dst_aspect;
    }

    const float crop_w = base_w / zoom;
    const float crop_h = base_h / zoom;
    const float slack_x = static_cast<float>(src_w) - crop_w;
    const float slack_y = static_cast<float>(src_h) - crop_h;

    FloatRect r;
    r.w = crop_w;
    r.h = crop_h;
    r.x = std::clamp(0.5f * slack_x * (1.0f + pan_x), 0.0f, std::max(0.0f, slack_x));
    r.y = std::clamp(0.5f * slack_y * (1.0f + pan_y), 0.0f, std::max(0.0f, slack_y));
    return r;
}

inline void resample_rgb24_subpixel_bilinear(const uint8_t* src_rgb,
                                             int src_w,
                                             int src_h,
                                             int src_stride,
                                             float crop_x,
                                             float crop_y,
                                             float crop_w,
                                             float crop_h,
                                             uint8_t* dst_rgb,
                                             int dst_w,
                                             int dst_h,
                                             int dst_stride) {
    const float step_x = crop_w / static_cast<float>(dst_w);
    const float step_y = crop_h / static_cast<float>(dst_h);
    const float max_x = static_cast<float>(src_w - 1);
    const float max_y = static_cast<float>(src_h - 1);

    for (int dy = 0; dy < dst_h; ++dy) {
        const float sy = std::clamp(crop_y + (static_cast<float>(dy) + 0.5f) * step_y - 0.5f, 0.0f, max_y);
        const int y0 = static_cast<int>(sy);
        const int y1 = std::min(y0 + 1, src_h - 1);
        const float fy = sy - static_cast<float>(y0);
        const float inv_fy = 1.0f - fy;

        const uint8_t* row0 = src_rgb + y0 * src_stride;
        const uint8_t* row1 = src_rgb + y1 * src_stride;
        uint8_t* dst_row = dst_rgb + dy * dst_stride;

        for (int dx = 0; dx < dst_w; ++dx) {
            const float sx = std::clamp(crop_x + (static_cast<float>(dx) + 0.5f) * step_x - 0.5f, 0.0f, max_x);
            const int x0 = static_cast<int>(sx);
            const int x1 = std::min(x0 + 1, src_w - 1);
            const float fx = sx - static_cast<float>(x0);
            const float inv_fx = 1.0f - fx;

            const float w00 = inv_fx * inv_fy;
            const float w10 = fx * inv_fy;
            const float w01 = inv_fx * fy;
            const float w11 = fx * fy;

            const uint8_t* p00 = row0 + x0 * 3;
            const uint8_t* p10 = row0 + x1 * 3;
            const uint8_t* p01 = row1 + x0 * 3;
            const uint8_t* p11 = row1 + x1 * 3;
            uint8_t* out = dst_row + dx * 3;

            out[0] = static_cast<uint8_t>(p00[0] * w00 + p10[0] * w10 + p01[0] * w01 + p11[0] * w11 + 0.5f);
            out[1] = static_cast<uint8_t>(p00[1] * w00 + p10[1] * w10 + p01[1] * w01 + p11[1] * w11 + 0.5f);
            out[2] = static_cast<uint8_t>(p00[2] * w00 + p10[2] * w10 + p01[2] * w01 + p11[2] * w11 + 0.5f);
        }
    }
}
