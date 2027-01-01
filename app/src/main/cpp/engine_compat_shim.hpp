// SpektraLab Android Custom — Engine C ABI compatibility shim
// Bridges newer JNI helper calls against upstream JamesQiu2005/SpektraLab@445e314
// + patches/engine-android.patch cleanly without modifying upstream engine ABI.
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "spektrafilm/spk_engine.h"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <vector>

struct spk_progress_tick {
    uint32_t fired = 0;
    uint32_t total = 0;
    uint32_t band = 0;
    uint32_t bands = 0;
    uint32_t cancelled = 0;
    uint32_t done = 0;
};

using spk_rgb_row_pull_fn = int (*)(void* context, uint32_t first_row, uint32_t rows, float* out);
using spk_rgba16_row_sink_fn = int (*)(void* context, uint32_t width, uint32_t height,
                                       uint32_t first_row, uint32_t rows,
                                       const uint16_t* pixels) noexcept;

inline const char* spk_device_caps(spk_engine*) {
    return "{\"backend\":\"vulkan\",\"custom_fork\":true}";
}

inline int spk_progress_tick_read(spk_session*, spk_progress_tick*) {
    return 0;
}

inline void spk_export_stage(spk_session*, const char*) {}

inline void spk_keep_float_result(spk_session*, int) {}

inline spk_status spk_copy_float_range(spk_session*, float*, uint32_t, uint32_t) {
    return SPK_ERR_INVALID_ARGUMENT;
}

inline spk_session* spk_open_rgb_rows(spk_engine* engine, uint32_t width, uint32_t height,
                                      spk_rgb_row_pull_fn pull, void* context) {
    if (!engine || !pull || width == 0 || height == 0) return nullptr;
    std::vector<float> buf(size_t(width) * height * 3u);
    constexpr uint32_t kBand = 128;
    for (uint32_t y = 0; y < height; y += kBand) {
        const uint32_t n = std::min(kBand, height - y);
        if (!pull(context, y, n, buf.data() + size_t(y) * width * 3u)) return nullptr;
    }
    spk_image img{};
    img.data = buf.data();
    img.width = width;
    img.height = height;
    img.channels = 3;
    char* open_json = nullptr;
    spk_session* s = spk_open(engine, &img, nullptr, &open_json);
    if (open_json) spk_string_free(open_json);
    return s;
}

inline spk_session* spk_open_export_rgb_rows(spk_engine* engine, uint32_t width, uint32_t height,
                                             spk_rgb_row_pull_fn pull, void* context) {
    return spk_open_rgb_rows(engine, width, height, pull, context);
}

inline spk_status spk_render_export(spk_session* session, const char* tier, spk_result* out) {
    return spk_render(session, tier, out);
}

inline spk_status spk_render_export_rows(spk_session* session, const char* tier,
                                         spk_rgba16_row_sink_fn sink, void* context,
                                         spk_result* out) {
    if (!session || !sink || !out) return SPK_ERR_INVALID_ARGUMENT;
    spk_result tmp{};
    const spk_status st = spk_render(session, tier, &tmp);
    if (st != SPK_OK) return st;
    const uint32_t w = tmp.width;
    const uint32_t h = tmp.height;
    const uint32_t stride = tmp.row_stride_px ? tmp.row_stride_px : w;
    if (!tmp.rgba16 || w == 0 || h == 0) {
        spk_result_free(&tmp);
        return SPK_ERR_IO;
    }
    constexpr uint32_t kBand = 128;
    std::vector<uint16_t> packed;
    if (stride != w) packed.resize(size_t(w) * kBand * 4u);
    int ok = 1;
    for (uint32_t y = 0; y < h && ok; y += kBand) {
        const uint32_t n = std::min(kBand, h - y);
        if (stride == w) {
            ok = sink(context, w, h, y, n, tmp.rgba16 + size_t(y) * w * 4u);
        } else {
            for (uint32_t r = 0; r < n; ++r) {
                std::memcpy(packed.data() + size_t(r) * w * 4u,
                            tmp.rgba16 + size_t(y + r) * stride * 4u,
                            size_t(w) * 4u * sizeof(uint16_t));
            }
            ok = sink(context, w, h, y, n, packed.data());
        }
    }
    // Preserve result dimensions/metadata for ExportRgba16Spool::map while releasing engine buffer.
    *out = tmp;
    spk_result_free(&tmp);
    out->width = w;
    out->height = h;
    out->row_stride_px = w;
    out->rgba16 = nullptr;
    out->texture = nullptr;
    out->owner = nullptr;
    return ok ? SPK_OK : SPK_ERR_IO;
}
