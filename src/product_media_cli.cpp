#include "ProductMedia.hpp"

#include <charconv>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace {
fs::path path_from_utf8(const std::string& value) {
    std::u8string encoded;
    encoded.reserve(value.size());
    for (const unsigned char byte : value) encoded.push_back(static_cast<char8_t>(byte));
    return fs::path(encoded);
}

int parse_integer(const std::string& value, const char* label) {
    int parsed = 0;
    const auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), parsed);
    if (error != std::errc{} || end != value.data() + value.size()) {
        throw std::invalid_argument(std::string("Invalid ") + label);
    }
    return parsed;
}

std::string read_bounded_file(const fs::path& path, std::size_t maximum) {
    std::ifstream input(path, std::ios::binary);
    if (!input) throw std::runtime_error("Browser helper did not create its HTML output");
    std::string contents;
    contents.resize(maximum + 1);
    input.read(contents.data(), static_cast<std::streamsize>(contents.size()));
    const auto size = static_cast<std::size_t>(input.gcount());
    if (size > maximum) throw std::runtime_error("Rendered product page exceeds the configured size limit");
    contents.resize(size);
    return contents;
}

struct Options {
    std::string url;
    std::string python = "python3";
    fs::path output;
    fs::path assets_root;
    fs::path browser_helper;
    product_media::GalleryOptions gallery;
    bool confirm_rights = false;
};

Options parse_args(int argc, char** argv) {
    Options options;
    const fs::path executable = fs::absolute(path_from_utf8(argv[0]));
    const fs::path repository = executable.parent_path().parent_path();
    options.assets_root = repository / "assets";
    options.browser_helper = repository / "scripts/download_product_broll.py";
    for (int index = 1; index < argc; ++index) {
        const std::string flag = argv[index];
        const auto next = [&]() -> std::string {
            if (index + 1 >= argc) throw std::invalid_argument("Missing value for " + flag);
            return argv[++index];
        };
        if (flag == "--url") options.url = next();
        else if (flag == "--out") options.output = path_from_utf8(next());
        else if (flag == "--assets-root") options.assets_root = path_from_utf8(next());
        else if (flag == "--python") options.python = next();
        else if (flag == "--browser-helper") options.browser_helper = path_from_utf8(next());
        else if (flag == "--min-width") options.gallery.minimum_width = parse_integer(next(), "minimum width");
        else if (flag == "--min-height") options.gallery.minimum_height = parse_integer(next(), "minimum height");
        else if (flag == "--min-photos") {
            const int count = parse_integer(next(), "minimum photo count");
            if (count < 0) throw std::invalid_argument("Invalid minimum photo count");
            options.gallery.minimum_photos = static_cast<std::size_t>(count);
        } else if (flag == "--use-playwright") options.gallery.browser_mode = next();
        else if (flag == "--confirm-rights") options.confirm_rights = true;
        else if (flag == "--help" || flag == "-h") {
            std::cout << "Usage: product_media_cli --url HTTPS_URL --out NEW_ASSETS_DIRECTORY --confirm-rights "
                         "[--min-width N] [--min-height N] [--min-photos N] "
                         "[--use-playwright auto|always|never] [--python EXECUTABLE]\n"
                         "Stages unique high-resolution product images for human review; it does not alter the storyboard.\n";
            std::exit(0);
        } else {
            throw std::invalid_argument("Unknown product media argument: " + flag);
        }
    }
    if (options.url.empty() || options.output.empty()) throw std::invalid_argument("--url and --out are required");
    if (!options.confirm_rights) throw std::invalid_argument("--confirm-rights is required; public availability does not establish usage rights");
    if (options.python.empty()) throw std::invalid_argument("Python executable cannot be empty");
    if (options.gallery.browser_mode != "never" && !fs::is_regular_file(options.browser_helper)) {
        throw std::invalid_argument("Browser helper is unavailable; use --use-playwright never or provide --browser-helper");
    }
    return options;
}

int run(int argc, char** argv) {
    auto options = parse_args(argc, argv);
    product_media::BrowserRenderer browser_renderer;
    if (options.gallery.browser_mode != "never") {
        browser_renderer = [options](const std::string& url) {
            product_media::TemporaryDirectory temporary(fs::temp_directory_path(), "product-gallery-html");
            const auto html_path = temporary.path() / "rendered.html";
            const auto result = run_process({options.python, options.browser_helper.string(), "--render-html", url,
                                             "--output-html", html_path.string()});
            if (result.timed_out || result.exit_code != 0) {
                throw std::runtime_error("JavaScript gallery rendering failed");
            }
            return read_bounded_file(html_path, product_media::kMaximumPageBytes);
        };
    }
    const auto files = product_media::stage_gallery(options.url, options.output, options.assets_root,
                                                    options.gallery, product_media::fetch_https, browser_renderer);
    std::cout << "[BROLL] Staged " << files.size() << " unique images for human review.\n";
    for (const auto& file : files) std::cout << "  " << file.filename().string() << '\n';
    std::cout << "[BROLL] Review image meaning, usage rights, and storyboard order before rendering.\n";
    return 0;
}
}  // namespace

int main(int argc, char** argv) {
    try {
        return run(argc, argv);
    } catch (const std::exception& error) {
        std::cerr << "[BROLL] Failed: " << error.what() << '\n';
        return 1;
    }
}
