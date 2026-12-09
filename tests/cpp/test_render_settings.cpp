#include "RenderSettings.hpp"

int main() {
    const RenderSettings settings;
    return settings.use_hardware ? 1 : 0;
}
