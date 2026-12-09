#pragma once

#include <cmath>
#include <cstdlib>
#include <iomanip>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include <nlohmann/json.hpp>

inline constexpr double kTargetIntegratedLufs = -14.0;
inline constexpr double kIntegratedLufsTolerance = 1.0;
inline constexpr double kMaximumTruePeakDbtp = -1.0;
inline constexpr double kNormalizeTruePeakDbtp = -1.5;

struct LoudnessMetrics {
    double integrated_lufs = 0.0;
    double true_peak_dbtp = 0.0;
};

inline double parse_loudness_value(const nlohmann::json& value, const char* field) {
    double parsed = 0.0;
    if (value.is_number()) {
        parsed = value.get<double>();
    } else if (value.is_string()) {
        const auto text = value.get<std::string>();
        std::size_t consumed = 0;
        try {
            parsed = std::stod(text, &consumed);
        } catch (const std::exception&) {
            throw std::runtime_error(std::string("FFmpeg loudness field is not numeric: ") + field);
        }
        if (consumed != text.size()) {
            throw std::runtime_error(std::string("FFmpeg loudness field is not numeric: ") + field);
        }
    } else {
        throw std::runtime_error(std::string("FFmpeg loudness field is missing or invalid: ") + field);
    }
    if (!std::isfinite(parsed)) {
        throw std::runtime_error(std::string("FFmpeg loudness field is not finite: ") + field);
    }
    return parsed;
}

inline LoudnessMetrics parse_loudness_report(std::string_view output) {
    std::size_t start = 0;
    while ((start = output.find('{', start)) != std::string_view::npos) {
        std::size_t end = start;
        std::size_t depth = 0;
        bool in_string = false;
        bool escaped = false;
        for (; end < output.size(); ++end) {
            const char character = output[end];
            if (in_string) {
                if (escaped) escaped = false;
                else if (character == '\\') escaped = true;
                else if (character == '"') in_string = false;
                continue;
            }
            if (character == '"') in_string = true;
            else if (character == '{') ++depth;
            else if (character == '}' && --depth == 0) break;
        }
        if (end == output.size()) break;

        const auto object_text = output.substr(start, end - start + 1);
        const auto report = nlohmann::json::parse(object_text, nullptr, false);
        if (report.is_object() && report.contains("input_i") && report.contains("input_tp")) {
            return {
                parse_loudness_value(report.at("input_i"), "input_i"),
                parse_loudness_value(report.at("input_tp"), "input_tp"),
            };
        }
        start = end + 1;
    }
    throw std::runtime_error("FFmpeg did not produce finite integrated loudness and true-peak measurements");
}

inline std::vector<std::string> validate_loudness(const LoudnessMetrics& metrics) {
    std::vector<std::string> failures;
    if (!std::isfinite(metrics.integrated_lufs)) {
        failures.emplace_back("integrated loudness measurement is missing or non-finite");
    } else if (std::abs(metrics.integrated_lufs - kTargetIntegratedLufs) > kIntegratedLufsTolerance) {
        std::ostringstream message;
        message << std::fixed << std::setprecision(2)
                << "integrated loudness " << metrics.integrated_lufs
                << " LUFS is outside " << kTargetIntegratedLufs << " ± "
                << kIntegratedLufsTolerance << " LU";
        failures.push_back(message.str());
    }
    if (!std::isfinite(metrics.true_peak_dbtp)) {
        failures.emplace_back("true-peak measurement is missing or non-finite");
    } else if (metrics.true_peak_dbtp > kMaximumTruePeakDbtp) {
        std::ostringstream message;
        message << std::fixed << std::setprecision(2)
                << "true peak " << metrics.true_peak_dbtp
                << " dBTP exceeds " << kMaximumTruePeakDbtp << " dBTP";
        failures.push_back(message.str());
    }
    return failures;
}
