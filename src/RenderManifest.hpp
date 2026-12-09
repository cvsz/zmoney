#pragma once

#include <array>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <memory>
#include <random>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#include <nlohmann/json.hpp>

extern "C" {
#include <libavutil/sha.h>
#include <libavutil/mem.h>
}

using ManifestJson = nlohmann::json;

struct RenderManifestTrack {
    std::string filename;
    std::string section_key;
    std::string items_key;
    std::string stem_prefix;
    std::string id_key;
};

inline std::string sha256_file(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary);
    if (!input) throw std::runtime_error("Could not open file for hashing: " + path.string());
    std::unique_ptr<AVSHA, decltype(&av_free)> sha(av_sha_alloc(), &av_free);
    if (!sha || av_sha_init(sha.get(), 256) < 0) {
        throw std::runtime_error("Could not initialize SHA-256 digest");
    }
    std::array<uint8_t, 1024 * 1024> buffer{};
    while (input) {
        input.read(reinterpret_cast<char*>(buffer.data()), static_cast<std::streamsize>(buffer.size()));
        const auto count = input.gcount();
        if (count > 0) av_sha_update(sha.get(), buffer.data(), static_cast<unsigned int>(count));
    }
    if (!input.eof()) throw std::runtime_error("Could not read file for hashing: " + path.string());
    std::array<uint8_t, 32> digest{};
    av_sha_final(sha.get(), digest.data());
    std::ostringstream output;
    output << std::hex << std::setfill('0');
    for (const auto byte : digest) output << std::setw(2) << static_cast<unsigned int>(byte);
    return output.str();
}

inline std::vector<std::string> validate_render_manifest_entry(
    const ManifestJson& manifest,
    const std::string& filename,
    const std::filesystem::path& video_path,
    const std::filesystem::path& assets_dir,
    int expected_fps) {
    std::vector<std::string> failures;
    if (!manifest.is_object() || manifest.value("schema_version", 0) != 1) {
        failures.emplace_back("render manifest is missing or has an unsupported schema");
        return failures;
    }
    if (manifest.value("fps", 0) != expected_fps) {
        failures.emplace_back("render manifest FPS does not match expected " + std::to_string(expected_fps));
    }
    if (!manifest.contains("masters") || !manifest.at("masters").is_object() ||
        !manifest.at("masters").contains(filename) || !manifest.at("masters").at(filename).is_object()) {
        failures.emplace_back("render manifest has no entry for this master");
        return failures;
    }
    const auto& entry = manifest.at("masters").at(filename);
    if (entry.value("visual_integrity", std::string()) != "asset_backed") {
        failures.emplace_back("render manifest does not certify source-asset-backed visuals");
    }
    if (!entry.contains("visual_assets") || !entry.at("visual_assets").is_array() ||
        entry.at("visual_assets").empty()) {
        failures.emplace_back("render manifest has no scene visual assets");
    } else if (!entry.contains("scene_count") || !entry.at("scene_count").is_number_integer() ||
               entry.at("scene_count").get<std::size_t>() != entry.at("visual_assets").size()) {
        failures.emplace_back("render manifest scene count does not match visual asset count");
    }
    try {
        if (!entry.contains("sha256") || !entry.at("sha256").is_string() ||
            entry.at("sha256").get<std::string>() != sha256_file(video_path)) {
            failures.emplace_back("master hash does not match render manifest");
        }
    } catch (const std::exception&) {
        failures.emplace_back("master could not be hashed");
    }

    const auto assets_root = std::filesystem::weakly_canonical(assets_dir);
    const auto& visuals = entry.contains("visual_assets") && entry.at("visual_assets").is_array()
        ? entry.at("visual_assets") : ManifestJson::array();
    for (const auto& visual : visuals) {
        if (!visual.is_object()) {
            failures.emplace_back("render manifest contains an invalid visual asset entry");
            continue;
        }
        if (!visual.contains("name") || !visual.at("name").is_string()) {
            failures.emplace_back("render manifest contains an invalid visual asset path");
            continue;
        }
        const auto name = visual.at("name").get<std::string>();
        const std::filesystem::path relative_name(name);
        if (name.empty() || relative_name.filename() != relative_name || name == "." || name == "..") {
            failures.emplace_back("render manifest contains an invalid visual asset path");
            continue;
        }
        const auto asset_path = assets_root / relative_name;
        try {
            if (!std::filesystem::is_regular_file(asset_path) ||
                std::filesystem::weakly_canonical(asset_path).parent_path() != assets_root) {
                failures.emplace_back("visual asset is missing or outside assets directory: " + name);
            } else if (!visual.contains("sha256") || !visual.at("sha256").is_string() ||
                       visual.at("sha256").get<std::string>() != sha256_file(asset_path)) {
                failures.emplace_back("visual asset hash changed since render: " + name);
            }
        } catch (const std::exception&) {
            failures.emplace_back("visual asset could not be hashed: " + name);
        }
    }
    return failures;
}

