#pragma once

#include <array>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <random>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include <nlohmann/json.hpp>
#include "ProcessRunner.hpp"

#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace QueueJobs {
namespace fs = std::filesystem;
using Json = nlohmann::json;

inline bool valid_queue_job_id(std::string_view value) {
    if (value.empty() || value.size() > 64) return false;
    const auto alphanumeric = [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
    };
    if (!alphanumeric(value.front()) || !alphanumeric(value.back())) return false;
    for (const char c : value) {
        if (!alphanumeric(c) && c != '-') return false;
    }
    return true;
}

inline std::vector<Json> parse_queue_jsonl(std::istream& input) {
    std::vector<Json> jobs;
    std::set<std::string> seen;
    std::string line;
    std::size_t line_number = 0;
    while (std::getline(input, line)) {
        ++line_number;
        if (line.find_first_not_of(" \t\r\n") == std::string::npos) continue;
        Json job = Json::parse(line, nullptr, false);
        if (job.is_discarded()) {
            throw std::runtime_error("Invalid JSON on queue line " + std::to_string(line_number));
        }
        if (!job.is_object()) {
            throw std::runtime_error("Queue line " + std::to_string(line_number) + " must be an object");
        }
        if (!job.contains("job_id") || !job.at("job_id").is_string() ||
            !valid_queue_job_id(job.at("job_id").get<std::string>())) {
            throw std::runtime_error("Invalid job_id on queue line " + std::to_string(line_number));
        }
        const auto id = job.at("job_id").get<std::string>();
        if (!seen.insert(id).second) throw std::runtime_error("Duplicate job_id in queue: " + id);
        jobs.push_back(std::move(job));
    }
    return jobs;
}

inline bool path_is_within(const fs::path& path, const fs::path& parent) {
    auto path_part = path.begin();
    auto parent_part = parent.begin();
    for (; parent_part != parent.end(); ++parent_part, ++path_part) {
        if (path_part == path.end() || *path_part != *parent_part) return false;
    }
    return true;
}

inline fs::path resolve_repo_path(const fs::path& root, const Json& job,
                                 const char* field, const char* label) {
    if (!job.contains(field) || !job.at(field).is_string() ||
        job.at(field).get<std::string>().empty()) {
        throw std::runtime_error(std::string("Queue job requires a relative ") + label + " path");
    }
    const auto raw = job.at(field).get<std::string>();
    std::u8string utf8;
    utf8.reserve(raw.size());
    for (const unsigned char byte : raw) utf8.push_back(static_cast<char8_t>(byte));
    const fs::path relative(utf8);
    if (relative.is_absolute() || relative.has_root_name()) {
        throw std::runtime_error(std::string("Queue ") + label + " must be repository-relative");
    }
    const fs::path canonical_root = fs::canonical(root);
    const fs::path resolved = fs::weakly_canonical(canonical_root / relative);
    if (!path_is_within(resolved, canonical_root)) {
        throw std::runtime_error(std::string("Queue ") + label + " escapes repository root");
    }
    return resolved;
}

inline std::string visual_stem(const char* prefix, int id) {
    std::ostringstream output;
    output << prefix << '_' << (id < 10 ? "0" : "") << id;
    return output.str();
}

