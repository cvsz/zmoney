#!/usr/bin/env bash
set -Eeuo pipefail

# ==============================================================================
# Deterministic SSOT Setup & Build Script: Thai Video Affiliate Engine
# Scaffolds C++20 FFmpeg/HarfBuzz/ICU Renderer + Python Automation Suite
# ==============================================================================

PROJECT_DIR="${1:-$(pwd)/thai-video-engine}"
INSTALL_APT_DEPS="${INSTALL_APT_DEPS:-1}"
BUILD_JOBS="${BUILD_JOBS:-$(nproc 2>/dev/null || echo 4)}"

log_info() { printf '\033[1;36m[INFO]\033[0m %s\n' "$*"; }
log_ok()   { printf '\033[1;32m[OK]\033[0m   %s\n' "$*"; }
log_err()  { printf '\033[1;31m[ERR]\033[0m  %s\n' "$*" >&2; }

trap 'log_err "Setup failed at line ${LINENO} (exit code $?)"' ERR

# 1. Optional System Package Bootstrap (Debian / Ubuntu / WSL2)
if [[ "${INSTALL_APT_DEPS}" == "1" ]] && command -v apt-get >/dev/null 2>&1; then
    log_info "Checking system build & media libraries via apt-get..."
    SUDO=""
    if [[ "${EUID}" -ne 0 ]] && command -v sudo >/dev/null 2>&1; then
        SUDO="sudo"
    fi
    ${SUDO} apt-get update -qq
    ${SUDO} apt-get install -y -qq \
        build-essential cmake pkg-config ninja-build \
        ffmpeg libavformat-dev libavcodec-dev libavutil-dev libswscale-dev libswresample-dev \
        libfreetype-dev libharfbuzz-dev libicu-dev nlohmann-json3-dev \
        fonts-noto-core fonts-noto-extra \
        python3 python3-venv python3-pip libxml2-dev libxslt1-dev
fi

for bin in cmake c++ pkg-config ffmpeg ffprobe python3; do
    if ! command -v "${bin}" >/dev/null 2>&1; then
        log_err "Required tool '${bin}' is missing from PATH."
        exit 1
    fi
done

# 2. Scaffold Deterministic Directory Layout
log_info "Scaffolding project tree in: ${PROJECT_DIR}"
mkdir -p "${PROJECT_DIR}"/{src,scripts,assets,dist,secrets}
chmod 700 "${PROJECT_DIR}/secrets"

