#pragma once

#include <algorithm>
#include <cctype>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

struct TtsJob {
    std::string stem;
    std::string text;
    std::string voice;
    std::string rate;
    std::string pitch;
};

inline std::string trim_tts_text(std::string value) {
    const auto non_space = [](unsigned char character) { return std::isspace(character) == 0; };
    const auto first = std::find_if(value.begin(), value.end(), non_space);
    const auto last = std::find_if(value.rbegin(), value.rend(), non_space).base();
    if (first >= last) return {};
    return std::string(first, last);
}

inline int tts_item_id(const nlohmann::json& item, const char* key) {
    if (!item.is_object() || !item.contains(key) || !item.at(key).is_number_integer()) {
        throw std::runtime_error(std::string("Storyboard TTS item requires integer ") + key);
    }
    const auto id = item.at(key).get<long long>();
    if (id < 1 || id > 9999) throw std::runtime_error("Storyboard TTS item identifier is out of range");
    return static_cast<int>(id);
}

inline std::string tts_text(const nlohmann::json& item, const char* key) {
    if (!item.contains(key) || item.at(key).is_null()) return {};
    if (!item.at(key).is_string()) throw std::runtime_error("Storyboard voiceover text must be a string");
    return trim_tts_text(item.at(key).get<std::string>());
}

inline std::vector<TtsJob> build_tts_jobs(
    const nlohmann::json& storyboard,
    const std::string& yt_voice,
    const std::string& short_voice,
    const std::string& yt_rate,
    const std::string& short_rate,
    const std::string& pitch) {
    if (!storyboard.is_object()) throw std::runtime_error("Storyboard root must be a JSON object");
    std::vector<TtsJob> jobs;
    const auto append_track = [&](const char* track, const char* items_key,
                                  const char* id_key, const char* prefix,
                                  const std::string& voice, const std::string& rate) {
        if (!storyboard.contains(track)) return;
        const auto& section = storyboard.at(track);
        if (!section.is_object() || !section.contains(items_key)) return;
        const auto& items = section.at(items_key);
        if (!items.is_array()) throw std::runtime_error("Storyboard TTS track items must be an array");
        for (const auto& item : items) {
            const int id = tts_item_id(item, id_key);
            const auto text = tts_text(item, "voiceover_text");
            if (text.empty()) continue;
            jobs.push_back({std::string(prefix) + (id < 10 ? "0" : "") + std::to_string(id) + "_tts",
                            text, voice, rate, pitch});
        }
    };
    append_track("youtube_longform", "scenes", "scene_id", "scene_", yt_voice, yt_rate);
    append_track("tiktok_shop_short", "beats", "beat_id", "beat_", short_voice, short_rate);

    if (storyboard.contains("tiktok_shop_short") && storyboard.at("tiktok_shop_short").is_object()) {
        const auto& section = storyboard.at("tiktok_shop_short");
        if (section.contains("beats") && section.at("beats").is_array() && !section.at("beats").empty()) {
            const int id = tts_item_id(section.at("beats").back(), "beat_id");
            std::string text;
            if (storyboard.contains("youtube_shorts_repurpose") &&
                storyboard.at("youtube_shorts_repurpose").is_object()) {
                text = tts_text(storyboard.at("youtube_shorts_repurpose"), "final_cta_voiceover");
            }
            if (!text.empty()) {
                jobs.push_back({"beat_" + (id < 10 ? std::string("0") : std::string()) +
                                    std::to_string(id) + "_yt_shorts_tts",
                                text, short_voice, short_rate, pitch});
            }
        }
    }
    std::set<std::string> stems;
    for (const auto& job : jobs) {
        if (!stems.insert(job.stem).second) throw std::runtime_error("Storyboard has duplicate TTS output identifiers");
    }
    return jobs;
}
