#include "TtsAdapter.hpp"

#include <iostream>
#include <stdexcept>

namespace {
void expect(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}
}  // namespace

int main() {
    const auto storyboard = nlohmann::json{
        {"youtube_longform", {{"scenes", nlohmann::json::array({
            {{"scene_id", 1}, {"voiceover_text", "  Thai voiceover  "}},
            {{"scene_id", 2}, {"voiceover_text", "   "}},
        })}}},
        {"tiktok_shop_short", {{"beats", nlohmann::json::array({
            {{"beat_id", 4}, {"voiceover_text", "Short voiceover"}},
        })}}},
        {"youtube_shorts_repurpose", {{"final_cta_voiceover", "Final call to action"}}},
    };
    const auto jobs = build_tts_jobs(storyboard, "yt-voice", "short-voice", "+4%", "+10%", "+0Hz");
    expect(jobs.size() == 3, "skip blank narration and create shorts CTA job");
    expect(jobs[0].stem == "scene_01_tts" && jobs[0].text == "Thai voiceover", "trim longform narration");
    expect(jobs[0].voice == "yt-voice" && jobs[0].rate == "+4%", "apply longform voice settings");
    expect(jobs[1].stem == "beat_04_tts" && jobs[1].voice == "short-voice", "apply shortform voice settings");
    expect(jobs[2].stem == "beat_04_yt_shorts_tts", "name the repurposed shorts CTA job");

    bool rejected = false;
    try {
        (void)build_tts_jobs(nlohmann::json{
            {"youtube_longform", {{"scenes", {{{"scene_id", 0}, {"voiceover_text", "Bad ID"}}}}}},
        }, "voice", "voice", "+0%", "+0%", "+0Hz");
    } catch (const std::runtime_error&) {
        rejected = true;
    }
    expect(rejected, "reject invalid storyboard item identifiers");
    std::cout << "TTS adapter job planning tests passed\n";
}