# ==============================================================================
# 3. CMakeLists.txt
# ==============================================================================
cat <<'EOF' > "${PROJECT_DIR}/CMakeLists.txt"
cmake_minimum_required(VERSION 3.20)
project(thai_video_renderer LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(FFMPEG_ROOT "" CACHE PATH "Root directory of FFmpeg SDK (Windows)")
set(FFMPEG_COMPONENTS avformat avcodec avutil swscale swresample)

find_package(PkgConfig QUIET)
if(PkgConfig_FOUND)
    pkg_check_modules(PC_FFMPEG QUIET IMPORTED_TARGET
        libavformat libavcodec libavutil libswscale libswresample)
    pkg_check_modules(PC_TEXT REQUIRED IMPORTED_TARGET freetype2 harfbuzz)
endif()

if(TARGET PkgConfig::PC_FFMPEG)
    add_library(FFmpeg::FFmpeg ALIAS PkgConfig::PC_FFMPEG)
else()
    set(_FFMPEG_HINTS ${FFMPEG_ROOT} "$ENV{FFMPEG_ROOT}" "C:/ffmpeg" "/usr/local" "/usr")
    find_path(FFMPEG_INCLUDE_DIR NAMES libavcodec/avcodec.h HINTS ${_FFMPEG_HINTS} PATH_SUFFIXES include)
    set(_FFMPEG_LIBS "")
    foreach(_comp IN LISTS FFMPEG_COMPONENTS)
        find_library(FFMPEG_${_comp}_LIBRARY NAMES ${_comp} lib${_comp} HINTS ${_FFMPEG_HINTS} PATH_SUFFIXES lib lib/x64 bin)
        if(NOT FFMPEG_${_comp}_LIBRARY)
            message(FATAL_ERROR "Missing FFmpeg library: ${_comp}")
        endif()
        list(APPEND _FFMPEG_LIBS "${FFMPEG_${_comp}_LIBRARY}")
    endforeach()
    add_library(FFmpeg::FFmpeg INTERFACE IMPORTED)
    target_include_directories(FFmpeg::FFmpeg INTERFACE "${FFMPEG_INCLUDE_DIR}")
    target_link_libraries(FFmpeg::FFmpeg INTERFACE ${_FFMPEG_LIBS})
    if(WIN32)
        target_link_libraries(FFmpeg::FFmpeg INTERFACE ws2_32 bcrypt secur32)
    endif()
endif()

find_package(ICU REQUIRED COMPONENTS uc)
find_package(nlohmann_json 3.11 QUIET)
if(NOT nlohmann_json_FOUND)
    include(FetchContent)
    FetchContent_Declare(
        nlohmann_json
        URL https://github.com/nlohmann/json/releases/download/v3.11.3/json.tar.xz
    )
    FetchContent_MakeAvailable(nlohmann_json)
endif()

add_executable(render_thai_video src/main.cpp)
target_include_directories(render_thai_video PRIVATE src)
target_link_libraries(render_thai_video PRIVATE
    FFmpeg::FFmpeg
    PkgConfig::PC_TEXT
    ICU::uc
    nlohmann_json::nlohmann_json
)

if(MSVC)
    target_compile_options(render_thai_video PRIVATE /O2 /W4 /arch:AVX2 /utf-8)
else()
    target_compile_options(render_thai_video PRIVATE -O3 -Wall -Wextra -Wpedantic)
    if(CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64")
        target_compile_options(render_thai_video PRIVATE -mavx2)
    endif()
endif()
EOF

# ==============================================================================
# 4. C++ Headers (src/*.hpp)
# ==============================================================================

# 4.1 GpuDeviceContext.hpp
cat <<'EOF' > "${PROJECT_DIR}/src/GpuDeviceContext.hpp"
#pragma once

#include <iostream>
#include <string>

extern "C" {
#include <libavutil/buffer.h>
#include <libavutil/hwcontext.h>
}

class GpuDeviceContext {
public:
    explicit GpuDeviceContext(bool enable_hw = true) {
        if (!enable_hw) return;

        if (try_create(AV_HWDEVICE_TYPE_CUDA, nullptr)) {
            type_ = AV_HWDEVICE_TYPE_CUDA;
            std::cout << "[GpuDeviceContext] Initialized shared CUDA hardware context\n";
            return;
        }

#if defined(__linux__)
        const char* render_nodes[] = {"/dev/dri/renderD128", "/dev/dri/renderD129", nullptr};
        for (const char* node : render_nodes) {
            if (try_create(AV_HWDEVICE_TYPE_VAAPI, node)) {
                type_ = AV_HWDEVICE_TYPE_VAAPI;
                std::cout << "[GpuDeviceContext] Initialized shared VAAPI hardware context ("
                          << (node ? node : "default") << ")\n";
                return;
            }
        }
#endif

        std::cout << "[GpuDeviceContext] No CUDA/VAAPI GPU context available; using CPU mode\n";
    }

    ~GpuDeviceContext() {
        if (dev_ctx_) {
            av_buffer_unref(&dev_ctx_);
        }
    }

    GpuDeviceContext(const GpuDeviceContext&) = delete;
    GpuDeviceContext& operator=(const GpuDeviceContext&) = delete;

    AVBufferRef* raw() const { return dev_ctx_; }
    AVHWDeviceType type() const { return type_; }
    bool is_valid() const { return dev_ctx_ != nullptr; }

private:
    bool try_create(AVHWDeviceType type, const char* device_str) {
        AVBufferRef* tmp = nullptr;
        if (av_hwdevice_ctx_create(&tmp, type, device_str, nullptr, 0) >= 0) {
            dev_ctx_ = tmp;
            return true;
        }
        return false;
    }

    AVBufferRef* dev_ctx_ = nullptr;
    AVHWDeviceType type_ = AV_HWDEVICE_TYPE_NONE;
};
EOF

# 4.2 KenBurns.hpp
cat <<'EOF' > "${PROJECT_DIR}/src/KenBurns.hpp"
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
EOF

# 4.3 CrossDissolve.hpp
cat <<'EOF' > "${PROJECT_DIR}/src/CrossDissolve.hpp"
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
EOF

# 4.4 AudioFileReader.hpp
cat <<'EOF' > "${PROJECT_DIR}/src/AudioFileReader.hpp"
#pragma once

#include <cstdint>
#include <stdexcept>
#include <string>
#include <vector>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
#include <libavutil/opt.h>
#include <libswresample/swresample.h>
}

class AudioFileReader {
public:
    explicit AudioFileReader(const std::string& input_path,
                             int target_sample_rate = 0,
                             int target_channels = 0) {
        check_ff(avformat_open_input(&fmt_ctx_, input_path.c_str(), nullptr, nullptr),
                 "avformat_open_input(" + input_path + ")");
        check_ff(avformat_find_stream_info(fmt_ctx_, nullptr), "avformat_find_stream_info");

        const AVCodec* decoder = nullptr;
        audio_stream_idx_ = av_find_best_stream(
            fmt_ctx_, AVMEDIA_TYPE_AUDIO, -1, -1, &decoder, 0);
        if (audio_stream_idx_ < 0 || !decoder) {
            cleanup();
            throw std::runtime_error("No audio stream found in: " + input_path);
        }

        AVStream* stream = fmt_ctx_->streams[audio_stream_idx_];
        dec_ctx_ = avcodec_alloc_context3(decoder);
        if (!dec_ctx_) {
            cleanup();
            throw std::runtime_error("avcodec_alloc_context3(audio) failed");
        }
        check_ff(avcodec_parameters_to_context(dec_ctx_, stream->codecpar),
                 "avcodec_parameters_to_context(audio)");
        check_ff(avcodec_open2(dec_ctx_, decoder, nullptr), "avcodec_open2(audio)");

        out_sample_rate_ = (target_sample_rate > 0) ? target_sample_rate : dec_ctx_->sample_rate;
        out_channels_ = (target_channels > 0) ? target_channels : dec_ctx_->ch_layout.nb_channels;
        if (out_channels_ <= 0) out_channels_ = 2;

        AVChannelLayout out_ch_layout{};
        av_channel_layout_default(&out_ch_layout, out_channels_);

        AVChannelLayout in_ch_layout{};
        if (dec_ctx_->ch_layout.nb_channels > 0) {
            av_channel_layout_copy(&in_ch_layout, &dec_ctx_->ch_layout);
        } else {
            av_channel_layout_default(&in_ch_layout, 2);
        }

        check_ff(swr_alloc_set_opts2(
            &swr_ctx_,
            &out_ch_layout,
            AV_SAMPLE_FMT_S16,
            out_sample_rate_,
            &in_ch_layout,
            dec_ctx_->sample_fmt,
            dec_ctx_->sample_rate,
            0,
            nullptr), "swr_alloc_set_opts2(audio_reader)");

        av_channel_layout_uninit(&out_ch_layout);
        av_channel_layout_uninit(&in_ch_layout);

        check_ff(swr_init(swr_ctx_), "swr_init(audio_reader)");

        frame_ = av_frame_alloc();
        pkt_ = av_packet_alloc();
    }

    ~AudioFileReader() {
        cleanup();
    }

    AudioFileReader(const AudioFileReader&) = delete;
    AudioFileReader& operator=(const AudioFileReader&) = delete;

    int sample_rate() const { return out_sample_rate_; }
    int channels() const { return out_channels_; }

    std::vector<int16_t> read_all_pcm_s16(double* out_duration_sec = nullptr) {
        std::vector<int16_t> pcm_out;

        auto drain_frames = [&]() {
            while (true) {
                int ret = avcodec_receive_frame(dec_ctx_, frame_);
                if (ret == AVERROR(EAGAIN) || ret == AVERROR_EOF) break;
                check_ff(ret, "avcodec_receive_frame(audio)");

                const int out_samples = swr_get_out_samples(swr_ctx_, frame_->nb_samples);
                std::vector<int16_t> tmp(static_cast<size_t>(out_samples) * out_channels_);
                uint8_t* out_planes[1] = {reinterpret_cast<uint8_t*>(tmp.data())};

                const int converted = swr_convert(
                    swr_ctx_,
                    out_planes,
                    out_samples,
                    const_cast<const uint8_t**>(frame_->extended_data),
                    frame_->nb_samples);
                check_ff(converted, "swr_convert(audio_reader)");

                if (converted > 0) {
                    pcm_out.insert(pcm_out.end(), tmp.begin(), tmp.begin() + converted * out_channels_);
                }
                av_frame_unref(frame_);
            }
        };

        while (av_read_frame(fmt_ctx_, pkt_) >= 0) {
            if (pkt_->stream_index == audio_stream_idx_) {
                check_ff(avcodec_send_packet(dec_ctx_, pkt_), "avcodec_send_packet(audio)");
                drain_frames();
            }
            av_packet_unref(pkt_);
        }

        check_ff(avcodec_send_packet(dec_ctx_, nullptr), "avcodec_send_packet(audio_flush)");
        drain_frames();

        // Flush remaining resampler delay buffer
        while (true) {
            const int buffered = swr_get_out_samples(swr_ctx_, 0);
            if (buffered <= 0) break;
            std::vector<int16_t> tmp(static_cast<size_t>(buffered) * out_channels_);
            uint8_t* out_planes[1] = {reinterpret_cast<uint8_t*>(tmp.data())};
            const int converted = swr_convert(swr_ctx_, out_planes, buffered, nullptr, 0);
            if (converted <= 0) break;
            pcm_out.insert(pcm_out.end(), tmp.begin(), tmp.begin() + converted * out_channels_);
        }

        if (out_duration_sec) {
            const size_t total_samples = pcm_out.size() / static_cast<size_t>(out_channels_);
            *out_duration_sec = static_cast<double>(total_samples) / static_cast<double>(out_sample_rate_);
        }
        return pcm_out;
    }

private:
    static void check_ff(int err, const std::string& ctx) {
        if (err < 0) {
            char buf[AV_ERROR_MAX_STRING_SIZE]{};
            av_strerror(err, buf, sizeof(buf));
            throw std::runtime_error(ctx + ": " + buf);
        }
    }

    void cleanup() {
        if (pkt_) av_packet_free(&pkt_);
        if (frame_) av_frame_free(&frame_);
        if (swr_ctx_) swr_free(&swr_ctx_);
        if (dec_ctx_) avcodec_free_context(&dec_ctx_);
        if (fmt_ctx_) avformat_close_input(&fmt_ctx_);
    }

    int audio_stream_idx_ = -1;
    int out_sample_rate_ = 48000;
    int out_channels_ = 2;

    AVFormatContext* fmt_ctx_ = nullptr;
    AVCodecContext* dec_ctx_ = nullptr;
    SwrContext* swr_ctx_ = nullptr;
    AVFrame* frame_ = nullptr;
    AVPacket* pkt_ = nullptr;
};
EOF

# 4.5 BackgroundMusicDucker.hpp
cat <<'EOF' > "${PROJECT_DIR}/src/BackgroundMusicDucker.hpp"
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

#include "AudioFileReader.hpp"

struct DuckingConfig {
    float idle_gain_db = -14.0f;
    float ducked_gain_db = -27.0f;
    float threshold_dbfs = -35.0f;
    float attack_ms = 12.0f;
    float release_ms = 340.0f;
};

class BackgroundMusicDucker {
public:
    BackgroundMusicDucker(const std::string& music_path,
                          int sample_rate,
                          int channels,
                          DuckingConfig cfg = {})
        : sample_rate_(sample_rate),
          channels_(channels),
          cfg_(cfg) {
        AudioFileReader reader(music_path, sample_rate, channels);
        music_pcm_ = reader.read_all_pcm_s16();

        idle_gain_ = db_to_linear(cfg_.idle_gain_db);
        ducked_gain_ = db_to_linear(cfg_.ducked_gain_db);
        threshold_lin_ = db_to_linear(cfg_.threshold_dbfs);
        current_gain_ = idle_gain_;

        const float sr = static_cast<float>(std::max(1, sample_rate_));
        env_attack_coeff_ = 1.0f - std::exp(-1.0f / (0.003f * sr));
        env_release_coeff_ = 1.0f - std::exp(-1.0f / (0.080f * sr));
        gain_attack_coeff_ = 1.0f - std::exp(-1.0f / ((std::max(0.5f, cfg_.attack_ms) * 0.001f) * sr));
        gain_release_coeff_ = 1.0f - std::exp(-1.0f / ((std::max(1.0f, cfg_.release_ms) * 0.001f) * sr));
    }

    void mix_in_place(std::vector<int16_t>& voice_pcm_s16) {
        if (music_pcm_.empty() || voice_pcm_s16.empty()) return;

        const size_t num_frames = voice_pcm_s16.size() / static_cast<size_t>(channels_);
        const size_t music_frames = music_pcm_.size() / static_cast<size_t>(channels_);
        if (music_frames == 0) return;

        for (size_t i = 0; i < num_frames; ++i) {
            float peak = 0.0f;
            for (int c = 0; c < channels_; ++c) {
                const float v = std::abs(static_cast<float>(voice_pcm_s16[i * channels_ + c])) / 32768.0f;
                peak = std::max(peak, v);
            }

            if (peak > voice_env_) {
                voice_env_ += env_attack_coeff_ * (peak - voice_env_);
            } else {
                voice_env_ += env_release_coeff_ * (peak - voice_env_);
            }

            const float target_gain = (voice_env_ >= threshold_lin_) ? ducked_gain_ : idle_gain_;
            if (target_gain < current_gain_) {
                current_gain_ += gain_attack_coeff_ * (target_gain - current_gain_);
            } else {
                current_gain_ += gain_release_coeff_ * (target_gain - current_gain_);
            }

            for (int c = 0; c < channels_; ++c) {
                const size_t idx = i * static_cast<size_t>(channels_) + static_cast<size_t>(c);
                const size_t m_idx = music_cursor_ * static_cast<size_t>(channels_) + static_cast<size_t>(c);

                const float v_sample = static_cast<float>(voice_pcm_s16[idx]);
                const float m_sample = static_cast<float>(music_pcm_[m_idx]) * current_gain_;

                // Soft-knee limiter near full scale to prevent digital clipping
                float sum = v_sample + m_sample;
                if (sum > 32767.0f) sum = 32767.0f;
                if (sum < -32768.0f) sum = -32768.0f;
                voice_pcm_s16[idx] = static_cast<int16_t>(std::lrintf(sum));
            }

            music_cursor_ = (music_cursor_ + 1) % music_frames;
        }
    }

private:
    static float db_to_linear(float db) {
        return std::pow(10.0f, db / 20.0f);
    }

    int sample_rate_;
    int channels_;
    DuckingConfig cfg_;

    std::vector<int16_t> music_pcm_;
    size_t music_cursor_ = 0;

    float idle_gain_ = 0.2f;
    float ducked_gain_ = 0.045f;
    float threshold_lin_ = 0.017f;
    float voice_env_ = 0.0f;
    float current_gain_ = 0.2f;

    float env_attack_coeff_ = 0.01f;
    float env_release_coeff_ = 0.001f;
    float gain_attack_coeff_ = 0.01f;
    float gain_release_coeff_ = 0.001f;
};
EOF

# 4.6 SubtitleOverlayRenderer.hpp (FreeType + HarfBuzz + ICU th_TH BreakIterator)
cat <<'EOF' > "${PROJECT_DIR}/src/SubtitleOverlayRenderer.hpp"
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

#include <ft2build.h>
#include FT_FREETYPE_H

#include <hb-ft.h>
#include <hb.h>

#include <unicode/brkiter.h>
#include <unicode/locid.h>
#include <unicode/unistr.h>

struct RgbColor {
    uint8_t r;
    uint8_t g;
    uint8_t b;
};

class SubtitleOverlayRenderer {
public:
    SubtitleOverlayRenderer(const std::string& font_path, unsigned int pixel_size = 54)
        : pixel_size_(pixel_size) {
        if (FT_Init_FreeType(&ft_lib_) != 0) {
            throw std::runtime_error("FT_Init_FreeType failed");
        }
        if (FT_New_Face(ft_lib_, font_path.c_str(), 0, &ft_face_) != 0) {
            FT_Done_FreeType(ft_lib_);
            throw std::runtime_error("Failed to load font: " + font_path);
        }
        if (FT_Set_Pixel_Sizes(ft_face_, 0, pixel_size_) != 0) {
            FT_Done_Face(ft_face_);
            FT_Done_FreeType(ft_lib_);
            throw std::runtime_error("FT_Set_Pixel_Sizes failed");
        }

        hb_font_ = hb_ft_font_create_referenced(ft_face_);
        if (!hb_font_) {
            FT_Done_Face(ft_face_);
            FT_Done_FreeType(ft_lib_);
            throw std::runtime_error("hb_ft_font_create_referenced failed");
        }
        hb_ft_font_set_funcs(hb_font_);

        UErrorCode status = U_ZERO_ERROR;
        line_breaker_.reset(
            icu::BreakIterator::createLineInstance(icu::Locale("th", "TH"), status));
        if (U_FAILURE(status) || !line_breaker_) {
            hb_font_destroy(hb_font_);
            FT_Done_Face(ft_face_);
            FT_Done_FreeType(ft_lib_);
            throw std::runtime_error(
                std::string("ICU BreakIterator::createLineInstance failed: ") + u_errorName(status));
        }

        status = U_ZERO_ERROR;
        char_breaker_.reset(
            icu::BreakIterator::createCharacterInstance(icu::Locale("th", "TH"), status));
        if (U_FAILURE(status) || !char_breaker_) {
            line_breaker_.reset();
            hb_font_destroy(hb_font_);
            FT_Done_Face(ft_face_);
            FT_Done_FreeType(ft_lib_);
            throw std::runtime_error(
                std::string("ICU BreakIterator::createCharacterInstance failed: ") + u_errorName(status));
        }
    }

    ~SubtitleOverlayRenderer() {
        char_breaker_.reset();
        line_breaker_.reset();
        if (hb_font_) hb_font_destroy(hb_font_);
        if (ft_face_) FT_Done_Face(ft_face_);
        if (ft_lib_) FT_Done_FreeType(ft_lib_);
    }

    SubtitleOverlayRenderer(const SubtitleOverlayRenderer&) = delete;
    SubtitleOverlayRenderer& operator=(const SubtitleOverlayRenderer&) = delete;

    void draw_centered_caption(uint8_t* rgb_data,
                               int width,
                               int height,
                               int stride,
                               const std::string& utf8_text,
                               int bottom_margin_px = 320,
                               RgbColor text_color = {255, 255, 255},
                               RgbColor outline_color = {0, 0, 0},
                               float box_opacity = 0.62f,
                               int side_margin_px = 64) {
        if (utf8_text.empty()) return;

        const int pad_x = 28;
        const int pad_y = 18;
        const int max_text_width_px = std::max(120, width - (side_margin_px * 2) - (pad_x * 2));

        std::vector<ShapedLine> shaped_lines;
        int max_line_width = 0;

        for (const auto& para : split_explicit_lines(utf8_text)) {
            std::vector<std::string> wrapped = wrap_paragraph_icu(para, max_text_width_px);
            for (const auto& wline : wrapped) {
                ShapedLine sl = shape_line(wline);
                max_line_width = std::max(max_line_width, sl.width_px);
                shaped_lines.push_back(std::move(sl));
            }
        }

        if (shaped_lines.empty()) return;

        const int ascender = static_cast<int>(ft_face_->size->metrics.ascender >> 6);
        const int descender = static_cast<int>(-ft_face_->size->metrics.descender >> 6);
        const int line_height = static_cast<int>(ft_face_->size->metrics.height >> 6);
        const int total_text_h =
            ascender + descender + static_cast<int>(shaped_lines.size() - 1) * line_height;

        const int box_w = std::min(width - (side_margin_px * 2), max_line_width + pad_x * 2);
        const int box_h = total_text_h + pad_y * 2;
        const int box_x = (width - box_w) / 2;
        const int box_y = std::max(20, height - bottom_margin_px - box_h);

        if (box_opacity > 0.0f) {
            blend_rect(rgb_data, width, height, stride,
                       box_x, box_y, box_w, box_h,
                       {12, 14, 20}, box_opacity);
        }

        int baseline_y = box_y + pad_y + ascender;
        for (const auto& sl : shaped_lines) {
            const int start_x = (width - sl.width_px) / 2;

            for (int dy = -2; dy <= 2; ++dy) {
                for (int dx = -2; dx <= 2; ++dx) {
                    if (dx == 0 && dy == 0) continue;
                    rasterize_shaped_line(rgb_data, width, height, stride,
                                          sl, start_x + dx, baseline_y + dy, outline_color);
                }
            }

            rasterize_shaped_line(rgb_data, width, height, stride,
                                  sl, start_x, baseline_y, text_color);

            baseline_y += line_height;
        }
    }

private:
    struct ShapedGlyph {
        uint32_t glyph_id;
        int x_offset;
        int y_offset;
        int x_advance;
        int y_advance;
    };

    struct ShapedLine {
        std::vector<ShapedGlyph> glyphs;
        int width_px = 0;
    };

    static std::vector<std::string> split_explicit_lines(const std::string& text) {
        std::vector<std::string> out;
        size_t start = 0;
        while (true) {
            size_t pos = text.find('\n', start);
            if (pos == std::string::npos) {
                out.push_back(text.substr(start));
                break;
            }
            out.push_back(text.substr(start, pos - start));
            start = pos + 1;
        }
        return out;
    }

    static std::string trim_trailing_spaces(const std::string& s) {
        size_t end = s.size();
        while (end > 0 && (s[end - 1] == ' ' || s[end - 1] == '\t' || s[end - 1] == '\r')) {
            --end;
        }
        return s.substr(0, end);
    }

    static std::string trim_leading_spaces(const std::string& s) {
        size_t start = 0;
        while (start < s.size() && (s[start] == ' ' || s[start] == '\t')) {
            ++start;
        }
        return s.substr(start);
    }

    std::vector<std::string> wrap_paragraph_icu(const std::string& utf8_para, int max_width_px) {
        if (utf8_para.empty()) return {""};

        icu::UnicodeString ustr = icu::UnicodeString::fromUTF8(utf8_para);
        line_breaker_->setText(ustr);

        std::vector<std::string> tokens;
        int32_t start = line_breaker_->first();
        for (int32_t end = line_breaker_->next();
             end != icu::BreakIterator::DONE;
             start = end, end = line_breaker_->next()) {
            std::string tok;
            ustr.tempSubStringBetween(start, end).toUTF8String(tok);
            if (!tok.empty()) {
                tokens.push_back(std::move(tok));
            }
        }

        std::vector<std::string> lines;
        std::string current_line;

        for (const auto& tok : tokens) {
            std::string candidate = current_line.empty()
                                        ? trim_leading_spaces(tok)
                                        : (current_line + tok);

            if (candidate.empty()) continue;

            const std::string trimmed_cand = trim_trailing_spaces(candidate);
            const int cand_width = shape_line(trimmed_cand).width_px;

            if (cand_width <= max_width_px) {
                current_line = std::move(candidate);
            } else if (!current_line.empty()) {
                lines.push_back(trim_trailing_spaces(current_line));
                current_line = trim_leading_spaces(tok);

                if (!current_line.empty() &&
                    shape_line(trim_trailing_spaces(current_line)).width_px > max_width_px) {
                    auto split_tok = split_oversized_token_by_grapheme(current_line, max_width_px);
                    for (size_t i = 0; i + 1 < split_tok.size(); ++i) {
                        lines.push_back(std::move(split_tok[i]));
                    }
                    current_line = split_tok.empty() ? "" : std::move(split_tok.back());
                }
            } else {
                auto split_tok = split_oversized_token_by_grapheme(
                    trim_leading_spaces(tok), max_width_px);
                for (size_t i = 0; i + 1 < split_tok.size(); ++i) {
                    lines.push_back(std::move(split_tok[i]));
                }
                current_line = split_tok.empty() ? "" : std::move(split_tok.back());
            }
        }

        if (!current_line.empty()) {
            lines.push_back(trim_trailing_spaces(current_line));
        }

        return lines;
    }

    std::vector<std::string> split_oversized_token_by_grapheme(const std::string& utf8_tok,
                                                               int max_width_px) {
        icu::UnicodeString ustr = icu::UnicodeString::fromUTF8(utf8_tok);
        char_breaker_->setText(ustr);

        std::vector<std::string> chunks;
        std::string cur;

        int32_t start = char_breaker_->first();
        for (int32_t end = char_breaker_->next();
             end != icu::BreakIterator::DONE;
             start = end, end = char_breaker_->next()) {
            std::string cluster;
            ustr.tempSubStringBetween(start, end).toUTF8String(cluster);

            std::string cand = cur + cluster;
            if (!cur.empty() && shape_line(cand).width_px > max_width_px) {
                chunks.push_back(std::move(cur));
                cur = std::move(cluster);
            } else {
                cur = std::move(cand);
            }
        }

        if (!cur.empty()) {
            chunks.push_back(std::move(cur));
        }
        return chunks;
    }

    ShapedLine shape_line(const std::string& utf8_line) {
        hb_buffer_t* buf = hb_buffer_create();
        hb_buffer_add_utf8(buf, utf8_line.c_str(), -1, 0, -1);
        hb_buffer_guess_segment_properties(buf);
        hb_shape(hb_font_, buf, nullptr, 0);

        unsigned int glyph_count = 0;
        const hb_glyph_info_t* info = hb_buffer_get_glyph_infos(buf, &glyph_count);
        const hb_glyph_position_t* pos = hb_buffer_get_glyph_positions(buf, &glyph_count);

        ShapedLine result;
        result.glyphs.reserve(glyph_count);

        int pen_x_26_6 = 0;
        for (unsigned int i = 0; i < glyph_count; ++i) {
            ShapedGlyph g{};
            g.glyph_id = info[i].codepoint;
            g.x_offset = pos[i].x_offset >> 6;
            g.y_offset = pos[i].y_offset >> 6;
            g.x_advance = pos[i].x_advance >> 6;
            g.y_advance = pos[i].y_advance >> 6;
            pen_x_26_6 += pos[i].x_advance;
            result.glyphs.push_back(g);
        }

        result.width_px = pen_x_26_6 >> 6;
        hb_buffer_destroy(buf);
        return result;
    }

    void rasterize_shaped_line(uint8_t* rgb_data,
                               int width,
                               int height,
                               int stride,
                               const ShapedLine& sl,
                               int pen_x,
                               int baseline_y,
                               RgbColor color) {
        for (const auto& g : sl.glyphs) {
            if (FT_Load_Glyph(ft_face_, g.glyph_id, FT_LOAD_RENDER) == 0) {
                const FT_GlyphSlot slot = ft_face_->glyph;
                const FT_Bitmap& bmp = slot->bitmap;

                const int dst_x0 = pen_x + g.x_offset + slot->bitmap_left;
                const int dst_y0 = baseline_y - g.y_offset - slot->bitmap_top;

                for (unsigned int row = 0; row < bmp.rows; ++row) {
                    const int py = dst_y0 + static_cast<int>(row);
                    if (py < 0 || py >= height) continue;

                    uint8_t* dst_row = rgb_data + py * stride;
                    const uint8_t* src_row = bmp.buffer + row * bmp.pitch;

                    for (unsigned int col = 0; col < bmp.width; ++col) {
                        const int px = dst_x0 + static_cast<int>(col);
                        if (px < 0 || px >= width) continue;

                        const uint8_t alpha = src_row[col];
                        if (alpha == 0) continue;

                        uint8_t* p = dst_row + px * 3;
                        const uint32_t a = alpha;
                        const uint32_t inv_a = 255 - a;
                        p[0] = static_cast<uint8_t>((color.r * a + p[0] * inv_a) / 255);
                        p[1] = static_cast<uint8_t>((color.g * a + p[1] * inv_a) / 255);
                        p[2] = static_cast<uint8_t>((color.b * a + p[2] * inv_a) / 255);
                    }
                }
            }
            pen_x += g.x_advance;
            baseline_y -= g.y_advance;
        }
    }

    static void blend_rect(uint8_t* rgb_data,
                           int width,
                           int height,
                           int stride,
                           int rx,
                           int ry,
                           int rw,
                           int rh,
                           RgbColor color,
                           float opacity) {
        const int x0 = std::max(0, rx);
        const int y0 = std::max(0, ry);
        const int x1 = std::min(width, rx + rw);
        const int y1 = std::min(height, ry + rh);
        const uint32_t a = static_cast<uint32_t>(std::clamp(opacity, 0.0f, 1.0f) * 255.0f);
        const uint32_t inv_a = 255 - a;

        for (int y = y0; y < y1; ++y) {
            uint8_t* row = rgb_data + y * stride;
            for (int x = x0; x < x1; ++x) {
                uint8_t* p = row + x * 3;
                p[0] = static_cast<uint8_t>((color.r * a + p[0] * inv_a) / 255);
                p[1] = static_cast<uint8_t>((color.g * a + p[1] * inv_a) / 255);
                p[2] = static_cast<uint8_t>((color.b * a + p[2] * inv_a) / 255);
            }
        }
    }

    unsigned int pixel_size_;
    FT_Library ft_lib_ = nullptr;
    FT_Face ft_face_ = nullptr;
    hb_font_t* hb_font_ = nullptr;
    std::unique_ptr<icu::BreakIterator> line_breaker_;
    std::unique_ptr<icu::BreakIterator> char_breaker_;
};
EOF

# 4.7 Mp4BrollReader.hpp (Shared CUDA/VAAPI HW Decode + Ken Burns Sub-Pixel Resampler)
cat <<'EOF' > "${PROJECT_DIR}/src/Mp4BrollReader.hpp"
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/hwcontext.h>
#include <libavutil/imgutils.h>
#include <libswscale/swscale.h>
}

