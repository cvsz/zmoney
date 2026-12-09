#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "AudioFileReader.hpp"
#include "BackgroundMusicDucker.hpp"
#include "CrossDissolve.hpp"
#include "GpuDeviceContext.hpp"
#include "KenBurns.hpp"
#include "Mp4BrollReader.hpp"
#include "Mp4VideoGenerator.hpp"
#include "MediaQuality.hpp"
#include "RenderManifest.hpp"
#include "RenderSettings.hpp"
#include "SubtitleOverlayRenderer.hpp"

namespace fs = std::filesystem;
using json = nlohmann::json;

struct CliOptions {
    fs::path storyboard_path = "storyboard_th.json";
    fs::path assets_dir = "assets";
    fs::path out_dir = "dist";
    fs::path font_path = "/usr/share/fonts/truetype/noto/NotoSansThai-Bold.ttf";
    std::optional<fs::path> bg_music_path;
    int fps = 30;
    double dissolve_sec = 0.40;
    double tail_pad_sec = 0.25;
    bool enable_hw = RenderSettings{}.use_hardware;
    bool render_yt = true;
    bool render_tt = true;
    bool render_yt_shorts = true;
};

struct RenderStats {
    std::string track_name;
    fs::path output_file;
    int width = 0;
    int height = 0;
    int fps = 0;
    size_t scene_count = 0;
    size_t still_image_scenes = 0;
    int64_t total_frames = 0;
    double media_duration_sec = 0.0;
    double wall_time_sec = 0.0;
    double render_fps = 0.0;
    double realtime_factor = 0.0;
    uintmax_t output_bytes = 0;
};

struct PreparedScene {
    int id = 0;
    std::string visual_stem;
    std::string audio_stem;
    std::optional<fs::path> visual_path;
    fs::path audio_path;
    std::string caption_utf8;
    std::vector<int16_t> pcm_s16;
    double speech_dur_sec = 0.0;
    double total_dur_sec = 0.0;
    KenBurnsSpec kb_spec;
};

static void print_usage(const char* prog) {
    std::cout << "Usage: " << prog << " [options]\n"
              << "  --storyboard <path>   Input Thai storyboard JSON (default: storyboard_th.json)\n"
              << "  --assets-dir <dir>    Directory with scene_XX / beat_XX media & TTS files\n"
              << "  --out-dir <dir>       Output directory for MP4 masters (default: dist)\n"
              << "  --font <path>         Thai/Latin TTF/OTF font path\n"
              << "  --bg-music <path>     Optional looping background music WAV/MP3\n"
              << "  --fps <int>           Target output FPS (default: 30)\n"
              << "  --dissolve <sec>      Cross-dissolve overlap seconds (default: 0.40)\n"
              << "  --hw                   Opt in to CUDA/VAAPI GPU decode & encode (CPU/RAM is default)\n"
              << "  --no-hw                Force CPU/RAM decode & encode\n"
              << "  --yt-only             Render only 16:9 YouTube Long-Form master\n"
              << "  --tt-only             Render only 9:16 TikTok Shop master\n"
              << "  --shorts-only         Render only 9:16 YouTube Shorts master\n"
              << "  --no-shorts           Skip 9:16 YouTube Shorts repurpose render\n";
}

