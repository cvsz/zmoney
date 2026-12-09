#include "MediaQuality.hpp"

#include <cstdlib>
#include <iostream>

static void expect(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "[FAIL] " << message << '\n';
        std::exit(1);
    }
}

int main() {
    MediaFileSummary valid{
        {
            {"video", "h264", 1920, 1080, 0, 0, 30, 1},
            {"audio", "aac", 0, 0, 48000, 2, 0, 1},
        },
        12.5,
    };
    expect(validate_media_summary(valid, 1920, 1080, 30).empty(), "accept valid 16:9 master");

    auto nominal_rate = valid;
    nominal_rate.streams.front().fps_num = 30;
    nominal_rate.streams.front().fps_den = 1;
    expect(validate_media_summary(nominal_rate, 1920, 1080, 30).empty(),
           "use nominal frame rate when tail duration skews the average");

    auto missing_audio = valid;
    missing_audio.streams.pop_back();
    expect(!validate_media_summary(missing_audio, 1920, 1080, 30).empty(), "reject missing audio");

    auto wrong_resolution = valid;
    wrong_resolution.streams.front().width = 1280;
    expect(!validate_media_summary(wrong_resolution, 1920, 1080, 30).empty(), "reject wrong dimensions");

    auto invalid_fps = valid;
    invalid_fps.streams.front().fps_den = 0;
    expect(!validate_media_summary(invalid_fps, 1920, 1080, 30).empty(), "reject invalid frame rate");

    auto wrong_audio = valid;
    wrong_audio.streams.back().channels = 1;
    expect(!validate_media_summary(wrong_audio, 1920, 1080, 30).empty(), "reject non-stereo audio");
}