#include "KenBurns.hpp"

class Mp4BrollReader {
public:
    Mp4BrollReader(const std::string& input_path,
                   int target_width,
                   int target_height,
                   double scene_duration_sec = 5.0,
                   AVBufferRef* shared_hw_device_ctx = nullptr)
        : target_w_(target_width),
          target_h_(target_height),
          scene_duration_sec_(std::max(0.1, scene_duration_sec)) {
        check_ff(avformat_open_input(&fmt_ctx_, input_path.c_str(), nullptr, nullptr),
                 "avformat_open_input(" + input_path + ")");
        check_ff(avformat_find_stream_info(fmt_ctx_, nullptr), "avformat_find_stream_info");

        const AVCodec* decoder = nullptr;
        video_stream_idx_ = av_find_best_stream(
            fmt_ctx_, AVMEDIA_TYPE_VIDEO, -1, -1, &decoder, 0);
        if (video_stream_idx_ < 0 || !decoder) {
            cleanup();
            throw std::runtime_error("No video/image stream found in: " + input_path);
        }

        v_stream_ = fmt_ctx_->streams[video_stream_idx_];
        is_still_image_ = detect_still_image(decoder);

        bool opened = false;
        if (shared_hw_device_ctx != nullptr && !is_still_image_) {
            opened = try_open_shared_hw_decoder(decoder, shared_hw_device_ctx);
        }
        if (!opened) {
            open_sw_decoder(decoder);
        }

        src_frame_ = av_frame_alloc();
        sw_transfer_frame_ = av_frame_alloc();
        pkt_ = av_packet_alloc();
        if (!src_frame_ || !sw_transfer_frame_ || !pkt_) {
            cleanup();
            throw std::runtime_error("Failed to allocate AVFrame/AVPacket");
        }

        if (dec_ctx_->width <= 0 || dec_ctx_->height <= 0) {
            cleanup();
            throw std::runtime_error("Invalid media dimensions in: " + input_path);
        }

        rgb_stride_ = target_w_ * 3;
        cached_rgb_.resize(static_cast<size_t>(target_h_) * rgb_stride_, 0);

        if (is_still_image_) {
            if (!decode_single_packet_frame()) {
                cleanup();
                throw std::runtime_error("Failed to decode still image frame: " + input_path);
            }
            has_decoded_frame_ = true;

            kb_spec_ = KenBurnsSpec{
                .start = {1.00f, -0.15f, 0.0f},
                .end   = {1.14f,  0.15f, 0.0f},
                .duration_sec = scene_duration_sec_,
                .ease_in_out = true
            };
            has_kb_ = true;
        }
    }

    ~Mp4BrollReader() {
        cleanup();
    }

    Mp4BrollReader(const Mp4BrollReader&) = delete;
    Mp4BrollReader& operator=(const Mp4BrollReader&) = delete;

    void set_ken_burns(const KenBurnsSpec& spec) {
        kb_spec_ = spec;
        if (kb_spec_.duration_sec <= 0.0) {
            kb_spec_.duration_sec = scene_duration_sec_;
        }
        has_kb_ = true;
    }

    bool is_still_image() const { return is_still_image_; }
    bool is_hw_accelerated() const { return hw_device_ctx_ != nullptr; }

    const uint8_t* frame_at_time(double target_sec, int* out_stride = nullptr) {
        if (out_stride) *out_stride = rgb_stride_;

        if (is_still_image_) {
            if (has_decoded_frame_) {
                render_src_frame_to_rgb(target_sec);
            }
            return cached_rgb_.data();
        }

        if (!has_decoded_frame_) {
            if (!decode_next_video_frame(true)) {
                return cached_rgb_.data();
            }
        }

        const double loop_pos = (clip_duration_sec_ > 0.0)
            ? std::fmod(target_sec, clip_duration_sec_)
            : target_sec;

        if (loop_pos + 0.05 < current_pts_sec_) {
            rewind();
            decode_next_video_frame(true);
        }

        while (current_pts_sec_ < loop_pos) {
            const double prev_pts = current_pts_sec_;
            if (!decode_next_video_frame(true)) break;
            if (current_pts_sec_ < prev_pts) {
                clip_duration_sec_ = prev_pts + (1.0 / 30.0);
                break;
            }
        }

        if (has_decoded_frame_) {
            render_src_frame_to_rgb(target_sec);
        }

        return cached_rgb_.data();
    }

    void rewind() {
        if (is_still_image_) return;
        check_ff(av_seek_frame(fmt_ctx_, video_stream_idx_, 0, AVSEEK_FLAG_BACKWARD),
                 "av_seek_frame(0)");
        avcodec_flush_buffers(dec_ctx_);
        flushing_ = false;
        current_pts_sec_ = 0.0;
    }

    int width() const { return target_w_; }
    int height() const { return target_h_; }
    int stride() const { return rgb_stride_; }

private:
    static void check_ff(int err, const std::string& ctx) {
        if (err < 0) {
            char buf[AV_ERROR_MAX_STRING_SIZE]{};
            av_strerror(err, buf, sizeof(buf));
            throw std::runtime_error(ctx + ": " + buf);
        }
    }

    static enum AVPixelFormat select_hw_format_cb(AVCodecContext* ctx,
                                                  const enum AVPixelFormat* pix_fmts) {
        const auto target_hw_fmt = *static_cast<const AVPixelFormat*>(ctx->opaque);
        for (const enum AVPixelFormat* p = pix_fmts; *p != AV_PIX_FMT_NONE; ++p) {
            if (*p == target_hw_fmt) {
                return *p;
            }
        }
        return pix_fmts[0];
    }

    bool try_open_shared_hw_decoder(const AVCodec* decoder, AVBufferRef* shared_dev_ctx) {
        const auto* hw_dev = reinterpret_cast<const AVHWDeviceContext*>(shared_dev_ctx->data);
        const AVHWDeviceType dev_type = hw_dev->type;

        AVPixelFormat candidate_pix_fmt = AV_PIX_FMT_NONE;
        for (int i = 0;; ++i) {
            const AVCodecHWConfig* cfg = avcodec_get_hw_config(decoder, i);
            if (!cfg) break;
            if ((cfg->methods & AV_CODEC_HW_CONFIG_METHOD_HW_DEVICE_CTX) &&
                cfg->device_type == dev_type) {
                candidate_pix_fmt = cfg->pix_fmt;
                break;
            }
        }
        if (candidate_pix_fmt == AV_PIX_FMT_NONE) {
            return false;
        }

        AVBufferRef* dev_ref = av_buffer_ref(shared_dev_ctx);
        if (!dev_ref) return false;

        AVCodecContext* ctx = avcodec_alloc_context3(decoder);
        if (!ctx) {
            av_buffer_unref(&dev_ref);
            return false;
        }

        if (avcodec_parameters_to_context(ctx, v_stream_->codecpar) < 0) {
            avcodec_free_context(&ctx);
            av_buffer_unref(&dev_ref);
            return false;
        }

        hw_pix_fmt_ = candidate_pix_fmt;
        ctx->opaque = &hw_pix_fmt_;
        ctx->get_format = &Mp4BrollReader::select_hw_format_cb;
        ctx->hw_device_ctx = av_buffer_ref(dev_ref);
        ctx->thread_count = 1;

        if (avcodec_open2(ctx, decoder, nullptr) < 0) {
            avcodec_free_context(&ctx);
            av_buffer_unref(&dev_ref);
            hw_pix_fmt_ = AV_PIX_FMT_NONE;
            return false;
        }

        dec_ctx_ = ctx;
        hw_device_ctx_ = dev_ref;
        return true;
    }

    void open_sw_decoder(const AVCodec* decoder) {
        dec_ctx_ = avcodec_alloc_context3(decoder);
        if (!dec_ctx_) {
            cleanup();
            throw std::runtime_error("avcodec_alloc_context3 failed");
        }
        check_ff(avcodec_parameters_to_context(dec_ctx_, v_stream_->codecpar),
                 "avcodec_parameters_to_context");
        dec_ctx_->thread_count = 0;
        check_ff(avcodec_open2(dec_ctx_, decoder, nullptr), "avcodec_open2(sw)");
        hw_pix_fmt_ = AV_PIX_FMT_NONE;
    }