static CliOptions parse_args(int argc, char** argv) {
    CliOptions opts;
    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        auto next_val = [&](const std::string& flag) -> std::string {
            if (i + 1 >= argc) throw std::runtime_error("Missing value for " + flag);
            return argv[++i];
        };

        if (arg == "--storyboard") opts.storyboard_path = next_val(arg);
        else if (arg == "--assets-dir") opts.assets_dir = next_val(arg);
        else if (arg == "--out-dir") opts.out_dir = next_val(arg);
        else if (arg == "--font") opts.font_path = next_val(arg);
        else if (arg == "--bg-music") opts.bg_music_path = next_val(arg);
        else if (arg == "--fps") opts.fps = std::stoi(next_val(arg));
        else if (arg == "--dissolve") opts.dissolve_sec = std::stod(next_val(arg));
        else if (arg == "--hw") opts.enable_hw = true;
        else if (arg == "--no-hw") opts.enable_hw = false;
        else if (arg == "--yt-only") {
            opts.render_yt = true;
            opts.render_tt = false;
            opts.render_yt_shorts = false;
        } else if (arg == "--tt-only") {
            opts.render_yt = false;
            opts.render_tt = true;
            opts.render_yt_shorts = false;
        } else if (arg == "--shorts-only") {
            opts.render_yt = false;
            opts.render_tt = false;
            opts.render_yt_shorts = true;
        } else if (arg == "--no-shorts") {
            opts.render_yt_shorts = false;
        } else if (arg == "-h" || arg == "--help") {
            print_usage(argv[0]);
            std::exit(0);
        } else {
            throw std::runtime_error("Unknown argument: " + arg);
        }
    }
    return opts;
}

static std::optional<fs::path> find_visual_asset(const fs::path& dir, const std::string& stem) {
    const std::vector<std::string> exts = {".mp4", ".mov", ".mkv", ".png", ".jpg", ".jpeg", ".webp"};
    for (const auto& ext : exts) {
        fs::path p = dir / (stem + ext);
        if (fs::exists(p) && fs::is_regular_file(p)) return p;
    }
    return std::nullopt;
}

static fs::path find_audio_asset_with_fallback(const fs::path& dir,
                                               const std::string& primary_stem,
                                               const std::string& fallback_stem) {
    const std::vector<std::string> suffixes = {"_tts.mp3", "_tts.wav", ".mp3", ".wav", ".aac", ".m4a"};

    for (const auto& suf : suffixes) {
        fs::path p = dir / (primary_stem + suf);
        if (fs::exists(p) && fs::is_regular_file(p)) return p;
    }

    if (!fallback_stem.empty() && fallback_stem != primary_stem) {
        for (const auto& suf : suffixes) {
            fs::path p = dir / (fallback_stem + suf);
            if (fs::exists(p) && fs::is_regular_file(p)) {
                std::cerr << "[WARN] Dedicated audio '" << primary_stem
                          << "_tts.*' not found; falling back to '" << p.filename().string() << "'\n";
                return p;
            }
        }
    }

    throw std::runtime_error("Missing TTS audio file for '" + primary_stem + "' in " + dir.string());
}

static KenBurnsSpec alternating_ken_burns(size_t index, double duration_sec) {
    switch (index % 3) {
        case 0:
            return KenBurnsSpec{{1.00f, -0.22f, 0.0f}, {1.15f,  0.22f, 0.0f}, duration_sec, true};
        case 1:
            return KenBurnsSpec{{1.15f,  0.20f, -0.10f}, {1.00f, -0.15f, 0.10f}, duration_sec, true};
        default:
            return KenBurnsSpec{{1.02f,  0.00f, -0.18f}, {1.16f,  0.00f, 0.18f}, duration_sec, true};
    }
}

static json build_youtube_shorts_beats(const json& sb) {
    json beats = sb.at("tiktok_shop_short").at("beats");
    if (!beats.is_array() || beats.empty()) {
        throw std::runtime_error("tiktok_shop_short.beats is empty; cannot build YouTube Shorts track");
    }

    const auto& repurpose = sb.at("youtube_shorts_repurpose");
    json& last_beat = beats.back();

    const int last_id = last_beat.at("beat_id").get<int>();
    char override_stem[48];
    std::snprintf(override_stem, sizeof(override_stem), "beat_%02d_yt_shorts", last_id);

    last_beat["audio_stem_override"] = std::string(override_stem);
    last_beat["voiceover_text"] = repurpose.at("final_cta_voiceover").get<std::string>();
    last_beat["on_screen_text"] = repurpose.at("final_cta_on_screen").get<std::string>();

    return beats;
}

