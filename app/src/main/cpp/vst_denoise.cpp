// SpektraLab Android Custom (Vulkan-only fork)
// Based on https://github.com/SAINTTaiYi/SpektraLab-Android
// Copyright (C) 2026 SAINTTaiYi and contributors.
// SPDX-License-Identifier: GPL-3.0-or-later

#include "vst_denoise.hpp"

#include <algorithm>
#include <cmath>
#include <vector>

namespace spk_denoise {
namespace {

// Generalized Anscombe Transform (GAT) for Poisson-Gaussian noise var(x) = a * x + b.
// Stabilizes variance to ~1.0 across shadows and highlights.
struct GatTransform {
    double a = 1e-4;
    double b = 1e-6;
    double inv_a = 1e4;
    double c_off = 0.375;  // 3/8 + b / a^2

    void init(double shot, double read) {
        a = std::max(1e-6, shot);
        b = std::max(1e-9, read);
        inv_a = 1.0 / a;
        c_off = 0.375 + b * inv_a * inv_a;
    }

    inline float fwd(float x) const {
        const double z = std::max(0.0, double(x) * inv_a + c_off);
        return float(2.0 * std::sqrt(z));
    }

    inline float inv(float y) const {
        const double y2 = std::max(0.0, double(y));
        const double v = (0.25 * y2 * y2 - c_off) * a;
        return float(std::max(0.0, v));
    }
};

// Separable 5-tap B3-spline a-trous kernel [1, 4, 6, 4, 1] / 16 with step = 2^scale,
// with optional luma-edge stopping so chroma/luma never bleeds across real edges.
void atrous_step_guided(const float* src, const float* guide,
                        float* tmp, float* dst,
                        uint32_t w, uint32_t h, int step,
                        float guide_edge_inv, float value_edge_inv) {
    static constexpr float kW[5] = {1.0f / 16.0f, 4.0f / 16.0f, 6.0f / 16.0f,
                                    4.0f / 16.0f, 1.0f / 16.0f};
    const int iw = int(w), ih = int(h);

    // Horizontal pass
    for (int y = 0; y < ih; ++y) {
        const size_t row = size_t(y) * w;
        for (int x = 0; x < iw; ++x) {
            const float c_val = src[row + x];
            const float c_g = guide ? guide[row + x] : 0.0f;
            float sum = 0.0f, wsum = 0.0f;
            for (int k = -2; k <= 2; ++k) {
                const int nx = std::clamp(x + k * step, 0, iw - 1);
                const float nv = src[row + nx];
                float wt = kW[k + 2];
                if (guide && guide_edge_inv > 0.0f) {
                    const float dg = guide[row + nx] - c_g;
                    wt *= 1.0f / (1.0f + dg * dg * guide_edge_inv);
                }
                if (value_edge_inv > 0.0f) {
                    const float dv = nv - c_val;
                    wt *= 1.0f / (1.0f + dv * dv * value_edge_inv);
                }
                sum += nv * wt;
                wsum += wt;
            }
            tmp[row + x] = (wsum > 1e-12f) ? (sum / wsum) : c_val;
        }
    }

    // Vertical pass
    for (int y = 0; y < ih; ++y) {
        const size_t row = size_t(y) * w;
        for (int x = 0; x < iw; ++x) {
            const float c_val = tmp[row + x];
            const float c_g = guide ? guide[row + x] : 0.0f;
            float sum = 0.0f, wsum = 0.0f;
            for (int k = -2; k <= 2; ++k) {
                const int ny = std::clamp(y + k * step, 0, ih - 1);
                const size_t nrow = size_t(ny) * w;
                const float nv = tmp[nrow + x];
                float wt = kW[k + 2];
                if (guide && guide_edge_inv > 0.0f) {
                    const float dg = guide[nrow + x] - c_g;
                    wt *= 1.0f / (1.0f + dg * dg * guide_edge_inv);
                }
                if (value_edge_inv > 0.0f) {
                    const float dv = nv - c_val;
                    wt *= 1.0f / (1.0f + dv * dv * value_edge_inv);
                }
                sum += nv * wt;
                wsum += wt;
            }
            dst[row + x] = (wsum > 1e-12f) ? (sum / wsum) : c_val;
        }
    }
}

// Non-negative Garrote shrinkage: smooth, less bias on strong edges than soft thresholding.
inline float garrote_shrink(float detail, float thresh) {
    if (thresh <= 1e-8f) return detail;
    const float a = std::fabs(detail);
    if (a <= thresh) return 0.0f;
    return detail - (thresh * thresh) / detail;
}

}  // namespace

NoiseEstimate estimate_linear_noise(const float* rgb, uint32_t width, uint32_t height,
                                    double profile_shot, double profile_read) {
    NoiseEstimate est;
    if (!rgb || width < 8 || height < 8) return est;

    // Sample diagonal Laplacian MAD on green channel across a strided grid (fast even on 50MP).
    const uint32_t step = std::max(1u, std::min(width, height) / 128u);
    std::vector<float> diffs;
    std::vector<float> levels;
    diffs.reserve(16384);
    levels.reserve(16384);
    for (uint32_t y = 1; y + 1 < height; y += step) {
        for (uint32_t x = 1; x + 1 < width; x += step) {
            const float c = rgb[(size_t(y) * width + x) * 3 + 1];
            if (c <= 1e-5f || c >= 0.92f) continue;
            const float l = rgb[(size_t(y) * width + (x - 1)) * 3 + 1];
            const float r = rgb[(size_t(y) * width + (x + 1)) * 3 + 1];
            const float u = rgb[(size_t(y - 1) * width + x) * 3 + 1];
            const float d = rgb[(size_t(y + 1) * width + x) * 3 + 1];
            // 2D Laplacian normalized by sqrt(20) has unit noise amplification.
            const float lap = std::fabs(4.0f * c - l - r - u - d) * 0.2236068f;
            diffs.push_back(lap);
            levels.push_back(c);
        }
    }

    float mad_sigma = 0.0025f;
    float med_level = 0.18f;
    if (!diffs.empty()) {
        const size_t mid = diffs.size() / 2;
        std::nth_element(diffs.begin(), diffs.begin() + mid, diffs.end());
        mad_sigma = std::clamp(diffs[mid] * 1.4826f, 1e-5f, 0.15f);
        std::nth_element(levels.begin(), levels.begin() + mid, levels.end());
        med_level = std::clamp(levels[mid], 0.02f, 0.8f);
    }
    est.fine_sigma = mad_sigma;

    if (profile_shot > 0.0 || profile_read > 0.0) {
        // Respect DNG NoiseProfile, capped safely for stacked/merged DNGs where actual
        // measured MAD may be significantly cleaner than single-frame sensor NoiseProfile.
        const double prof_var_at_med = profile_shot * med_level + profile_read;
        const double meas_var = double(mad_sigma) * double(mad_sigma);
        double scale = 1.0;
        if (prof_var_at_med > 1e-10 && meas_var < prof_var_at_med * 0.5) {
            scale = std::clamp(meas_var / prof_var_at_med, 0.1, 1.0);
        }
        est.shot = std::max(1e-6, profile_shot * scale);
        est.read = std::max(1e-9, profile_read * scale);
    } else {
        // Fallback Poisson-Gaussian split (shot-dominated with realistic 5% crossover).
        const double var = double(mad_sigma) * double(mad_sigma);
        est.shot = std::max(1e-6, (var * 0.88) / std::max(0.05, double(med_level)));
        est.read = std::max(1e-9, var * 0.12);
    }
    return est;
}

void apply_vst_wavelet_denoise(float* rgb, uint32_t width, uint32_t height,
                               const VstDenoiseParams& params) {
    if (!rgb || width < 4 || height < 4) return;
    const bool do_chroma = params.chroma_strength > 1e-4f;
    const bool do_luma = params.luma_strength > 1e-4f;
    if (!do_chroma && !do_luma) return;

    const NoiseEstimate est = estimate_linear_noise(
            rgb, width, height, params.noise_shot, params.noise_read);
    GatTransform gat;
    gat.init(est.shot, est.read);

    const size_t npix = size_t(width) * height;
    std::vector<float> Y(npix);
    std::vector<float> Co(npix);
    std::vector<float> Cg(npix);
    std::vector<float> Y_orig;
    if (do_luma) Y_orig.resize(npix);

    // Forward GAT -> Opponent (Y, Co, Cg) preserving exact invertibility.
    for (size_t i = 0; i < npix; ++i) {
        const float r = gat.fwd(rgb[i * 3 + 0]);
        const float g = gat.fwd(rgb[i * 3 + 1]);
        const float b = gat.fwd(rgb[i * 3 + 2]);
        const float co = r - b;
        const float t = b + 0.5f * co;
        const float cg = g - t;
        const float y = t + 0.5f * cg;  // (r + 2g + b) / 4
        Y[i] = y;
        Co[i] = co;
        Cg[i] = cg;
        if (do_luma) Y_orig[i] = y;
    }

    std::vector<float> cur(npix), nxt(npix), tmp(npix);

    // 1. Chroma-first multi-scale luma-guided a-trous wavelet denoise (5 scales).
    // In GAT space, R/G/B have unit variance, so Co = R - B has sigma = sqrt(2)
    // and Cg = G - 0.5*(R+B) has sigma = sqrt(1.5). Edge-stopping is guided by
    // luma Y so chroma noise averages out cleanly without bleeding across edges.
    if (do_chroma) {
        static constexpr float kBandSigma[5] = {0.89f, 0.35f, 0.18f, 0.10f, 0.06f};
        const float cs = std::clamp(params.chroma_strength, 0.0f, 2.5f);
        auto denoise_chroma_plane = [&](std::vector<float>& plane, float plane_sigma) {
            std::vector<float> acc(npix, 0.0f);
            cur = plane;
            for (int s = 0; s < 5; ++s) {
                const int step = 1 << s;
                const float band_sig = kBandSigma[s] * plane_sigma;
                atrous_step_guided(cur.data(), Y.data(), tmp.data(), nxt.data(),
                                   width, height, step,
                                   /*guide_edge_inv=*/0.15f,
                                   /*value_edge_inv=*/0.01f / std::max(0.5f, band_sig * band_sig));
                const float thr = band_sig * cs * (s >= 2 ? 2.8f : 2.2f);
                for (size_t i = 0; i < npix; ++i) {
                    const float d = cur[i] - nxt[i];
                    // Coherent coarse-scale genuine saturated features (>6 sigma on scales >= 2)
                    // are preserved; isolated fine-scale chroma noise is always shrunk.
                    const float keep = (s >= 2 && std::fabs(d) > 6.0f * band_sig)
                                     ? d
                                     : garrote_shrink(d, thr);
                    acc[i] += keep;
                }
                cur.swap(nxt);
            }
            for (size_t i = 0; i < npix; ++i) {
                plane[i] = cur[i] + acc[i];
            }
        };
        denoise_chroma_plane(Co, 1.41421356f);
        denoise_chroma_plane(Cg, 1.22474487f);
    }

    // 2. Anti-plastic edge-preserving luminance wavelet denoise (3 scales) +
    //    micro-texture residual retention so flat regions clean up without waxy skin/foliage.
    if (do_luma) {
        static constexpr float kLumaSigma[3] = {0.89f, 0.35f, 0.18f};
        const float ls = std::clamp(params.luma_strength, 0.0f, 2.0f);
        const float ret = std::clamp(params.detail_retention, 0.0f, 1.0f);
        std::vector<float> acc(npix, 0.0f);
        std::vector<float> fine_detail(npix, 0.0f);
        cur = Y;
        for (int s = 0; s < 3; ++s) {
            const int step = 1 << s;
            // Tight value_edge_inv protects edges & fine texture contrast.
            atrous_step_guided(cur.data(), nullptr, tmp.data(), nxt.data(),
                               width, height, step,
                               0.0f,
                               /*value_edge_inv=*/0.65f / std::max(0.25f, ls));
            const float thr = kLumaSigma[s] * ls * 1.15f;
            for (size_t i = 0; i < npix; ++i) {
                const float d = cur[i] - nxt[i];
                if (s == 0) fine_detail[i] = d;
                acc[i] += garrote_shrink(d, thr);
            }
            cur.swap(nxt);
        }
        // Reconstruct with micro-detail retention (mix back a fraction of band-0
        // natural texture so denoised areas blend seamlessly with spectral film grain).
        const float micro_keep = ret * 0.55f;
        for (size_t i = 0; i < npix; ++i) {
            const float y_dn = cur[i] + acc[i];
            const float y_retained = y_dn + micro_keep * (Y_orig[i] - y_dn);
            // Soft clamp against overshoot on fine detail.
            Y[i] = std::max(0.0f, y_retained);
        }
    }

    // Inverse Opponent -> Inverse GAT back to linear float32 RGB.
    for (size_t i = 0; i < npix; ++i) {
        const float y = Y[i];
        const float co = Co[i];
        const float cg = Cg[i];
        const float t = y - 0.5f * cg;
        const float g = cg + t;
        const float b = t - 0.5f * co;
        const float r = b + co;
        // Preserve >1.0 DCG16 highlights smoothly without clipping.
        rgb[i * 3 + 0] = gat.inv(r);
        rgb[i * 3 + 1] = gat.inv(g);
        rgb[i * 3 + 2] = gat.inv(b);
    }
}

}  // namespace spk_denoise
