// SpektraLab Android Custom (Vulkan-only fork)
// Based on https://github.com/SAINTTaiYi/SpektraLab-Android
// Copyright (C) 2026 SAINTTaiYi and contributors.
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Zero-dependency DNG OpcodeList2/3 & metadata evaluator for smartphone RAWs
// (including Rawr Bayer, 50MP high-res, stacked/linear, and 16-bit DCG16 DNGs).
// Supports:
//   - Opcode 9: GainMap (1-plane, 3-plane RGB, and 4-plane Bayer RGGB grids)
//   - Opcode 4/5: FixBadPixelsConstant / FixBadPixelsList
//   - Opcode 1: WarpRectilinear (multi-plane R/G/B lateral CA extraction)
//   - DNG NoiseProfile (tag 51041) & BaselineExposure (tag 50730) across IFD0 + SubIFDs
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace spk_dng {

struct GainMap {
    uint32_t top = 0, left = 0, bottom = 0, right = 0;
    uint32_t plane = 0, planes = 1;
    uint32_t row_pitch = 1, col_pitch = 1;
    uint32_t map_points_v = 0, map_points_h = 0;
    double map_spacing_v = 0.0, map_spacing_h = 0.0;
    double map_origin_v = 0.0, map_origin_h = 0.0;
    uint32_t map_planes = 1;
    std::vector<float> gains;  // size = map_points_v * map_points_h * map_planes

    bool valid() const {
        return map_points_v >= 2 && map_points_h >= 2 && map_planes >= 1 &&
               gains.size() == size_t(map_points_v) * map_points_h * map_planes;
    }
};

struct BadPixelPoint {
    uint32_t row = 0;
    uint32_t col = 0;
};

struct BadPixelRect {
    uint32_t top = 0, left = 0, bottom = 0, right = 0;
};

struct WarpPlane {
    double kr[4] = {1.0, 0.0, 0.0, 0.0};
    double kt[2] = {0.0, 0.0};
};

struct WarpRectilinear {
    bool present = false;
    uint32_t planes = 0;
    WarpPlane plane[3];
    double cx = 0.5, cy = 0.5;
};

struct NoiseProfile {
    bool present = false;
    // Green-channel (or average) shot-noise S and read-noise O: var(x) = S * x + O
    double shot = 0.0;
    double read = 0.0;
    std::vector<double> raw_pairs;  // [S0, O0, S1, O1, ...]
};

struct DngMetadata {
    std::vector<GainMap> gain_maps;
    std::vector<BadPixelPoint> bad_points;
    std::vector<BadPixelRect> bad_rects;
    bool has_bad_pixel_constant = false;
    uint32_t bad_pixel_constant = 0;
    WarpRectilinear warp;
    NoiseProfile noise_profile;
    bool has_baseline_exposure = false;
    double baseline_exposure = 0.0;
    uint32_t sensor_width = 0;
    uint32_t sensor_height = 0;
    bool is_linear_dng = false;
    uint32_t bits_per_sample = 0;
};

// Parse DNG IFD0 + SubIFDs from a file path (reads headers/IFDs on demand, safe for 200MP DNGs).
bool parse_dng_file(const char* path, DngMetadata& out);

// Parse DNG from an in-memory buffer (used by unit tests and small probes).
bool parse_dng_buffer(const uint8_t* data, size_t size, DngMetadata& out);

// Apply parsed GainMaps (Opcode 9) to a linear float32 RGB image [width * height * 3].
// Handles LibRaw orientation flip (`raw_flip` in 0..7 matching dcraw flip convention)
// and Bayer 4-plane / RGB 3-plane / 1-plane GainMaps smoothly via bilinear interpolation.
void apply_gain_maps(float* rgb, uint32_t width, uint32_t height,
                     int raw_flip, const DngMetadata& meta);

// Apply parsed FixBadPixelsList / FixBadPixelsConstant repairs + isolated impulse hot-pixel
// suppression on a linear float32 RGB image [width * height * 3].
void apply_bad_pixel_fix(float* rgb, uint32_t width, uint32_t height,
                         int raw_flip, const DngMetadata& meta);

// Apply lateral chromatic aberration (per-channel radial R/B scaling around cx, cy)
// combining auto multi-plane WarpRectilinear delta + manual user R/B fringe sliders (-1..+1).
void apply_lateral_ca(float* rgb, uint32_t width, uint32_t height,
                      const WarpRectilinear& warp,
                      float manual_ca_red, float manual_ca_blue);

// Apply linear-space keystone / perspective warp (vertical & horizontal tilt in -1..+1)
// and radial lens vignette correction (-1..+1) prior to spectral film printing.
void apply_keystone_and_vignette(float* rgb, uint32_t width, uint32_t height,
                                 float keystone_v, float keystone_h,
                                 float lens_vignette);

// Sanitize linear float RGB buffer after decode (eliminates NaN/Inf/negative values
// while preserving >1.0 DCG16 / HDR linear highlight headroom).
void sanitize_linear_headroom(float* rgb, size_t pixel_count);

}  // namespace spk_dng
