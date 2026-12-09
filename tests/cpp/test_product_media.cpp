#include "ProductMedia.hpp"

#include <cassert>
#include <filesystem>
#include <map>
#include <sstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;

static std::vector<unsigned char> make_ppm(int seed) {
    std::ostringstream header;
    header << "P6\n64 64\n255\n";
    std::string bytes = header.str();
    unsigned int value = static_cast<unsigned int>(seed + 1);
    for (int y = 0; y < 64; ++y) {
        for (int x = 0; x < 64; ++x) {
            if (x % 8 == 0 && y % 8 == 0) value = value * 1103515245U + 12345U;
            const auto shade = static_cast<unsigned char>(32U + ((value >> ((x + y) % 24)) & 0xDFU));
            bytes.push_back(static_cast<char>(shade));
            bytes.push_back(static_cast<char>((shade + x * 3) & 0xff));
            bytes.push_back(static_cast<char>((shade + y * 5) & 0xff));
        }
    }
    return {bytes.begin(), bytes.end()};
}

int main() {
    using namespace product_media;
    assert(is_public_ip_address("8.8.8.8"));
    assert(!is_public_ip_address("127.0.0.1"));
    assert(!is_public_ip_address("169.254.169.254"));
    assert(!is_public_ip_address("100.64.0.1"));
    assert(!is_public_ip_address("192.0.2.1"));
    assert(is_public_ip_address("2606:4700:4700::1111"));
    assert(!is_public_ip_address("fd00::1"));
    assert(!is_public_ip_address("2001:db8::1"));
    assert(!is_public_ip_address("::ffff:127.0.0.1"));
    const auto page = validate_https_url("https://zeaz.dev/item?ref=1");
    assert(page.host == "zeaz.dev");
    assert(page.path == "/item?ref=1");
    for (const auto* invalid : {
             "http://zeaz.dev/item", "https://user:pass@zeaz.dev/item",
             "https://zeaz.dev:8443/item", "https://zeaz.dev/item\n"}) {
        bool rejected = false;
        try {
            (void)validate_https_url(invalid);
        } catch (const std::invalid_argument&) {
            rejected = true;
        }
        assert(rejected);
    }

    const std::string html = R"HTML(
      <html><head>
        <meta property="og:image" content="/main.jpg?x=1&amp;y=2">
        <script type="application/ld+json">
          {"@type":"Product","image":["https://cdn.zeaz.dev/a.jpg",{"@type":"ImageObject","url":"https://cdn.zeaz.dev/b.jpg"}]}
        </script>
      </head><body>
        <img src="https://cdn.zeaz.dev/a.jpg" srcset="/large.jpg 1200w, /small.jpg 600w">
        <img src="http://unsafe.example/no.jpg">
      </body></html>)HTML";
    const auto urls = extract_image_urls(html, "https://zeaz.dev/product");
    assert(urls.size() == 5);
    assert(urls[0] == "https://cdn.zeaz.dev/a.jpg");
    assert(urls[1] == "https://cdn.zeaz.dev/b.jpg");
    assert(urls[2] == "https://zeaz.dev/main.jpg?x=1&y=2");
    assert(urls[3] == "https://zeaz.dev/large.jpg");
    assert(urls[4] == "https://zeaz.dev/small.jpg");

    const auto scratch = fs::temp_directory_path() / "zmoney-product-media-test";
    fs::remove_all(scratch);
    fs::create_directories(scratch / "assets");
    std::map<std::string, std::vector<unsigned char>> images;
    std::string gallery = "<html><body>";
    for (int index = 0; index < 9; ++index) {
        const auto url = "https://cdn.example/" + std::to_string(index) + ".ppm";
        gallery += "<img src=\"" + url + "\">";
        images.emplace(url, make_ppm(index));
    }
    gallery += "</body></html>";
    const Fetcher fetch = [&](const std::string& url, std::size_t maximum) {
        if (url == "https://shop.example/item") {
            return FetchResult{{gallery.begin(), gallery.end()}, "text/html"};
        }
        const auto found = images.find(url);
        if (found == images.end() || found->second.size() > maximum) throw std::runtime_error("unexpected image fetch");
        return FetchResult{found->second, "image/x-portable-pixmap"};
    };
    GalleryOptions options;
    options.minimum_width = 64;
    options.minimum_height = 64;
    options.browser_mode = "never";
    const auto staged = stage_gallery("https://shop.example/item", scratch / "assets/queue/demo",
                                      scratch / "assets", options, fetch);
    assert(staged.size() == 9);
    assert(fs::is_regular_file(scratch / "assets/queue/demo/scene_01.jpg"));
    assert(fs::is_regular_file(scratch / "assets/queue/demo/beat_04.jpg"));
    options.minimum_photos = 10;
    bool rejected_count = false;
    try {
        (void)stage_gallery("https://shop.example/item", scratch / "assets/queue/too-many",
                            scratch / "assets", options, fetch);
    } catch (const std::invalid_argument& error) {
        rejected_count = std::string(error.what()).find("photo count") != std::string::npos;
    }
    assert(rejected_count);
    assert(!fs::exists(scratch / "assets/queue/too-many"));
#ifndef _WIN32
    fs::create_directories(scratch / "outside");
    fs::create_directory_symlink(scratch / "outside", scratch / "assets/escape");
    bool rejected_symlink = false;
    try {
        (void)stage_gallery("https://shop.example/item", scratch / "assets/escape/staged",
                            scratch / "assets", GalleryOptions{64, 64, 1, "never"}, fetch);
    } catch (const std::invalid_argument&) {
        rejected_symlink = true;
    }
    assert(rejected_symlink);
    assert(!fs::exists(scratch / "outside/staged"));
#endif
    fs::remove_all(scratch);
}
