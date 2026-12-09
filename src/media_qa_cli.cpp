#include "AudioQuality.hpp"
#include "MediaQuality.hpp"
#include "ProcessRunner.hpp"
#include "RenderManifest.hpp"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <random>
#include <sstream>
#include <string>
#include <ctime>
#include <vector>

namespace fs = std::filesystem;

namespace {
struct MasterTarget {
    const char* filename;
    int width;
    int height;
};

constexpr MasterTarget kMasters[] = {
    {"youtube_16x9_master.mp4", 1920, 1080},
    {"tiktok_shop_9x16_master.mp4", 1080, 1920},
    {"youtube_shorts_9x16_master.mp4", 1080, 1920},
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

int parse_int(const std::string& value, const char* label) {
    std::size_t consumed = 0;
    const int parsed = std::stoi(value, &consumed);
    if (consumed != value.size() || parsed <= 0) throw std::runtime_error(std::string("Invalid ") + label);
    return parsed;
}

std::vector<std::string> read_manifest(const fs::path& dist_dir, ManifestJson& manifest) {
    std::vector<std::string> failures;
    const auto path = dist_dir / "render_manifest.json";
    std::error_code error;
    const auto status = fs::symlink_status(path, error);
    if (error || fs::is_symlink(status) || !fs::is_regular_file(status)) {
        failures.emplace_back("render manifest is missing or is not a regular file");
        return failures;
    }
    try {
        std::ifstream input(path, std::ios::binary);
        input >> manifest;
        if (!manifest.is_object()) throw std::runtime_error("invalid root");
    } catch (const std::exception&) {
        failures.emplace_back("render manifest is not valid JSON");
    }
    return failures;
}

std::vector<std::string> measure_audio(
    const fs::path& audio_cli, const fs::path& master, LoudnessMetrics& metrics) {
    std::vector<std::string> failures;
    const auto result = run_process({path_to_utf8(audio_cli), "measure", path_to_utf8(master)});
    if (result.timed_out) {
        failures.emplace_back("audio loudness analysis timed out");
        return failures;
    }
    if (result.exit_code != 0) {
        failures.emplace_back("audio loudness analysis failed");
        return failures;
    }
    try {
        const auto json = ManifestJson::parse(result.output);
        metrics.integrated_lufs = json.at("integrated_lufs").get<double>();
        metrics.true_peak_dbtp = json.at("true_peak_dbtp").get<double>();
    } catch (const std::exception&) {
        failures.emplace_back("audio loudness analysis returned invalid metrics");
        return failures;
    }
    const auto policy_failures = validate_loudness(metrics);
    failures.insert(failures.end(), policy_failures.begin(), policy_failures.end());
    return failures;
}

std::string utc_timestamp() {
    const auto now = std::chrono::system_clock::now();
    const std::time_t value = std::chrono::system_clock::to_time_t(now);
    std::tm utc{};
#ifdef _WIN32
    gmtime_s(&utc, &value);
#else
    gmtime_r(&value, &utc);
#endif
    std::ostringstream output;
    output << std::put_time(&utc, "%Y-%m-%dT%H:%M:%SZ");
    return output.str();
}

void write_qa_report(int argc, char** argv) {
    if (argc != 6 || std::string(argv[2]) != "--dist-dir" || std::string(argv[4]) != "--assets-dir") {
        throw std::runtime_error("Usage: media_qa_cli report --dist-dir DIR --assets-dir DIR");
    }
    const fs::path dist_dir = path_from_utf8(argv[3]);
    const fs::path assets_dir = path_from_utf8(argv[5]);
    const fs::path luma_path = dist_dir / "luma_report.json";
    const fs::path manifest_path = dist_dir / "render_manifest.json";
    const fs::path report_path = dist_dir / "qa_report.json";
    std::error_code status_error;
    const auto report_status = fs::symlink_status(report_path, status_error);
    if (status_error && status_error != std::errc::no_such_file_or_directory) {
        throw std::runtime_error("Could not inspect existing QA report");
    }
    if (!status_error && fs::is_symlink(report_status)) {
        throw std::runtime_error("Refusing symlinked QA report output");
    }
    if (!status_error && fs::exists(report_status)) fs::remove(report_path);
    ManifestJson luma;
    ManifestJson manifest;
    {
        std::ifstream input(luma_path, std::ios::binary);
        if (!input) throw std::runtime_error("Luma report is missing");
        input >> luma;
    }
    if (!luma.is_object() || !luma.value("passed", false) ||
        !luma.contains("contacts") || !luma.at("contacts").is_object() ||
        !luma.contains("frames") || !luma.at("frames").is_array() || luma.at("frames").empty()) {
        throw std::runtime_error("Luma report did not pass required image checks");
    }
    for (const auto* filename : {"contact_16x9.jpg", "contact_9x16.jpg", "contact_shorts_9x16.jpg"}) {
        if (!luma.at("contacts").contains(filename)) throw std::runtime_error("Luma report is missing a contact sheet");
    }
    for (const auto* track : {"16x9", "9x16", "shorts_9x16"}) {
        const bool found = std::any_of(luma.at("frames").begin(), luma.at("frames").end(), [&](const auto& frame) {
            return frame.is_object() && frame.value("track", std::string()) == track && frame.value("passed", false);
        });
        if (!found) throw std::runtime_error("Luma report is missing a passing review frame");
    }
    {
        std::ifstream input(manifest_path, std::ios::binary);
        if (!input) throw std::runtime_error("Render manifest is missing");
        input >> manifest;
    }
    if (!manifest.is_object() || manifest.value("schema_version", 0) != 1 ||
        !manifest.contains("fps") || !manifest.at("fps").is_number_integer() ||
        !manifest.contains("masters") || !manifest.at("masters").is_object()) {
        throw std::runtime_error("Render manifest is invalid");
    }
    const fs::path executable = fs::absolute(path_from_utf8(argv[0]));
    const fs::path audio_cli = executable.parent_path() /
#ifdef _WIN32
        "audio_quality_cli.exe";
#else
        "audio_quality_cli";
#endif

    ManifestJson audio = ManifestJson::object();
    ManifestJson masters = ManifestJson::object();
    for (const auto& target : kMasters) {
        const fs::path master_path = dist_dir / target.filename;
        if (!manifest.at("masters").contains(target.filename) ||
            !manifest.at("masters").at(target.filename).is_object()) {
            throw std::runtime_error("Render manifest is missing a required master");
        }
        const auto manifest_problems = validate_render_manifest_entry(
            manifest, target.filename, master_path, assets_dir, manifest.at("fps").get<int>());
        if (!manifest_problems.empty()) throw std::runtime_error("Render provenance changed before QA report creation");
        const auto& entry = manifest.at("masters").at(target.filename);
        if (!entry.contains("sha256") || !entry.at("sha256").is_string() ||
            entry.at("sha256").get<std::string>() != sha256_file(master_path)) {
            throw std::runtime_error("Master hash changed before QA report creation");
        }
        LoudnessMetrics metrics;
        const auto problems = measure_audio(audio_cli, master_path, metrics);
        if (!problems.empty()) throw std::runtime_error("Audio policy failed before QA report creation");
        audio[target.filename] = {
            {"integrated_lufs", metrics.integrated_lufs},
            {"true_peak_dbtp", metrics.true_peak_dbtp},
        };
        masters[target.filename] = {
            {"sha256", entry.at("sha256")},
            {"visual_integrity", entry.at("visual_integrity")},
        };
    }
    const ManifestJson report = {
        {"schema_version", 1},
        {"passed", true},
        {"created_at_utc", utc_timestamp()},
        {"audio_targets", {
            {"integrated_lufs", kTargetIntegratedLufs},
            {"tolerance_lu", kIntegratedLufsTolerance},
            {"max_true_peak_dbtp", kMaximumTruePeakDbtp},
        }},
        {"audio", std::move(audio)},
        {"masters", std::move(masters)},
        {"luma", std::move(luma)},
    };
    std::random_device random;
    const fs::path temporary = dist_dir / (".qa-report-" + std::to_string(random()) + ".tmp");
    try {
        {
            std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
            if (!output) throw std::runtime_error("Could not create temporary QA report");
            output << report.dump(2) << '\n';
            output.flush();
            if (!output) throw std::runtime_error("Could not write QA report");
        }
#ifdef _WIN32
        if (!MoveFileExW(temporary.c_str(), report_path.c_str(),
                         MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
            throw std::runtime_error("Could not atomically install QA report");
        }
#else
        fs::rename(temporary, report_path);
#endif
    } catch (...) {
        std::error_code ignored;
        fs::remove(temporary, ignored);
        throw;
    }
    std::cout << "[QA] Wrote passed report: " << path_to_utf8(report_path.filename()) << '\n';
}

int verify_masters(int argc, char** argv) {
    if (argc != 8) {
        throw std::runtime_error("Usage: media_qa_cli verify --dist-dir DIR --assets-dir DIR --expected-fps FPS");
    }
    fs::path dist_dir;
    fs::path assets_dir;
    int expected_fps = 30;
    for (int index = 2; index < argc; index += 2) {
        const std::string flag = argv[index];
        if (flag == "--dist-dir") dist_dir = path_from_utf8(argv[index + 1]);
        else if (flag == "--assets-dir") assets_dir = path_from_utf8(argv[index + 1]);
        else if (flag == "--expected-fps") expected_fps = parse_int(argv[index + 1], "expected FPS");
        else throw std::runtime_error("Unknown media verifier argument");
    }
    if (dist_dir.empty() || assets_dir.empty()) throw std::runtime_error("Distribution and assets directories are required");
    const fs::path executable = fs::absolute(path_from_utf8(argv[0]));
    const fs::path audio_cli = executable.parent_path() /
#ifdef _WIN32
        "audio_quality_cli.exe";
#else
        "audio_quality_cli";
#endif

    ManifestJson manifest = ManifestJson::object();
    const auto manifest_failures = read_manifest(dist_dir, manifest);
    int failures = 0;
    for (const auto& target : kMasters) {
        const fs::path path = dist_dir / target.filename;
        std::error_code error;
        const auto status = fs::symlink_status(path, error);
        if (error || fs::is_symlink(status) || !fs::is_regular_file(status)) {
            std::cerr << "[FAIL] Missing regular master: " << target.filename << '\n';
            ++failures;
            continue;
        }
        std::vector<std::string> problems;
        MediaFileSummary media;
        bool probed = false;
        try {
            media = probe_media_file(path_to_utf8(path));
            probed = true;
            const auto media_failures = validate_media_summary(media, target.width, target.height, expected_fps);
            problems.insert(problems.end(), media_failures.begin(), media_failures.end());
        } catch (const std::exception&) {
            problems.emplace_back("could not probe rendered media streams");
        }
        if (manifest_failures.empty()) {
            const auto entry_failures = validate_render_manifest_entry(
                manifest, target.filename, path, assets_dir, expected_fps);
            problems.insert(problems.end(), entry_failures.begin(), entry_failures.end());
        } else {
            problems.insert(problems.end(), manifest_failures.begin(), manifest_failures.end());
        }

        LoudnessMetrics loudness;
        const auto audio_failures = measure_audio(audio_cli, path, loudness);
        problems.insert(problems.end(), audio_failures.begin(), audio_failures.end());
        if (!problems.empty()) {
            std::ostringstream joined;
            for (std::size_t index = 0; index < problems.size(); ++index) {
                if (index != 0) joined << "; ";
                joined << problems[index];
            }
            std::cerr << "[FAIL] " << target.filename << ": " << joined.str() << '\n';
            ++failures;
            continue;
        }
        const auto audio = std::find_if(media.streams.begin(), media.streams.end(), [](const auto& stream) {
            return stream.type == "audio";
        });
        if (!probed || audio == media.streams.end()) {
            std::cerr << "[FAIL] " << target.filename << ": required stream summary is missing\n";
            ++failures;
            continue;
        }
        const auto video = std::find_if(media.streams.begin(), media.streams.end(), [](const auto& stream) {
            return stream.type == "video";
        });
        if (video == media.streams.end() || video->fps_den == 0) {
            std::cerr << "[FAIL] " << target.filename << ": video frame rate is unavailable\n";
            ++failures;
            continue;
        }
        const auto fps = static_cast<double>(video->fps_num) / static_cast<double>(video->fps_den);
        std::cout << "[OK] " << target.filename << " | " << target.width << 'x' << target.height
                  << " @ " << fps << "fps | " << media.duration_seconds << "s | "
                  << loudness.integrated_lufs << " LUFS / " << loudness.true_peak_dbtp << " dBTP\n";
    }
    return failures == 0 ? 0 : 1;
}
}  // namespace

int main(int argc, char** argv) {
    try {
        if (argc < 2) throw std::runtime_error("Usage: media_qa_cli verify ...");
        if (std::string(argv[1]) == "verify") return verify_masters(argc, argv);
        if (std::string(argv[1]) == "report") {
            write_qa_report(argc, argv);
            return 0;
        }
        throw std::runtime_error("Unknown media QA operation");
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 2;
    }
}
