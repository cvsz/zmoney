#include "AudioQuality.hpp"

#include <cstdlib>
#include <iostream>
#include <stdexcept>

static void expect(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "[FAIL] " << message << '\n';
        std::exit(1);
    }
}

int main() {
    const auto parsed = parse_loudness_report(
        "ffmpeg output\n[Parsed_loudnorm_0] {\"input_i\":\"-14.2\",\"input_tp\":\"-1.3\"}\n");
    expect(parsed.integrated_lufs == -14.2, "parse integrated loudness from FFmpeg JSON text");
    expect(parsed.true_peak_dbtp == -1.3, "parse true peak from FFmpeg JSON text");

    bool rejected_missing = false;
    try {
        (void)parse_loudness_report("{\"input_i\":\"-14.0\"}");
    } catch (const std::runtime_error&) {
        rejected_missing = true;
    }
    expect(rejected_missing, "reject a loudness report missing true peak");

    expect(validate_loudness({-13.0, -1.0}).empty(), "accept upper loudness and true-peak boundaries");
    expect(validate_loudness({-15.0, -1.0}).empty(), "accept lower loudness boundary");
    expect(!validate_loudness({-12.99, -1.0}).empty(), "reject loudness above tolerance");
    expect(!validate_loudness({-14.0, -0.99}).empty(), "reject true peak above limit");
}
