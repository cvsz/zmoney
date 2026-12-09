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
