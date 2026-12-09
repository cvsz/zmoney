#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace media_pipeline {
namespace fs = std::filesystem;

struct Options {
    fs::path storyboard = "storyboard_th.json";
    fs::path assets_dir = "assets";
    fs::path dist_dir = "dist";
    fs::path frames_out = "/tmp/thai_video_frames";
    fs::path font;
    fs::path background_music;
    std::string python = "python3";
    std::string voice = "th-TH-PremwadeeNeural";
    int fps = 30;
    bool no_hardware = false;
    bool overwrite_tts = false;
    bool qa_only = false;
};

struct Step {
    std::string label;
    std::vector<std::string> arguments;
};

inline std::string path_to_utf8(const fs::path& path) {
    const auto encoded = path.u8string();
    return {reinterpret_cast<const char*>(encoded.data()), encoded.size()};
}

inline std::string executable_name(const char* stem) {
#ifdef _WIN32
    return std::string(stem) + ".exe";
#else
    return stem;
#endif
}

inline std::vector<Step> build_pipeline(const Options& options, const fs::path& binary_dir) {
    const auto executable = [&](const char* stem) {
        return path_to_utf8(binary_dir / executable_name(stem));
    };
    const auto storyboard = path_to_utf8(options.storyboard);
    const auto assets = path_to_utf8(options.assets_dir);
    const auto dist = path_to_utf8(options.dist_dir);
    const auto frames = path_to_utf8(options.frames_out);
    std::vector<Step> steps;

    std::vector<std::string> tts{
        executable("tts_adapter"), "--storyboard", storyboard,
        "--assets-dir", assets, "--voice", options.voice, "--python", options.python,
    };
    if (options.overwrite_tts) tts.emplace_back("--overwrite");
    steps.push_back({"Synthesize TTS voice tracks", std::move(tts)});

    std::vector<std::string> render{
        executable("render_thai_video"), "--storyboard", storyboard,
        "--assets-dir", assets, "--out-dir", dist, "--fps", std::to_string(options.fps),
    };
    if (!options.font.empty()) render.insert(render.end(), {"--font", path_to_utf8(options.font)});
    if (!options.background_music.empty()) {
        render.insert(render.end(), {"--bg-music", path_to_utf8(options.background_music)});
    }
    if (options.no_hardware) render.emplace_back("--no-hw");
    steps.push_back({"Render all master formats", std::move(render)});

    for (const auto* filename : {
             "youtube_16x9_master.mp4", "tiktok_shop_9x16_master.mp4", "youtube_shorts_9x16_master.mp4"}) {
        steps.push_back({"Normalize master audio", {
            executable("audio_quality_cli"), "normalize", path_to_utf8(options.dist_dir / filename),
        }});
    }

    steps.push_back({"Verify master streams and provenance", {
        executable("media_qa_cli"), "verify", "--dist-dir", dist,
        "--assets-dir", assets, "--expected-fps", std::to_string(options.fps),
    }});
    steps.push_back({"Extract contact sheets and review frames", {
        executable("image_luma_cli"), "extract", dist, frames, std::to_string(options.fps),
    }});
    steps.push_back({"Enforce contact-sheet and frame luma", {
        executable("image_luma_cli"), "qa", frames, "12", path_to_utf8(options.dist_dir / "luma_report.json"),
        "1", "3", "2", "2", "2",
    }});
    steps.push_back({"Write passed technical QA report", {
        executable("media_qa_cli"), "report", "--dist-dir", dist, "--assets-dir", assets,
    }});
    if (options.qa_only) steps.erase(steps.begin(), steps.begin() + 5);
    return steps;
}

}  // namespace media_pipeline
