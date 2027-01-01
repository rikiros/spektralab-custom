// SpektraLab Android Custom (Vulkan-only fork)
// Based on https://github.com/SAINTTaiYi/SpektraLab-Android
// Copyright (C) 2026 SAINTTaiYi and contributors.
// SPDX-License-Identifier: GPL-3.0-or-later

#include "ai_denoise.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <mutex>

#if defined(__linux__) || defined(__ANDROID__)
#include <dlfcn.h>
#endif

#ifdef SPK_WITH_ORT
#include <onnxruntime_c_api.h>
#endif

namespace spk_ai_denoise {
namespace {

std::mutex g_ai_mu;
std::string g_model_path;
std::string g_provider = "none";
std::string g_last_error;

#ifdef SPK_WITH_ORT
void* g_ort_dl = nullptr;
const OrtApi* g_ort = nullptr;
OrtEnv* g_env = nullptr;
OrtSessionOptions* g_opts = nullptr;
OrtSession* g_session = nullptr;
OrtMemoryInfo* g_mem = nullptr;
std::string g_input_name = "input";
std::string g_output_name = "output";

bool ensure_ort_loaded(std::string& err) {
    if (g_ort) return true;
    g_ort_dl = dlopen("libonnxruntime.so", RTLD_NOW | RTLD_LOCAL);
    if (!g_ort_dl) {
        err = "libonnxruntime.so not available in this build";
        return false;
    }
    using GetApiBaseFn = const OrtApiBase* (*)();
    auto fn = reinterpret_cast<GetApiBaseFn>(dlsym(g_ort_dl, "OrtGetApiBase"));
    if (!fn) {
        err = "OrtGetApiBase symbol missing";
        return false;
    }
    const OrtApiBase* base = fn();
    if (!base) {
        err = "OrtGetApiBase returned null";
        return false;
    }
    g_ort = base->GetApi(ORT_API_VERSION);
    if (!g_ort) {
        err = "ONNX Runtime API version mismatch";
        return false;
    }
    OrtStatus* st = g_ort->CreateEnv(ORT_LOGGING_LEVEL_WARNING, "spektralab-ai", &g_env);
    if (st) {
        err = g_ort->GetErrorMessage(st);
        g_ort->ReleaseStatus(st);
        return false;
    }
    st = g_ort->CreateCpuMemoryInfo(OrtArenaAllocator, OrtMemTypeDefault, &g_mem);
    if (st) {
        err = g_ort->GetErrorMessage(st);
        g_ort->ReleaseStatus(st);
        return false;
    }
    return true;
}

void release_session_locked() {
    if (g_ort) {
        if (g_session) { g_ort->ReleaseSession(g_session); g_session = nullptr; }
        if (g_opts) { g_ort->ReleaseSessionOptions(g_opts); g_opts = nullptr; }
    }
    g_model_path.clear();
    g_provider = "none";
}
#endif

#ifdef SPK_WITH_ORT
// Raised-cosine 1D feather weight across tile overlap margins for seamless tiling.
inline float tile_weight(int pos, int tile_len, int full_pos, int full_len, int overlap) {
    float w = 1.0f;
    if (full_pos > 0 && pos < overlap) {
        const float t = float(pos + 0.5f) / float(overlap);
        w *= 0.5f * (1.0f - std::cos(3.14159265f * t));
    }
    if (full_pos + tile_len < full_len && pos >= tile_len - overlap) {
        const float t = float(tile_len - pos - 0.5f) / float(overlap);
        w *= 0.5f * (1.0f - std::cos(3.14159265f * t));
    }
    return std::max(1e-4f, w);
}

// Perceptual log-gamma shaping so linear HDR/DCG16 values fit cleanly into [0,1]
// expected by RawNIND / NIND models while preserving >1.0 highlight headroom cleanly.
inline float lin_to_nn(float v) {
    const float x = std::max(0.0f, v);
    // Soft Reinhard shoulder above 1.0 preserves highlight gradation instead of hard clip.
    const float s = (x <= 1.0f) ? x : (1.0f + std::log1p(x - 1.0f) * 0.25f);
    return std::pow(std::clamp(s, 0.0f, 1.5f) / 1.5f, 1.0f / 2.2f);
}

inline float nn_to_lin(float v) {
    const float s = std::pow(std::clamp(v, 0.0f, 1.0f), 2.2f) * 1.5f;
    return (s <= 1.0f) ? s : (1.0f + std::expm1((s - 1.0f) * 4.0f));
}
#endif

}  // namespace

bool load_model(const std::string& onnx_path, std::string& error_out) {
    std::lock_guard<std::mutex> lock(g_ai_mu);
    error_out.clear();
#ifdef SPK_WITH_ORT
    if (!ensure_ort_loaded(error_out)) {
        g_last_error = error_out;
        return false;
    }
    release_session_locked();
    OrtStatus* st = g_ort->CreateSessionOptions(&g_opts);
    if (st) {
        error_out = g_ort->GetErrorMessage(st);
        g_ort->ReleaseStatus(st);
        g_last_error = error_out;
        return false;
    }
    g_ort->SetIntraOpNumThreads(g_opts, 4);
    g_ort->SetSessionGraphOptimizationLevel(g_opts, ORT_ENABLE_ALL);

    // Try NNAPI (Adreno/Hexagon acceleration on Android) dynamically if exported.
    using AppendNnapiFn = OrtStatus* (*)(OrtSessionOptions*, uint32_t);
    auto append_nnapi = reinterpret_cast<AppendNnapiFn>(
            dlsym(g_ort_dl, "OrtSessionOptionsAppendExecutionProvider_Nnapi"));
    g_provider = "CPU";
    if (append_nnapi) {
        // Flag 1 = NNAPI_FLAG_USE_FP16
        OrtStatus* nst = append_nnapi(g_opts, 1u);
        if (!nst) {
            g_provider = "NNAPI-FP16";
        } else {
            g_ort->ReleaseStatus(nst);
        }
    }

    st = g_ort->CreateSession(g_env, onnx_path.c_str(), g_opts, &g_session);
    if (st) {
        error_out = g_ort->GetErrorMessage(st);
        g_ort->ReleaseStatus(st);
        release_session_locked();
        g_last_error = error_out;
        return false;
    }

    OrtAllocator* alloc = nullptr;
    if (g_ort->GetAllocatorWithDefaultOptions(&alloc) == nullptr && alloc) {
        char* in_name = nullptr;
        char* out_name = nullptr;
        if (g_ort->SessionGetInputName(g_session, 0, alloc, &in_name) == nullptr && in_name) {
            g_input_name = in_name;
            alloc->Free(alloc, in_name);
        }
        if (g_ort->SessionGetOutputName(g_session, 0, alloc, &out_name) == nullptr && out_name) {
            g_output_name = out_name;
            alloc->Free(alloc, out_name);
        }
    }

    g_model_path = onnx_path;
    g_last_error.clear();
    return true;
#else
    (void)onnx_path;
    error_out = "ONNX Runtime support not linked in this build (compile with -DSPK_WITH_ORT=1)";
    g_last_error = error_out;
    return false;
#endif
}

void unload_model() {
    std::lock_guard<std::mutex> lock(g_ai_mu);
#ifdef SPK_WITH_ORT
    release_session_locked();
#endif
}

AiStatus status() {
    std::lock_guard<std::mutex> lock(g_ai_mu);
    AiStatus st;
#ifdef SPK_WITH_ORT
    std::string dummy;
    st.runtime_available = ensure_ort_loaded(dummy);
    st.model_loaded = (g_session != nullptr);
#else
    st.runtime_available = false;
    st.model_loaded = false;
#endif
    st.model_path = g_model_path;
    st.provider = g_provider;
    st.last_error = g_last_error;
    return st;
}

bool run_tiled_rgb(const float* in_rgb, uint32_t width, uint32_t height,
                   std::vector<float>& out_rgb, std::string& error_out) {
    std::lock_guard<std::mutex> lock(g_ai_mu);
    error_out.clear();
    if (!in_rgb || width < 16 || height < 16) {
        error_out = "invalid input dimensions";
        return false;
    }
#ifdef SPK_WITH_ORT
    if (!g_session || !g_ort || !g_mem) {
        error_out = "no AI denoise ONNX model loaded";
        return false;
    }

    constexpr int kTile = 512;
    constexpr int kOverlap = 48;
    constexpr int kStride = kTile - kOverlap * 2;
    const int iw = int(width), ih = int(height);

    out_rgb.assign(size_t(width) * height * 3, 0.0f);
    std::vector<float> weight_acc(size_t(width) * height, 0.0f);
    std::vector<float> tile_in(size_t(3) * kTile * kTile);

    const char* in_names[1] = {g_input_name.c_str()};
    const char* out_names[1] = {g_output_name.c_str()};

    for (int y0 = 0; y0 < ih; y0 += kStride) {
        const int th = std::min(kTile, ih - y0);
        // Pad tile dimensions up to multiple of 16 (required by 4-pool U-Net / NAFNet).
        const int ph = (th + 15) & ~15;
        for (int x0 = 0; x0 < iw; x0 += kStride) {
            const int tw = std::min(kTile, iw - x0);
            const int pw = (tw + 15) & ~15;

            const size_t plane_sz = size_t(pw) * ph;
            if (tile_in.size() < plane_sz * 3) tile_in.resize(plane_sz * 3);

            // Pack CHW with mirror padding on right/bottom edges.
            for (int ty = 0; ty < ph; ++ty) {
                const int sy = std::min(ih - 1, y0 + std::min(ty, th - 1));
                for (int tx = 0; tx < pw; ++tx) {
                    const int sx = std::min(iw - 1, x0 + std::min(tx, tw - 1));
                    const float* px = in_rgb + (size_t(sy) * width + sx) * 3;
                    const size_t idx = size_t(ty) * pw + tx;
                    tile_in[0 * plane_sz + idx] = lin_to_nn(px[0]);
                    tile_in[1 * plane_sz + idx] = lin_to_nn(px[1]);
                    tile_in[2 * plane_sz + idx] = lin_to_nn(px[2]);
                }
            }

            const int64_t shape[4] = {1, 3, ph, pw};
            OrtValue* in_tensor = nullptr;
            OrtStatus* st = g_ort->CreateTensorWithDataAsOrtValue(
                    g_mem, tile_in.data(), plane_sz * 3 * sizeof(float),
                    shape, 4, ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT, &in_tensor);
            if (st) {
                error_out = g_ort->GetErrorMessage(st);
                g_ort->ReleaseStatus(st);
                return false;
            }

            OrtValue* out_tensor = nullptr;
            st = g_ort->Run(g_session, nullptr, in_names, &in_tensor, 1,
                            out_names, 1, &out_tensor);
            g_ort->ReleaseValue(in_tensor);
            if (st) {
                error_out = g_ort->GetErrorMessage(st);
                g_ort->ReleaseStatus(st);
                return false;
            }

            float* out_data = nullptr;
            st = g_ort->GetTensorMutableData(out_tensor, reinterpret_cast<void**>(&out_data));
            if (st || !out_data) {
                if (st) { error_out = g_ort->GetErrorMessage(st); g_ort->ReleaseStatus(st); }
                else { error_out = "ORT output tensor null"; }
                g_ort->ReleaseValue(out_tensor);
                return false;
            }

            for (int ty = 0; ty < th; ++ty) {
                const float wy = tile_weight(ty, th, y0, ih, kOverlap);
                const size_t dy = size_t(y0 + ty) * width;
                for (int tx = 0; tx < tw; ++tx) {
                    const float w = wy * tile_weight(tx, tw, x0, iw, kOverlap);
                    const size_t idx = size_t(ty) * pw + tx;
                    const size_t dst_i = dy + size_t(x0 + tx);
                    out_rgb[dst_i * 3 + 0] += nn_to_lin(out_data[0 * plane_sz + idx]) * w;
                    out_rgb[dst_i * 3 + 1] += nn_to_lin(out_data[1 * plane_sz + idx]) * w;
                    out_rgb[dst_i * 3 + 2] += nn_to_lin(out_data[2 * plane_sz + idx]) * w;
                    weight_acc[dst_i] += w;
                }
            }
            g_ort->ReleaseValue(out_tensor);
            if (x0 + tw >= iw) break;
        }
        if (y0 + th >= ih) break;
    }

    const size_t npix = size_t(width) * height;
    for (size_t i = 0; i < npix; ++i) {
        const float inv_w = (weight_acc[i] > 1e-8f) ? (1.0f / weight_acc[i]) : 1.0f;
        out_rgb[i * 3 + 0] *= inv_w;
        out_rgb[i * 3 + 1] *= inv_w;
        out_rgb[i * 3 + 2] *= inv_w;
    }
    return true;
#else
    (void)out_rgb;
    error_out = "ONNX Runtime support not linked in this build";
    return false;
#endif
}

void blend_anti_plastic(const float* orig_rgb, const float* ai_rgb,
                        float* dst_rgb, uint32_t width, uint32_t height,
                        const AiBlendParams& params) {
    if (!orig_rgb || !ai_rgb || !dst_rgb || width < 3 || height < 3) return;
    const float cb = std::clamp(params.chroma_blend, 0.0f, 1.0f);
    const float lb = std::clamp(params.luma_blend, 0.0f, 1.0f);
    const float dr = std::clamp(params.detail_retention, 0.0f, 1.0f);

    const size_t npix = size_t(width) * height;
    // Extract original luminance for high-frequency Laplacian micro-detail retention.
    std::vector<float> orig_y(npix);
    for (size_t i = 0; i < npix; ++i) {
        orig_y[i] = 0.25f * orig_rgb[i * 3 + 0] +
                    0.50f * orig_rgb[i * 3 + 1] +
                    0.25f * orig_rgb[i * 3 + 2];
    }

    for (uint32_t y = 0; y < height; ++y) {
        const uint32_t ym = (y > 0) ? (y - 1) : 0;
        const uint32_t yp = (y + 1 < height) ? (y + 1) : (height - 1);
        for (uint32_t x = 0; x < width; ++x) {
            const uint32_t xm = (x > 0) ? (x - 1) : 0;
            const uint32_t xp = (x + 1 < width) ? (x + 1) : (width - 1);
            const size_t i = size_t(y) * width + x;

            const float or_ = orig_rgb[i * 3 + 0];
            const float og_ = orig_rgb[i * 3 + 1];
            const float ob_ = orig_rgb[i * 3 + 2];
            const float o_co = or_ - ob_;
            const float o_t = ob_ + 0.5f * o_co;
            const float o_cg = og_ - o_t;
            const float o_y = o_t + 0.5f * o_cg;

            const float ar_ = ai_rgb[i * 3 + 0];
            const float ag_ = ai_rgb[i * 3 + 1];
            const float ab_ = ai_rgb[i * 3 + 2];
            const float a_co = ar_ - ab_;
            const float a_t = ab_ + 0.5f * a_co;
            const float a_cg = ag_ - a_t;
            const float a_y = a_t + 0.5f * a_cg;

            // High-frequency micro-texture residual from untouched RAW (clamped to
            // prevent isolated hot pixels from sneaking back through).
            const float nb_avg = 0.25f * (orig_y[size_t(ym) * width + x] +
                                          orig_y[size_t(yp) * width + x] +
                                          orig_y[size_t(y) * width + xm] +
                                          orig_y[size_t(y) * width + xp]);
            const float hf = std::clamp(o_y - nb_avg, -0.08f * (o_y + 0.05f),
                                        0.08f * (o_y + 0.05f));

            // Separate Chroma and Luma blends + micro-detail restoration.
            const float out_co = o_co + (a_co - o_co) * cb;
            const float out_cg = o_cg + (a_cg - o_cg) * cb;
            const float out_y = std::max(0.0f, o_y + (a_y - o_y) * lb + hf * dr * lb);

            const float t = out_y - 0.5f * out_cg;
            dst_rgb[i * 3 + 0] = std::max(0.0f, t - 0.5f * out_co + out_co);
            dst_rgb[i * 3 + 1] = std::max(0.0f, out_cg + t);
            dst_rgb[i * 3 + 2] = std::max(0.0f, t - 0.5f * out_co);
        }
    }
}

}  // namespace spk_ai_denoise