inline std::filesystem::path find_manifest_visual(const std::filesystem::path& assets_root, const std::string& stem) {
    static const std::vector<std::string> extensions = {
        ".mp4", ".mov", ".mkv", ".png", ".jpg", ".jpeg", ".webp"};
    for (const auto& extension : extensions) {
        const auto candidate = assets_root / (stem + extension);
        if (std::filesystem::is_regular_file(candidate)) {
            if (std::filesystem::weakly_canonical(candidate).parent_path() != std::filesystem::weakly_canonical(assets_root)) {
                throw std::runtime_error("Visual asset resolves outside assets directory: " + stem);
            }
            return candidate;
        }
    }
    throw std::runtime_error("Required visual asset missing: " + stem);
}

inline ManifestJson build_render_manifest(
    const ManifestJson& storyboard,
    const std::filesystem::path& assets_dir,
    const std::filesystem::path& dist_dir,
    int fps,
    const std::vector<RenderManifestTrack>& tracks) {
    const auto assets_root = std::filesystem::weakly_canonical(assets_dir);
    const auto output_root = std::filesystem::weakly_canonical(dist_dir);
    ManifestJson masters = ManifestJson::object();
    for (const auto& track : tracks) {
        const auto section = storyboard.find(track.section_key);
        if (section == storyboard.end() || !section->is_object()) continue;
        const auto entries = section->find(track.items_key);
        if (entries == section->end() || !entries->is_array() || entries->empty()) continue;

        const auto video_path = output_root / track.filename;
        if (std::filesystem::weakly_canonical(video_path).parent_path() != output_root || !std::filesystem::is_regular_file(video_path)) {
            throw std::runtime_error("Rendered master missing or outside output directory: " + track.filename);
        }
        ManifestJson visuals = ManifestJson::array();
        for (const auto& entry : *entries) {
            if (!entry.contains(track.id_key)) throw std::runtime_error("Storyboard item is missing its media ID");
            const int item_id = entry.at(track.id_key).get<int>();
            std::ostringstream stem;
            stem << track.stem_prefix << '_' << std::setw(2) << std::setfill('0') << item_id;
            const auto asset = find_manifest_visual(assets_root, stem.str());
            visuals.push_back({{"name", asset.filename().string()}, {"sha256", sha256_file(asset)}});
        }
        masters[track.filename] = {
            {"sha256", sha256_file(video_path)},
            {"scene_count", entries->size()},
            {"visual_integrity", "asset_backed"},
            {"visual_assets", std::move(visuals)},
        };
    }
    if (masters.empty()) throw std::runtime_error("Renderer produced no track masters");
    return {{"schema_version", 1}, {"fps", fps}, {"masters", std::move(masters)}};
}

inline std::filesystem::path write_render_manifest(
    const ManifestJson& storyboard,
    const std::filesystem::path& assets_dir,
    const std::filesystem::path& dist_dir,
    int fps,
    const std::vector<RenderManifestTrack>& tracks) {
    std::filesystem::create_directories(dist_dir);
    const auto root = std::filesystem::weakly_canonical(dist_dir);
    const auto manifest = build_render_manifest(storyboard, assets_dir, root, fps, tracks);
    std::random_device random;
    const auto temporary = root / (".render-manifest-" + std::to_string(random()) + ".tmp");
    const auto destination = root / "render_manifest.json";
    try {
        {
            std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
            if (!output) throw std::runtime_error("Could not create temporary render manifest");
            output << manifest.dump(2) << '\n';
            output.flush();
            if (!output) throw std::runtime_error("Could not write render manifest");
        }
#ifdef _WIN32
        if (!MoveFileExW(temporary.c_str(), destination.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
            throw std::runtime_error("Could not atomically replace render manifest (Windows error " +
                                     std::to_string(GetLastError()) + ")");
        }
#else
        std::error_code error;
        std::filesystem::rename(temporary, destination, error);
        if (error) throw std::filesystem::filesystem_error("Could not atomically replace render manifest", temporary, destination, error);
#endif
    } catch (...) {
        std::error_code ignored;
        std::filesystem::remove(temporary, ignored);
        throw;
    }
    return destination;
}