static RenderStats render_track(const std::string& track_name,
                                const json& items_json,
                                const std::string& stem_prefix,
                                const std::string& id_key,
                                const std::string& text_key,
                                const std::string& disclosure_banner,
                                int bottom_caption_margin_px,
                                const fs::path& output_mp4,
                                int width,
                                int height,
                                const CliOptions& opts,
                                AVBufferRef* shared_hw_device_ctx) {
    const auto t_start = std::chrono::steady_clock::now();

    if (!items_json.is_array() || items_json.empty()) {
        throw std::runtime_error("Track '" + track_name + "' has no scenes/beats in storyboard JSON");
    }

    int master_rate = 0;
    int master_ch = 0;
    std::vector<PreparedScene> scenes;
    scenes.reserve(items_json.size());

    for (const auto& item : items_json) {
        const int item_id = item.at(id_key).get<int>();
        char stem_buf[32];
        std::snprintf(stem_buf, sizeof(stem_buf), "%s_%02d", stem_prefix.c_str(), item_id);
        if (!find_visual_asset(opts.assets_dir, stem_buf)) {
            throw std::runtime_error("Missing required visual asset for '" + std::string(stem_buf) +
                                     "' in " + opts.assets_dir.string());
        }
    }

    for (size_t i = 0; i < items_json.size(); ++i) {
        const auto& item = items_json[i];
        PreparedScene ps;
        ps.id = item.at(id_key).get<int>();

        char stem_buf[32];
        std::snprintf(stem_buf, sizeof(stem_buf), "%s_%02d", stem_prefix.c_str(), ps.id);
        ps.visual_stem = stem_buf;
        ps.audio_stem = item.value("audio_stem_override", ps.visual_stem);

        ps.visual_path = find_visual_asset(opts.assets_dir, ps.visual_stem);
        ps.audio_path = find_audio_asset_with_fallback(opts.assets_dir, ps.audio_stem, ps.visual_stem);
        ps.caption_utf8 = item.value(text_key, item.value("voiceover_text", ""));

        AudioFileReader a_reader(ps.audio_path.string());
        if (i == 0) {
            master_rate = a_reader.sample_rate();
            master_ch = a_reader.channels();
        } else if (a_reader.sample_rate() != master_rate || a_reader.channels() != master_ch) {
            throw std::runtime_error(
                "Sample rate/channel mismatch in " + ps.audio_path.string() +
                " (expected " + std::to_string(master_rate) + "Hz / " + std::to_string(master_ch) + "ch)");
        }

        ps.pcm_s16 = a_reader.read_all_pcm_s16(&ps.speech_dur_sec);
        const size_t pad_samples = static_cast<size_t>(std::llround(opts.tail_pad_sec * master_rate));
        ps.pcm_s16.resize(ps.pcm_s16.size() + pad_samples * static_cast<size_t>(master_ch), 0);

        const size_t total_samples = ps.pcm_s16.size() / static_cast<size_t>(master_ch);
        ps.total_dur_sec = static_cast<double>(total_samples) / static_cast<double>(master_rate);
        ps.kb_spec = alternating_ken_burns(i, ps.total_dur_sec);

        scenes.push_back(std::move(ps));
    }

    fs::create_directories(output_mp4.parent_path());
    Mp4VideoGenerator gen(
        output_mp4.string(), width, height, opts.fps,
        master_rate, master_ch, AV_SAMPLE_FMT_S16, shared_hw_device_ctx);

    const unsigned int font_px = (width < height) ? 58 : 48;
    SubtitleOverlayRenderer sub_renderer(opts.font_path.string(), font_px);

    std::unique_ptr<BackgroundMusicDucker> ducker;
    if (opts.bg_music_path && fs::exists(*opts.bg_music_path)) {
        DuckingConfig dcfg;
        dcfg.idle_gain_db = -15.0f;
        dcfg.ducked_gain_db = -28.0f;
        dcfg.threshold_dbfs = -35.0f;
        dcfg.attack_ms = 12.0f;
        dcfg.release_ms = 340.0f;
        ducker = std::make_unique<BackgroundMusicDucker>(
            opts.bg_music_path->string(), master_rate, master_ch, dcfg);
    }

    const int stride = width * 3;
    const size_t frame_bytes = static_cast<size_t>(height) * stride;
    std::vector<uint8_t> work_rgb(frame_bytes);

    RenderStats stats;
    stats.track_name = track_name;
    stats.output_file = output_mp4;
    stats.width = width;
    stats.height = height;
    stats.fps = opts.fps;
    stats.scene_count = scenes.size();

    auto open_scene_reader = [&](const PreparedScene& sc, bool count_stats) -> std::unique_ptr<Mp4BrollReader> {
        if (!sc.visual_path) {
            throw std::runtime_error("Missing required visual asset for '" + sc.visual_stem + "'");
        }
        auto reader = std::make_unique<Mp4BrollReader>(
            sc.visual_path->string(), width, height, sc.total_dur_sec, shared_hw_device_ctx);
        reader->set_ken_burns(sc.kb_spec);
        if (count_stats && reader->is_still_image()) {
            stats.still_image_scenes++;
        }
        return reader;
    };

    double global_time_sec = 0.0;

    for (size_t s = 0; s < scenes.size(); ++s) {
        auto curr_reader = open_scene_reader(scenes[s], true);
        const bool has_next = (s + 1 < scenes.size());
        std::unique_ptr<Mp4BrollReader> next_reader;
        if (has_next) {
            next_reader = open_scene_reader(scenes[s + 1], false);
        }

        const size_t total_scene_samples = scenes[s].pcm_s16.size() / static_cast<size_t>(master_ch);
        const int total_scene_frames = std::max(1, static_cast<int>(std::llround(scenes[s].total_dur_sec * opts.fps)));

        const int dissolve_frames = has_next
            ? std::min(total_scene_frames / 2, static_cast<int>(std::llround(opts.dissolve_sec * opts.fps)))
            : 0;
        const int dissolve_start_frame = total_scene_frames - dissolve_frames;

        const double prev_overlap_sec = (s > 0) ? opts.dissolve_sec : 0.0;
        size_t sample_cursor = 0;

        for (int f = 0; f < total_scene_frames; ++f) {
            const double scene_t = static_cast<double>(f) / static_cast<double>(opts.fps);
            const double visual_t = prev_overlap_sec + scene_t;

            const uint8_t* ptr_a = nullptr;
            if (curr_reader) {
                ptr_a = curr_reader->frame_at_time(visual_t);
            }

            if (has_next && f >= dissolve_start_frame && dissolve_frames > 0) {
                const int trans_idx = f - dissolve_start_frame;
                const double next_t = static_cast<double>(trans_idx) / static_cast<double>(opts.fps);

                const uint8_t* ptr_b = nullptr;
                if (next_reader) {
                    ptr_b = next_reader->frame_at_time(next_t);
                }

                const float linear_alpha = static_cast<float>(trans_idx + 1) / static_cast<float>(dissolve_frames);
                blend_rgb24_cross_dissolve(
                    ptr_a, ptr_b, work_rgb.data(), frame_bytes, smoothstep_alpha(linear_alpha));
            } else {
                std::memcpy(work_rgb.data(), ptr_a, frame_bytes);
            }

            if (global_time_sec < 5.0 && !disclosure_banner.empty()) {
                sub_renderer.draw_centered_caption(
                    work_rgb.data(), width, height, stride,
                    disclosure_banner,
                    height - ((width < height) ? 170 : 95),
                    {255, 230, 100},
                    {0, 0, 0},
                    0.72f,
                    (width < height) ? 70 : 120);
            }

            if (!scenes[s].caption_utf8.empty() && scene_t <= scenes[s].speech_dur_sec) {
                sub_renderer.draw_centered_caption(
                    work_rgb.data(), width, height, stride,
                    scenes[s].caption_utf8,
                    bottom_caption_margin_px,
                    {255, 255, 255},
                    {0, 0, 0},
                    0.65f,
                    (width < height) ? 90 : 160);
            }

            gen.write_rgb_frame(work_rgb.data(), stride);

            size_t target_cursor = static_cast<size_t>(
                std::llround((static_cast<double>(f + 1) / opts.fps) * master_rate));
            if (f == total_scene_frames - 1 || target_cursor > total_scene_samples) {
                target_cursor = total_scene_samples;
            }

            if (target_cursor > sample_cursor) {
                const int count = static_cast<int>(target_cursor - sample_cursor);
                const size_t start_scalar = sample_cursor * static_cast<size_t>(master_ch);
                const size_t num_scalars = static_cast<size_t>(count) * static_cast<size_t>(master_ch);

                if (ducker) {
                    std::vector<int16_t> mixed_pcm(
                        scenes[s].pcm_s16.begin() + static_cast<std::ptrdiff_t>(start_scalar),
                        scenes[s].pcm_s16.begin() + static_cast<std::ptrdiff_t>(start_scalar + num_scalars));
                    ducker->mix_in_place(mixed_pcm);
                    gen.write_pcm_s16(mixed_pcm.data(), count);
                } else {
                    gen.write_pcm_s16(scenes[s].pcm_s16.data() + start_scalar, count);
                }
                sample_cursor = target_cursor;
            }

            stats.total_frames++;
            global_time_sec += 1.0 / static_cast<double>(opts.fps);
        }
    }

    gen.finish();

    const auto media_failures = validate_media_file(output_mp4.string(), width, height, opts.fps);
    if (!media_failures.empty()) {
        std::string details;
        for (const auto& failure : media_failures) {
            if (!details.empty()) details += "; ";
            details += failure;
        }
        throw std::runtime_error("Rendered master failed native media validation: " + details);
    }

    const auto t_end = std::chrono::steady_clock::now();
    stats.media_duration_sec = global_time_sec;
    stats.wall_time_sec = std::chrono::duration<double>(t_end - t_start).count();
    stats.render_fps = (stats.wall_time_sec > 0.0) ? (stats.total_frames / stats.wall_time_sec) : 0.0;
    stats.realtime_factor = (stats.wall_time_sec > 0.0) ? (stats.media_duration_sec / stats.wall_time_sec) : 0.0;
    stats.output_bytes = fs::exists(output_mp4) ? fs::file_size(output_mp4) : 0;

    return stats;
}

