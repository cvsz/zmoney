#include "MediaPipeline.hpp"

#include <cassert>
#include <string>

int main() {
    media_pipeline::Options options;
    options.storyboard = "reviewed storyboard.json";
    options.assets_dir = "assets/demo";
    options.dist_dir = "output/demo";
    options.frames_out = "review frames";
    options.font = "font.ttf";
    options.background_music = "music.wav";
    options.python = "python-test";
    options.voice = "th-TH-TestVoice";
    options.fps = 24;
    options.no_hardware = true;
    options.overwrite_tts = true;

    const auto steps = media_pipeline::build_pipeline(options, "build");
    assert(steps.size() == 9);
    assert(steps[0].arguments[0] == "build/tts_adapter");
    assert(steps[0].arguments[1] == "--storyboard");
    assert(steps[0].arguments[2] == "reviewed storyboard.json");
    assert(steps[0].arguments[7] == "--python");
    assert(steps[0].arguments[8] == "python-test");
    assert(steps[0].arguments.back() == "--overwrite");

    assert(steps[1].arguments[0] == "build/render_thai_video");
    assert(steps[1].arguments[2] == "reviewed storyboard.json");
    assert(steps[1].arguments[6] == "output/demo");
    assert(steps[1].arguments.back() == "--no-hw");

    assert(steps[2].arguments[0] == "build/audio_quality_cli");
    assert(steps[2].arguments[1] == "normalize");
    assert(steps[4].arguments[2] == "output/demo/youtube_shorts_9x16_master.mp4");
    assert(steps[5].arguments[0] == "build/media_qa_cli");
    assert(steps[5].arguments[1] == "verify");
    assert(steps[6].arguments[0] == "build/image_luma_cli");
    assert(steps[6].arguments[1] == "extract");
    assert(steps[7].arguments[1] == "qa");
    assert(steps[7].arguments[4] == "output/demo/luma_report.json");
    assert(steps[7].arguments[5] == "1");
    assert(steps[8].arguments[0] == "build/media_qa_cli");
    assert(steps[8].arguments[1] == "report");

    options.no_hardware = false;
    options.overwrite_tts = false;
    options.background_music.clear();
    const auto defaults = media_pipeline::build_pipeline(options, "bin");
    assert(defaults[0].arguments.back() != "--overwrite");
    assert(defaults[1].arguments.back() != "--no-hw");
    assert(defaults[1].arguments[1] == "--storyboard");
    for (const auto& argument : defaults[1].arguments) assert(argument != "--bg-music");

    options.qa_only = true;
    const auto qa = media_pipeline::build_pipeline(options, "bin");
    assert(qa.size() == 4);
    assert(qa.front().arguments[1] == "verify");
    assert(qa.back().arguments[1] == "report");
}
