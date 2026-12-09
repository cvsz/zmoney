#include "QueueJobs.hpp"

#include <iostream>

namespace {
std::filesystem::path path_from_utf8(const std::string& value) {
    std::u8string encoded;
    encoded.reserve(value.size());
    for (const unsigned char byte : value) encoded.push_back(static_cast<char8_t>(byte));
    return std::filesystem::path(encoded);
}

}

int main(int argc, char** argv) {
    try {
        std::filesystem::path root;
        std::filesystem::path queue_file;
        bool apply = false;
        std::string python = "python3";
        for (int index = 1; index < argc; ++index) {
            const std::string argument = argv[index];
            if (argument == "--root" || argument == "--queue-file") {
                if (index + 1 >= argc) throw std::runtime_error("Missing value for " + argument);
                (argument == "--root" ? root : queue_file) = path_from_utf8(argv[++index]);
            } else if (argument == "--python") {
                if (index + 1 >= argc) throw std::runtime_error("Missing value for --python");
                python = argv[++index];
            } else if (argument == "--apply") {
                apply = true;
            } else if (argument == "--help" || argument == "-h") {
                std::cout << "Usage: queue_jobs_cli --root path --queue-file JSONL [--apply] [--python executable]\n";
                return 0;
            } else {
                throw std::runtime_error("Unknown argument: " + argument);
            }
        }
        if (root.empty() || queue_file.empty()) {
            throw std::runtime_error("Both --root and --queue-file are required");
        }
        std::ifstream input(queue_file, std::ios::binary);
        if (!input) throw std::runtime_error("Queue file does not exist or cannot be read");
        const auto jobs = parse_queue_jsonl(input);
        for (const auto& job : jobs) {
            validate_reviewed_queue_job(root, job);
        }
        const auto pipeline = root / "scripts" / "run_pipeline.py";
        return QueueJobs::process_reviewed_queue(root, jobs, apply, python, pipeline, run_process);
    } catch (const std::exception& error) {
        std::cerr << "[QUEUE] " << error.what() << '\n';
        return 1;
    }
}
