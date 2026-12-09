#pragma once

#include <cmath>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

extern "C" {
#include <libavformat/avformat.h>
}

struct MediaStreamSummary {
    std::string type;
    std::string codec;
    int width = 0;
    int height = 0;
    int sample_rate = 0;
    int channels = 0;
    int fps_num = 0;
    int fps_den = 1;
};

struct MediaFileSummary {
    std::vector<MediaStreamSummary> streams;
    double duration_seconds = 0.0;
};

inline std::vector<std::string> validate_media_summary(
    const MediaFileSummary& media, int expected_width, int expected_height, int expected_fps);

inline MediaFileSummary probe_media_file(const std::string& path) {
    AVFormatContext* raw_context = nullptr;
    if (avformat_open_input(&raw_context, path.c_str(), nullptr, nullptr) < 0) {
        throw std::runtime_error("Could not open rendered media file: " + path);
    }
    struct ContextCloser {
        void operator()(AVFormatContext* context) const { avformat_close_input(&context); }
    };
    std::unique_ptr<AVFormatContext, ContextCloser> context(raw_context);
    if (avformat_find_stream_info(context.get(), nullptr) < 0) {
        throw std::runtime_error("Could not read rendered media streams: " + path);
    }

    MediaFileSummary summary;
    if (context->duration != AV_NOPTS_VALUE) {
        summary.duration_seconds = static_cast<double>(context->duration) / AV_TIME_BASE;
    }
    for (unsigned int index = 0; index < context->nb_streams; ++index) {
        const AVStream* stream = context->streams[index];
        const AVCodecParameters* parameters = stream->codecpar;
        MediaStreamSummary item;
        if (parameters->codec_type == AVMEDIA_TYPE_VIDEO) {
            item.type = "video";
            item.width = parameters->width;
            item.height = parameters->height;
            item.codec = avcodec_get_name(parameters->codec_id);
            AVRational rate = stream->r_frame_rate;
            if (rate.num <= 0 || rate.den <= 0) rate = stream->avg_frame_rate;
            item.fps_num = rate.num;
            item.fps_den = rate.den;
        } else if (parameters->codec_type == AVMEDIA_TYPE_AUDIO) {
            item.type = "audio";
            item.codec = avcodec_get_name(parameters->codec_id);
            item.sample_rate = parameters->sample_rate;
            item.channels = parameters->ch_layout.nb_channels;
        } else {
            continue;
        }
        summary.streams.push_back(std::move(item));
    }
    return summary;
}

inline std::vector<std::string> validate_media_file(
    const std::string& path, int expected_width, int expected_height, int expected_fps) {
    return validate_media_summary(probe_media_file(path), expected_width, expected_height, expected_fps);
}

inline std::vector<std::string> validate_media_summary(
    const MediaFileSummary& media, int expected_width, int expected_height, int expected_fps) {
    std::vector<std::string> failures;
    std::vector<const MediaStreamSummary*> videos;
    std::vector<const MediaStreamSummary*> audios;
    for (const auto& stream : media.streams) {
        if (stream.type == "video") videos.push_back(&stream);
        if (stream.type == "audio") audios.push_back(&stream);
    }
    if (videos.size() != 1) failures.emplace_back("expected exactly one video stream");
    if (audios.empty()) failures.emplace_back("audio stream is missing");
    if (videos.empty()) return failures;

    const auto& video = *videos.front();
    if (video.width != expected_width || video.height != expected_height) {
        failures.emplace_back("video dimensions do not match the expected output");
    }
    if (video.codec != "h264") failures.emplace_back("expected h264 video");
    const double fps = video.fps_den == 0 ? 0.0
        : static_cast<double>(video.fps_num) / static_cast<double>(video.fps_den);
    if (!std::isfinite(fps) || std::abs(fps - expected_fps) > 0.01) {
        failures.emplace_back("video frame rate does not match the expected output");
    }
    for (const auto* audio : audios) {
        if (audio->codec != "aac") failures.emplace_back("expected aac audio");
        if (audio->sample_rate != 48000) failures.emplace_back("expected 48000 Hz audio");
        if (audio->channels != 2) failures.emplace_back("expected stereo audio");
    }
    if (!std::isfinite(media.duration_seconds) || media.duration_seconds <= 0.0) {
        failures.emplace_back("duration must be positive");
    }
    return failures;
}