    bool detect_still_image(const AVCodec* decoder) const {
        if ((v_stream_->disposition & AV_DISPOSITION_ATTACHED_PIC) != 0) return true;
        if (v_stream_->nb_frames == 1) return true;

        if (fmt_ctx_->iformat && fmt_ctx_->iformat->name) {
            const std::string fmt_name = fmt_ctx_->iformat->name;
            if (fmt_name.find("image2") != std::string::npos ||
                fmt_name.find("_pipe") != std::string::npos ||
                fmt_name == "mjpeg" ||
                fmt_name == "jpeg_pipe") {
                return true;
            }
        }

        const AVCodecID cid = decoder->id;
        const bool is_image_codec =
            (cid == AV_CODEC_ID_PNG || cid == AV_CODEC_ID_MJPEG ||
             cid == AV_CODEC_ID_WEBP || cid == AV_CODEC_ID_BMP ||
             cid == AV_CODEC_ID_TIFF);
        return is_image_codec && (v_stream_->duration <= 1 || fmt_ctx_->duration <= 0);
    }

    bool decode_single_packet_frame() {
        while (av_read_frame(fmt_ctx_, pkt_) >= 0) {
            if (pkt_->stream_index != video_stream_idx_) {
                av_packet_unref(pkt_);
                continue;
            }
            check_ff(avcodec_send_packet(dec_ctx_, pkt_), "avcodec_send_packet(image)");
            av_packet_unref(pkt_);

            check_ff(avcodec_send_packet(dec_ctx_, nullptr), "avcodec_send_packet(image_flush)");
            int ret = avcodec_receive_frame(dec_ctx_, src_frame_);
            if (ret == 0) return true;
            check_ff(ret, "avcodec_receive_frame(image)");
        }
        return false;
    }

    bool decode_next_video_frame(bool loop) {
        while (true) {
            AVFrame* tmp = av_frame_alloc();
            int ret = avcodec_receive_frame(dec_ctx_, tmp);
            if (ret == 0) {
                const int64_t raw_pts = (tmp->best_effort_timestamp != AV_NOPTS_VALUE)
                    ? tmp->best_effort_timestamp
                    : tmp->pts;

                if (tmp->format == hw_pix_fmt_ && hw_pix_fmt_ != AV_PIX_FMT_NONE) {
                    av_frame_unref(sw_transfer_frame_);
                    check_ff(av_hwframe_transfer_data(sw_transfer_frame_, tmp, 0),
                             "av_hwframe_transfer_data(decode)");
                    av_frame_unref(src_frame_);
                    av_frame_move_ref(src_frame_, sw_transfer_frame_);
                } else {
                    av_frame_unref(src_frame_);
                    av_frame_move_ref(src_frame_, tmp);
                }
                av_frame_free(&tmp);

                if (raw_pts != AV_NOPTS_VALUE) {
                    current_pts_sec_ = raw_pts * av_q2d(v_stream_->time_base);
                    clip_duration_sec_ = std::max(clip_duration_sec_, current_pts_sec_);
                }
                has_decoded_frame_ = true;
                return true;
            }
            av_frame_free(&tmp);

            if (ret != AVERROR(EAGAIN) && ret != AVERROR_EOF) {
                check_ff(ret, "avcodec_receive_frame");
            }

            if (ret == AVERROR_EOF) {
                if (!loop) return false;
                rewind();
                continue;
            }

            if (!flushing_) {
                int read_ret = av_read_frame(fmt_ctx_, pkt_);
                if (read_ret == AVERROR_EOF) {
                    flushing_ = true;
                    check_ff(avcodec_send_packet(dec_ctx_, nullptr), "avcodec_send_packet(flush)");
                    continue;
                }
                check_ff(read_ret, "av_read_frame");

                if (pkt_->stream_index != video_stream_idx_) {
                    av_packet_unref(pkt_);
                    continue;
                }

                check_ff(avcodec_send_packet(dec_ctx_, pkt_), "avcodec_send_packet");
                av_packet_unref(pkt_);
            }
        }
    }

    void render_src_frame_to_rgb(double timeline_sec) {
        const int src_w = src_frame_->width;
        const int src_h = src_frame_->height;
        const auto src_fmt = static_cast<AVPixelFormat>(src_frame_->format);

        const KenBurnsSpec active_spec = has_kb_
            ? kb_spec_
            : KenBurnsSpec{KenBurnsKey{1.0f, 0.0f, 0.0f}, KenBurnsKey{1.0f, 0.0f, 0.0f}, 1.0, false};

        const FloatRect frect = compute_ken_burns_rect(
            src_w, src_h, target_w_, target_h_, active_spec, timeline_sec);

        const AVPixFmtDescriptor* desc = av_pix_fmt_desc_get(src_fmt);
        const bool is_planar = desc && (desc->flags & AV_PIX_FMT_FLAG_PLANAR);

        if (is_planar) {
            const int ix0 = std::max(0, (static_cast<int>(std::floor(frect.x)) - 2) & ~1);
            const int iy0 = std::max(0, (static_cast<int>(std::floor(frect.y)) - 2) & ~1);
            const int ix1 = std::min(src_w, (static_cast<int>(std::ceil(frect.x + frect.w)) + 3) & ~1);
            const int iy1 = std::min(src_h, (static_cast<int>(std::ceil(frect.y + frect.h)) + 3) & ~1);

            const int roi_w = std::max(2, ix1 - ix0);
            const int roi_h = std::max(2, iy1 - iy0);

            sws_ctx_ = sws_getCachedContext(
                sws_ctx_,
                roi_w, roi_h, src_fmt,
                roi_w, roi_h, AV_PIX_FMT_RGB24,
                SWS_BILINEAR, nullptr, nullptr, nullptr);

            const int shift_x = desc->log2_chroma_w;
            const int shift_y = desc->log2_chroma_h;

            const uint8_t* src_slices[4]{};
            int src_strides[4]{};
            for (int p = 0; p < 4 && src_frame_->data[p]; ++p) {
                const int sub_x = (p == 1 || p == 2) ? (ix0 >> shift_x) : ix0;
                const int sub_y = (p == 1 || p == 2) ? (iy0 >> shift_y) : iy0;
                const int bps = (desc->comp[p].depth > 8) ? 2 : 1;
                src_slices[p] = src_frame_->data[p] + sub_y * src_frame_->linesize[p] + sub_x * bps;
                src_strides[p] = src_frame_->linesize[p];
            }

            const int roi_stride = roi_w * 3;
            roi_rgb_.resize(static_cast<size_t>(roi_h) * roi_stride);
            uint8_t* roi_slices[1] = {roi_rgb_.data()};
            int roi_strides[1] = {roi_stride};

            sws_scale(sws_ctx_, src_slices, src_strides, 0, roi_h, roi_slices, roi_strides);

            resample_rgb24_subpixel_bilinear(
                roi_rgb_.data(), roi_w, roi_h, roi_stride,
                frect.x - ix0, frect.y - iy0, frect.w, frect.h,
                cached_rgb_.data(), target_w_, target_h_, rgb_stride_);
        } else {
            if (roi_rgb_.empty() || !is_still_image_) {
                sws_ctx_ = sws_getCachedContext(
                    sws_ctx_,
                    src_w, src_h, src_fmt,
                    src_w, src_h, AV_PIX_FMT_RGB24,
                    SWS_BILINEAR, nullptr, nullptr, nullptr);

                const int full_stride = src_w * 3;
                roi_rgb_.resize(static_cast<size_t>(src_h) * full_stride);
                uint8_t* dst_slices[1] = {roi_rgb_.data()};
                int dst_strides[1] = {full_stride};

                sws_scale(sws_ctx_, src_frame_->data, src_frame_->linesize,
                          0, src_h, dst_slices, dst_strides);
            }

            resample_rgb24_subpixel_bilinear(
                roi_rgb_.data(), src_w, src_h, src_w * 3,
                frect.x, frect.y, frect.w, frect.h,
                cached_rgb_.data(), target_w_, target_h_, rgb_stride_);
        }
    }

    void cleanup() {
        if (sws_ctx_) { sws_freeContext(sws_ctx_); sws_ctx_ = nullptr; }
        if (pkt_) av_packet_free(&pkt_);
        if (sw_transfer_frame_) av_frame_free(&sw_transfer_frame_);
        if (src_frame_) av_frame_free(&src_frame_);
        if (dec_ctx_) avcodec_free_context(&dec_ctx_);
        if (hw_device_ctx_) av_buffer_unref(&hw_device_ctx_);
        if (fmt_ctx_) avformat_close_input(&fmt_ctx_);
    }

    int target_w_;
    int target_h_;
    double scene_duration_sec_;
    int rgb_stride_ = 0;

    int video_stream_idx_ = -1;
    bool is_still_image_ = false;
    bool flushing_ = false;
    bool has_decoded_frame_ = false;
    double current_pts_sec_ = 0.0;
    double clip_duration_sec_ = 0.0;

    KenBurnsSpec kb_spec_{};
    bool has_kb_ = false;

    AVPixelFormat hw_pix_fmt_ = AV_PIX_FMT_NONE;
    AVBufferRef* hw_device_ctx_ = nullptr;

    AVFormatContext* fmt_ctx_ = nullptr;
    AVStream* v_stream_ = nullptr;
    AVCodecContext* dec_ctx_ = nullptr;
    AVFrame* src_frame_ = nullptr;
    AVFrame* sw_transfer_frame_ = nullptr;
    AVPacket* pkt_ = nullptr;
    SwsContext* sws_ctx_ = nullptr;

    std::vector<uint8_t> roi_rgb_;
    std::vector<uint8_t> cached_rgb_;
};
EOF

# 4.8 Mp4VideoGenerator.hpp (Shared NVENC/VAAPI GPU + libx264 Fallback Muxer)
cat <<'EOF' > "${PROJECT_DIR}/src/Mp4VideoGenerator.hpp"
#pragma once

#include <cstdint>
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <string>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/audio_fifo.h>
#include <libavutil/channel_layout.h>
#include <libavutil/hwcontext.h>
#include <libavutil/imgutils.h>
#include <libavutil/opt.h>
#include <libswresample/swresample.h>
#include <libswscale/swscale.h>
}

class Mp4VideoGenerator {
public:
    enum class VideoBackend { NVENC, VAAPI, LIBX264 };

    Mp4VideoGenerator(const std::string& output_path,
                      int width,
                      int height,
                      int fps,
                      int in_sample_rate = 48000,
                      int in_channels = 2,
                      AVSampleFormat in_sample_fmt = AV_SAMPLE_FMT_S16,
                      AVBufferRef* shared_hw_device_ctx = nullptr)
        : width_(width),
          height_(height),
          fps_(fps),
          in_sample_rate_(in_sample_rate),
          in_channels_(in_channels),
          in_sample_fmt_(in_sample_fmt) {
        check_ff(avformat_alloc_output_context2(&fmt_ctx_, nullptr, nullptr, output_path.c_str()),
                 "avformat_alloc_output_context2");

        init_video_stream(shared_hw_device_ctx);
        init_audio_stream();

        if (!(fmt_ctx_->oformat->flags & AVFMT_NOFILE)) {
            check_ff(avio_open(&fmt_ctx_->pb, output_path.c_str(), AVIO_FLAG_WRITE), "avio_open");
        }

        AVDictionary* mux_opts = nullptr;
        av_dict_set(&mux_opts, "movflags", "faststart", 0);
        check_ff(avformat_write_header(fmt_ctx_, &mux_opts), "avformat_write_header");
        av_dict_free(&mux_opts);
    }

    ~Mp4VideoGenerator() {
        cleanup();
    }

    Mp4VideoGenerator(const Mp4VideoGenerator&) = delete;
    Mp4VideoGenerator& operator=(const Mp4VideoGenerator&) = delete;

    void write_rgb_frame(const uint8_t* rgb_data, int src_stride) {
        const uint8_t* src_slices[1] = {rgb_data};
        int src_strides[1] = {src_stride};

        check_ff(av_frame_make_writable(sw_frame_), "av_frame_make_writable(sw_frame)");
        sws_scale(sws_ctx_, src_slices, src_strides, 0, height_,
                  sw_frame_->data, sw_frame_->linesize);

        if (video_backend_ == VideoBackend::LIBX264) {
            sw_frame_->pts = next_video_pts_++;
            encode_video_frame(sw_frame_);
        } else {
            check_ff(av_frame_make_writable(hw_frame_), "av_frame_make_writable(hw_frame)");
            check_ff(av_hwframe_transfer_data(hw_frame_, sw_frame_, 0),
                     "av_hwframe_transfer_data(encode)");
            hw_frame_->pts = next_video_pts_++;
            encode_video_frame(hw_frame_);
        }
    }

    void write_pcm_s16(const int16_t* samples, int num_samples_per_channel) {
        if (!samples || num_samples_per_channel <= 0) return;

        const int out_samples = swr_get_out_samples(swr_ctx_, num_samples_per_channel);
        AVFrame* resampled = av_frame_alloc();
        resampled->format = a_codec_ctx_->sample_fmt;
        av_channel_layout_copy(&resampled->ch_layout, &a_codec_ctx_->ch_layout);
        resampled->sample_rate = a_codec_ctx_->sample_rate;
        resampled->nb_samples = out_samples;
        check_ff(av_frame_get_buffer(resampled, 0), "av_frame_get_buffer(resampled)");

        const uint8_t* in_planes[1] = {reinterpret_cast<const uint8_t*>(samples)};
        const int converted = swr_convert(
            swr_ctx_, resampled->data, out_samples, in_planes, num_samples_per_channel);
        check_ff(converted, "swr_convert(encode)");

        if (converted > 0) {
            av_audio_fifo_write(audio_fifo_, reinterpret_cast<void**>(resampled->data), converted);
        }
        av_frame_free(&resampled);

        drain_audio_fifo(false);
    }

