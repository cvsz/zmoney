#pragma once

#include <iostream>
#include <string>

extern "C" {
#include <libavutil/buffer.h>
#include <libavutil/hwcontext.h>
}

class GpuDeviceContext {
public:
    explicit GpuDeviceContext(bool enable_hw = false) {
        if (!enable_hw) {
            std::cout << "[GpuDeviceContext] CPU/RAM mode selected; CUDA/VAAPI not initialized\n";
            return;
        }

        if (try_create(AV_HWDEVICE_TYPE_CUDA, nullptr)) {
            type_ = AV_HWDEVICE_TYPE_CUDA;
            std::cout << "[GpuDeviceContext] Initialized shared CUDA hardware context\n";
            return;
        }

#if defined(__linux__)
        const char* render_nodes[] = {"/dev/dri/renderD128", "/dev/dri/renderD129", nullptr};
        for (const char* node : render_nodes) {
            if (try_create(AV_HWDEVICE_TYPE_VAAPI, node)) {
                type_ = AV_HWDEVICE_TYPE_VAAPI;
                std::cout << "[GpuDeviceContext] Initialized shared VAAPI hardware context ("
                          << (node ? node : "default") << ")\n";
                return;
            }
        }
#endif

        std::cout << "[GpuDeviceContext] No CUDA/VAAPI GPU context available; using CPU mode\n";
    }

    ~GpuDeviceContext() {
        if (dev_ctx_) {
            av_buffer_unref(&dev_ctx_);
        }
    }

    GpuDeviceContext(const GpuDeviceContext&) = delete;
    GpuDeviceContext& operator=(const GpuDeviceContext&) = delete;

    AVBufferRef* raw() const { return dev_ctx_; }
    AVHWDeviceType type() const { return type_; }
    bool is_valid() const { return dev_ctx_ != nullptr; }

private:
    bool try_create(AVHWDeviceType type, const char* device_str) {
        AVBufferRef* tmp = nullptr;
        if (av_hwdevice_ctx_create(&tmp, type, device_str, nullptr, 0) >= 0) {
            dev_ctx_ = tmp;
            return true;
        }
        return false;
    }

    AVBufferRef* dev_ctx_ = nullptr;
    AVHWDeviceType type_ = AV_HWDEVICE_TYPE_NONE;
};