inline void validate_reviewed_queue_job(const fs::path& repository_root, const Json& job) {
    const auto job_id = job.at("job_id").get<std::string>();
    const fs::path storyboard_path = resolve_repo_path(repository_root, job, "storyboard", "storyboard");
    const fs::path assets_path = resolve_repo_path(repository_root, job, "assets_dir", "assets_dir");
    const fs::path root = fs::canonical(repository_root);
    const fs::path assets_root = fs::weakly_canonical(root / "assets");
    if (!path_is_within(assets_path, assets_root)) {
        throw std::runtime_error("Job " + job_id + ": assets_dir must be under assets/");
    }
    if (!fs::is_regular_file(storyboard_path)) {
        throw std::runtime_error("Job " + job_id + ": storyboard does not exist");
    }
    if (!fs::is_directory(assets_path)) {
        throw std::runtime_error("Job " + job_id + ": assets_dir does not exist");
    }

    Json storyboard;
    try {
        std::ifstream input(storyboard_path, std::ios::binary);
        if (!input) throw std::runtime_error("open failed");
        input >> storyboard;
    } catch (...) {
        throw std::runtime_error("Job " + job_id + ": storyboard is not readable JSON");
    }
    const auto reviewed = [](const Json& data) {
        if (!data.is_object() || !data.contains("compliance_audit") ||
            !data.at("compliance_audit").is_object()) return false;
        const auto& compliance = data.at("compliance_audit");
        return compliance.contains("disclosure_verified") &&
               compliance.at("disclosure_verified").is_boolean() &&
               compliance.at("disclosure_verified").get<bool>() &&
               compliance.contains("prohibited_claims_checked") &&
               compliance.at("prohibited_claims_checked").is_boolean() &&
               compliance.at("prohibited_claims_checked").get<bool>() &&
               !data.value("review_required", true);
    };
    if (!reviewed(storyboard)) {
        throw std::runtime_error("Job " + job_id + ": storyboard must have completed human compliance review");
    }

    struct Section { const char* name; const char* field; const char* prefix; const char* id_field; };
    constexpr std::array<Section, 2> sections{{
        {"scenes", "scenes", "scene", "scene_id"},
        {"beats", "beats", "beat", "beat_id"},
    }};
    constexpr std::array<const char*, 7> extensions{
        ".mp4", ".mov", ".mkv", ".png", ".jpg", ".jpeg", ".webp",
    };
    const std::array<const char*, 2> track_names{"youtube_longform", "tiktok_shop_short"};
    for (std::size_t section_index = 0; section_index < sections.size(); ++section_index) {
        const auto& section = sections[section_index];
        const auto& track_name = track_names[section_index];
        if (!storyboard.contains(track_name) || !storyboard.at(track_name).is_object() ||
            !storyboard.at(track_name).contains(section.field) ||
            !storyboard.at(track_name).at(section.field).is_array() ||
            storyboard.at(track_name).at(section.field).empty()) {
            throw std::runtime_error("Job " + job_id + ": storyboard has no " + section.name);
        }
        for (const auto& item : storyboard.at(track_name).at(section.field)) {
            if (!item.is_object() || !item.contains(section.id_field) ||
                !item.at(section.id_field).is_number_integer() ||
                item.at(section.id_field).get<long long>() < 1 ||
                item.at(section.id_field).get<long long>() > 2147483647LL) {
                throw std::runtime_error("Job " + job_id + ": invalid storyboard " + section.name + " entry");
            }
            const auto stem = visual_stem(section.prefix, static_cast<int>(item.at(section.id_field).get<long long>()));
            bool found = false;
            for (const char* extension : extensions) {
                const auto candidate = assets_path / (stem + extension);
                std::error_code error;
                const auto status = fs::symlink_status(candidate, error);
                if (!error && fs::is_regular_file(status)) { found = true; break; }
            }
            if (!found) throw std::runtime_error("Job " + job_id + ": required visual asset missing for " + stem);
        }
    }
}

inline fs::path job_output_path(const fs::path& root, const std::string& job_id) {
    return root / "dist" / "queue" / job_id;
}

inline fs::path job_status_path(const fs::path& root, const std::string& job_id) {
    return root / ".tmp" / "queue-status" / (job_id + ".json");
}

inline fs::path job_lock_path(const fs::path& root, const std::string& job_id) {
    return root / ".tmp" / "queue-status" / (job_id + ".lock");
}

inline void create_safe_directory_path(const fs::path& root, const fs::path& destination) {
    const fs::path canonical_root = fs::canonical(root);
    const fs::path normalized = (canonical_root / destination.lexically_relative(canonical_root)).lexically_normal();
    if (!path_is_within(normalized, canonical_root)) throw std::runtime_error("Queue output path escapes repository root");
    fs::path current = canonical_root;
    auto relative = normalized.lexically_relative(canonical_root);
    for (const auto& part : relative) {
        current /= part;
        std::error_code error;
        const auto status = fs::symlink_status(current, error);
        if (!error && fs::is_symlink(status)) throw std::runtime_error("Refusing symlinked queue output directory");
        if (error && error != std::errc::no_such_file_or_directory) {
            throw std::runtime_error("Could not inspect queue output directory");
        }
        if (error || !fs::exists(status)) {
            if (!fs::create_directory(current) && !fs::is_directory(current)) {
                throw std::runtime_error("Could not create queue output directory");
            }
        } else if (!fs::is_directory(status)) {
            throw std::runtime_error("Queue output path component is not a directory");
        }
    }
}