    void finish() {
        if (finished_) return;
        finished_ = true;

        drain_audio_fifo(true);
        encode_audio_frame(nullptr);
        encode_video_frame(nullptr);

        check_ff(av_write_trailer(fmt_ctx_), "av_write_trailer");
    }

private:
    static void check_ff(int err, const std::string& ctx) {
        if (err < 0) {
            char buf[AV_ERROR_MAX_STRING_SIZE]{};
            av_strerror(err, buf, sizeof(buf));
            throw std::runtime_error(ctx + ": " + buf);
        }
    }

    void init_video_stream(AVBufferRef* shared_hw_device_ctx) {
        v_stream_ = avformat_new_stream(fmt_ctx_, nullptr);
        if (!v_stream_) throw std::runtime_error("Failed to create video AVStream");
        v_stream_->id = static_cast<int>(fmt_ctx_->nb_streams - 1);
        v_stream_->time_base = AVRational{1, fps_};

        bool hw_opened = false;
        if (shared_hw_device_ctx != nullptr) {
            const auto* hw_dev = reinterpret_cast<const AVHWDeviceContext*>(shared_hw_device_ctx->data);
            if (hw_dev->type == AV_HWDEVICE_TYPE_CUDA) {
                hw_opened = try_open_hw_encoder(shared_hw_device_ctx, "h264_nvenc", AV_PIX_FMT_CUDA, VideoBackend::NVENC);
            } else if (hw_dev->type == AV_HWDEVICE_TYPE_VAAPI) {
                hw_opened = try_open_hw_encoder(shared_hw_device_ctx, "h264_vaapi", AV_PIX_FMT_VAAPI, VideoBackend::VAAPI);
            }
        }

        if (!hw_opened) {
            if (!try_open_libx264()) {
                throw std::runtime_error("Failed to initialize any H.264 encoder");
            }
            video_backend_ = VideoBackend::LIBX264;
        }

        check_ff(avcodec_parameters_from_context(v_stream_->codecpar, v_codec_ctx_),
                 "avcodec_parameters_from_context(video)");

        const AVPixelFormat sw_fmt = (video_backend_ == VideoBackend::LIBX264)
                                         ? AV_PIX_FMT_YUV420P
                                         : AV_PIX_FMT_NV12;

        sw_frame_ = av_frame_alloc();
        sw_frame_->format = sw_fmt;
        sw_frame_->width = width_;
        sw_frame_->height = height_;
        check_ff(av_frame_get_buffer(sw_frame_, 32), "av_frame_get_buffer(sw_frame)");

        if (video_backend_ != VideoBackend::LIBX264) {
            hw_frame_ = av_frame_alloc();
            check_ff(av_hwframe_get_buffer(hw_frames_ctx_, hw_frame_, 0),
                     "av_hwframe_get_buffer(hw_frame)");
        }

        v_pkt_ = av_packet_alloc();

        sws_ctx_ = sws_getContext(
            width_, height_, AV_PIX_FMT_RGB24,
            width_, height_, sw_fmt,
            SWS_BILINEAR, nullptr, nullptr, nullptr);
        if (!sws_ctx_) throw std::runtime_error("Failed to allocate SwsContext");
    }

    bool try_open_hw_encoder(AVBufferRef* shared_dev_ctx,
                             const char* encoder_name,
                             AVPixelFormat hw_pix_fmt,
                             VideoBackend backend) {
        const AVCodec* codec = avcodec_find_encoder_by_name(encoder_name);
        if (!codec) return false;

        AVBufferRef* dev_ref = av_buffer_ref(shared_dev_ctx);
        if (!dev_ref) return false;

        AVBufferRef* frames_ref = av_hwframe_ctx_alloc(dev_ref);
        if (!frames_ref) {
            av_buffer_unref(&dev_ref);
            return false;
        }

        auto* frames_ctx = reinterpret_cast<AVHWFramesContext*>(frames_ref->data);
        frames_ctx->format = hw_pix_fmt;
        frames_ctx->sw_format = AV_PIX_FMT_NV12;
        frames_ctx->width = width_;
        frames_ctx->height = height_;
        frames_ctx->initial_pool_size = 8;

        if (av_hwframe_ctx_init(frames_ref) < 0) {
            av_buffer_unref(&frames_ref);
            av_buffer_unref(&dev_ref);
            return false;
        }

        AVCodecContext* ctx = avcodec_alloc_context3(codec);
        ctx->codec_id = codec->id;
        ctx->width = width_;
        ctx->height = height_;
        ctx->time_base = AVRational{1, fps_};
        ctx->framerate = AVRational{fps_, 1};
        ctx->gop_size = fps_ * 2;
        ctx->max_b_frames = (backend == VideoBackend::NVENC) ? 2 : 0;
        ctx->pix_fmt = hw_pix_fmt;
        ctx->hw_frames_ctx = av_buffer_ref(frames_ref);

        if (fmt_ctx_->oformat->flags & AVFMT_GLOBALHEADER) {
            ctx->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
        }

        if (backend == VideoBackend::NVENC) {
            av_opt_set(ctx->priv_data, "preset", "p4", 0);
            av_opt_set(ctx->priv_data, "rc", "vbr", 0);
            av_opt_set(ctx->priv_data, "cq", "21", 0);
            av_opt_set(ctx->priv_data, "b:v", "0", 0);
        } else {
            av_opt_set_int(ctx->priv_data, "qp", 21, 0);
        }

        if (avcodec_open2(ctx, codec, nullptr) < 0) {
            avcodec_free_context(&ctx);
            av_buffer_unref(&frames_ref);
            av_buffer_unref(&dev_ref);
            return false;
        }

        v_codec_ctx_ = ctx;
        hw_device_ctx_ = dev_ref;
        hw_frames_ctx_ = frames_ref;
        video_backend_ = backend;
        std::cout << "[Mp4VideoGenerator] Attached to shared GPU encoder: " << encoder_name << "\n";
        return true;
    }

    bool try_open_libx264() {
        const AVCodec* codec = avcodec_find_encoder_by_name("libx264");
        if (!codec) codec = avcodec_find_encoder(AV_CODEC_ID_H264);
        if (!codec) return false;

        AVCodecContext* ctx = avcodec_alloc_context3(codec);
        ctx->codec_id = codec->id;
        ctx->width = width_;
        ctx->height = height_;
        ctx->time_base = AVRational{1, fps_};
        ctx->framerate = AVRational{fps_, 1};
        ctx->gop_size = fps_ * 2;
        ctx->max_b_frames = 2;
        ctx->pix_fmt = AV_PIX_FMT_YUV420P;

        if (fmt_ctx_->oformat->flags & AVFMT_GLOBALHEADER) {
            ctx->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
        }

        av_opt_set(ctx->priv_data, "preset", "veryfast", 0);
        av_opt_set(ctx->priv_data, "crf", "20", 0);
        av_opt_set(ctx->priv_data, "profile", "high", 0);

        if (avcodec_open2(ctx, codec, nullptr) < 0) {
            avcodec_free_context(&ctx);
            return false;
        }
        v_codec_ctx_ = ctx;
        std::cout << "[Mp4VideoGenerator] Using CPU H.264 encoder: libx264\n";
        return true;
    }

    void init_audio_stream() {
        const AVCodec* aac = avcodec_find_encoder(AV_CODEC_ID_AAC);
        if (!aac) throw std::runtime_error("AAC encoder not found in FFmpeg");

        a_stream_ = avformat_new_stream(fmt_ctx_, nullptr);
        if (!a_stream_) throw std::runtime_error("Failed to create audio AVStream");
        a_stream_->id = static_cast<int>(fmt_ctx_->nb_streams - 1);

        a_codec_ctx_ = avcodec_alloc_context3(aac);
        a_codec_ctx_->sample_rate = in_sample_rate_;
        av_channel_layout_default(&a_codec_ctx_->ch_layout, in_channels_);
        a_codec_ctx_->sample_fmt = AV_SAMPLE_FMT_FLTP;
        a_codec_ctx_->bit_rate = 192000;
        a_codec_ctx_->time_base = AVRational{1, a_codec_ctx_->sample_rate};

        if (fmt_ctx_->oformat->flags & AVFMT_GLOBALHEADER) {
            a_codec_ctx_->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
        }

        check_ff(avcodec_open2(a_codec_ctx_, aac, nullptr), "avcodec_open2(aac)");
        check_ff(avcodec_parameters_from_context(a_stream_->codecpar, a_codec_ctx_),
                 "avcodec_parameters_from_context(audio)");

        a_stream_->time_base = a_codec_ctx_->time_base;

        AVChannelLayout in_layout{};
        av_channel_layout_default(&in_layout, in_channels_);
        check_ff(swr_alloc_set_opts2(
            &swr_ctx_,
            &a_codec_ctx_->ch_layout,
            a_codec_ctx_->sample_fmt,
            a_codec_ctx_->sample_rate,
            &in_layout,
            in_sample_fmt_,
            in_sample_rate_,
            0,
            nullptr), "swr_alloc_set_opts2(encode)");
        av_channel_layout_uninit(&in_layout);
        check_ff(swr_init(swr_ctx_), "swr_init(encode)");

        audio_fifo_ = av_audio_fifo_alloc(
            a_codec_ctx_->sample_fmt, a_codec_ctx_->ch_layout.nb_channels, 4096);
        a_pkt_ = av_packet_alloc();
    }

    void encode_video_frame(AVFrame* frame) {
        check_ff(avcodec_send_frame(v_codec_ctx_, frame), "avcodec_send_frame(video)");
        while (true) {
            int ret = avcodec_receive_packet(v_codec_ctx_, v_pkt_);
            if (ret == AVERROR(EAGAIN) || ret == AVERROR_EOF) break;
            check_ff(ret, "avcodec_receive_packet(video)");

            av_packet_rescale_ts(v_pkt_, v_codec_ctx_->time_base, v_stream_->time_base);
            v_pkt_->stream_index = v_stream_->index;
            check_ff(av_interleaved_write_frame(fmt_ctx_, v_pkt_), "av_interleaved_write_frame(video)");
            av_packet_unref(v_pkt_);
        }
    }

    void drain_audio_fifo(bool flush_partial) {
        const int frame_size = a_codec_ctx_->frame_size > 0 ? a_codec_ctx_->frame_size : 1024;
        while (av_audio_fifo_size(audio_fifo_) >= frame_size ||
               (flush_partial && av_audio_fifo_size(audio_fifo_) > 0)) {
            const int to_read = std::min(av_audio_fifo_size(audio_fifo_), frame_size);

            AVFrame* aframe = av_frame_alloc();
            aframe->nb_samples = to_read;
            aframe->format = a_codec_ctx_->sample_fmt;
            av_channel_layout_copy(&aframe->ch_layout, &a_codec_ctx_->ch_layout);
            aframe->sample_rate = a_codec_ctx_->sample_rate;
            check_ff(av_frame_get_buffer(aframe, 0), "av_frame_get_buffer(aframe)");

            av_audio_fifo_read(audio_fifo_, reinterpret_cast<void**>(aframe->data), to_read);
            aframe->pts = next_audio_pts_;
            next_audio_pts_ += to_read;

            encode_audio_frame(aframe);
            av_frame_free(&aframe);
        }
    }

    void encode_audio_frame(AVFrame* frame) {
        check_ff(avcodec_send_frame(a_codec_ctx_, frame), "avcodec_send_frame(audio)");
        while (true) {
            int ret = avcodec_receive_packet(a_codec_ctx_, a_pkt_);
            if (ret == AVERROR(EAGAIN) || ret == AVERROR_EOF) break;
            check_ff(ret, "avcodec_receive_packet(audio)");

            av_packet_rescale_ts(a_pkt_, a_codec_ctx_->time_base, a_stream_->time_base);
            a_pkt_->stream_index = a_stream_->index;
            check_ff(av_interleaved_write_frame(fmt_ctx_, a_pkt_), "av_interleaved_write_frame(audio)");
            av_packet_unref(a_pkt_);
        }
    }

    void cleanup() {
        if (!finished_ && fmt_ctx_) {
            try { finish(); } catch (...) {}
        }
        if (sws_ctx_) sws_freeContext(sws_ctx_);
        if (v_pkt_) av_packet_free(&v_pkt_);
        if (a_pkt_) av_packet_free(&a_pkt_);
        if (sw_frame_) av_frame_free(&sw_frame_);
        if (hw_frame_) av_frame_free(&hw_frame_);
        if (audio_fifo_) av_audio_fifo_free(audio_fifo_);
        if (swr_ctx_) swr_free(&swr_ctx_);
        if (v_codec_ctx_) avcodec_free_context(&v_codec_ctx_);
        if (a_codec_ctx_) avcodec_free_context(&a_codec_ctx_);
        if (hw_frames_ctx_) av_buffer_unref(&hw_frames_ctx_);
        if (hw_device_ctx_) av_buffer_unref(&hw_device_ctx_);
        if (fmt_ctx_) {
            if (!(fmt_ctx_->oformat->flags & AVFMT_NOFILE) && fmt_ctx_->pb) {
                avio_closep(&fmt_ctx_->pb);
            }
            avformat_free_context(fmt_ctx_);
        }
    }

    int width_;
    int height_;
    int fps_;
    int in_sample_rate_;
    int in_channels_;
    AVSampleFormat in_sample_fmt_;

    VideoBackend video_backend_ = VideoBackend::LIBX264;
    bool finished_ = false;
    int64_t next_video_pts_ = 0;
    int64_t next_audio_pts_ = 0;

    AVFormatContext* fmt_ctx_ = nullptr;
    AVStream* v_stream_ = nullptr;
    AVStream* a_stream_ = nullptr;
    AVCodecContext* v_codec_ctx_ = nullptr;
    AVCodecContext* a_codec_ctx_ = nullptr;
    AVBufferRef* hw_device_ctx_ = nullptr;
    AVBufferRef* hw_frames_ctx_ = nullptr;
    AVFrame* sw_frame_ = nullptr;
    AVFrame* hw_frame_ = nullptr;
    AVPacket* v_pkt_ = nullptr;
    AVPacket* a_pkt_ = nullptr;
    SwsContext* sws_ctx_ = nullptr;
    SwrContext* swr_ctx_ = nullptr;
    AVAudioFifo* audio_fifo_ = nullptr;
};
EOF

