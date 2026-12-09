#include "ImageLuma.hpp"
#include "ProcessRunner.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <random>
#include <string>
#include <vector>

namespace fs = std::filesystem;

#include <nlohmann/json.hpp>

namespace {
int parse_int(const char* value, const char* label) {
    std::size_t consumed = 0;
    const int parsed = std::stoi(value, &consumed);
    if (consumed != std::string(value).size()) throw std::runtime_error(std::string("Invalid ") + label);
    return parsed;
}

double parse_double(const char* value, const char* label) {
    std::size_t consumed = 0;
    const double parsed = std::stod(value, &consumed);
    if (consumed != std::string(value).size() || !std::isfinite(parsed)) {
        throw std::runtime_error(std::string("Invalid ") + label);
    }
    return parsed;
}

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

void run_ffmpeg(const std::vector<std::string>& arguments) {
    auto command = arguments;
    command.insert(command.begin(), "ffmpeg");
    const auto result = run_process(command);
    if (result.timed_out) throw std::runtime_error("FFmpeg frame extraction timed out");
    if (result.exit_code != 0) throw std::runtime_error("FFmpeg frame extraction failed");
}

bool is_frame_file(const fs::directory_entry& entry) {
    const auto filename = entry.path().filename().string();
    return filename.starts_with("frame_") && entry.path().extension() == ".jpg";
}

std::size_t count_frames(const fs::path& directory) {
    std::size_t count = 0;
    for (const auto& entry : fs::directory_iterator(directory)) {
        if (is_frame_file(entry) && !entry.is_symlink() && entry.is_regular_file()) ++count;
    }
    return count;
}

void clear_known_frames(const fs::path& frames_root, const fs::path& track_dir,
                        const fs::path& contact_path) {
    std::error_code status_error;
    const auto root_status = fs::symlink_status(frames_root, status_error);
    if (status_error && status_error != std::errc::no_such_file_or_directory) {
        throw std::runtime_error("Could not inspect frames output directory");
    }
    if (!status_error && fs::is_symlink(root_status)) {
        throw std::runtime_error("Refusing a symlinked frames output directory");
    }
    fs::create_directories(frames_root);
    status_error.clear();
    const auto track_status = fs::symlink_status(track_dir, status_error);
    if (status_error && status_error != std::errc::no_such_file_or_directory) {
        throw std::runtime_error("Could not inspect review-frame track directory");
    }
    if (!status_error && (fs::exists(track_status) || fs::is_symlink(track_status))) {
        if (fs::is_symlink(track_status) || !fs::is_directory(track_status)) {
            throw std::runtime_error("Refusing an invalid review-frame track directory");
        }
        for (const auto& entry : fs::directory_iterator(track_dir)) {
            if (!is_frame_file(entry)) continue;
            if (entry.is_directory()) throw std::runtime_error("Refusing a directory named as a review frame");
            fs::remove(entry.path());
        }
    } else {
        fs::create_directories(track_dir);
    }
    status_error.clear();
    const auto contact_status = fs::symlink_status(contact_path, status_error);
    if (!status_error && (fs::exists(contact_status) || fs::is_symlink(contact_status))) {
        fs::remove(contact_path);
    }
    else if (status_error && status_error != std::errc::no_such_file_or_directory) {
        throw std::runtime_error("Could not inspect existing contact sheet");
    }
}

int extract_frames(int argc, char** argv) {
    if (argc != 5) throw std::runtime_error("Usage: image_luma_cli extract dist-dir frames-out fps");
    const fs::path dist_dir = path_from_utf8(argv[2]);
    const fs::path frames_root = path_from_utf8(argv[3]);
    const int fps = parse_int(argv[4], "frame rate");
    if (fps > 240) throw std::runtime_error("Frame rate exceeds the supported sampling limit");
    const int sample_interval = fps * 5;
    struct Target {
        const char* master;
        const char* track;
        const char* contact;
        int columns;
        int rows;
        int width;
    };
    static constexpr Target targets[] = {
        {"youtube_16x9_master.mp4", "16x9", "contact_16x9.jpg", 3, 2, 640},
        {"tiktok_shop_9x16_master.mp4", "9x16", "contact_9x16.jpg", 2, 2, 540},
        {"youtube_shorts_9x16_master.mp4", "shorts_9x16", "contact_shorts_9x16.jpg", 2, 2, 540},
    };
    int failures = 0;
    for (const auto& target : targets) {
        const auto master = dist_dir / target.master;
        const auto track_dir = frames_root / target.track;
        const auto contact = frames_root / target.contact;
        try {
            clear_known_frames(frames_root, track_dir, contact);
            const auto master_status = fs::symlink_status(master);
            if (fs::is_symlink(master_status) || !fs::is_regular_file(master_status)) {
                std::cerr << "[FAIL] Expected regular master is missing: " << target.master << '\n';
                ++failures;
                continue;
            }
            const std::string sample_filter = "select='eq(n,0)+not(mod(n," +
                std::to_string(sample_interval) + "))'";
            const std::string filter = sample_filter + ",scale=" + std::to_string(target.width) + ":-1";
            run_ffmpeg({
                "-y", "-hide_banner", "-loglevel", "error", "-i", path_to_utf8(master),
                "-vf", filter, "-fps_mode", "vfr", "-pix_fmt", "yuvj420p", "-q:v", "2",
                path_to_utf8(track_dir / "frame_%03d.jpg"),
            });
            if (count_frames(track_dir) == 0) throw std::runtime_error("No review frames were generated");
            run_ffmpeg({
                "-y", "-hide_banner", "-loglevel", "error", "-i", path_to_utf8(master),
                "-frames:v", "1", "-vf", filter + ",tile=" + std::to_string(target.columns) +
                    "x" + std::to_string(target.rows), "-pix_fmt", "yuvj420p", path_to_utf8(contact),
            });
            if (!fs::is_regular_file(contact) || fs::file_size(contact) == 0) {
                throw std::runtime_error("Contact sheet was not created");
            }
            std::cout << "[OK] Generated " << target.contact << '\n';
        } catch (const std::exception&) {
            std::cerr << "[FAIL] Frame extraction failed for " << target.master << '\n';
            ++failures;
        }
    }
    return failures == 0 ? 0 : 1;
}

int tile_report(int argc, char** argv) {
    if (argc != 7) throw std::runtime_error("Usage: image_luma_cli tile image cols rows minimum active_tiles");
    const auto image = decode_rgb_image(argv[2]);
    const int columns = parse_int(argv[3], "columns");
    const int rows = parse_int(argv[4], "rows");
    const double minimum = parse_double(argv[5], "minimum luma");
    const int active = parse_int(argv[6], "active tile count");
    if (columns <= 0 || rows <= 0 || columns > 64 || rows > 64 || active < 0) {
        throw std::runtime_error("Invalid tile grid");
    }
    const int tile_width = image.width / columns;
    const int tile_height = image.height / rows;
    if (tile_width <= 0 || tile_height <= 0) throw std::runtime_error("Tile dimensions are empty");
    const int active_count = std::clamp(active, 0, columns * rows);
    nlohmann::json tiles = nlohmann::json::array();
    for (int row = 0; row < rows; ++row) {
        for (int column = 0; column < columns; ++column) {
            const int index = row * columns + column;
            const bool occupied = index < active_count;
            const double mean = occupied
                ? mean_rgb_luma(image, column * tile_width, row * tile_height, tile_width, tile_height)
                : 0.0;
            tiles.push_back({
                {"row", row}, {"column", column},
                {"mean_luma", occupied ? nlohmann::json(mean) : nlohmann::json(nullptr)},
                {"occupied", occupied}, {"passed", !occupied || mean >= minimum},
            });
        }
    }
    std::cout << nlohmann::json{
        {"width", image.width}, {"height", image.height}, {"tiles", std::move(tiles)},
    }.dump() << '\n';
    return 0;
}

int frame_report(int argc, char** argv) {
    if (argc != 4) throw std::runtime_error("Usage: image_luma_cli frame image minimum");
    const auto image = decode_rgb_image(argv[2]);
    const double minimum = parse_double(argv[3], "minimum luma");
    const double mean = mean_rgb_luma(image, 0, 0, image.width, image.height);
    std::cout << nlohmann::json{
        {"width", image.width}, {"height", image.height},
        {"mean_luma", mean}, {"passed", mean >= minimum},
    }.dump() << '\n';
    return 0;
}

void write_json_atomic(const fs::path& destination, const nlohmann::json& report) {
    if (destination.empty()) throw std::runtime_error("Luma report output path is required");
    std::error_code error;
    const auto status = fs::symlink_status(destination, error);
    if (!error && fs::is_symlink(status)) throw std::runtime_error("Refusing symlinked luma report output");
    if (error && error != std::errc::no_such_file_or_directory) {
        throw std::runtime_error("Could not inspect luma report output");
    }
    if (!destination.parent_path().empty()) fs::create_directories(destination.parent_path());
    std::random_device random;
    fs::path temporary;
    for (int attempt = 0; attempt < 16; ++attempt) {
        temporary = destination.parent_path() /
            ("." + destination.filename().string() + "-" + std::to_string(random()) + ".tmp");
        if (!fs::exists(temporary)) break;
        temporary.clear();
    }
    if (temporary.empty()) throw std::runtime_error("Could not reserve temporary luma report output");
    try {
        {
            std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
            if (!output) throw std::runtime_error("Could not create temporary luma report");
            output << report.dump(2) << '\n';
            output.flush();
            if (!output) throw std::runtime_error("Could not write luma report");
        }
#ifdef _WIN32
        if (!MoveFileExW(temporary.c_str(), destination.c_str(),
                         MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
            throw std::runtime_error("Could not atomically install luma report");
        }
#else
        fs::rename(temporary, destination);
#endif
    } catch (...) {
        std::error_code ignored;
        fs::remove(temporary, ignored);
        throw;
    }
}

int quality_report(int argc, char** argv) {
    if (argc != 10) {
        throw std::runtime_error("Usage: image_luma_cli qa frames-dir minimum json-out fail-on-low cols16 rows16 cols9 rows9");
    }
    const fs::path frames_root = path_from_utf8(argv[2]);
    const double minimum = parse_double(argv[3], "minimum luma");
    const fs::path output_path = path_from_utf8(argv[4]);
    const bool fail_on_low = parse_int(argv[5], "fail-on-low-luma") != 0;
    const int cols16 = parse_int(argv[6], "16x9 columns");
    const int rows16 = parse_int(argv[7], "16x9 rows");
    const int cols9 = parse_int(argv[8], "9x16 columns");
    const int rows9 = parse_int(argv[9], "9x16 rows");
    if (cols16 <= 0 || rows16 <= 0 || cols9 <= 0 || rows9 <= 0 ||
        cols16 > 64 || rows16 > 64 || cols9 > 64 || rows9 > 64) {
        throw std::runtime_error("Invalid contact-sheet grid");
    }
    struct Target { const char* filename; const char* track; int columns; int rows; };
    const std::array<Target, 3> targets{{
        {"contact_16x9.jpg", "16x9", cols16, rows16},
        {"contact_9x16.jpg", "9x16", cols9, rows9},
        {"contact_shorts_9x16.jpg", "shorts_9x16", cols9, rows9},
    }};
    nlohmann::json report{{"minimum_luma", minimum}, {"contacts", nlohmann::json::object()},
                          {"frames", nlohmann::json::array()}};
    std::vector<std::string> low_luma;
    for (const auto& target : targets) {
        const auto contact_path = frames_root / target.filename;
        const auto contact_status = fs::symlink_status(contact_path);
        if (fs::is_symlink(contact_status) || !fs::is_regular_file(contact_status)) {
            std::cerr << "[TILE-LUMA] Missing expected contact sheet: " << target.filename << '\n';
            return 1;
        }
        std::vector<fs::path> frames;
        const auto track_dir = frames_root / target.track;
        const auto track_status = fs::symlink_status(track_dir);
        if (fs::is_symlink(track_status) || !fs::is_directory(track_status)) {
            std::cerr << "[TILE-LUMA] Missing extracted review frames for: " << target.track << '\n';
            return 1;
        }
        for (const auto& entry : fs::directory_iterator(track_dir)) {
            const auto filename = entry.path().filename().string();
            if (filename.starts_with("frame_") && entry.path().extension() == ".jpg" &&
                !entry.is_symlink() && entry.is_regular_file()) frames.push_back(entry.path());
        }
        std::sort(frames.begin(), frames.end());
        if (frames.empty()) {
            std::cerr << "[TILE-LUMA] Missing extracted review frames for: " << target.track << '\n';
            return 1;
        }
        const auto image = decode_rgb_image(path_to_utf8(contact_path));
        const int tile_width = image.width / target.columns;
        const int tile_height = image.height / target.rows;
        if (tile_width <= 0 || tile_height <= 0) throw std::runtime_error("Contact tile dimensions are empty");
        nlohmann::json tiles = nlohmann::json::array();
        for (int row = 0; row < target.rows; ++row) {
            for (int column = 0; column < target.columns; ++column) {
                const int index = row * target.columns + column;
                const bool occupied = static_cast<std::size_t>(index) < frames.size();
                const double mean = occupied
                    ? mean_rgb_luma(image, column * tile_width, row * tile_height, tile_width, tile_height)
                    : 0.0;
                const bool passed = !occupied || mean >= minimum;
                tiles.push_back({
                    {"row", row}, {"column", column},
                    {"mean_luma", occupied ? nlohmann::json(mean) : nlohmann::json(nullptr)},
                    {"occupied", occupied}, {"passed", passed},
                });
                if (occupied && !passed) low_luma.push_back(std::string(target.filename) + " tile " + std::to_string(index));
            }
        }
        report["contacts"][target.filename] = {
            {"width", image.width}, {"height", image.height}, {"tiles", std::move(tiles)},
        };
        for (const auto& frame_path : frames) {
            const auto frame = decode_rgb_image(path_to_utf8(frame_path));
            const double mean = mean_rgb_luma(frame, 0, 0, frame.width, frame.height);
            const bool passed = mean >= minimum;
            report["frames"].push_back({
                {"track", target.track}, {"name", frame_path.filename().string()},
                {"width", frame.width}, {"height", frame.height},
                {"mean_luma", mean}, {"passed", passed},
            });
            if (!passed) low_luma.push_back(std::string(target.track) + "/" + frame_path.filename().string());
        }
    }
    report["passed"] = low_luma.empty();
    write_json_atomic(output_path, report);
    if (!low_luma.empty()) {
        std::cerr << "[TILE-LUMA] Low-luma content detected in " << low_luma.size() << " sample(s)\n";
        return fail_on_low ? 1 : 0;
    }
    std::cout << "[TILE-LUMA] Passed.\n";
    return 0;
}
}  // namespace

int main(int argc, char** argv) {
    try {
        if (argc < 2) throw std::runtime_error("Usage: image_luma_cli {tile|frame} ...");
        const std::string operation = argv[1];
        if (operation == "extract") return extract_frames(argc, argv);
        if (operation == "tile") return tile_report(argc, argv);
        if (operation == "frame") return frame_report(argc, argv);
        if (operation == "qa") return quality_report(argc, argv);
        throw std::runtime_error("Unknown image luma operation");
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
