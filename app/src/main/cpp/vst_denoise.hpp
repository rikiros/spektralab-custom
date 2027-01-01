// SpektraLab Android Custom (Vulkan-only fork)
// Based on https://github.com/SAINTTaiYi/SpektraLab-Android
// Copyright (C) 2026 SAINTTaiYi and contributors.
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Tier 1 Anti-Plastic RAW Denoise:
// Linear-domain Generalized Anscombe Transform (GAT) + Opponent-space (Y, Co, Cg)
// luma-guided multi-scale a-trous B3-spline wavelet chroma denoiser and
// edge-preserving, micro-detail-retaining luminance denoiser.
#pragma once

#include <cstdint>

namespace spk_denoise {

struct VstDenoiseParams {
    // Chroma wavelet denoise strength (0 = off, 1 = calibrated 1x sigma, 2 = strong).
    // When luma_strength == 0, luminance Y is 100% preserved bit-for-bit.
    float chroma_strength = 0.0f;
    // Edge-preserving luminance wavelet denoise strength (0 = off, 1 = gentle, 2 = strong).
    float luma_strength = 0.0f;
    // High-frequency micro-texture retention [0..1] (0.45 default prevents plastic skin/foliage).
    float detail_retention = 0.45f;
    // Optional physical sensor noise model from DNG NoiseProfile: var(x) = shot * x + read.
    // When shot <= 0 and read <= 0, the model is estimated robustly from fine-band green MAD.
    double noise_shot = 0.0;
    double noise_read = 0.0;
};

struct NoiseEstimate {
    double shot = 0.0;
    double read = 0.0;
    float fine_sigma = 0.0f;
};

// Estimate sensor noise sigma directly from linear float32 RGB [width * height * 3].
NoiseEstimate estimate_linear_noise(const float* rgb, uint32_t width, uint32_t height,
                                    double profile_shot, double profile_read);

// Apply Tier 1 anti-plastic VST wavelet denoise in-place on linear float32 RGB.
// Preserves >1.0 DCG16/HDR highlight headroom and leaves Y untouched when luma_strength == 0.
void apply_vst_wavelet_denoise(float* rgb, uint32_t width, uint32_t height,
                               const VstDenoiseParams& params);

}  // namespace spk_denoise