# ==============================================================================
# 5. C++ CLI Runner (src/main.cpp)
# ==============================================================================
cat <<'EOF' > "${PROJECT_DIR}/src/main.cpp"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "AudioFileReader.hpp"
#include "BackgroundMusicDucker.hpp"
#include "CrossDissolve.hpp"
#include "GpuDeviceContext.hpp"
#include "KenBurns.hpp"
#include "Mp4BrollReader.hpp"
#include "Mp4VideoGenerator.hpp"
#include "SubtitleOverlayRenderer.hpp"

namespace fs = std::filesystem;
using json = nlohmann::json;

struct CliOptions {
    fs::path storyboard_path = "storyboard_th.json";
    fs::path assets_dir = "assets";
    fs::path out_dir = "dist";
    fs::path font_path = "/usr/share/fonts/truetype/noto/NotoSansThai-Bold.ttf";
    std::optional<fs::path> bg_music_path;
    int fps = 30;
    double dissolve_sec = 0.40;
    double tail_pad_sec = 0.25;
    bool enable_hw = true;
    bool render_yt = true;
    bool render_tt = true;
    bool render_yt_shorts = true;
};

struct RenderStats {
    std::string track_name;
    fs::path output_file;
    int width = 0;
    int height = 0;
    int fps = 0;
    size_t scene_count = 0;
    size_t still_image_scenes = 0;
    size_t fallback_slate_scenes = 0;
    int64_t total_frames = 0;
    double media_duration_sec = 0.0;
    double wall_time_sec = 0.0;
    double render_fps = 0.0;
    double realtime_factor = 0.0;
    uintmax_t output_bytes = 0;
};

struct PreparedScene {
    int id = 0;
    std::string visual_stem;
    std::string audio_stem;
    std::optional<fs::path> visual_path;
    fs::path audio_path;
    std::string caption_utf8;
    std::vector<int16_t> pcm_s16;
    double speech_dur_sec = 0.0;
    double total_dur_sec = 0.0;
    KenBurnsSpec kb_spec;
};

static void print_usage(const char* prog) {
    std::cout << "Usage: " << prog << " [options]\n"
              << "  --storyboard <path>   Input Thai storyboard JSON (default: storyboard_th.json)\n"
              << "  --assets-dir <dir>    Directory with scene_XX / beat_XX media & TTS files\n"
              << "  --out-dir <dir>       Output directory for MP4 masters (default: dist)\n"
              << "  --font <path>         Thai/Latin TTF/OTF font path\n"
              << "  --bg-music <path>     Optional looping background music WAV/MP3\n"
              << "  --fps <int>           Target output FPS (default: 30)\n"
              << "  --dissolve <sec>      Cross-dissolve overlap seconds (default: 0.40)\n"
              << "  --no-hw               Disable CUDA/VAAPI GPU decode & encode\n"
              << "  --yt-only             Render only 16:9 YouTube Long-Form master\n"
              << "  --tt-only             Render only 9:16 TikTok Shop master\n"
              << "  --shorts-only         Render only 9:16 YouTube Shorts master\n"
              << "  --no-shorts           Skip 9:16 YouTube Shorts repurpose render\n";
}

static CliOptions parse_args(int argc, char** argv) {
    CliOptions opts;
    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        auto next_val = [&](const std::string& flag) -> std::string {
            if (i + 1 >= argc) throw std::runtime_error("Missing value for " + flag);
            return argv[++i];
        };

        if (arg == "--storyboard") opts.storyboard_path = next_val(arg);
        else if (arg == "--assets-dir") opts.assets_dir = next_val(arg);
        else if (arg == "--out-dir") opts.out_dir = next_val(arg);
        else if (arg == "--font") opts.font_path = next_val(arg);
        else if (arg == "--bg-music") opts.bg_music_path = next_val(arg);
        else if (arg == "--fps") opts.fps = std::stoi(next_val(arg));
        else if (arg == "--dissolve") opts.dissolve_sec = std::stod(next_val(arg));
        else if (arg == "--no-hw") opts.enable_hw = false;
        else if (arg == "--yt-only") {
            opts.render_yt = true;
            opts.render_tt = false;
            opts.render_yt_shorts = false;
        } else if (arg == "--tt-only") {
            opts.render_yt = false;
            opts.render_tt = true;
            opts.render_yt_shorts = false;
        } else if (arg == "--shorts-only") {
            opts.render_yt = false;
            opts.render_tt = false;
            opts.render_yt_shorts = true;
        } else if (arg == "--no-shorts") {
            opts.render_yt_shorts = false;
        } else if (arg == "-h" || arg == "--help") {
            print_usage(argv[0]);
            std::exit(0);
        } else {
            throw std::runtime_error("Unknown argument: " + arg);
        }
    }
    return opts;
}

static std::optional<fs::path> find_visual_asset(const fs::path& dir, const std::string& stem) {
    const std::vector<std::string> exts = {".mp4", ".mov", ".mkv", ".png", ".jpg", ".jpeg", ".webp"};
    for (const auto& ext : exts) {
        fs::path p = dir / (stem + ext);
        if (fs::exists(p) && fs::is_regular_file(p)) return p;
    }
    return std::nullopt;
}

static fs::path find_audio_asset_with_fallback(const fs::path& dir,
                                               const std::string& primary_stem,
                                               const std::string& fallback_stem) {
    const std::vector<std::string> suffixes = {"_tts.mp3", "_tts.wav", ".mp3", ".wav", ".aac", ".m4a"};

    for (const auto& suf : suffixes) {
        fs::path p = dir / (primary_stem + suf);
        if (fs::exists(p) && fs::is_regular_file(p)) return p;
    }

    if (!fallback_stem.empty() && fallback_stem != primary_stem) {
        for (const auto& suf : suffixes) {
            fs::path p = dir / (fallback_stem + suf);
            if (fs::exists(p) && fs::is_regular_file(p)) {
                std::cerr << "[WARN] Dedicated audio '" << primary_stem
                          << "_tts.*' not found; falling back to '" << p.filename().string() << "'\n";
                return p;
            }
        }
    }

    throw std::runtime_error("Missing TTS audio file for '" + primary_stem + "' in " + dir.string());
}

static KenBurnsSpec alternating_ken_burns(size_t index, double duration_sec) {
    switch (index % 3) {
        case 0:
            return KenBurnsSpec{{1.00f, -0.22f, 0.0f}, {1.15f,  0.22f, 0.0f}, duration_sec, true};
        case 1:
            return KenBurnsSpec{{1.15f,  0.20f, -0.10f}, {1.00f, -0.15f, 0.10f}, duration_sec, true};
        default:
            return KenBurnsSpec{{1.02f,  0.00f, -0.18f}, {1.16f,  0.00f, 0.18f}, duration_sec, true};
    }
}

static void fill_procedural_slate(std::vector<uint8_t>& rgb, int width, int height, double t) {
    const int stride = width * 3;
    for (int y = 0; y < height; ++y) {
        uint8_t* row = rgb.data() + static_cast<size_t>(y) * stride;
        const uint8_t base_g = static_cast<uint8_t>(22 + (y * 28) / height);
        for (int x = 0; x < width; ++x) {
            const float wave = std::sin(x * 0.008f + static_cast<float>(t) * 2.5f) * 0.5f + 0.5f;
            row[x * 3 + 0] = static_cast<uint8_t>(18 + (x * 24) / width);
            row[x * 3 + 1] = base_g;
            row[x * 3 + 2] = static_cast<uint8_t>(38 + wave * 35.0f);
        }
    }
}

static json build_youtube_shorts_beats(const json& sb) {
    json beats = sb.at("tiktok_shop_short").at("beats");
    if (!beats.is_array() || beats.empty()) {
        throw std::runtime_error("tiktok_shop_short.beats is empty; cannot build YouTube Shorts track");
    }

    const auto& repurpose = sb.at("youtube_shorts_repurpose");
    json& last_beat = beats.back();

    const int last_id = last_beat.at("beat_id").get<int>();
    char override_stem[48];
    std::snprintf(override_stem, sizeof(override_stem), "beat_%02d_yt_shorts", last_id);

    last_beat["audio_stem_override"] = std::string(override_stem);
    last_beat["voiceover_text"] = repurpose.at("final_cta_voiceover").get<std::string>();
    last_beat["on_screen_text"] = repurpose.at("final_cta_on_screen").get<std::string>();

    return beats;
}

static RenderStats render_track(const std::string& track_name,
                                const json& items_json,
                                const std::string& stem_prefix,
                                const std::string& id_key,
                                const std::string& text_key,
                                const std::string& disclosure_banner,
                                int bottom_caption_margin_px,
                                const fs::path& output_mp4,
                                int width,
                                int height,
                                const CliOptions& opts,
                                AVBufferRef* shared_hw_device_ctx) {
    const auto t_start = std::chrono::steady_clock::now();

    if (!items_json.is_array() || items_json.empty()) {
        throw std::runtime_error("Track '" + track_name + "' has no scenes/beats in storyboard JSON");
    }

    int master_rate = 0;
    int master_ch = 0;
    std::vector<PreparedScene> scenes;
    scenes.reserve(items_json.size());

    for (size_t i = 0; i < items_json.size(); ++i) {
        const auto& item = items_json[i];
        PreparedScene ps;
        ps.id = item.at(id_key).get<int>();

        char stem_buf[32];
        std::snprintf(stem_buf, sizeof(stem_buf), "%s_%02d", stem_prefix.c_str(), ps.id);
        ps.visual_stem = stem_buf;
        ps.audio_stem = item.value("audio_stem_override", ps.visual_stem);

        ps.visual_path = find_visual_asset(opts.assets_dir, ps.visual_stem);
        ps.audio_path = find_audio_asset_with_fallback(opts.assets_dir, ps.audio_stem, ps.visual_stem);
        ps.caption_utf8 = item.value(text_key, item.value("voiceover_text", ""));

        AudioFileReader a_reader(ps.audio_path.string());
        if (i == 0) {
            master_rate = a_reader.sample_rate();
            master_ch = a_reader.channels();
        } else if (a_reader.sample_rate() != master_rate || a_reader.channels() != master_ch) {
            throw std::runtime_error(
                "Sample rate/channel mismatch in " + ps.audio_path.string() +
                " (expected " + std::to_string(master_rate) + "Hz / " + std::to_string(master_ch) + "ch)");
        }

        ps.pcm_s16 = a_reader.read_all_pcm_s16(&ps.speech_dur_sec);
        const size_t pad_samples = static_cast<size_t>(std::llround(opts.tail_pad_sec * master_rate));
        ps.pcm_s16.resize(ps.pcm_s16.size() + pad_samples * static_cast<size_t>(master_ch), 0);

        const size_t total_samples = ps.pcm_s16.size() / static_cast<size_t>(master_ch);
        ps.total_dur_sec = static_cast<double>(total_samples) / static_cast<double>(master_rate);
        ps.kb_spec = alternating_ken_burns(i, ps.total_dur_sec);

        scenes.push_back(std::move(ps));
    }

    fs::create_directories(output_mp4.parent_path());
    Mp4VideoGenerator gen(
        output_mp4.string(), width, height, opts.fps,
        master_rate, master_ch, AV_SAMPLE_FMT_S16, shared_hw_device_ctx);

    const unsigned int font_px = (width < height) ? 58 : 48;
    SubtitleOverlayRenderer sub_renderer(opts.font_path.string(), font_px);

    std::unique_ptr<BackgroundMusicDucker> ducker;
    if (opts.bg_music_path && fs::exists(*opts.bg_music_path)) {
        DuckingConfig dcfg;
        dcfg.idle_gain_db = -15.0f;
        dcfg.ducked_gain_db = -28.0f;
        dcfg.threshold_dbfs = -35.0f;
        dcfg.attack_ms = 12.0f;
        dcfg.release_ms = 340.0f;
        ducker = std::make_unique<BackgroundMusicDucker>(
            opts.bg_music_path->string(), master_rate, master_ch, dcfg);
    }

    const int stride = width * 3;
    const size_t frame_bytes = static_cast<size_t>(height) * stride;
    std::vector<uint8_t> work_rgb(frame_bytes);
    std::vector<uint8_t> fallback_a(frame_bytes);
    std::vector<uint8_t> fallback_b(frame_bytes);

    RenderStats stats;
    stats.track_name = track_name;
    stats.output_file = output_mp4;
    stats.width = width;
    stats.height = height;
    stats.fps = opts.fps;
    stats.scene_count = scenes.size();

    auto open_scene_reader = [&](const PreparedScene& sc, bool count_stats) -> std::unique_ptr<Mp4BrollReader> {
        if (!sc.visual_path) {
            if (count_stats) stats.fallback_slate_scenes++;
            return nullptr;
        }
        auto reader = std::make_unique<Mp4BrollReader>(
            sc.visual_path->string(), width, height, sc.total_dur_sec, shared_hw_device_ctx);
        reader->set_ken_burns(sc.kb_spec);
        if (count_stats && reader->is_still_image()) {
            stats.still_image_scenes++;
        }
        return reader;
    };

    double global_time_sec = 0.0;

    for (size_t s = 0; s < scenes.size(); ++s) {
        auto curr_reader = open_scene_reader(scenes[s], true);
        const bool has_next = (s + 1 < scenes.size());
        std::unique_ptr<Mp4BrollReader> next_reader;
        if (has_next) {
            next_reader = open_scene_reader(scenes[s + 1], false);
        }

        const size_t total_scene_samples = scenes[s].pcm_s16.size() / static_cast<size_t>(master_ch);
        const int total_scene_frames = std::max(1, static_cast<int>(std::llround(scenes[s].total_dur_sec * opts.fps)));

        const int dissolve_frames = has_next
            ? std::min(total_scene_frames / 2, static_cast<int>(std::llround(opts.dissolve_sec * opts.fps)))
            : 0;
        const int dissolve_start_frame = total_scene_frames - dissolve_frames;

        const double prev_overlap_sec = (s > 0) ? opts.dissolve_sec : 0.0;
        size_t sample_cursor = 0;

        for (int f = 0; f < total_scene_frames; ++f) {
            const double scene_t = static_cast<double>(f) / static_cast<double>(opts.fps);
            const double visual_t = prev_overlap_sec + scene_t;

            const uint8_t* ptr_a = nullptr;
            if (curr_reader) {
                ptr_a = curr_reader->frame_at_time(visual_t);
            } else {
                fill_procedural_slate(fallback_a, width, height, global_time_sec);
                ptr_a = fallback_a.data();
            }

            if (has_next && f >= dissolve_start_frame && dissolve_frames > 0) {
                const int trans_idx = f - dissolve_start_frame;
                const double next_t = static_cast<double>(trans_idx) / static_cast<double>(opts.fps);

                const uint8_t* ptr_b = nullptr;
                if (next_reader) {
                    ptr_b = next_reader->frame_at_time(next_t);
                } else {
                    fill_procedural_slate(fallback_b, width, height, global_time_sec);
                    ptr_b = fallback_b.data();
                }

                const float linear_alpha = static_cast<float>(trans_idx + 1) / static_cast<float>(dissolve_frames);
                blend_rgb24_cross_dissolve(
                    ptr_a, ptr_b, work_rgb.data(), frame_bytes, smoothstep_alpha(linear_alpha));
            } else {
                std::memcpy(work_rgb.data(), ptr_a, frame_bytes);
            }

            if (global_time_sec < 5.0 && !disclosure_banner.empty()) {
                sub_renderer.draw_centered_caption(
                    work_rgb.data(), width, height, stride,
                    disclosure_banner,
                    height - ((width < height) ? 170 : 95),
                    {255, 230, 100},
                    {0, 0, 0},
                    0.72f,
                    (width < height) ? 70 : 120);
            }

            if (!scenes[s].caption_utf8.empty() && scene_t <= scenes[s].speech_dur_sec) {
                sub_renderer.draw_centered_caption(
                    work_rgb.data(), width, height, stride,
                    scenes[s].caption_utf8,
                    bottom_caption_margin_px,
                    {255, 255, 255},
                    {0, 0, 0},
                    0.65f,
                    (width < height) ? 90 : 160);
            }

            gen.write_rgb_frame(work_rgb.data(), stride);

            size_t target_cursor = static_cast<size_t>(
                std::llround((static_cast<double>(f + 1) / opts.fps) * master_rate));
            if (f == total_scene_frames - 1 || target_cursor > total_scene_samples) {
                target_cursor = total_scene_samples;
            }

            if (target_cursor > sample_cursor) {
                const int count = static_cast<int>(target_cursor - sample_cursor);
                const size_t start_scalar = sample_cursor * static_cast<size_t>(master_ch);
                const size_t num_scalars = static_cast<size_t>(count) * static_cast<size_t>(master_ch);

                if (ducker) {
                    std::vector<int16_t> mixed_pcm(
                        scenes[s].pcm_s16.begin() + static_cast<std::ptrdiff_t>(start_scalar),
                        scenes[s].pcm_s16.begin() + static_cast<std::ptrdiff_t>(start_scalar + num_scalars));
                    ducker->mix_in_place(mixed_pcm);
                    gen.write_pcm_s16(mixed_pcm.data(), count);
                } else {
                    gen.write_pcm_s16(scenes[s].pcm_s16.data() + start_scalar, count);
                }
                sample_cursor = target_cursor;
            }

            stats.total_frames++;
            global_time_sec += 1.0 / static_cast<double>(opts.fps);
        }
    }

    gen.finish();

    const auto t_end = std::chrono::steady_clock::now();
    stats.media_duration_sec = global_time_sec;
    stats.wall_time_sec = std::chrono::duration<double>(t_end - t_start).count();
    stats.render_fps = (stats.wall_time_sec > 0.0) ? (stats.total_frames / stats.wall_time_sec) : 0.0;
    stats.realtime_factor = (stats.wall_time_sec > 0.0) ? (stats.media_duration_sec / stats.wall_time_sec) : 0.0;
    stats.output_bytes = fs::exists(output_mp4) ? fs::file_size(output_mp4) : 0;

    return stats;
}