static void print_stats_summary(const std::vector<RenderStats>& all_stats) {
    std::cout << "\n==================== RENDER SUMMARY ====================\n";
    for (const auto& st : all_stats) {
        const double mb = static_cast<double>(st.output_bytes) / (1024.0 * 1024.0);
        std::cout << std::fixed << std::setprecision(2)
                  << "Track           : " << st.track_name << " (" << st.width << "x" << st.height << " @ " << st.fps << "fps)\n"
                  << "Output File     : " << st.output_file.string() << " (" << mb << " MB)\n"
                  << "Scenes          : " << st.scene_count
                  << " (Still images: " << st.still_image_scenes << ")\n"
                  << "Total Frames    : " << st.total_frames << " (" << st.media_duration_sec << "s media)\n"
                  << "Render Time     : " << st.wall_time_sec << "s ("
                  << st.render_fps << " fps | " << st.realtime_factor << "x realtime)\n"
                  << "--------------------------------------------------------\n";
    }
}

int main(int argc, char** argv) {
    try {
        CliOptions opts = parse_args(argc, argv);

        if (!fs::exists(opts.storyboard_path)) {
            throw std::runtime_error("Storyboard JSON not found: " + opts.storyboard_path.string());
        }
        if (!fs::exists(opts.font_path)) {
            throw std::runtime_error("Font file not found: " + opts.font_path.string());
        }

        std::ifstream ifs(opts.storyboard_path);
        json sb = json::parse(ifs);

        if (!sb.contains("compliance_audit") ||
            !sb["compliance_audit"].value("disclosure_verified", false) ||
            !sb["compliance_audit"].value("prohibited_claims_checked", false)) {
            throw std::runtime_error(
                "Compliance gate aborted render: verify disclosure and prohibited-claims review manually.");
        }

        GpuDeviceContext gpu_ctx(opts.enable_hw);
        std::vector<RenderStats> results;

        if (opts.render_yt && sb.contains("youtube_longform")) {
            std::cout << "[Pipeline] Rendering 16:9 YouTube Long-Form master...\n";
            results.push_back(render_track(
                "YouTube Long-Form (16:9)",
                sb["youtube_longform"].at("scenes"),
                "scene",
                "scene_id",
                "voiceover_text",
                "คลิปนี้มีลิงก์ Affiliate (รายละเอียดใต้คลิป)",
                85,
                opts.out_dir / "youtube_16x9_master.mp4",
                1920,
                1080,
                opts,
                gpu_ctx.raw()));
        }

        if (opts.render_tt && sb.contains("tiktok_shop_short")) {
            std::cout << "[Pipeline] Rendering 9:16 TikTok Shop master...\n";
            results.push_back(render_track(
                "TikTok Shop Demo (9:16)",
                sb["tiktok_shop_short"].at("beats"),
                "beat",
                "beat_id",
                "voiceover_text",
                "โฆษณา | ได้รับค่าคอมมิชชั่น",
                340,
                opts.out_dir / "tiktok_shop_9x16_master.mp4",
                1080,
                1920,
                opts,
                gpu_ctx.raw()));
        }

        if (opts.render_yt_shorts &&
            sb.contains("tiktok_shop_short") &&
            sb.contains("youtube_shorts_repurpose")) {
            std::cout << "[Pipeline] Rendering 9:16 YouTube Shorts master...\n";
            json shorts_beats = build_youtube_shorts_beats(sb);
            results.push_back(render_track(
                "YouTube Shorts Repurpose (9:16)",
                shorts_beats,
                "beat",
                "beat_id",
                "voiceover_text",
                "คลิปนี้มีลิงก์ Affiliate (ลิงก์ในคอมเมนต์ปักหมุด)",
                220,
                opts.out_dir / "youtube_shorts_9x16_master.mp4",
                1080,
                1920,
                opts,
                gpu_ctx.raw()));
        }

        std::vector<RenderManifestTrack> manifest_tracks;
        if (opts.render_yt && sb.contains("youtube_longform")) {
            manifest_tracks.push_back({"youtube_16x9_master.mp4", "youtube_longform", "scenes", "scene", "scene_id"});
        }
        if (opts.render_tt && sb.contains("tiktok_shop_short")) {
            manifest_tracks.push_back({"tiktok_shop_9x16_master.mp4", "tiktok_shop_short", "beats", "beat", "beat_id"});
        }
        if (opts.render_yt_shorts && sb.contains("tiktok_shop_short") && sb.contains("youtube_shorts_repurpose")) {
            manifest_tracks.push_back({"youtube_shorts_9x16_master.mp4", "tiktok_shop_short", "beats", "beat", "beat_id"});
        }
        const auto manifest_path = write_render_manifest(
            sb, opts.assets_dir, opts.out_dir, opts.fps, manifest_tracks);
        std::cout << "[Pipeline] Wrote visual provenance manifest: " << manifest_path.string() << "\n";

        print_stats_summary(results);
        return 0;
    } catch (const std::exception& ex) {
        std::cerr << "[FATAL] " << ex.what() << "\n";
        return 1;
    }
}
