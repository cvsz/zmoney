#pragma once

#include <algorithm>
#include <array>
#include <bit>
#include <cctype>
#include <cstdio>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <random>
#include <stdexcept>
#include <string>
#include <system_error>
#include <vector>

#include <curl/curl.h>
#include "ImageLuma.hpp"
#include "ProcessRunner.hpp"
#include "RenderManifest.hpp"
#include <libxml/HTMLparser.h>
#include <libxml/uri.h>
#include <libxml/tree.h>
#include <nlohmann/json.hpp>

#ifdef _WIN32
#define NOMINMAX
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <netdb.h>
#include <sys/socket.h>
#endif

namespace product_media {

namespace fs = std::filesystem;

inline constexpr std::size_t kMaximumPageBytes = 2 * 1024 * 1024;
inline constexpr std::size_t kMaximumImageBytes = 20 * 1024 * 1024;
inline constexpr std::size_t kMaximumCandidates = 40;
inline constexpr std::size_t kMinimumPhotos = 9;
inline constexpr std::size_t kMaximumTotalImageBytes = 160 * 1024 * 1024;
inline constexpr const char* kUserAgent = "zmoney-product-media-stager/1.0 (+operator initiated)";

struct UrlParts {
    std::string host;
    std::string path;
};

inline bool is_public_ip_address(const std::string& address) {
    in_addr ipv4{};
    if (inet_pton(AF_INET, address.c_str(), &ipv4) == 1) {
        const uint32_t value = ntohl(ipv4.s_addr);
        const auto in_range = [value](uint32_t base, uint32_t mask) { return (value & mask) == base; };
        if (in_range(0x00000000U, 0xff000000U) || in_range(0x0a000000U, 0xff000000U) ||
            in_range(0x64400000U, 0xffc00000U) || in_range(0x7f000000U, 0xff000000U) ||
            in_range(0xa9fe0000U, 0xffff0000U) || in_range(0xac100000U, 0xfff00000U) ||
            in_range(0xc0000000U, 0xffffff00U) || in_range(0xc0000200U, 0xffffff00U) ||
            in_range(0xc0a80000U, 0xffff0000U) || in_range(0xc0586300U, 0xffffff00U) ||
            in_range(0xc6120000U, 0xfffe0000U) ||
            in_range(0xc6336400U, 0xffffff00U) || in_range(0xcb007100U, 0xffffff00U) ||
            in_range(0xe0000000U, 0xf0000000U) || in_range(0xf0000000U, 0xf0000000U)) return false;
        return true;
    }
    in6_addr ipv6{};
    if (inet_pton(AF_INET6, address.c_str(), &ipv6) != 1) return false;
    const auto* bytes = ipv6.s6_addr;
    const bool all_zero = std::all_of(bytes, bytes + 16, [](uint8_t value) { return value == 0; });
    const bool loopback = all_zero && bytes[15] == 1;
    const bool ipv6_special = bytes[0] == 0x20U && bytes[1] == 0x01U &&
        (bytes[2] <= 0x01U ||
         (bytes[2] == 0x0dU && bytes[3] == 0xb8U));
    const bool ipv6_documentation = bytes[0] == 0x3fU && bytes[1] == 0xffU && (bytes[2] & 0xf0U) == 0;
    if (all_zero || loopback || (bytes[0] & 0xfeU) == 0xfcU ||
        (bytes[0] == 0xfeU && (bytes[1] & 0xc0U) == 0x80U) || bytes[0] == 0xffU ||
        (bytes[0] == 0x20U && bytes[1] == 0x02U) || ipv6_special || ipv6_documentation) return false;
    const bool mapped_v4 = std::all_of(bytes, bytes + 10, [](uint8_t value) { return value == 0; }) &&
                           bytes[10] == 0xffU && bytes[11] == 0xffU;
    if (mapped_v4) {
        const std::string mapped = std::to_string(bytes[12]) + "." + std::to_string(bytes[13]) + "." +
                                   std::to_string(bytes[14]) + "." + std::to_string(bytes[15]);
        return is_public_ip_address(mapped);
    }
    return (bytes[0] & 0xe0U) == 0x20U;
}

inline std::vector<std::string> resolve_public_addresses(const std::string& host) {
    static const CURLcode curl_initialized = curl_global_init(CURL_GLOBAL_DEFAULT);
    if (curl_initialized != CURLE_OK) throw std::runtime_error("Could not initialize HTTPS client");
    if (is_public_ip_address(host)) return {host};
    in_addr ipv4{};
    in6_addr ipv6{};
    if (inet_pton(AF_INET, host.c_str(), &ipv4) == 1 || inet_pton(AF_INET6, host.c_str(), &ipv6) == 1) {
        throw std::invalid_argument("Refusing non-public media host");
    }
    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    addrinfo* records = nullptr;
    const int status = getaddrinfo(host.c_str(), "443", &hints, &records);
    if (status != 0 || records == nullptr) throw std::runtime_error("Could not resolve public media host");
    std::unique_ptr<addrinfo, decltype(&freeaddrinfo)> resolved(records, &freeaddrinfo);
    std::vector<std::string> addresses;
    for (auto* record = records; record != nullptr; record = record->ai_next) {
        std::array<char, NI_MAXHOST> buffer{};
        if (getnameinfo(record->ai_addr, static_cast<socklen_t>(record->ai_addrlen), buffer.data(),
                        static_cast<socklen_t>(buffer.size()), nullptr, 0, NI_NUMERICHOST) != 0) continue;
        const std::string address(buffer.data());
        if (!is_public_ip_address(address)) throw std::invalid_argument("Refusing non-public media host");
        if (std::find(addresses.begin(), addresses.end(), address) == addresses.end()) addresses.push_back(address);
    }
    if (addresses.empty()) throw std::runtime_error("Could not resolve public media host");
    std::sort(addresses.begin(), addresses.end());
    return addresses;
}

inline UrlParts validate_https_url(const std::string& url) {
    if (url.empty() || std::any_of(url.begin(), url.end(), [](unsigned char ch) { return ch < 0x20 || ch == 0x7f; })) {
        throw std::invalid_argument("URL is empty or contains control characters");
    }
    std::unique_ptr<CURLU, decltype(&curl_url_cleanup)> handle(curl_url(), &curl_url_cleanup);
    if (!handle) throw std::runtime_error("Could not allocate an HTTPS URL parser");
    const CURLUcode set_status = curl_url_set(handle.get(), CURLUPART_URL, url.c_str(), CURLU_DISALLOW_USER);
    if (set_status != CURLUE_OK) throw std::invalid_argument("Invalid credential-free HTTPS URL");

    char* raw_scheme = nullptr;
    char* raw_host = nullptr;
    char* raw_port = nullptr;
    char* raw_path = nullptr;
    char* raw_query = nullptr;
    const auto get_part = [&](CURLUPart part, char** output, unsigned int flags = 0) {
        return curl_url_get(handle.get(), part, output, flags);
    };
    if (get_part(CURLUPART_SCHEME, &raw_scheme) != CURLUE_OK ||
        get_part(CURLUPART_HOST, &raw_host) != CURLUE_OK) {
        curl_free(raw_scheme);
        curl_free(raw_host);
        throw std::invalid_argument("HTTPS URL must include a host");
    }
    std::unique_ptr<char, decltype(&curl_free)> scheme(raw_scheme, &curl_free);
    std::unique_ptr<char, decltype(&curl_free)> host(raw_host, &curl_free);
    if (std::string(scheme.get()) != "https") throw std::invalid_argument("Only HTTPS URLs are accepted");

    const CURLUcode port_status = get_part(CURLUPART_PORT, &raw_port, CURLU_NO_DEFAULT_PORT);
    std::unique_ptr<char, decltype(&curl_free)> port(raw_port, &curl_free);
    if (port_status == CURLUE_OK && std::string(port.get()) != "443") {
        throw std::invalid_argument("Only HTTPS port 443 is accepted");
    }
    if (port_status != CURLUE_OK && port_status != CURLUE_NO_PORT) {
        throw std::invalid_argument("Invalid HTTPS port");
    }

    const CURLUcode path_status = get_part(CURLUPART_PATH, &raw_path);
    std::unique_ptr<char, decltype(&curl_free)> path(raw_path, &curl_free);
    if (path_status != CURLUE_OK || path == nullptr || std::string(path.get()).empty()) {
        return {host.get(), "/"};
    }
    std::string target(path.get());
    if (get_part(CURLUPART_QUERY, &raw_query) == CURLUE_OK) {
        std::unique_ptr<char, decltype(&curl_free)> query(raw_query, &curl_free);
        target += "?";
        target += query.get();
    }
    return {host.get(), std::move(target)};
}

struct FetchResult {
    std::vector<unsigned char> body;
    std::string content_type;
};

inline std::string lower_ascii(std::string value);

struct TransferBuffer {
    std::vector<unsigned char> body;
    std::size_t maximum = 0;
    bool exceeded = false;
};

inline std::size_t append_response_bytes(char* data, std::size_t size, std::size_t count, void* context) {
    auto* buffer = static_cast<TransferBuffer*>(context);
    if (size != 0 && count > static_cast<std::size_t>(-1) / size) return 0;
    const std::size_t bytes = size * count;
    if (bytes > buffer->maximum - std::min(buffer->maximum, buffer->body.size())) {
        buffer->exceeded = true;
        return 0;
    }
    buffer->body.insert(buffer->body.end(), reinterpret_cast<unsigned char*>(data),
                        reinterpret_cast<unsigned char*>(data) + bytes);
    return bytes;
}

inline FetchResult fetch_https(const std::string& url, std::size_t maximum_bytes) {
    const auto parts = validate_https_url(url);
    const auto addresses = resolve_public_addresses(parts.host);
    for (const auto& address : addresses) {
        std::unique_ptr<CURL, decltype(&curl_easy_cleanup)> request(curl_easy_init(), &curl_easy_cleanup);
        if (!request) throw std::runtime_error("Could not initialize HTTPS request");
        curl_slist* raw_resolve = nullptr;
        const std::string resolve_ip = address.find(':') == std::string::npos ? address : "[" + address + "]";
        raw_resolve = curl_slist_append(raw_resolve, (parts.host + ":443:" + resolve_ip).c_str());
        if (raw_resolve == nullptr) throw std::runtime_error("Could not pin media host to its validated address");
        std::unique_ptr<curl_slist, decltype(&curl_slist_free_all)> resolve(raw_resolve, &curl_slist_free_all);
        curl_slist* raw_headers = nullptr;
        raw_headers = curl_slist_append(raw_headers, "Accept: text/html,image/*;q=0.9,*/*;q=0.1");
        if (raw_headers == nullptr) throw std::runtime_error("Could not create HTTPS request headers");
        std::unique_ptr<curl_slist, decltype(&curl_slist_free_all)> headers(raw_headers, &curl_slist_free_all);
        TransferBuffer buffer{{}, maximum_bytes, false};
        const auto set_option = [&](CURLoption option, auto value) {
            if (curl_easy_setopt(request.get(), option, value) != CURLE_OK) {
                throw std::runtime_error("Could not configure safe HTTPS request");
            }
        };
        set_option(CURLOPT_URL, url.c_str());
        set_option(CURLOPT_RESOLVE, resolve.get());
        set_option(CURLOPT_HTTPHEADER, headers.get());
        set_option(CURLOPT_USERAGENT, kUserAgent);
        set_option(CURLOPT_WRITEFUNCTION, append_response_bytes);
        set_option(CURLOPT_WRITEDATA, &buffer);
        set_option(CURLOPT_CONNECTTIMEOUT_MS, 10000L);
        set_option(CURLOPT_TIMEOUT_MS, 20000L);
        set_option(CURLOPT_NOSIGNAL, 1L);
        set_option(CURLOPT_FOLLOWLOCATION, 0L);
        set_option(CURLOPT_MAXREDIRS, 0L);
        set_option(CURLOPT_MAXFILESIZE_LARGE, static_cast<curl_off_t>(maximum_bytes));
        set_option(CURLOPT_SSL_VERIFYPEER, 1L);
        set_option(CURLOPT_SSL_VERIFYHOST, 2L);
        set_option(CURLOPT_PROTOCOLS_STR, "https");
        set_option(CURLOPT_REDIR_PROTOCOLS_STR, "https");
        set_option(CURLOPT_PROXY, "");
        set_option(CURLOPT_NOPROXY, "*");

        const CURLcode result = curl_easy_perform(request.get());
        if (buffer.exceeded) throw std::invalid_argument("Remote response exceeds the configured size limit");
        if (result != CURLE_OK) continue;
        long response_code = 0;
        curl_easy_getinfo(request.get(), CURLINFO_RESPONSE_CODE, &response_code);
        if (response_code != 200) {
            throw std::invalid_argument("Media server returned HTTP " + std::to_string(response_code) +
                                        "; redirects are not followed");
        }
        char* raw_content_type = nullptr;
        curl_easy_getinfo(request.get(), CURLINFO_CONTENT_TYPE, &raw_content_type);
        std::string content_type = raw_content_type == nullptr ? "" : raw_content_type;
        const auto semicolon = content_type.find(';');
        if (semicolon != std::string::npos) content_type.resize(semicolon);
        content_type = lower_ascii(std::move(content_type));
        return {std::move(buffer.body), std::move(content_type)};
    }
    throw std::runtime_error("Could not fetch remote resource over validated HTTPS");
}

inline std::string xml_attribute(xmlNode* node, const char* name) {
    xmlChar* value = xmlGetProp(node, BAD_CAST name);
    if (value == nullptr) return {};
    std::string result(reinterpret_cast<const char*>(value));
    xmlFree(value);
    return result;
}

inline std::string lower_ascii(std::string value) {
    std::transform(value.begin(), value.end(), value.begin(), [](unsigned char ch) {
        return static_cast<char>(std::tolower(ch));
    });
    return value;
}

inline void collect_json_images(const nlohmann::json& value, std::vector<std::string>& candidates) {
    if (value.is_string()) {
        candidates.push_back(value.get<std::string>());
    } else if (value.is_array()) {
        for (const auto& item : value) collect_json_images(item, candidates);
    } else if (value.is_object()) {
        bool image_object = false;
        if (value.contains("@type")) {
            const auto& type = value.at("@type");
            image_object = type == "ImageObject" ||
                (type.is_array() && std::find(type.begin(), type.end(), nlohmann::json("ImageObject")) != type.end());
        }
        if (image_object) {
            for (const auto* key : {"contentUrl", "url"}) {
                if (value.contains(key) && value.at(key).is_string()) candidates.push_back(value.at(key).get<std::string>());
            }
        }
        if (value.contains("image")) collect_json_images(value.at("image"), candidates);
        for (auto it = value.begin(); it != value.end(); ++it) {
            if (it.key() != "image" && it.key() != "@context" && (it.value().is_object() || it.value().is_array())) {
                collect_json_images(it.value(), candidates);
            }
        }
    }
}

inline std::string node_text(xmlNode* node) {
    xmlChar* content = xmlNodeGetContent(node);
    if (content == nullptr) return {};
    std::string result(reinterpret_cast<const char*>(content));
    xmlFree(content);
    return result;
}

inline void collect_nodes(xmlNode* node, std::vector<xmlNode*>& scripts,
                          std::vector<xmlNode*>& metas, std::vector<xmlNode*>& images) {
    for (xmlNode* current = node; current != nullptr; current = current->next) {
        if (current->type == XML_ELEMENT_NODE) {
            const std::string name = lower_ascii(reinterpret_cast<const char*>(current->name));
            if (name == "script" && lower_ascii(xml_attribute(current, "type")) == "application/ld+json") {
                scripts.push_back(current);
            } else if (name == "meta") {
                metas.push_back(current);
            } else if (name == "img") {
                images.push_back(current);
            }
        }
        collect_nodes(current->children, scripts, metas, images);
    }
}

inline std::string trim_ascii(std::string value) {
    const auto first = std::find_if_not(value.begin(), value.end(), [](unsigned char ch) { return std::isspace(ch); });
    const auto last = std::find_if_not(value.rbegin(), value.rend(), [](unsigned char ch) { return std::isspace(ch); }).base();
    if (first >= last) return {};
    return std::string(first, last);
}

inline std::string normalize_candidate(const std::string& candidate, const std::string& page_url) {
    const std::string cleaned = trim_ascii(candidate);
    if (cleaned.empty()) return {};
    xmlChar* resolved = xmlBuildURI(BAD_CAST cleaned.c_str(), BAD_CAST page_url.c_str());
    if (resolved == nullptr) return {};
    std::unique_ptr<xmlChar, decltype(xmlFree)> uri(resolved, xmlFree);
    try {
        (void)validate_https_url(reinterpret_cast<const char*>(uri.get()));
    } catch (const std::invalid_argument&) {
        return {};
    }
    std::unique_ptr<CURLU, decltype(&curl_url_cleanup)> handle(curl_url(), &curl_url_cleanup);
    if (!handle || curl_url_set(handle.get(), CURLUPART_URL, reinterpret_cast<const char*>(uri.get()), CURLU_DISALLOW_USER) != CURLUE_OK) {
        return {};
    }
    (void)curl_url_set(handle.get(), CURLUPART_FRAGMENT, nullptr, 0);
    char* normalized = nullptr;
    if (curl_url_get(handle.get(), CURLUPART_URL, &normalized, CURLU_NO_DEFAULT_PORT) != CURLUE_OK) return {};
    std::unique_ptr<char, decltype(&curl_free)> result(normalized, &curl_free);
    return result.get();
}

inline std::vector<std::string> extract_image_urls(const std::string& html, const std::string& page_url) {
    if (html.size() > kMaximumPageBytes) throw std::invalid_argument("Product HTML exceeds the configured size limit");
    (void)validate_https_url(page_url);
    htmlDocPtr raw_document = htmlReadMemory(html.data(), static_cast<int>(html.size()), page_url.c_str(), "UTF-8",
                                             HTML_PARSE_NONET | HTML_PARSE_NOERROR | HTML_PARSE_NOWARNING | HTML_PARSE_COMPACT);
    if (raw_document == nullptr) throw std::invalid_argument("Product response is not parseable HTML");
    std::unique_ptr<xmlDoc, decltype(&xmlFreeDoc)> document(raw_document, &xmlFreeDoc);
    std::vector<xmlNode*> scripts;
    std::vector<xmlNode*> metas;
    std::vector<xmlNode*> images;
    collect_nodes(xmlDocGetRootElement(document.get()), scripts, metas, images);

    std::vector<std::string> candidates;
    for (xmlNode* script : scripts) {
        try {
            const auto value = nlohmann::json::parse(node_text(script));
            collect_json_images(value, candidates);
        } catch (const nlohmann::json::exception&) {
            continue;
        }
    }
    for (xmlNode* meta : metas) {
        const auto key = lower_ascii(xml_attribute(meta, "property"));
        const auto name = lower_ascii(xml_attribute(meta, "name"));
        if (key == "og:image" || name == "twitter:image") {
            const auto content = xml_attribute(meta, "content");
            if (!content.empty()) candidates.push_back(content);
        }
    }
    for (xmlNode* image : images) {
        for (const auto* attribute : {"src", "data-src", "data-original", "data-lazy-src"}) {
            const auto source = xml_attribute(image, attribute);
            if (!source.empty()) candidates.push_back(source);
        }
        const auto srcset = xml_attribute(image, "srcset");
        std::size_t offset = 0;
        while (offset < srcset.size()) {
            const auto end = srcset.find(',', offset);
            const auto item = trim_ascii(srcset.substr(offset, end == std::string::npos ? std::string::npos : end - offset));
            const auto whitespace = item.find_first_of(" \t\r\n");
            const auto source = item.substr(0, whitespace);
            if (!source.empty()) candidates.push_back(source);
            if (end == std::string::npos) break;
            offset = end + 1;
        }
    }

    std::vector<std::string> result;
    for (const auto& candidate : candidates) {
        const auto normalized = normalize_candidate(candidate, page_url);
        if (normalized.empty() || std::find(result.begin(), result.end(), normalized) != result.end()) continue;
        result.push_back(normalized);
        if (result.size() == kMaximumCandidates) break;
    }
    return result;
}

struct GalleryOptions {
    int minimum_width = 600;
    int minimum_height = 600;
    std::size_t minimum_photos = kMinimumPhotos;
    std::string browser_mode = "auto";
};

using Fetcher = std::function<FetchResult(const std::string&, std::size_t)>;
using BrowserRenderer = std::function<std::string(const std::string&)>;

class TemporaryDirectory {
public:
    explicit TemporaryDirectory(const fs::path& parent, const std::string& prefix) {
        std::random_device random;
        for (int attempt = 0; attempt < 16; ++attempt) {
            path_ = parent / ("." + prefix + "-" + std::to_string(random()));
            std::error_code error;
            if (fs::create_directory(path_, error)) return;
            if (error != std::errc::file_exists) throw std::runtime_error("Could not create temporary media workspace");
        }
        throw std::runtime_error("Could not reserve a unique temporary media workspace");
    }
    TemporaryDirectory(const TemporaryDirectory&) = delete;
    TemporaryDirectory& operator=(const TemporaryDirectory&) = delete;
    ~TemporaryDirectory() {
        std::error_code ignored;
        fs::remove_all(path_, ignored);
    }
    const fs::path& path() const { return path_; }

private:
    fs::path path_;
};

inline std::uint64_t average_hash(const DecodedRgbImage& image) {
    if (image.width <= 0 || image.height <= 0 || image.pixels.empty()) {
        throw std::invalid_argument("Image is empty");
    }
    SwsContext* raw_scale = sws_getContext(image.width, image.height, AV_PIX_FMT_RGB24, 8, 8,
                                            AV_PIX_FMT_GRAY8, SWS_LANCZOS, nullptr, nullptr, nullptr);
    if (raw_scale == nullptr) throw std::runtime_error("Could not create duplicate-image analyzer");
    struct ScaleCloser {
        void operator()(SwsContext* value) const { sws_freeContext(value); }
    };
    std::unique_ptr<SwsContext, ScaleCloser> scale(raw_scale);
    std::vector<unsigned char> gray(8 * 16 + 64);
    const unsigned char* source_data[4] = {image.pixels.data(), nullptr, nullptr, nullptr};
    const int source_stride[4] = {image.width * 3, 0, 0, 0};
    unsigned char* target_data[4] = {gray.data(), nullptr, nullptr, nullptr};
    const int target_stride[4] = {16, 0, 0, 0};
    if (sws_scale(scale.get(), source_data, source_stride, 0, image.height,
                  target_data, target_stride) != 8) {
        throw std::runtime_error("Could not analyze image similarity");
    }
    unsigned int sum = 0;
    for (int row = 0; row < 8; ++row) {
        for (int column = 0; column < 8; ++column) sum += gray[static_cast<std::size_t>(row) * 16 + column];
    }
    const double mean = static_cast<double>(sum) / 64.0;
    std::uint64_t hash = 0;
    for (int row = 0; row < 8; ++row) {
        for (int column = 0; column < 8; ++column) {
            const auto value = gray[static_cast<std::size_t>(row) * 16 + column];
            if (value >= mean) hash |= (std::uint64_t{1} << (row * 8 + column));
        }
    }
    return hash;
}

inline int hamming_distance(std::uint64_t left, std::uint64_t right) {
    return std::popcount(left ^ right);
}

inline bool load_usable_image(const std::vector<unsigned char>& data, const fs::path& workspace,
                              std::size_t index, int minimum_width, int minimum_height,
                              fs::path& normalized_path, std::string& digest, std::uint64_t& image_hash) {
    const fs::path source_path = workspace / ("source-" + std::to_string(index) + ".img");
    normalized_path = workspace / ("normalized-" + std::to_string(index) + ".jpg");
    {
        std::ofstream output(source_path, std::ios::binary | std::ios::trunc);
        if (!output) throw std::runtime_error("Could not create temporary media file");
        output.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
        if (!output) throw std::runtime_error("Could not write temporary media file");
    }
    DecodedRgbImage source;
    try {
        source = decode_rgb_image(source_path.string(), 30000000);
    } catch (const std::exception&) {
        fs::remove(source_path);
        return false;
    }
    if (source.width < minimum_width || source.height < minimum_height) {
        fs::remove(source_path);
        return false;
    }
    digest = sha256_file(source_path);
    const auto result = run_process({
        "ffmpeg", "-y", "-hide_banner", "-loglevel", "error", "-i", source_path.string(),
        "-vf", "scale=1920:1920:force_original_aspect_ratio=decrease", "-frames:v", "1",
        "-q:v", "2", normalized_path.string(),
    });
    fs::remove(source_path);
    if (result.timed_out || result.exit_code != 0 || !fs::is_regular_file(normalized_path)) {
        std::error_code ignored;
        fs::remove(normalized_path, ignored);
        return false;
    }
    try {
        image_hash = average_hash(decode_rgb_image(normalized_path.string(), 4000000));
    } catch (const std::exception&) {
        fs::remove(normalized_path);
        return false;
    }
    return true;
}

inline fs::path canonical_child_path(const fs::path& assets_root, const fs::path& output_dir) {
    std::error_code error;
    const auto assets = fs::canonical(assets_root, error);
    if (error || !fs::is_directory(assets)) throw std::invalid_argument("Assets root must be an existing directory");
    const auto absolute_output = output_dir.is_absolute() ? output_dir : fs::current_path() / output_dir;
    const auto output = fs::weakly_canonical(absolute_output, error);
    if (error) throw std::invalid_argument("Could not resolve gallery output directory");
    const auto relative = output.lexically_relative(assets);
    if (relative.empty() || relative.is_absolute() || *relative.begin() == "..") {
        throw std::invalid_argument("Output directory must be a new child under repository assets/");
    }
    const auto status = fs::symlink_status(absolute_output, error);
    if (!error && fs::is_symlink(status)) throw std::invalid_argument("Output directory cannot be a symlink");
    if (!error && fs::exists(status)) throw std::filesystem::filesystem_error(
        "Output directory already exists", absolute_output, std::make_error_code(std::errc::file_exists));
    if (error && error != std::errc::no_such_file_or_directory) {
        throw std::invalid_argument("Could not inspect gallery output directory");
    }
    return output;
}

inline std::vector<fs::path> stage_gallery(const std::string& page_url, const fs::path& output_dir,
                                           const fs::path& assets_root, const GalleryOptions& options,
                                           const Fetcher& fetch = fetch_https,
                                           const BrowserRenderer& render_browser = {}) {
    (void)validate_https_url(page_url);
    if (options.minimum_width < 1 || options.minimum_height < 1 || options.minimum_photos < 1 ||
        options.minimum_photos > kMinimumPhotos) {
        throw std::invalid_argument("Invalid image dimensions or photo count");
    }
    if (options.browser_mode != "auto" && options.browser_mode != "always" && options.browser_mode != "never") {
        throw std::invalid_argument("Browser mode must be auto, always, or never");
    }
    const auto output_root = canonical_child_path(assets_root, output_dir);
    TemporaryDirectory workspace(fs::temp_directory_path(), "product-gallery-work");
    const auto page = fetch(page_url, kMaximumPageBytes);
    if (page.body.size() > kMaximumPageBytes) {
        throw std::invalid_argument("Product HTML exceeds the configured size limit");
    }
    std::string page_html(page.body.begin(), page.body.end());
    if (page.content_type.find("html") == std::string::npos) {
        const auto lower_page = lower_ascii(page_html.substr(0, std::min<std::size_t>(page_html.size(), 256)));
        if (lower_page.find("<html") == std::string::npos && lower_page.find("<!doctype html") == std::string::npos) {
            throw std::invalid_argument("Product URL did not return an HTML page");
        }
    }
    auto candidates = extract_image_urls(page_html, page_url);
    std::vector<fs::path> accepted;
    std::vector<std::string> hashes;
    std::vector<std::uint64_t> average_hashes;
    std::size_t total_bytes = 0;
    std::size_t next_index = 0;
    std::vector<std::string> seen_urls;
    const auto collect_images = [&](const std::vector<std::string>& image_urls) {
        for (const auto& image_url : image_urls) {
            if (accepted.size() >= options.minimum_photos) break;
            if (std::find(seen_urls.begin(), seen_urls.end(), image_url) != seen_urls.end()) continue;
            seen_urls.push_back(image_url);
            FetchResult image_response;
            try {
                image_response = fetch(image_url, kMaximumImageBytes);
            } catch (const std::exception&) {
                continue;
            }
            if (image_response.body.size() > kMaximumImageBytes) {
                throw std::invalid_argument("Remote image exceeds the configured size limit");
            }
            if (image_response.body.size() > kMaximumTotalImageBytes - total_bytes) break;
            total_bytes += image_response.body.size();
            if (total_bytes > kMaximumTotalImageBytes) break;
            if (!image_response.content_type.empty() && !image_response.content_type.starts_with("image/")) continue;
            fs::path normalized;
            std::string digest;
            std::uint64_t image_hash = 0;
            if (!load_usable_image(image_response.body, workspace.path(), next_index++, options.minimum_width,
                                   options.minimum_height, normalized, digest, image_hash)) continue;
            if (std::find(hashes.begin(), hashes.end(), digest) != hashes.end()) {
                fs::remove(normalized);
                continue;
            }
            if (std::any_of(average_hashes.begin(), average_hashes.end(), [&](std::uint64_t prior) {
                    return hamming_distance(image_hash, prior) <= 4;
                })) {
                fs::remove(normalized);
                continue;
            }
            hashes.push_back(std::move(digest));
            average_hashes.push_back(image_hash);
            accepted.push_back(std::move(normalized));
        }
    };
    collect_images(candidates);
    std::string browser_error;
    if (accepted.size() < options.minimum_photos && options.browser_mode != "never") {
        try {
            if (!render_browser) throw std::runtime_error("optional browser helper is unavailable");
            const auto rendered_html = render_browser(page_url);
            collect_images(extract_image_urls(rendered_html, page_url));
        } catch (const std::exception& error) {
            browser_error = error.what();
            if (options.browser_mode == "always") {
                throw std::runtime_error("Playwright gallery extraction failed: " + browser_error);
            }
        }
    }
    if (accepted.size() < options.minimum_photos) {
        const auto note = browser_error.empty() ? "" : "; browser fallback unavailable";
        throw std::runtime_error("Only " + std::to_string(accepted.size()) + " unique high-resolution images found; " +
                                 std::to_string(options.minimum_photos) + " required" + note + ". No assets were written.");
    }

    const auto parent = output_root.parent_path();
    fs::create_directories(parent);
    const auto final_output = canonical_child_path(assets_root, output_root);
    TemporaryDirectory staging(parent, output_root.filename().string());
    std::vector<std::string> names;
    for (int index = 1; index <= 5; ++index) {
        char name[32];
        std::snprintf(name, sizeof(name), "scene_%02d.jpg", index);
        names.emplace_back(name);
    }
    for (int index = 1; index <= 4; ++index) {
        char name[32];
        std::snprintf(name, sizeof(name), "beat_%02d.jpg", index);
        names.emplace_back(name);
    }
    std::vector<fs::path> result;
    for (std::size_t index = 0; index < options.minimum_photos; ++index) {
        const auto staged_path = staging.path() / names[index];
        fs::copy_file(accepted[index], staged_path, fs::copy_options::none);
        result.push_back(final_output / names[index]);
    }
    fs::rename(staging.path(), final_output);
    return result;
}

}  // namespace product_media
