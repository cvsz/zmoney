#include "RenderManifest.hpp"

#include <cstdlib>
#include <fstream>
#include <iostream>

namespace fs = std::filesystem;

static void expect(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "[FAIL] " << message << '\n';
        std::exit(1);
    }
}

int main() {
    const auto root = fs::temp_directory_path() / "zmoney-cpp-manifest-test";
    fs::remove_all(root);
    fs::create_directories(root / "assets");
    fs::create_directories(root / "dist");
    {
        std::ofstream(root / "assets" / "scene_01.jpg", std::ios::binary) << "approved-image";
        std::ofstream(root / "dist" / "youtube_16x9_master.mp4", std::ios::binary) << "encoded-master";
    }

    const ManifestJson storyboard = {
        {"youtube_longform", {{"scenes", ManifestJson::array({{{"scene_id", 1}}})}}},
    };
    const std::vector<RenderManifestTrack> tracks = {
        {"youtube_16x9_master.mp4", "youtube_longform", "scenes", "scene", "scene_id"},
    };
    const auto output = write_render_manifest(storyboard, root / "assets", root / "dist", 30, tracks);
    expect(fs::is_regular_file(output), "write manifest to dist");
    const auto manifest = ManifestJson::parse(std::ifstream(output));
    expect(manifest.at("schema_version") == 1, "preserve manifest schema version");
    expect(manifest.at("fps") == 30, "record render frame rate");
    const auto& entry = manifest.at("masters").at("youtube_16x9_master.mp4");
    expect(entry.at("visual_integrity") == "asset_backed", "certify source-backed visuals");
    expect(entry.at("scene_count") == 1, "record scene count");
    expect(entry.at("visual_assets").at(0).at("name") == "scene_01.jpg", "record visual asset name");
    expect(entry.at("sha256").get<std::string>().size() == 64, "record master SHA-256");
    expect(entry.at("visual_assets").at(0).at("sha256").get<std::string>().size() == 64,
           "record visual asset SHA-256");
    expect(validate_render_manifest_entry(
               manifest, "youtube_16x9_master.mp4", root / "dist" / "youtube_16x9_master.mp4",
               root / "assets", 30).empty(),
           "accept master and visual hashes from the generated manifest");
    expect(!validate_render_manifest_entry(
                manifest, "youtube_16x9_master.mp4", root / "dist" / "youtube_16x9_master.mp4",
                root / "assets", 24).empty(),
           "reject render manifest with a mismatched frame rate");
    {
        std::ofstream(root / "assets" / "scene_01.jpg", std::ios::binary | std::ios::trunc) << "changed-image";
    }
    const auto changed_asset = validate_render_manifest_entry(
        manifest, "youtube_16x9_master.mp4", root / "dist" / "youtube_16x9_master.mp4",
        root / "assets", 30);
    expect(!changed_asset.empty(), "reject visual asset changed after render");

    fs::remove_all(root);
}
