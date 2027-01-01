// SpektraLab Android Custom (Vulkan-only fork)
// Based on https://github.com/SAINTTaiYi/SpektraLab-Android
// Copyright (C) 2026 SAINTTaiYi and contributors.
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Tier 2 Pro AI RAW Denoise (RawNIND / NAFNet ONNX via ONNX Runtime C API).
// Supports tiled overlap-feathered inference on arbitrary resolutions (12MP/50MP/200MP)
// and instant anti-plastic Chroma / Luma / Detail-Retention residual blending.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace spk_ai_denoise {

struct AiBlendParams {
    bool enabled = false;
    float chroma_blend = 0.90f;      // [0..1] how much AI chroma replaces raw chroma
    float luma_blend = 0.50f;        // [0..1] how much AI luma replaces raw luma
    float detail_retention = 0.35f;  // [0..1] high-frequency micro-texture mix-back
};

struct AiStatus {
    bool runtime_available = false;
    bool model_loaded = false;
    std::string model_path;
    std::string provider;
    std::string last_error;
};

// Load an ONNX denoising model (e.g. Darktable RawNIND denoise-nind.onnx or NAFNet-RGB).
// Dynamically resolves libonnxruntime.so so builds without ORT still work gracefully.
bool load_model(const std::string& onnx_path, std::string& error_out);

void unload_model();
AiStatus status();

// Run tiled overlap-feathered inference on linear float32 RGB [width * height * 3].
// Writes denoised linear RGB into `out_rgb` (same dimensions).
bool run_tiled_rgb(const float* in_rgb, uint32_t width, uint32_t height,
                   std::vector<float>& out_rgb, std::string& error_out);

// Anti-plastic opponent-space blend between untouched linear RAW (`orig_rgb`) and
// cached AI output (`ai_rgb`) using separate Chroma Blend, Luma Blend, and
// high-frequency Laplacian Detail-Retention mix-back. Runs in ~5-15 ms.
void blend_anti_plastic(const float* orig_rgb, const float* ai_rgb,
                        float* dst_rgb, uint32_t width, uint32_t height,
                        const AiBlendParams& params);

}  // namespace spk_ai_denoise
