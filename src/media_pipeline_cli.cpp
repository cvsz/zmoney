#include "MediaPipeline.hpp"
#include "ProcessRunner.hpp"

#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace {
fs::path path_from_utf8(const std::string& value) {
    std::u8string encoded;
    encoded.reserve(value.size());
    for (const unsigned char byte : value) encoded.push_back(static_cast<char8_t>(byte));
    return fs::path(encoded);
}

int parse_positive_int(const std::string& value, const char* label, int maximum) {
    std::size_t consumed = 0;
    const int parsed = std::stoi(value, &consumed);
    if (consumed != value.size() || parsed <= 0 || parsed > maximum) {
        throw std::runtime_error(std::string("Invalid ") + label);
    }
    return parsed;
}

media_pipeline::Options parse_args(int argc, char** argv) {
    media_pipeline::Options options;
    for (int index = 1; index < argc; ++index) {
        const std::string flag = argv[index];
        const auto next = [&]() -> std::string {
            if (index + 1 >= argc) throw std::runtime_error("Missing value for " + flag);
            return argv[++index];
        };
        if (flag == "--storyboard") options.storyboard = path_from_utf8(next());
        else if (flag == "--assets-dir") options.assets_dir = path_from_utf8(next());
        else if (flag == "--out-dir") options.dist_dir = path_from_utf8(next());
        else if (flag == "--frames-out") options.frames_out = path_from_utf8(next());
        else if (flag == "--font") options.font = path_from_utf8(next());
        else if (flag == "--bg-music") options.background_music = path_from_utf8(next());
        else if (flag == "--python") options.python = next();
        else if (flag == "--voice") options.voice = next();
        else if (flag == "--fps") options.fps = parse_positive_int(next(), "frame rate", 240);
        else if (flag == "--no-hw") options.no_hardware = true;
        else if (flag == "--overwrite-tts") options.overwrite_tts = true;
        else if (flag == "--qa-only") options.qa_only = true;
        else if (flag == "--help" || flag == "-h") {
            std::cout << "Usage: media_pipeline_cli [--storyboard path] [--assets-dir dir] [--out-dir dir] "
                         "[--frames-out dir] [--font path] [--bg-music path] [--python executable] "
                         "[--voice name] [--fps 1..240] [--no-hw] [--overwrite-tts] [--qa-only]\n"
                         "Runs synthesis, rendering, audio normalization and technical QA, or only QA.\n";
            std::exit(0);
        } else {
            throw std::runtime_error("Unknown media pipeline argument: " + flag);
        }
    }
    if (options.python.empty() || options.voice.empty()) {
        throw std::runtime_error("Python executable and TTS voice cannot be empty");
    }
    return options;
}

void resolve_font(media_pipeline::Options& options) {
    if (!options.font.empty()) {
        if (!fs::is_regular_file(options.font)) throw std::runtime_error("Requested Thai font is not a regular file");
        return;
    }
    const std::vector<fs::path> candidates{
        "/usr/share/fonts/truetype/noto/NotoSansThai-Bold.ttf",
        "/usr/share/fonts/opentype/noto/NotoSansThai-Bold.ttf",
        "/usr/share/fonts/truetype/noto/NotoSansThai-Regular.ttf",
        "C:/Windows/Fonts/LeelawUI.ttf",
    };
    for (const auto& candidate : candidates) {
        if (fs::is_regular_file(candidate)) {
            options.font = candidate;
            return;
        }
    }
    throw std::runtime_error("No Thai font found; pass --font explicitly");
}

void clear_previous_qa_reports(const fs::path& dist_dir) {
    for (const auto* name : {"qa_report.json", "luma_report.json"}) {
        const auto path = dist_dir / name;
        std::error_code error;
        const auto status = fs::symlink_status(path, error);
        if (error == std::errc::no_such_file_or_directory) continue;
        if (error) throw std::runtime_error("Could not inspect existing QA report output");
        if (fs::is_symlink(status)) throw std::runtime_error("Refusing symlinked QA report output");
        if (fs::exists(status)) {
            if (!fs::is_regular_file(status)) throw std::runtime_error("Existing QA report output is not a file");
            fs::remove(path);
        }
    }
}

int run(int argc, char** argv) {
    auto options = parse_args(argc, argv);
    if (!options.qa_only) resolve_font(options);
    clear_previous_qa_reports(options.dist_dir);
    const auto executable = fs::absolute(path_from_utf8(argv[0]));
    const auto steps = media_pipeline::build_pipeline(options, executable.parent_path());
    for (const auto& step : steps) {
        std::cout << "\n>>> " << step.label << '\n' << std::flush;
        const auto result = run_process(step.arguments);
        if (!result.output.empty()) std::cout << result.output << std::flush;
        if (result.timed_out) throw std::runtime_error(step.label + " timed out");
        if (result.exit_code != 0) {
            throw std::runtime_error(step.label + " failed with exit code " + std::to_string(result.exit_code));
        }
    }
    std::cout << "[PIPELINE] All local render and QA gates passed; no upload or prune was performed.\n";
    return 0;
}
}  // namespace

int main(int argc, char** argv) {
    try {
        return run(argc, argv);
    } catch (const std::exception& error) {
        std::cerr << "[PIPELINE] " << error.what() << '\n';
        return 1;
    }
}
