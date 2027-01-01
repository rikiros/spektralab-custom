// SpektraLab Android Custom — Engine C ABI compatibility shim
// Bridges newer JNI helper calls and parameter deltas against upstream
// JamesQiu2005/SpektraLab@445e314 + patches/engine-android.patch cleanly.
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "spektrafilm/spk_engine.h"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <string>
#include <unordered_set>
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

namespace spk_shim {

inline std::mutex& schema_mutex() {
    static std::mutex mu;
    return mu;
}

inline std::unordered_set<std::string>& allowed_keys() {
    static std::unordered_set<std::string> keys;
    return keys;
}

// Known post-patch keys sent by v1.7.8gn MainActivity.java that are not in
// JamesQiu2005/SpektraLab@445e314 + patches/engine-android.patch.
inline bool is_known_unsupported_key(const std::string& k) {
    static const std::unordered_set<std::string> kDrop = {
        "date_imprint_ink_r", "date_imprint_ink_g", "date_imprint_ink_b",
        "developer_depletion",
        "lens_distortion", "lens_distortion_c1", "lens_distortion_c3",
        "lens_distortion_center_x", "lens_distortion_center_y",
        "lens_distortion_gain", "lens_distortion_k2", "lens_distortion_k3",
        "lens_distortion_t0", "lens_distortion_t1",
        "scan_hdr_headroom",
    };
    return kDrop.find(k) != kDrop.end();
}

// Parse top-level or "params"/"properties" keys from spk_params_schema JSON.
inline void init_schema_keys(spk_engine* engine) {
    if (!engine) return;
    const char* raw = spk_params_schema(engine);
    if (!raw || !*raw) return;
    std::unordered_set<std::string> found;
    const char* p = raw;
    // Extract every `"name":"<key>"` or object key matching snake_case param identifiers.
    while (*p) {
        if (*p == '"') {
            ++p;
            const char* s = p;
            while (*p && *p != '"') {
                if (*p == '\\' && p[1]) p += 2;
                else ++p;
            }
            const std::string tok(s, size_t(p - s));
            if (*p == '"') ++p;
            while (*p && std::isspace(static_cast<unsigned char>(*p))) ++p;
            if (*p == ':' && !tok.empty() && tok.size() < 64) {
                found.insert(tok);
            }
            if (tok == "name" && *p == ':') {
                ++p;
                while (*p && std::isspace(static_cast<unsigned char>(*p))) ++p;
                if (*p == '"') {
                    ++p;
                    const char* ns = p;
                    while (*p && *p != '"') {
                        if (*p == '\\' && p[1]) p += 2;
                        else ++p;
                    }
                    found.emplace(ns, size_t(p - ns));
                    if (*p == '"') ++p;
                }
            }
        } else {
            ++p;
        }
    }
    if (found.size() >= 10) {
        std::lock_guard<std::mutex> lk(schema_mutex());
        allowed_keys().swap(found);
    }
}

inline void skip_ws(const char*& p) {
    while (*p && std::isspace(static_cast<unsigned char>(*p))) ++p;
}

inline bool skip_json_string(const char*& p) {
    if (*p != '"') return false;
    ++p;
    while (*p) {
        if (*p == '\\' && p[1]) { p += 2; continue; }
        if (*p == '"') { ++p; return true; }
        ++p;
    }
    return false;
}

inline bool skip_json_value(const char*& p) {
    skip_ws(p);
    if (!*p) return false;
    if (*p == '"') return skip_json_string(p);
    if (*p == '{' || *p == '[') {
        const char open = *p, close = (open == '{') ? '}' : ']';
        int depth = 0;
        while (*p) {
            if (*p == '"') {
                if (!skip_json_string(p)) return false;
                continue;
            }
            if (*p == open) ++depth;
            else if (*p == close) {
                --depth;
                ++p;
                if (depth == 0) return true;
                continue;
            }
            ++p;
        }
        return false;
    }
    // Number, true, false, null
    while (*p && *p != ',' && *p != '}' && *p != ']' &&
           !std::isspace(static_cast<unsigned char>(*p))) {
        ++p;
    }
    return true;
}

// Strip any top-level parameter key unsupported by the compiled engine schema.
inline std::string filter_params_json(const char* json) {
    if (!json || !*json) return "";
    const char* p = json;
    skip_ws(p);
    if (*p != '{') return json;
    ++p;

    std::unordered_set<std::string> schema;
    {
        std::lock_guard<std::mutex> lk(schema_mutex());
        schema = allowed_keys();
    }

    std::string out;
    out.reserve(std::strlen(json));
    out.push_back('{');
    bool first = true;

    while (*p) {
        skip_ws(p);
        if (*p == '}') { ++p; break; }
        if (*p == ',') { ++p; continue; }
        const char* key_start = p;
        if (!skip_json_string(p)) return json;  // malformed: fall back to raw input
        const std::string key(key_start + 1, size_t(p - key_start - 2));
        skip_ws(p);
        if (*p != ':') return json;
        ++p;
        skip_ws(p);
        const char* val_start = p;
        if (!skip_json_value(p)) return json;
        const char* val_end = p;

        bool keep = !is_known_unsupported_key(key);
        if (keep && !schema.empty()) {
            keep = (schema.find(key) != schema.end());
        }
        if (keep) {
            if (!first) out.push_back(',');
            first = false;
            out.append(key_start, size_t(val_end - key_start));
        }
    }
    out.push_back('}');
    return out;
}

}  // namespace spk_shim

inline const char* spk_device_caps(spk_engine*) {
    return "{\"backend\":\"vulkan\",\"custom_fork\":true}";
}

inline int spk_progress_tick_read(spk_session*, spk_progress_tick*) {
    return 0;
}

inline void spk_export_stage(spk_session*, const char*) {}

inline void spk_keep_float_result(spk_session*, int) {}

inline spk_status spk_copy_float_range(spk_session*, float*, uint32_t, uint32_t) {
    return SPK_ERR_INVALID_ARG;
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
    if (!session || !sink || !out) return SPK_ERR_INVALID_ARG;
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
