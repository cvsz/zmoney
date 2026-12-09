#include "ProcessRunner.hpp"
#include "TtsAdapter.hpp"

#include <atomic>
#include <cmath>
#include <filesystem>
#include <iostream>
#include <fstream>
#include <mutex>
#include <random>
#include <thread>

#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif

namespace fs = std::filesystem;

namespace {
std::mutex output_mutex;
struct Options {
    fs::path storyboard = "storyboard_th.json";
    fs::path assets_dir = "assets";
    std::string python = "python3";
    std::string voice = "th-TH-PremwadeeNeural";
    std::string yt_voice;
    std::string short_voice;
    std::string yt_rate = "+4%";
    std::string short_rate = "+10%";
    std::string pitch = "+0Hz";
    std::size_t concurrency = 3;
    bool overwrite = false;
    bool trim_silence = true;
};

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

Options parse_args(int argc, char** argv) {
    Options options;
    for (int index = 1; index < argc; ++index) {
        const std::string flag = argv[index];
        const auto next = [&]() -> std::string {
            if (index + 1 >= argc) throw std::runtime_error("Missing value for " + flag);
            return argv[++index];
        };
        if (flag == "--storyboard") options.storyboard = path_from_utf8(next());
        else if (flag == "--assets-dir") options.assets_dir = path_from_utf8(next());
        else if (flag == "--python") options.python = next();
        else if (flag == "--voice") options.voice = next();
        else if (flag == "--yt-voice") options.yt_voice = next();
        else if (flag == "--short-voice") options.short_voice = next();
        else if (flag == "--yt-rate") options.yt_rate = next();
        else if (flag == "--short-rate") options.short_rate = next();
        else if (flag == "--pitch") options.pitch = next();
        else if (flag == "--concurrency") {
            const auto raw = next();
            std::size_t consumed = 0;
            const auto value = std::stoul(raw, &consumed);
            if (consumed != raw.size() || value == 0 || value > 16) {
                throw std::runtime_error("Concurrency must be between 1 and 16");
            }
            options.concurrency = value;
        } else if (flag == "--overwrite") options.overwrite = true;
        else if (flag == "--no-trim") options.trim_silence = false;
        else if (flag == "--help" || flag == "-h") {
            std::cout << "Usage: tts_adapter [--storyboard path] [--assets-dir dir] [--python executable] "
                         "[--voice name] [--yt-voice name] [--short-voice name] [--yt-rate rate] "
                         "[--short-rate rate] [--pitch pitch] [--concurrency 1..16] [--overwrite] [--no-trim]\n";
            std::exit(0);
        } else {
            throw std::runtime_error("Unknown TTS adapter argument: " + flag);
        }
    }
    if (options.yt_voice.empty()) options.yt_voice = options.voice;
    if (options.short_voice.empty()) options.short_voice = options.voice;
    return options;
}

struct TemporaryWorkspace {
    fs::path path;
    ~TemporaryWorkspace() {
        std::error_code ignored;
        fs::remove_all(path, ignored);
    }
};

TemporaryWorkspace make_temporary_workspace() {
    std::random_device random;
    for (int attempt = 0; attempt < 16; ++attempt) {
        const auto candidate = fs::temp_directory_path() /
            ("thai_edge_tts_" + std::to_string(random()));
        std::error_code error;
        if (fs::create_directory(candidate, error)) return {candidate};
    }
    throw std::runtime_error("Could not create temporary TTS workspace");
}

fs::path create_temporary_output(const fs::path& destination) {
    std::random_device random;
    for (int attempt = 0; attempt < 16; ++attempt) {
        const auto filename = "." + path_to_utf8(destination.stem()) + "-" +
            std::to_string(random()) + ".mp3";
        const auto candidate = destination.parent_path() / path_from_utf8(filename);
#ifdef _WIN32
        HANDLE file = CreateFileW(candidate.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                                  FILE_ATTRIBUTE_TEMPORARY, nullptr);
        if (file != INVALID_HANDLE_VALUE) {
            CloseHandle(file);
            return candidate;
        }
        if (GetLastError() != ERROR_FILE_EXISTS && GetLastError() != ERROR_ALREADY_EXISTS) {
            throw std::runtime_error("Could not reserve temporary TTS output");
        }
#else
        const int file = open(candidate.c_str(), O_CREAT | O_EXCL | O_WRONLY, 0600);
        if (file >= 0) {
            close(file);
            return candidate;
        }
        if (errno != EEXIST) throw std::runtime_error("Could not reserve temporary TTS output");
#endif
    }
    throw std::runtime_error("Could not reserve a unique temporary TTS output");
}

ProcessResult run_command(const std::vector<std::string>& command, const char* label) {
    const auto result = run_process(command);
    if (result.timed_out) throw std::runtime_error(std::string(label) + " timed out");
    if (result.exit_code != 0) throw std::runtime_error(std::string(label) + " failed");
    return result;
}

void replace_file(const fs::path& temporary, const fs::path& destination) {
#ifdef _WIN32
    if (!MoveFileExW(temporary.c_str(), destination.c_str(),
                     MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        throw std::runtime_error("Could not atomically install synthesized audio");
    }
#else
    fs::rename(temporary, destination);
#endif
}

bool output_exists(const fs::path& path) {
    std::error_code error;
    const auto status = fs::symlink_status(path, error);
    if (error == std::errc::no_such_file_or_directory) return false;
    if (error) throw std::runtime_error("Could not inspect existing TTS output");
    if (fs::is_symlink(status)) throw std::runtime_error("Refusing symlinked TTS output");
    if (!fs::is_regular_file(status)) throw std::runtime_error("Existing TTS output is not a regular file");
    return true;
}

void synthesize_job(const TtsJob& job, const Options& options, const fs::path& workspace) {
    const fs::path destination = options.assets_dir / (job.stem + ".mp3");
    if (output_exists(destination) && !options.overwrite) {
        std::lock_guard<std::mutex> lock(output_mutex);
        std::cout << "[SKIP] " << destination.filename().string() << " already exists\n";
        return;
    }
    const fs::path raw_path = workspace / (job.stem + "_raw.mp3");
    const fs::path temporary = create_temporary_output(destination);
    try {
        run_command({
            options.python, "-m", "edge_tts", "--no-progress", "--voice", job.voice,
            "--rate=" + job.rate, "--pitch=" + job.pitch, "--text", job.text,
            "--write-media=" + path_to_utf8(raw_path),
        }, "Edge TTS provider request");
        if (!fs::is_regular_file(raw_path) || fs::file_size(raw_path) == 0) {
            throw std::runtime_error("Edge TTS provider returned no audio file");
        }
        std::vector<std::string> ffmpeg{
            "ffmpeg", "-y", "-hide_banner", "-loglevel", "error", "-i", path_to_utf8(raw_path),
        };
        if (options.trim_silence) {
            ffmpeg.insert(ffmpeg.end(), {
                "-af", "silenceremove=start_periods=1:start_duration=0.02:start_threshold=-55dB,"
                       "areverse,silenceremove=start_periods=1:start_duration=0.05:start_threshold=-55dB,areverse",
            });
        }
        ffmpeg.insert(ffmpeg.end(), {
            "-ar", "48000", "-ac", "2", "-c:a", "libmp3lame", "-b:a", "192k",
            path_to_utf8(temporary),
        });
        run_command(ffmpeg, "TTS audio conversion");
        if (!fs::is_regular_file(temporary) || fs::file_size(temporary) == 0) {
            throw std::runtime_error("TTS conversion produced no audio file");
        }
        const auto probe = run_command({
            "ffprobe", "-v", "error", "-show_entries", "format=duration",
            "-of", "default=noprint_wrappers=1:nokey=1", path_to_utf8(temporary),
        }, "TTS audio probe");
        std::size_t consumed = 0;
        const double duration = std::stod(probe.output, &consumed);
        if (consumed == 0 || !std::isfinite(duration) || duration <= 0.0) {
            throw std::runtime_error("TTS conversion produced invalid audio duration");
        }
        replace_file(temporary, destination);
        std::lock_guard<std::mutex> lock(output_mutex);
        std::cout << "[OK] " << destination.filename().string() << " | " << duration
                  << "s | 48kHz stereo | " << job.voice << '\n';
    } catch (...) {
        std::error_code ignored;
        fs::remove(temporary, ignored);
        throw;
    }
}

int run(const Options& options) {
    std::ifstream input(options.storyboard, std::ios::binary);
    if (!input) throw std::runtime_error("Could not open storyboard JSON");
    nlohmann::json storyboard;
    input >> storyboard;
    const auto jobs = build_tts_jobs(storyboard, options.yt_voice, options.short_voice,
                                     options.yt_rate, options.short_rate, options.pitch);
    fs::create_directories(options.assets_dir);
    auto workspace = make_temporary_workspace();
    std::cout << "[Edge-TTS] Synthesizing " << jobs.size()
              << " Thai voiceover tracks into assets directory\n";

    std::atomic_size_t next{0};
    std::vector<std::exception_ptr> failures(jobs.size());
    const auto worker = [&] {
        for (;;) {
            const auto index = next.fetch_add(1);
            if (index >= jobs.size()) return;
            try {
                synthesize_job(jobs[index], options, workspace.path);
            } catch (...) {
                failures[index] = std::current_exception();
            }
        }
    };
    const auto count = std::min(options.concurrency, std::max<std::size_t>(1, jobs.size()));
    std::vector<std::jthread> workers;
    workers.reserve(count);
    for (std::size_t index = 0; index < count; ++index) workers.emplace_back(worker);
    workers.clear();
    const auto failed = std::count_if(failures.begin(), failures.end(), [](const auto& item) {
        return static_cast<bool>(item);
    });
    if (failed != 0) throw std::runtime_error(std::to_string(failed) + " TTS job(s) failed; no fallback provider was used");
    return 0;
}
}  // namespace

int main(int argc, char** argv) {
    try {
        return run(parse_args(argc, argv));
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
