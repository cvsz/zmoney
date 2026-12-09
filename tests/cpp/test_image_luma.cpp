#include "ImageLuma.hpp"

#include <cmath>
#include <iostream>
#include <stdexcept>

namespace {
void expect(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}
}  // namespace

int main() {
    const uint8_t rgb[] = {255, 0, 0, 0, 255, 0, 0, 0, 255};
    const double actual = mean_rgb_luma(rgb, 3);
    expect(std::abs(actual - (0.299 * 255 + 0.587 * 255 + 0.114 * 255) / 3.0) < 0.001,
           "RGB luma must use the existing Rec. 601 weights");
    bool rejected = false;
    try {
        (void)mean_rgb_luma(nullptr, 0);
    } catch (const std::invalid_argument&) {
        rejected = true;
    }
    expect(rejected, "reject an empty RGB image");
    std::cout << "Image luma tests passed\n";
}