static void print_stats_summary(const std::vector<RenderStats>& all_stats) {
    std::cout << "\n==================== RENDER SUMMARY ====================\n";
    for (const auto& st : all_stats) {
        const double mb = static_cast<double>(st.output_bytes) / (1024.0 * 1024.0);
        std::cout << std::fixed << std::setprecision(2)
                  << "Track           : " << st.track_name << " (" << st.width << "x" << st.height << " @ " << st.fps << "fps)\n"
                  << "Output File     : " << st.output_file.string() << " (" << mb << " MB)\n"
                  << "Scenes          : " << st.scene_count
                  << " (Still images: " << st.still_image_scenes
                  << ", Fallback slates: " << st.fallback_slate_scenes << ")\n"
                  << "Total Frames    : " << st.total_frames << " (" << st.media_duration_sec << "s media)\n"
                  << "Render Time     : " << st.wall_time_sec << "s ("
                  << st.render_fps << " fps | " << st.realtime_factor << "x realtime)\n"
                  << "--------------------------------------------------------\n";
    }
}

int main(int argc, char** argv) {
    try {
        CliOptions opts = parse_args(argc, argv);

        if (!fs::exists(opts.storyboard_path)) {
            throw std::runtime_error("Storyboard JSON not found: " + opts.storyboard_path.string());
        }
        if (!fs::exists(opts.font_path)) {
            throw std::runtime_error("Font file not found: " + opts.font_path.string());
        }

        std::ifstream ifs(opts.storyboard_path);
        json sb = json::parse(ifs);

        if (!sb.contains("compliance_audit") ||
            !sb["compliance_audit"].value("disclosure_verified", false)) {
            throw std::runtime_error(
                "Compliance gate aborted render: compliance_audit.disclosure_verified is false.");
        }

        GpuDeviceContext gpu_ctx(opts.enable_hw);
        std::vector<RenderStats> results;

        if (opts.render_yt && sb.contains("youtube_longform")) {
            std::cout << "[Pipeline] Rendering 16:9 YouTube Long-Form master...\n";
            results.push_back(render_track(
                "YouTube Long-Form (16:9)",
                sb["youtube_longform"].at("scenes"),
                "scene",
                "scene_id",
                "voiceover_text",
                "คลิปนี้มีลิงก์ Affiliate (รายละเอียดใต้คลิป)",
                85,
                opts.out_dir / "youtube_16x9_master.mp4",
                1920,
                1080,
                opts,
                gpu_ctx.raw()));
        }

        if (opts.render_tt && sb.contains("tiktok_shop_short")) {
            std::cout << "[Pipeline] Rendering 9:16 TikTok Shop master...\n";
            results.push_back(render_track(
                "TikTok Shop Demo (9:16)",
                sb["tiktok_shop_short"].at("beats"),
                "beat",
                "beat_id",
                "voiceover_text",
                "โฆษณา | ได้รับค่าคอมมิชชั่น",
                340,
                opts.out_dir / "tiktok_shop_9x16_master.mp4",
                1080,
                1920,
                opts,
                gpu_ctx.raw()));
        }

        if (opts.render_yt_shorts &&
            sb.contains("tiktok_shop_short") &&
            sb.contains("youtube_shorts_repurpose")) {
            std::cout << "[Pipeline] Rendering 9:16 YouTube Shorts master...\n";
            json shorts_beats = build_youtube_shorts_beats(sb);
            results.push_back(render_track(
                "YouTube Shorts Repurpose (9:16)",
                shorts_beats,
                "beat",
                "beat_id",
                "voiceover_text",
                "คลิปนี้มีลิงก์ Affiliate (ลิงก์ในคอมเมนต์ปักหมุด)",
                220,
                opts.out_dir / "youtube_shorts_9x16_master.mp4",
                1080,
                1920,
                opts,
                gpu_ctx.raw()));
        }

        print_stats_summary(results);
        return 0;
    } catch (const std::exception& ex) {
        std::cerr << "[FATAL] " << ex.what() << "\n";
        return 1;
    }
}
EOF

# ==============================================================================
# 6. Python Automation Suite (scripts/*.py)
# ==============================================================================

# 6.1 requirements.txt
cat <<'EOF' > "${PROJECT_DIR}/scripts/requirements.txt"
httpx>=0.27.0
pydantic>=2.7.0
beautifulsoup4>=4.12.3
lxml>=5.2.0
edge-tts>=6.1.12
google-api-python-client>=2.130.0
google-auth-oauthlib>=1.2.0
google-auth-httplib2>=0.2.0
EOF

# 6.2 synthesize_thai_tts.py
cat <<'EOF' > "${PROJECT_DIR}/scripts/synthesize_thai_tts.py"
#!/usr/bin/env python3
import argparse
import asyncio
import json
import shutil
import subprocess
import tempfile
from dataclasses import dataclass
from pathlib import Path
from typing import List

import edge_tts

DEFAULT_THAI_VOICE = "th-TH-PremwadeeNeural"

@dataclass
class TtsJob:
    stem: str
    text: str
    voice: str
    rate: str
    pitch: str
    output_mp3: Path

def build_tts_jobs(
    sb: dict,
    assets_dir: Path,
    yt_voice: str,
    short_voice: str,
    yt_rate: str,
    short_rate: str,
    pitch: str,
) -> List[TtsJob]:
    jobs: List[TtsJob] = []

    for sc in sb.get("youtube_longform", {}).get("scenes", []):
        sid = int(sc["scene_id"])
        text = sc.get("voiceover_text", "").strip()
        if not text:
            continue
        stem = f"scene_{sid:02d}_tts"
        jobs.append(TtsJob(stem, text, yt_voice, yt_rate, pitch, assets_dir / f"{stem}.mp3"))

    tt_beats = sb.get("tiktok_shop_short", {}).get("beats", [])
    for bt in tt_beats:
        bid = int(bt["beat_id"])
        text = bt.get("voiceover_text", "").strip()
        if not text:
            continue
        stem = f"beat_{bid:02d}_tts"
        jobs.append(TtsJob(stem, text, short_voice, short_rate, pitch, assets_dir / f"{stem}.mp3"))

    cta_text = sb.get("youtube_shorts_repurpose", {}).get("final_cta_voiceover", "").strip()
    if tt_beats and cta_text:
        last_bid = int(tt_beats[-1]["beat_id"])
        stem = f"beat_{last_bid:02d}_yt_shorts_tts"
        jobs.append(TtsJob(stem, cta_text, short_voice, short_rate, pitch, assets_dir / f"{stem}.mp3"))

    return jobs

def transcode_to_48khz_stereo(raw_mp3: Path, final_mp3: Path, trim_silence: bool = True) -> float:
    final_mp3.parent.mkdir(parents=True, exist_ok=True)
    cmd = ["ffmpeg", "-y", "-hide_banner", "-loglevel", "error", "-i", str(raw_mp3)]
    if trim_silence:
        cmd += [
            "-af",
            "silenceremove=start_periods=1:start_duration=0.02:start_threshold=-55dB,"
            "areverse,silenceremove=start_periods=1:start_duration=0.05:start_threshold=-55dB,areverse",
        ]
    cmd += ["-ar", "48000", "-ac", "2", "-c:a", "libmp3lame", "-b:a", "192k", str(final_mp3)]
    subprocess.run(cmd, check=True)

    probe = subprocess.run(
        ["ffprobe", "-v", "error", "-show_entries", "format=duration",
         "-of", "default=noprint_wrappers=1:nokey=1", str(final_mp3)],
        capture_output=True, text=True, check=True,
    )
    return float(probe.stdout.strip())

async def synthesize_single_job(
    job: TtsJob, tmp_dir: Path, sem: asyncio.Semaphore, overwrite: bool, trim_silence: bool
) -> None:
    if job.output_mp3.exists() and not overwrite:
        print(f"  [SKIP] {job.output_mp3.name} already exists")
        return

    async with sem:
        raw_path = tmp_dir / f"{job.stem}_raw.mp3"
        communicate = edge_tts.Communicate(text=job.text, voice=job.voice, rate=job.rate, pitch=job.pitch)
        await communicate.save(str(raw_path))
        dur_sec = await asyncio.to_thread(transcode_to_48khz_stereo, raw_path, job.output_mp3, trim_silence)
        print(f"  [OK] {job.output_mp3.name:<28} | {dur_sec:5.2f}s | 48kHz stereo | {job.voice}")

async def run_all_jobs(jobs: List[TtsJob], concurrency: int, overwrite: bool, trim_silence: bool) -> None:
    sem = asyncio.Semaphore(max(1, concurrency))
    with tempfile.TemporaryDirectory(prefix="thai_edge_tts_") as tmp:
        tmp_dir = Path(tmp)
        await asyncio.gather(*(synthesize_single_job(j, tmp_dir, sem, overwrite, trim_silence) for j in jobs))

def main() -> None:
    parser = argparse.ArgumentParser(description="Generate 48kHz stereo Thai TTS MP3 files from storyboard_th.json.")
    parser.add_argument("--storyboard", type=Path, default=Path("storyboard_th.json"))
    parser.add_argument("--assets-dir", type=Path, default=Path("assets"))
    parser.add_argument("--voice", type=str, default=DEFAULT_THAI_VOICE)
    parser.add_argument("--yt-voice", type=str, default=None)
    parser.add_argument("--short-voice", type=str, default=None)
    parser.add_argument("--yt-rate", type=str, default="+4%")
    parser.add_argument("--short-rate", type=str, default="+10%")
    parser.add_argument("--pitch", type=str, default="+0Hz")
    parser.add_argument("--concurrency", type=int, default=3)
    parser.add_argument("--overwrite", action="store_true")
    parser.add_argument("--no-trim", action="store_true")
    args = parser.parse_args()

    if not shutil.which("ffmpeg") or not shutil.which("ffprobe"):
        raise RuntimeError("ffmpeg and ffprobe must be installed in PATH.")
    sb = json.loads(args.storyboard.read_text(encoding="utf-8"))
    jobs = build_tts_jobs(
        sb, args.assets_dir,
        args.yt_voice or args.voice,
        args.short_voice or args.voice,
        args.yt_rate, args.short_rate, args.pitch,
    )
    print(f"[Edge-TTS] Synthesizing {len(jobs)} Thai voiceover tracks into {args.assets_dir}/ ...")
    asyncio.run(run_all_jobs(jobs, args.concurrency, args.overwrite, not args.no_trim))

