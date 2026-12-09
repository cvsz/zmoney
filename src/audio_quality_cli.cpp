#include "AudioQuality.hpp"

#include <iostream>
#include <iterator>
#include <filesystem>
#include <random>
#include <string>
#include <vector>

#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#endif

#include "ProcessRunner.hpp"

namespace fs = std::filesystem;

namespace {
std::string path_to_utf8(const fs::path& path) {
    const auto encoded = path.u8string();
    return {reinterpret_cast<const char*>(encoded.data()), encoded.size()};
}

fs::path path_from_utf8(const std::string& value) {
    std::u8string encoded;
    encoded.reserve(value.size());
    for (const unsigned char byte : value) encoded.push_back(static_cast<char8_t>(byte));
    return fs::path(encoded);
}

ProcessResult run_ffmpeg(std::vector<std::string> arguments) {
    arguments.insert(arguments.begin(), "ffmpeg");
    const auto result = run_process(arguments);
    if (result.timed_out) throw std::runtime_error("FFmpeg operation timed out");
    if (result.exit_code != 0) throw std::runtime_error("FFmpeg operation failed");
    return result;
}

LoudnessMetrics measure(const fs::path& media_path) {
    if (!fs::is_regular_file(media_path)) throw std::runtime_error("Media file is not a regular file");
    const auto result = run_ffmpeg({
        "-hide_banner", "-nostats", "-i", path_to_utf8(media_path), "-vn",
        "-af", "loudnorm=I=-14:TP=-1.5:LRA=11:print_format=json", "-f", "null", "-",
    });
    return parse_loudness_report(result.output);
}

fs::path make_temporary_path(const fs::path& input) {
    std::random_device random;
    for (int attempt = 0; attempt < 16; ++attempt) {
        const auto nonce = std::to_string(random());
        const auto filename = "." + path_to_utf8(input.stem()) + "-normalize-" + nonce + ".mp4";
        const auto candidate = input.parent_path() / path_from_utf8(filename);
        if (!fs::exists(candidate)) return candidate;
    }
    throw std::runtime_error("Could not allocate a temporary output path");
}

void replace_file(const fs::path& temporary, const fs::path& destination) {
#ifdef _WIN32
    if (!MoveFileExW(temporary.c_str(), destination.c_str(),
                     MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        throw std::runtime_error("Could not atomically replace normalized media file");
    }
#else
    fs::rename(temporary, destination);
#endif
}

LoudnessMetrics normalize(const fs::path& media_path) {
    if (!fs::is_regular_file(media_path)) throw std::runtime_error("Media file is not a regular file");
    const fs::path temporary_path = make_temporary_path(media_path);
    try {
        (void)run_ffmpeg({
            "-y", "-hide_banner", "-loglevel", "error", "-i", path_to_utf8(media_path),
            "-map", "0:v:0", "-map", "0:a:0", "-c:v", "copy",
            "-af", "loudnorm=I=-14:TP=-1.5:LRA=11", "-c:a", "aac", "-b:a", "192k",
            "-ar", "48000", "-ac", "2", "-movflags", "+faststart", path_to_utf8(temporary_path),
        });
        if (!fs::is_regular_file(temporary_path) || fs::file_size(temporary_path) == 0) {
            throw std::runtime_error("FFmpeg produced an empty normalized media file");
        }
        const auto metrics = measure(temporary_path);
        if (!validate_loudness(metrics).empty()) {
            throw std::runtime_error("Normalized media failed loudness validation");
        }
        replace_file(temporary_path, media_path);
        return metrics;
    } catch (...) {
        std::error_code ignored;
        fs::remove(temporary_path, ignored);
        throw;
    }
}

void print_metrics(const LoudnessMetrics& metrics) {
    std::cout << nlohmann::json{
        {"integrated_lufs", metrics.integrated_lufs},
        {"true_peak_dbtp", metrics.true_peak_dbtp},
    }.dump() << '\n';
}
}  // namespace

namespace {
int parse_report() {
    const std::string input{std::istreambuf_iterator<char>(std::cin), std::istreambuf_iterator<char>()};
    const auto metrics = parse_loudness_report(input);
    std::cout << nlohmann::json{
        {"integrated_lufs", metrics.integrated_lufs},
        {"true_peak_dbtp", metrics.true_peak_dbtp},
    }.dump() << '\n';
    return 0;
}

int validate_metrics() {
    nlohmann::json input;
    std::cin >> input;
    if (!input.is_object() || !input.contains("integrated_lufs") || !input.contains("true_peak_dbtp")) {
        std::cerr << "Expected integrated_lufs and true_peak_dbtp JSON fields\n";
        return 2;
    }
    const LoudnessMetrics metrics{
        input.at("integrated_lufs").get<double>(),
        input.at("true_peak_dbtp").get<double>(),
    };
    const auto failures = validate_loudness(metrics);
    std::cout << nlohmann::json{{"failures", failures}}.dump() << '\n';
    return failures.empty() ? 0 : 1;
}

int print_policy() {
    std::cout << nlohmann::json{
        {"integrated_lufs", kTargetIntegratedLufs},
        {"tolerance_lu", kIntegratedLufsTolerance},
        {"max_true_peak_dbtp", kMaximumTruePeakDbtp},
        {"normalize_true_peak_dbtp", kNormalizeTruePeakDbtp},
    }.dump() << '\n';
    return 0;
}
}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        std::cerr << "Usage: audio_quality_cli {parse-report|validate|policy|measure|normalize} [media-file]\n";
        return 2;
    }
    try {
        const std::string operation = argv[1];
        if (operation == "parse-report" && argc == 2) return parse_report();
        if (operation == "validate" && argc == 2) return validate_metrics();
        if (operation == "policy" && argc == 2) return print_policy();
        if ((operation == "measure" || operation == "normalize") && argc == 3) {
            const fs::path media_path = path_from_utf8(argv[2]);
            print_metrics(operation == "measure" ? measure(media_path) : normalize(media_path));
            return 0;
        }
        std::cerr << "Unknown audio quality operation\n";
        return 2;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        std::cerr << "Audio quality operation failed\n";
        return 1;
    }
}
