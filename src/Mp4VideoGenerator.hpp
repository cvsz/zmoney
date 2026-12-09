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
