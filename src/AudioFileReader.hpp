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