class ExclusiveJobLock {
public:
    explicit ExclusiveJobLock(const fs::path& path) : path_(path) {
#ifdef _WIN32
        handle_ = CreateFileW(path_.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
        if (handle_ == INVALID_HANDLE_VALUE) {
            if (GetLastError() == ERROR_FILE_EXISTS || GetLastError() == ERROR_ALREADY_EXISTS) {
                throw std::runtime_error("Another worker or stale lock exists for queue job");
            }
            throw std::runtime_error("Could not create queue job lock");
        }
#else
        descriptor_ = ::open(path_.c_str(), O_CREAT | O_EXCL | O_WRONLY, S_IRUSR | S_IWUSR);
        if (descriptor_ < 0) {
            if (errno == EEXIST) throw std::runtime_error("Another worker or stale lock exists for queue job");
            throw std::runtime_error("Could not create queue job lock");
        }
#endif
        owns_ = true;
    }

    ExclusiveJobLock(const ExclusiveJobLock&) = delete;
    ExclusiveJobLock& operator=(const ExclusiveJobLock&) = delete;

    ~ExclusiveJobLock() {
        if (!owns_) return;
#ifdef _WIN32
        CloseHandle(handle_);
#else
        ::close(descriptor_);
#endif
        std::error_code ignored;
        fs::remove(path_, ignored);
    }

private:
    fs::path path_;
    bool owns_ = false;
#ifdef _WIN32
    HANDLE handle_ = INVALID_HANDLE_VALUE;
#else
    int descriptor_ = -1;
#endif
};

inline void write_job_status_atomic(const fs::path& path, const Json& value) {
    static std::atomic_uint64_t sequence{0};
    for (int attempt = 0; attempt < 16; ++attempt) {
        const auto suffix = std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) +
                            "-" + std::to_string(sequence.fetch_add(1));
        const fs::path temporary = path.parent_path() / ("." + path.stem().string() + "-" + suffix + ".tmp");
#ifdef _WIN32
        HANDLE file = CreateFileW(temporary.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                                  FILE_ATTRIBUTE_TEMPORARY, nullptr);
        if (file == INVALID_HANDLE_VALUE) {
            if (GetLastError() == ERROR_FILE_EXISTS) continue;
            throw std::runtime_error("Could not create temporary queue status file");
        }
        const std::string contents = value.dump(2) + "\n";
        DWORD written = 0;
        const bool write_ok = WriteFile(file, contents.data(), static_cast<DWORD>(contents.size()), &written, nullptr) &&
                              written == contents.size();
        const bool flush_ok = FlushFileBuffers(file) != 0;
        const bool close_ok = CloseHandle(file) != 0;
        if (!write_ok || !flush_ok || !close_ok) {
            DeleteFileW(temporary.c_str());
            throw std::runtime_error("Could not write queue status file");
        }
        if (!MoveFileExW(temporary.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
            DeleteFileW(temporary.c_str());
            throw std::runtime_error("Could not atomically install queue status file");
        }
#else
        const int descriptor = ::open(temporary.c_str(), O_CREAT | O_EXCL | O_WRONLY, S_IRUSR | S_IWUSR);
        if (descriptor < 0) {
            if (errno == EEXIST) continue;
            throw std::runtime_error("Could not create temporary queue status file");
        }
        const std::string contents = value.dump(2) + "\n";
        std::size_t offset = 0;
        while (offset < contents.size()) {
            const auto written = ::write(descriptor, contents.data() + offset, contents.size() - offset);
            if (written <= 0) {
                ::close(descriptor);
                ::unlink(temporary.c_str());
                throw std::runtime_error("Could not write queue status file");
            }
            offset += static_cast<std::size_t>(written);
        }
        const int flush_result = ::fsync(descriptor);
        const int close_result = ::close(descriptor);
        if (flush_result != 0 || close_result != 0) {
            ::unlink(temporary.c_str());
            throw std::runtime_error("Could not flush queue status file");
        }
        if (::rename(temporary.c_str(), path.c_str()) != 0) {
            ::unlink(temporary.c_str());
            throw std::runtime_error("Could not atomically install queue status file");
        }
#endif
        return;
    }
    throw std::runtime_error("Could not reserve a unique temporary queue status file");
}

inline Json read_json_file(const fs::path& path, const std::string& error_message) {
    try {
        std::ifstream input(path, std::ios::binary);
        if (!input) throw std::runtime_error("open failed");
        Json value;
        input >> value;
        return value;
    } catch (...) {
        throw std::runtime_error(error_message);
    }
}

inline std::string path_to_utf8(const fs::path& path) {
    const auto encoded = path.u8string();
    return {reinterpret_cast<const char*>(encoded.data()), encoded.size()};
}

using PipelineRunner = std::function<ProcessResult(const std::vector<std::string>&)>;

inline int process_reviewed_queue(const fs::path& repository_root, const std::vector<Json>& jobs,
                                  bool apply, const std::string& python, const fs::path& pipeline,
                                  const PipelineRunner& run_pipeline) {
    const fs::path root = fs::canonical(repository_root);
    std::cout << "[QUEUE] Validated " << jobs.size() << " job(s)\n";
    if (!apply) {
        for (const auto& job : jobs) {
            const auto storyboard = resolve_repo_path(root, job, "storyboard", "storyboard");
            const auto assets = resolve_repo_path(root, job, "assets_dir", "assets_dir");
            std::cout << "  [" << job.at("job_id").get<std::string>() << "] storyboard="
                      << path_to_utf8(storyboard.lexically_relative(root)) << " assets="
                      << path_to_utf8(assets.lexically_relative(root)) << '\n';
        }
        return 0;
    }

    for (const auto& job : jobs) {
        const auto job_id = job.at("job_id").get<std::string>();
        const auto storyboard = resolve_repo_path(root, job, "storyboard", "storyboard");
        const auto assets = resolve_repo_path(root, job, "assets_dir", "assets_dir");
        const auto output = job_output_path(root, job_id);
        const auto status = job_status_path(root, job_id);
        const auto lock = job_lock_path(root, job_id);
        if (!path_is_within(status, root) || !path_is_within(lock, root) || !path_is_within(output, root)) {
            throw std::runtime_error("Job " + job_id + ": generated output path escapes repository root");
        }

        std::error_code status_error;
        const auto status_type = fs::symlink_status(status, status_error);
        if (!status_error && fs::is_symlink(status_type)) {
            throw std::runtime_error("Job " + job_id + ": refusing symlinked status file");
        }
        Json prior_status = Json::object();
        if (!status_error && fs::exists(status_type)) {
            prior_status = read_json_file(status, "Job " + job_id + ": status file is invalid; refusing to overwrite");
            if (!prior_status.is_object()) {
                throw std::runtime_error("Job " + job_id + ": status file is invalid; refusing to overwrite");
            }
        } else if (status_error && status_error != std::errc::no_such_file_or_directory) {
            throw std::runtime_error("Job " + job_id + ": could not inspect status file");
        }
        if (prior_status.contains("status") && prior_status.at("status").is_string() &&
            prior_status.at("status").get<std::string>() == "passed") {
            const auto report = output / "qa_report.json";
            const auto completion = read_json_file(report, "Job " + job_id + ": passed status has no readable QA report");
            const bool completed_report_passed = completion.is_object() && completion.contains("passed") &&
                completion.at("passed").is_boolean() && completion.at("passed").get<bool>();
            if (!completed_report_passed) {
                throw std::runtime_error("Job " + job_id + ": status says passed but QA report does not");
            }
            std::cout << "[QUEUE] Skipping already-passed job " << job_id << '\n';
            continue;
        }

        std::error_code output_error;
        const auto output_type = fs::symlink_status(output, output_error);
        if (!output_error && fs::exists(output_type)) {
            throw std::runtime_error("Job " + job_id + ": output already exists; refusing to overwrite");
        }
        if (output_error && output_error != std::errc::no_such_file_or_directory) {
            throw std::runtime_error("Job " + job_id + ": could not inspect output path");
        }
        create_safe_directory_path(root, output.parent_path());
        create_safe_directory_path(root, status.parent_path());
        ExclusiveJobLock job_lock(lock);
        if (!fs::create_directory(output)) {
            throw std::runtime_error("Job " + job_id + ": output already exists or could not be created");
        }
        write_job_status_atomic(status, Json{{"job_id", job_id}, {"status", "running"}});
        ProcessResult result;
        try {
            result = run_pipeline({
                python, path_to_utf8(pipeline), "--storyboard", path_to_utf8(storyboard),
                "--assets-dir", path_to_utf8(assets), "--out-dir", path_to_utf8(output),
            });
            std::cout << result.output;
            if (result.timed_out || result.exit_code != 0) {
                write_job_status_atomic(status, Json{{"job_id", job_id}, {"status", "failed"},
                                                     {"error_type", result.timed_out ? "PipelineTimeout" : "PipelineFailure"}});
                std::cerr << "[QUEUE] Job " << job_id << " failed; no publisher was invoked\n";
                return 1;
            }
        } catch (...) {
            write_job_status_atomic(status, Json{{"job_id", job_id}, {"status", "failed"},
                                                 {"error_type", "PipelineFailure"}});
            throw;
        }
        const auto report_path = output / "qa_report.json";
        Json report;
        try {
            report = read_json_file(report_path, "missing");
        } catch (...) {
            write_job_status_atomic(status, Json{{"job_id", job_id}, {"status", "failed"},
                                                 {"error_type", "QA_REPORT_MISSING"}});
            return 1;
        }
        const bool report_passed = report.is_object() && report.contains("passed") &&
            report.at("passed").is_boolean() && report.at("passed").get<bool>();
        if (!report_passed) {
            write_job_status_atomic(status, Json{{"job_id", job_id}, {"status", "failed"},
                                                 {"error_type", "QA_REPORT_FAILED"}});
            return 1;
        }
        const auto relative_report = path_to_utf8(report_path.lexically_relative(root));
        write_job_status_atomic(status, Json{{"job_id", job_id}, {"status", "passed"},
                                             {"qa_report", relative_report}});
        std::cout << "[QUEUE] Job " << job_id << " passed QA: " << relative_report << '\n';
    }
    return 0;
}

}  // namespace QueueJobs

using QueueJobs::parse_queue_jsonl;
using QueueJobs::valid_queue_job_id;
using QueueJobs::validate_reviewed_queue_job;
