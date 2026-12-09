#pragma once

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libswscale/swscale.h>
}

struct DecodedRgbImage {
    int width = 0;
    int height = 0;
    std::vector<uint8_t> pixels;
};

inline double mean_rgb_luma(const uint8_t* pixels, std::size_t pixel_count) {
    if (pixels == nullptr || pixel_count == 0) throw std::invalid_argument("RGB image is empty");
    double sum = 0.0;
    for (std::size_t index = 0; index < pixel_count; ++index) {
        const auto offset = index * 3;
        sum += 0.299 * pixels[offset] + 0.587 * pixels[offset + 1] + 0.114 * pixels[offset + 2];
    }
    return sum / static_cast<double>(pixel_count);
}

inline DecodedRgbImage decode_rgb_image(const std::string& path, std::int64_t maximum_pixels = 100000000) {
    AVFormatContext* raw_format = nullptr;
    if (avformat_open_input(&raw_format, path.c_str(), nullptr, nullptr) < 0) {
        throw std::runtime_error("Could not open image for luma analysis");
    }
    struct FormatCloser {
        void operator()(AVFormatContext* format) const { avformat_close_input(&format); }
    };
    std::unique_ptr<AVFormatContext, FormatCloser> format(raw_format);
    if (avformat_find_stream_info(format.get(), nullptr) < 0) {
        throw std::runtime_error("Could not read image stream information");
    }
    const int stream_index = av_find_best_stream(format.get(), AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
    if (stream_index < 0) throw std::runtime_error("Image has no decodable video stream");
    const AVCodecParameters* parameters = format->streams[stream_index]->codecpar;
    const AVCodec* decoder = avcodec_find_decoder(parameters->codec_id);
    if (decoder == nullptr) throw std::runtime_error("Image codec is unsupported");
    AVCodecContext* raw_codec = avcodec_alloc_context3(decoder);
    if (raw_codec == nullptr) throw std::runtime_error("Could not allocate image decoder");
    struct CodecCloser {
        void operator()(AVCodecContext* codec) const { avcodec_free_context(&codec); }
    };
    std::unique_ptr<AVCodecContext, CodecCloser> codec(raw_codec);
    if (avcodec_parameters_to_context(codec.get(), parameters) < 0 || avcodec_open2(codec.get(), decoder, nullptr) < 0) {
        throw std::runtime_error("Could not initialize image decoder");
    }

    AVPacket* raw_packet = av_packet_alloc();
    AVFrame* raw_frame = av_frame_alloc();
    if (raw_packet == nullptr || raw_frame == nullptr) {
        av_packet_free(&raw_packet);
        av_frame_free(&raw_frame);
        throw std::runtime_error("Could not allocate image decode buffers");
    }
    struct PacketCloser {
        void operator()(AVPacket* value) const { av_packet_free(&value); }
    };
    struct FrameCloser {
        void operator()(AVFrame* value) const { av_frame_free(&value); }
    };
    std::unique_ptr<AVPacket, PacketCloser> packet(raw_packet);
    std::unique_ptr<AVFrame, FrameCloser> frame(raw_frame);

    bool decoded = false;
    while (av_read_frame(format.get(), packet.get()) >= 0) {
        if (packet->stream_index == stream_index && avcodec_send_packet(codec.get(), packet.get()) >= 0) {
            const int status = avcodec_receive_frame(codec.get(), frame.get());
            if (status >= 0) decoded = true;
        }
        av_packet_unref(packet.get());
        if (decoded) break;
    }
    if (!decoded) throw std::runtime_error("Could not decode image pixels");
    if (frame->width <= 0 || frame->height <= 0 || frame->width > 16384 || frame->height > 16384 ||
        maximum_pixels <= 0 || static_cast<int64_t>(frame->width) * frame->height > maximum_pixels) {
        throw std::runtime_error("Image dimensions are invalid or exceed the inspection limit");
    }

    DecodedRgbImage image;
    image.width = frame->width;
    image.height = frame->height;
    image.pixels.resize(static_cast<std::size_t>(image.width) * image.height * 3);
    const int output_linesize_bytes = (image.width * 3 + 63) & ~63;
    std::vector<uint8_t> aligned_pixels(
        static_cast<std::size_t>(output_linesize_bytes) * image.height + 64);
    uint8_t* output_data[4] = {aligned_pixels.data(), nullptr, nullptr, nullptr};
    int output_linesize[4] = {output_linesize_bytes, 0, 0, 0};
    SwsContext* raw_scale = sws_getContext(
        image.width, image.height, static_cast<AVPixelFormat>(frame->format),
        image.width, image.height, AV_PIX_FMT_RGB24, SWS_BILINEAR, nullptr, nullptr, nullptr);
    if (raw_scale == nullptr) throw std::runtime_error("Could not create RGB image converter");
    struct ScaleCloser {
        void operator()(SwsContext* scale) const { sws_freeContext(scale); }
    };
    std::unique_ptr<SwsContext, ScaleCloser> scale(raw_scale);
    if (sws_scale(scale.get(), frame->data, frame->linesize, 0, image.height,
                  output_data, output_linesize) != image.height) {
        throw std::runtime_error("Could not convert image to RGB");
    }
    for (int row = 0; row < image.height; ++row) {
        std::memcpy(image.pixels.data() + static_cast<std::size_t>(row) * image.width * 3,
                    aligned_pixels.data() + static_cast<std::size_t>(row) * output_linesize_bytes,
                    static_cast<std::size_t>(image.width) * 3);
    }
    return image;
}

inline double mean_rgb_luma(const DecodedRgbImage& image, int x, int y, int width, int height) {
    if (width <= 0 || height <= 0 || x < 0 || y < 0 ||
        x + width > image.width || y + height > image.height) {
        throw std::invalid_argument("RGB image crop is out of bounds");
    }
    double sum = 0.0;
    for (int row = y; row < y + height; ++row) {
        for (int column = x; column < x + width; ++column) {
            const auto offset = (static_cast<std::size_t>(row) * image.width + column) * 3;
            sum += 0.299 * image.pixels[offset] + 0.587 * image.pixels[offset + 1] +
                   0.114 * image.pixels[offset + 2];
        }
    }
    return sum / static_cast<double>(width * height);
}
