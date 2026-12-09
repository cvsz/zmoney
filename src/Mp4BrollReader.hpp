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