if __name__ == "__main__":
    main()
EOF

# 6.3 run_pipeline.py (Master End-to-End Orchestrator)
cat <<'EOF' > "${PROJECT_DIR}/scripts/run_pipeline.py"
#!/usr/bin/env python3
"""
Master End-to-End Pipeline Orchestrator
Chains:
  1. Edge-TTS 48kHz stereo synthesis (synthesize_thai_tts.py)
  2. C++20 GPU/AVX2 video renderer (./build/render_thai_video)
  3. Optional YouTube Data API v3 upload (--upload-yt)
  4. Optional TikTok Content Posting API v2 upload (--upload-tt)
"""

import argparse
import os
import subprocess
import sys
from pathlib import Path

def resolve_thai_font() -> Path:
    candidates = [
        Path("/usr/share/fonts/truetype/noto/NotoSansThai-Bold.ttf"),
        Path("/usr/share/fonts/opentype/noto/NotoSansThai-Bold.ttf"),
        Path("/usr/share/fonts/truetype/noto/NotoSansThai-Regular.ttf"),
        Path("C:/Windows/Fonts/LeelawUI.ttf"),
    ]
    for p in candidates:
        if p.exists():
            return p
    raise FileNotFoundError("No Thai TTF/OTF font found. Pass --font explicitly.")

def run_step(cmd: list[str], env: dict[str, str] | None = None) -> None:
    print(f"\n>>> EXEC: {' '.join(cmd)}")
    subprocess.run(cmd, check=True, env=env)

def main() -> None:
    root_dir = Path(__file__).resolve().parent.parent
    parser = argparse.ArgumentParser(description="Run end-to-end Thai Affiliate Video Pipeline.")
    parser.add_argument("--storyboard", type=Path, default=root_dir / "storyboard_th.json")
    parser.add_argument("--assets-dir", type=Path, default=root_dir / "assets")
    parser.add_argument("--out-dir", type=Path, default=root_dir / "dist")
    parser.add_argument("--font", type=Path, default=None)
    parser.add_argument("--bg-music", type=Path, default=None)
    parser.add_argument("--voice", type=str, default="th-TH-PremwadeeNeural")
    parser.add_argument("--fps", type=int, default=30)
    parser.add_argument("--no-hw", action="store_true")
    parser.add_argument("--overwrite-tts", action="store_true")
    parser.add_argument("--upload-yt", action="store_true", help="Upload 16:9 & Shorts masters to YouTube")
    parser.add_argument("--upload-tt", action="store_true", help="Upload 9:16 master to TikTok Inbox")
    args = parser.parse_args()

    font_path = args.font or resolve_thai_font()
    renderer_bin = root_dir / "build" / ("render_thai_video.exe" if os.name == "nt" else "render_thai_video")
    if not renderer_bin.exists():
        raise FileNotFoundError(f"Compiled C++ renderer not found: {renderer_bin}")

    # Step 1: Synthesize 48kHz stereo Thai TTS tracks
    tts_cmd = [
        sys.executable,
        str(root_dir / "scripts" / "synthesize_thai_tts.py"),
        "--storyboard", str(args.storyboard),
        "--assets-dir", str(args.assets_dir),
        "--voice", args.voice,
    ]
    if args.overwrite_tts:
        tts_cmd.append("--overwrite")
    run_step(tts_cmd)

    # Step 2: Render 16:9 YouTube, 9:16 TikTok Shop, and 9:16 YouTube Shorts MP4 masters
    render_cmd = [
        str(renderer_bin),
        "--storyboard", str(args.storyboard),
        "--assets-dir", str(args.assets_dir),
        "--out-dir", str(args.out_dir),
        "--font", str(font_path),
        "--fps", str(args.fps),
    ]
    if args.bg_music and args.bg_music.exists():
        render_cmd += ["--bg-music", str(args.bg_music)]
    if args.no_hw:
        render_cmd.append("--no-hw")
    run_step(render_cmd)

    # Step 3: Optional YouTube Data API v3 upload
    if args.upload_yt:
        yt_script = root_dir / "scripts" / "upload_youtube_masters.py"
        if not yt_script.exists():
            raise FileNotFoundError(f"Missing uploader script: {yt_script}")
        run_step([
            sys.executable, str(yt_script),
            "--storyboard", str(args.storyboard),
            "--dist-dir", str(args.out_dir),
            "--client-secrets", str(root_dir / "secrets" / "client_secrets.json"),
            "--token-file", str(root_dir / "secrets" / "youtube_token.json"),
        ])

    # Step 4: Optional TikTok Content Posting API v2 upload
    if args.upload_tt:
        tt_script = root_dir / "scripts" / "upload_tiktok_shop.py"
        if not tt_script.exists():
            raise FileNotFoundError(f"Missing uploader script: {tt_script}")
        run_step([
            sys.executable, str(tt_script),
            "--storyboard", str(args.storyboard),
            "--video", str(args.out_dir / "tiktok_shop_9x16_master.mp4"),
            "--mode", "inbox",
        ])

    print("\n[PIPELINE COMPLETE] All requested stages succeeded.")

if __name__ == "__main__":
    main()
EOF

chmod +x "${PROJECT_DIR}/scripts/"*.py

# ==============================================================================
# 7. Sample Validated Thai Storyboard (storyboard_th.json) for Immediate Smoke Test
# ==============================================================================
if [[ ! -f "${PROJECT_DIR}/storyboard_th.json" ]]; then
    log_info "Writing initial validated storyboard_th.json..."
    cat <<'EOF' > "${PROJECT_DIR}/storyboard_th.json"
{
  "schema_version": "1.0.0-th",
  "product_name_th": "ไมโครโฟนไร้สาย Pro Dual-Channel USB-C",
  "target_audience_th": "ครีเอเตอร์สายรีวิวและแม่ค้าออนไลน์ในไทย",
  "compliance_audit": {
    "disclosure_verified": true,
    "altered_synthetic_content_flag": true,
    "prohibited_claims_checked": true
  },
  "youtube_longform": {
    "title": "รีวิวไมค์ไร้สาย Pro Dual-Channel เสียงใสตัดเสียงรบกวนจริงไหม?",
    "description_above_fold": "⚠️ หมายเหตุ: ลิงก์ด้านล่างเป็นลิงก์ Affiliate ผู้จัดทำอาจได้รับค่าคอมมิชชั่นโดยไม่มีค่าใช้จ่ายเพิ่มเติม\nพิกัดสั่งซื้อไมค์ไร้สาย Pro Dual-Channel: [AFFILIATE_LINK]",
    "pinned_comment": "📌 พิกัดไมค์ไร้สาย Pro Dual-Channel (ลิงก์ Affiliate ได้รับค่าคอมมิชชั่น): [AFFILIATE_LINK]",
    "scenes": [
      {
        "scene_id": 1,
        "section_name": "ปัญหาเสียงก้องและเสียงลมเวลาถ่ายนอกสถานที่",
        "timestamp_range": "0:00 - 0:15",
        "visual_broll_prompt": "Creator recording smartphone video outdoors in Bangkok street traffic",
        "voiceover_text": "เคยไหมครับ อัดคลิปนอกสถานที่ทีไร เสียงรถเสียงลมกลบเสียงพูดจนฟังแทบไม่รู้เรื่อง"
      },
      {
        "scene_id": 2,
        "section_name": "แกะกล่องและดีไซน์ตัวรับส่ง USB-C",
        "timestamp_range": "0:15 - 0:35",
        "visual_broll_prompt": "Close up unboxing compact charging case with two clip-on wireless microphones",
        "voiceover_text": "ตัวนี้คือไมค์ไร้สาย Pro Dual-Channel เสียบตัวรับเข้ามือถือปุ๊บ ใช้งานได้ทันทีไม่ต้องลงแอปเพิ่ม"
      },
      {
        "scene_id": 3,
        "section_name": "ทดสอบระบบตัดเสียงรบกวน ENC 3 ระดับ",
        "timestamp_range": "0:35 - 1:00",
        "visual_broll_prompt": "Side by side waveform comparison showing noise cancellation active",
        "voiceover_text": "จุดเด่นคือชิปตัดเสียงรบกวน ENC กดปุ่มเดียวเสียงพัดลมและเสียงถนนหายไปชัดเจน แต่เนื้อเสียงยังใสเป็นธรรมชาติ"
      },
      {
        "scene_id": 4,
        "section_name": "ข้อดีและข้อสังเกตก่อนตัดสินใจซื้อ",
        "timestamp_range": "1:00 - 1:20",
        "visual_broll_prompt": "Charging case battery LED indicator and wind muff attachment",
        "voiceover_text": "แบตเตอรี่รวมเคสชาร์จใช้งานได้นานสูงสุด 24 ชั่วโมง ข้อสังเกตคือรุ่นหัวต่อ USB-C จะใช้กับ iPhone รุ่นเก่าที่เป็น Lightning ไม่ได้ครับ"
      },
      {
        "scene_id": 5,
        "section_name": "สรุปความคุ้มค่าและพิกัดสั่งซื้อ",
        "timestamp_range": "1:20 - 1:35",
        "visual_broll_prompt": "Clean studio product shot with price tag and affiliate disclosure",
        "voiceover_text": "ใครกำลังหาไมค์ไร้สายงบประหยัดที่จบงานได้จริง ตัวนี้คุ้มมากครับ กดดูรายละเอียดเพิ่มเติมได้ที่ลิงก์ Affiliate ใต้คลิปได้เลย"
      }
    ]
  },
  "tiktok_shop_short": {
    "commercial_label_type": "branded_content",
    "caption": "#โฆษณา ไมค์ไร้สายเสียบมือถือปุ๊บเสียงใสปั๊บ ตัดเสียงรบกวนโคตรดี พิกัดตะกร้าเหลือง!",
    "hashtags": ["#โฆษณา", "#ไมค์ไร้สาย", "#รีวิวของดี", "#อุปกรณ์ถ่ายคลิป", "#ป้ายยา"],
    "beats": [
      {
        "beat_id": 1,
        "time_window": "0:00 - 0:06",
        "visual_broll_prompt": "Vertical close up clipping wireless mic onto collar",
        "voiceover_text": "หยุดใช้ไมค์มือถือเปล่าๆ อัดคลิปได้แล้วครับ ถ้าไม่อยากให้เสียงลมกลบเสียงพูด",
        "on_screen_text": "เสียงคลิปไม่ชัดเพราะไม่มีไมค์แยก!"
      },
      {
        "beat_id": 2,
        "time_window": "0:06 - 0:15",
        "visual_broll_prompt": "Plugging USB-C receiver into smartphone and tapping ENC noise cancel button",
        "voiceover_text": "ไมค์ไร้สายตัวนี้เสียบปุ๊บติดปั๊บ กดเปิดโหมดตัดเสียงรบกวนทีเดียว เสียงพูดชัดเหมือนอัดในห้องสตู",
        "on_screen_text": "เสียบปุ๊บใช้ได้ทันที + ตัดเสียงรบกวน ENC"
      },
      {
        "beat_id": 3,
        "time_window": "0:15 - 0:23",
        "visual_broll_prompt": "Opening compact charging case showing two transmitters",
        "voiceover_text": "ได้ไมค์ถึง 2 ตัวพร้อมเคสชาร์จ ใช้งานได้ทั้งวันสบายๆ",
        "on_screen_text": "ได้ไมค์คู่ 2 ตัว + เคสชาร์จ 24 ชม."
      },
      {
        "beat_id": 4,
        "time_window": "0:23 - 0:30",
        "visual_broll_prompt": "Pointing toward bottom-left TikTok Shop basket area",
        "voiceover_text": "ปักพิกัดตัวนี้ไว้ให้แล้วในตะกร้าเหลืองมุมซ้ายล่าง กดสั่งได้เลยครับ",
        "on_screen_text": "กดสั่งที่ตะกร้าเหลืองมุมซ้ายล่าง 👇"
      }
    ]
  },
  "youtube_shorts_repurpose": {
    "final_cta_voiceover": "ใครสนใจไมค์ไร้สายรุ่นนี้ ผมแปะลิงก์ Affiliate ไว้ให้แล้วในคอมเมนต์ปักหมุดครับ",
    "final_cta_on_screen": "พิกัดสั่งซื้อในคอมเมนต์ปักหมุด 👇",
    "pinned_comment": "📌 พิกัดไมค์ไร้สาย Pro Dual-Channel (ลิงก์ Affiliate ได้รับค่าคอมมิชชั่น): [AFFILIATE_LINK]"
  }
}
EOF
fi

# ==============================================================================
# 8. Python Virtual Environment & Package Installation
# ==============================================================================
log_info "Creating Python virtual environment and installing packages..."
python3 -m venv "${PROJECT_DIR}/.venv"
"${PROJECT_DIR}/.venv/bin/pip" install --upgrade pip -q
"${PROJECT_DIR}/.venv/bin/pip" install -r "${PROJECT_DIR}/scripts/requirements.txt" -q

# ==============================================================================
# 9. Configure & Build C++20 Renderer (Release + AVX2)
# ==============================================================================
log_info "Configuring CMake Release build..."
cmake -S "${PROJECT_DIR}" -B "${PROJECT_DIR}/build" -DCMAKE_BUILD_TYPE=Release

log_info "Compiling render_thai_video using ${BUILD_JOBS} parallel jobs..."
cmake --build "${PROJECT_DIR}/build" -j "${BUILD_JOBS}"

if [[ ! -x "${PROJECT_DIR}/build/render_thai_video" ]]; then
    log_err "Build completed but binary ${PROJECT_DIR}/build/render_thai_video was not produced."
    exit 1
fi

log_ok "Build succeeded: ${PROJECT_DIR}/build/render_thai_video"
printf '\nNext steps to run an immediate end-to-end test:\n'
printf '  cd "%s"\n' "${PROJECT_DIR}"
printf '  ./.venv/bin/python scripts/run_pipeline.py --storyboard storyboard_th.json\n'
