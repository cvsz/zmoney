#include "QueueJobs.hpp"

#include <cassert>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace fs = std::filesystem;
using namespace QueueJobs;

int main() {
    assert(valid_queue_job_id("job-1"));
    assert(!valid_queue_job_id("../job"));
    assert(!valid_queue_job_id("UPPER"));

    std::istringstream valid(
        R"({"job_id":"job-1","storyboard":"reviewed.json","assets_dir":"assets/job-1"})" "\n");
    const auto jobs = parse_queue_jsonl(valid);
    assert(jobs.size() == 1);
    assert(jobs.front().at("job_id") == "job-1");

    std::istringstream duplicate(
        R"({"job_id":"job-1"})" "\n" R"({"job_id":"job-1"})" "\n");
    bool rejected = false;
    try {
        (void)parse_queue_jsonl(duplicate);
    } catch (const std::runtime_error&) {
        rejected = true;
    }
    assert(rejected);

    const auto root = fs::temp_directory_path() / ("zmoney-queue-jobs-test-" + std::to_string(
        std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directories(root / "assets" / "job-1");
    {
        std::ofstream storyboard(root / "reviewed.json");
        storyboard << R"({"review_required":false,"compliance_audit":{"disclosure_verified":true,"prohibited_claims_checked":true},"youtube_longform":{"scenes":[{"scene_id":1}]},"tiktok_shop_short":{"beats":[{"beat_id":1}]}})";
        std::ofstream(root / "assets" / "job-1" / "scene_01.jpg") << "fixture";
        std::ofstream(root / "assets" / "job-1" / "beat_01.jpg") << "fixture";
    }
    const auto job = jobs.front();
    validate_reviewed_queue_job(root, job);

    int launches = 0;
    auto runner = [&](const std::vector<std::string>& command) {
        ++launches;
        assert(command.size() == 8);
        const fs::path output(command.back());
        fs::create_directories(output);
        std::ofstream(output / "qa_report.json") << R"({"passed":true})";
        return ProcessResult{0, false, "synthetic pipeline complete\n"};
    };
    assert(process_reviewed_queue(root, jobs, false, "python", root / "scripts/run_pipeline.py", runner) == 0);
    assert(launches == 0);
    assert(process_reviewed_queue(root, jobs, true, "python", root / "scripts/run_pipeline.py", runner) == 0);
    assert(launches == 1);
    assert(Json::parse(std::ifstream(job_status_path(root, "job-1"))).at("status") == "passed");
    assert(!fs::exists(job_lock_path(root, "job-1")));
    assert(process_reviewed_queue(root, jobs, true, "python", root / "scripts/run_pipeline.py", runner) == 0);
    assert(launches == 1);

    Json failed_job = job;
    failed_job["job_id"] = "job-failed";
    int failing_launches = 0;
    auto failing_runner = [&](const std::vector<std::string>&) {
        ++failing_launches;
        return ProcessResult{7, false, ""};
    };
    assert(process_reviewed_queue(root, {failed_job}, true, "python", root / "scripts/run_pipeline.py", failing_runner) == 1);
    assert(failing_launches == 1);
    assert(Json::parse(std::ifstream(job_status_path(root, "job-failed"))).at("status") == "failed");
    assert(!fs::exists(job_lock_path(root, "job-failed")));

    Json locked_job = job;
    locked_job["job_id"] = "job-locked";
    fs::create_directories(job_lock_path(root, "job-locked").parent_path());
    std::ofstream(job_lock_path(root, "job-locked")) << "active";
    bool lock_rejected = false;
    try {
        (void)process_reviewed_queue(root, {locked_job}, true, "python", root / "scripts/run_pipeline.py", runner);
    } catch (const std::runtime_error&) {
        lock_rejected = true;
    }
    assert(lock_rejected);
    assert(launches == 1);

#ifndef _WIN32
    Json symlink_job = job;
    symlink_job["job_id"] = "job-symlink";
    const auto outside = root.parent_path() / (root.filename().string() + "-outside");
    fs::create_directory(outside);
    fs::remove_all(root / "dist");
    fs::create_directory_symlink(outside, root / "dist");
    bool symlink_rejected = false;
    try {
        (void)process_reviewed_queue(root, {symlink_job}, true, "python", root / "scripts/run_pipeline.py", runner);
    } catch (const std::runtime_error&) {
        symlink_rejected = true;
    }
    assert(symlink_rejected);
    assert(launches == 1);
    assert(fs::is_empty(outside));
    fs::remove(root / "dist");
    fs::remove(outside);
#endif

    fs::remove(root / "assets" / "job-1" / "beat_01.jpg");
    rejected = false;
    try {
        validate_reviewed_queue_job(root, job);
    } catch (const std::runtime_error&) {
        rejected = true;
    }
    assert(rejected);
    fs::remove_all(root);
}
