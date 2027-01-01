// SpektraLab Android Custom (Vulkan-only fork)
// Based on https://github.com/SAINTTaiYi/SpektraLab-Android
// Copyright (C) 2026 SAINTTaiYi and contributors.
// SPDX-License-Identifier: GPL-3.0-or-later

#include "dng_opcodes.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace spk_dng {
namespace {

constexpr uint16_t TAG_IMAGE_WIDTH = 256;
constexpr uint16_t TAG_IMAGE_LENGTH = 257;
constexpr uint16_t TAG_BITS_PER_SAMPLE = 258;
constexpr uint16_t TAG_PHOTOMETRIC = 262;
constexpr uint16_t TAG_SUBIFDS = 330;
constexpr uint16_t TAG_BASELINE_EXPOSURE = 50730;
constexpr uint16_t TAG_OPCODE_LIST_2 = 51009;
constexpr uint16_t TAG_OPCODE_LIST_3 = 51022;
constexpr uint16_t TAG_NOISE_PROFILE = 51041;

constexpr uint32_t OPCODE_WARP_RECTILINEAR = 1;
constexpr uint32_t OPCODE_FIX_BAD_PIXELS_CONSTANT = 4;
constexpr uint32_t OPCODE_FIX_BAD_PIXELS_LIST = 5;
constexpr uint32_t OPCODE_GAIN_MAP = 9;

struct Reader {
    virtual ~Reader() = default;
    virtual bool read_at(uint64_t off, uint8_t* dst, size_t n) const = 0;
    virtual uint64_t size() const = 0;
};

struct MemReader final : Reader {
    const uint8_t* data;
    size_t len;
    MemReader(const uint8_t* d, size_t n) : data(d), len(n) {}
    bool read_at(uint64_t off, uint8_t* dst, size_t n) const override {
        if (off > len || n > len - off) return false;
        std::memcpy(dst, data + off, n);
        return true;
    }
    uint64_t size() const override { return len; }
};

struct FileReader final : Reader {
    FILE* fp = nullptr;
    uint64_t len = 0;
    explicit FileReader(const char* path) {
        fp = std::fopen(path, "rb");
        if (fp) {
            if (std::fseek(fp, 0, SEEK_END) == 0) {
                long sz = std::ftell(fp);
                if (sz > 0) len = uint64_t(sz);
            }
            std::fseek(fp, 0, SEEK_SET);
        }
    }
    ~FileReader() override {
        if (fp) std::fclose(fp);
    }
    bool read_at(uint64_t off, uint8_t* dst, size_t n) const override {
        if (!fp || off > len || n > len - off) return false;
        if (std::fseek(fp, long(off), SEEK_SET) != 0) return false;
        return std::fread(dst, 1, n, fp) == n;
    }
    uint64_t size() const override { return len; }
};

uint16_t u16(const uint8_t* p, bool le) {
    return le ? uint16_t(p[0] | (uint16_t(p[1]) << 8))
              : uint16_t((uint16_t(p[0]) << 8) | p[1]);
}

uint32_t u32(const uint8_t* p, bool le) {
    return le ? (uint32_t(p[0]) | (uint32_t(p[1]) << 8) |
                 (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24))
              : ((uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) |
                 (uint32_t(p[2]) << 8) | uint32_t(p[3]));
}

int32_t s32(const uint8_t* p, bool le) { return int32_t(u32(p, le)); }

double f64(const uint8_t* p, bool le) {
    uint64_t v = 0;
    if (le) {
        for (int i = 7; i >= 0; --i) v = (v << 8) | p[i];
    } else {
        for (int i = 0; i < 8; ++i) v = (v << 8) | p[i];
    }
    double d = 0.0;
    std::memcpy(&d, &v, sizeof(d));
    return d;
}

// DNG Opcode streams are ALWAYS big-endian regardless of TIFF byte order.
uint32_t be32(const uint8_t* p) {
    return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) |
           (uint32_t(p[2]) << 8) | uint32_t(p[3]);
}

float be_f32(const uint8_t* p) {
    uint32_t v = be32(p);
    float f = 0.0f;
    std::memcpy(&f, &v, sizeof(f));
    return f;
}

double be_f64(const uint8_t* p) {
    uint64_t v = (uint64_t(be32(p)) << 32) | uint64_t(be32(p + 4));
    double d = 0.0;
    std::memcpy(&d, &v, sizeof(d));
    return d;
}

void parse_opcode_list(const uint8_t* buf, size_t len, DngMetadata& out) {
    if (len < 4) return;
    const uint32_t count = be32(buf);
    size_t at = 4;
    for (uint32_t i = 0; i < count; ++i) {
        if (at + 16 > len) break;
        const uint32_t id = be32(buf + at);
        // uint32_t ver = be32(buf + at + 4);
        // uint32_t flags = be32(buf + at + 8);
        const uint32_t psize = be32(buf + at + 12);
        at += 16;
        if (psize > len - at) break;
        const uint8_t* p = buf + at;

        if (id == OPCODE_GAIN_MAP && psize >= 76) {
            GainMap gm;
            gm.top = be32(p + 0);
            gm.left = be32(p + 4);
            gm.bottom = be32(p + 8);
            gm.right = be32(p + 12);
            gm.plane = be32(p + 16);
            gm.planes = be32(p + 20);
            gm.row_pitch = std::max(1u, be32(p + 24));
            gm.col_pitch = std::max(1u, be32(p + 28));
            gm.map_points_v = be32(p + 32);
            gm.map_points_h = be32(p + 36);
            gm.map_spacing_v = be_f64(p + 40);
            gm.map_spacing_h = be_f64(p + 48);
            gm.map_origin_v = be_f64(p + 56);
            gm.map_origin_h = be_f64(p + 64);
            gm.map_planes = be32(p + 72);
            const uint64_t total = uint64_t(gm.map_points_v) * gm.map_points_h * gm.map_planes;
            if (gm.map_points_v >= 2 && gm.map_points_h >= 2 && gm.map_planes >= 1 &&
                gm.map_planes <= 4 && total <= (1ull << 20) &&
                76ull + total * 4ull <= psize) {
                gm.gains.resize(size_t(total));
                for (size_t k = 0; k < size_t(total); ++k) {
                    float g = be_f32(p + 76 + k * 4);
                    if (!std::isfinite(g) || g <= 0.05f || g > 16.0f) g = 1.0f;
                    gm.gains[k] = g;
                }
                out.gain_maps.push_back(std::move(gm));
            }
        } else if (id == OPCODE_FIX_BAD_PIXELS_CONSTANT && psize >= 8) {
            out.has_bad_pixel_constant = true;
            out.bad_pixel_constant = be32(p + 0);
        } else if (id == OPCODE_FIX_BAD_PIXELS_LIST && psize >= 12) {
            // uint32_t bayer_phase = be32(p + 0);
            const uint32_t n_pts = be32(p + 4);
            const uint32_t n_rects = be32(p + 8);
            const uint64_t need = 12ull + uint64_t(n_pts) * 8ull + uint64_t(n_rects) * 16ull;
            if (need <= psize && n_pts <= 65536 && n_rects <= 4096) {
                size_t cur = 12;
                for (uint32_t k = 0; k < n_pts; ++k, cur += 8) {
                    out.bad_points.push_back({be32(p + cur), be32(p + cur + 4)});
                }
                for (uint32_t k = 0; k < n_rects; ++k, cur += 16) {
                    out.bad_rects.push_back({be32(p + cur), be32(p + cur + 4),
                                             be32(p + cur + 8), be32(p + cur + 12)});
                }
            }
        } else if (id == OPCODE_WARP_RECTILINEAR && psize >= 4 + 48 + 16) {
            const uint32_t planes = be32(p + 0);
            if (planes >= 1 && planes <= 4 && psize >= 4 + 48 * planes + 16) {
                WarpRectilinear w;
                w.present = true;
                w.planes = std::min(planes, 3u);
                bool ok = true;
                for (uint32_t pl = 0; pl < w.planes; ++pl) {
                    const uint8_t* q = p + 4 + pl * 48;
                    for (int k = 0; k < 4; ++k) {
                        w.plane[pl].kr[k] = be_f64(q + k * 8);
                        if (!std::isfinite(w.plane[pl].kr[k])) ok = false;
                    }
                    for (int k = 0; k < 2; ++k) {
                        w.plane[pl].kt[k] = be_f64(q + 32 + k * 8);
                        if (!std::isfinite(w.plane[pl].kt[k])) ok = false;
                    }
                }
                w.cx = be_f64(p + 4 + planes * 48);
                w.cy = be_f64(p + 4 + planes * 48 + 8);
                if (ok && std::isfinite(w.cx) && std::isfinite(w.cy)) {
                    out.warp = w;
                }
            }
        }

        at += psize;
    }
}

void parse_ifd(const Reader& r, uint64_t ifd_off, bool le, DngMetadata& out, int depth) {
    if (depth > 3 || ifd_off == 0 || ifd_off + 2 > r.size()) return;
    uint8_t cnt_buf[2];
    if (!r.read_at(ifd_off, cnt_buf, 2)) return;
    const uint16_t n = u16(cnt_buf, le);
    if (n == 0 || n > 1024) return;
    std::vector<uint8_t> entries(size_t(n) * 12);
    if (!r.read_at(ifd_off + 2, entries.data(), entries.size())) return;

    std::vector<uint32_t> sub_ifds;
    uint32_t local_w = 0, local_h = 0, local_photo = 0, local_bps = 0;

    for (uint16_t i = 0; i < n; ++i) {
        const uint8_t* e = entries.data() + size_t(i) * 12;
        const uint16_t tag = u16(e, le);
        const uint16_t typ = u16(e + 2, le);
        const uint32_t count = u32(e + 4, le);
        const uint32_t val_off = u32(e + 8, le);

        auto read_u32_scalar = [&]() -> uint32_t {
            if (typ == 3) return u16(e + 8, le);
            return val_off;
        };

        if (tag == TAG_IMAGE_WIDTH) {
            local_w = read_u32_scalar();
        } else if (tag == TAG_IMAGE_LENGTH) {
            local_h = read_u32_scalar();
        } else if (tag == TAG_PHOTOMETRIC) {
            local_photo = read_u32_scalar();
        } else if (tag == TAG_BITS_PER_SAMPLE) {
            if (count == 1 && typ == 3) {
                local_bps = u16(e + 8, le);
            } else if (count >= 1 && typ == 3 && uint64_t(val_off) + 2 <= r.size()) {
                uint8_t b[2];
                if (r.read_at(val_off, b, 2)) local_bps = u16(b, le);
            }
        } else if (tag == TAG_SUBIFDS && count >= 1 && count <= 16) {
            if (count == 1) {
                sub_ifds.push_back(val_off);
            } else if (uint64_t(val_off) + uint64_t(count) * 4 <= r.size()) {
                std::vector<uint8_t> sb(size_t(count) * 4);
                if (r.read_at(val_off, sb.data(), sb.size())) {
                    for (uint32_t k = 0; k < count; ++k)
                        sub_ifds.push_back(u32(sb.data() + k * 4, le));
                }
            }
        } else if (tag == TAG_BASELINE_EXPOSURE && typ == 10 && count == 1) {
            uint8_t rb[8];
            if (r.read_at(val_off, rb, 8)) {
                const int32_t num = s32(rb, le);
                const int32_t den = s32(rb + 4, le);
                if (den != 0) {
                    out.has_baseline_exposure = true;
                    out.baseline_exposure = double(num) / double(den);
                }
            }
        } else if (tag == TAG_NOISE_PROFILE && typ == 12 && count >= 2 && count <= 16) {
            std::vector<uint8_t> nb(size_t(count) * 8);
            if (r.read_at(val_off, nb.data(), nb.size())) {
                out.noise_profile.raw_pairs.resize(count);
                for (uint32_t k = 0; k < count; ++k)
                    out.noise_profile.raw_pairs[k] = f64(nb.data() + k * 8, le);
                // Green plane is index 1 when 3+ planes exist, else plane 0.
                const size_t gidx = (count >= 4) ? 2 : 0;
                const double s = out.noise_profile.raw_pairs[gidx];
                const double o = out.noise_profile.raw_pairs[gidx + 1];
                if (std::isfinite(s) && std::isfinite(o) && s >= 0.0 && o >= 0.0) {
                    out.noise_profile.present = true;
                    out.noise_profile.shot = s;
                    out.noise_profile.read = o;
                }
            }
        } else if ((tag == TAG_OPCODE_LIST_2 || tag == TAG_OPCODE_LIST_3) &&
                   count >= 4 && count <= (8u << 20)) {
            std::vector<uint8_t> ob(count);
            if (r.read_at(val_off, ob.data(), ob.size())) {
                parse_opcode_list(ob.data(), ob.size(), out);
            }
        }
    }

    // Track the largest RAW/Linear IFD dimensions.
    if (local_w > out.sensor_width && local_h > out.sensor_height) {
        out.sensor_width = local_w;
        out.sensor_height = local_h;
        out.is_linear_dng = (local_photo == 34892u);  // LinearRaw
        if (local_bps > 0) out.bits_per_sample = local_bps;
    }

    for (uint32_t sub : sub_ifds) {
        parse_ifd(r, sub, le, out, depth + 1);
    }
}

bool parse_reader(const Reader& r, DngMetadata& out) {
    out = DngMetadata{};
    uint8_t hdr[8];
    if (!r.read_at(0, hdr, 8)) return false;
    bool le = false;
    if (hdr[0] == 'I' && hdr[1] == 'I') le = true;
    else if (hdr[0] == 'M' && hdr[1] == 'M') le = false;
    else return false;
    if (u16(hdr + 2, le) != 42) return false;
    const uint32_t ifd0 = u32(hdr + 4, le);
    parse_ifd(r, ifd0, le, out, 0);
    return true;
}

// Map normalized display coordinates (u, v in [0,1]) back to sensor coordinates
// accounting for LibRaw's `flip` bitmask (0, 3=180, 5=90CCW, 6=90CW).
inline void display_to_sensor_uv(double u, double v, int raw_flip, double& su, double& sv) {
    switch (raw_flip) {
        case 3: su = 1.0 - u; sv = 1.0 - v; break;
        case 5: su = 1.0 - v; sv = u; break;
        case 6: su = v; sv = 1.0 - u; break;
        case 2: su = 1.0 - u; sv = v; break;
        case 4: su = u; sv = 1.0 - v; break;
        case 7: su = 1.0 - v; sv = 1.0 - u; break;
        case 1: su = v; sv = u; break;
        default: su = u; sv = v; break;
    }
}

inline float sample_gain_grid(const GainMap& gm, double sv, double sh, uint32_t plane_idx) {
    const double fy = (gm.map_spacing_v > 1e-9)
            ? (sv - gm.map_origin_v) / gm.map_spacing_v
            : sv * double(gm.map_points_v - 1);
    const double fx = (gm.map_spacing_h > 1e-9)
            ? (sh - gm.map_origin_h) / gm.map_spacing_h
            : sh * double(gm.map_points_h - 1);
    const double cy = std::clamp(fy, 0.0, double(gm.map_points_v - 1));
    const double cx = std::clamp(fx, 0.0, double(gm.map_points_h - 1));
    const uint32_t y0 = uint32_t(std::floor(cy));
    const uint32_t x0 = uint32_t(std::floor(cx));
    const uint32_t y1 = std::min(y0 + 1, gm.map_points_v - 1);
    const uint32_t x1 = std::min(x0 + 1, gm.map_points_h - 1);
    const double ty = cy - y0;
    const double tx = cx - x0;
    const uint32_t mp = gm.map_planes;
    const uint32_t p = std::min(plane_idx, mp - 1);
    const float g00 = gm.gains[(size_t(y0) * gm.map_points_h + x0) * mp + p];
    const float g10 = gm.gains[(size_t(y0) * gm.map_points_h + x1) * mp + p];
    const float g01 = gm.gains[(size_t(y1) * gm.map_points_h + x0) * mp + p];
    const float g11 = gm.gains[(size_t(y1) * gm.map_points_h + x1) * mp + p];
    const double g0 = g00 * (1.0 - tx) + g10 * tx;
    const double g1 = g01 * (1.0 - tx) + g11 * tx;
    return float(g0 * (1.0 - ty) + g1 * ty);
}

// Bilinear sample from float32 RGB image.
inline void sample_rgb_bilinear(const float* src, uint32_t w, uint32_t h,
                                double x, double y, float out[3]) {
    const double cx = std::clamp(x, 0.0, double(w - 1));
    const double cy = std::clamp(y, 0.0, double(h - 1));
    const uint32_t x0 = uint32_t(std::floor(cx));
    const uint32_t y0 = uint32_t(std::floor(cy));
    const uint32_t x1 = std::min(x0 + 1, w - 1);
    const uint32_t y1 = std::min(y0 + 1, h - 1);
    const float tx = float(cx - x0);
    const float ty = float(cy - y0);
    const float* p00 = src + (size_t(y0) * w + x0) * 3;
    const float* p10 = src + (size_t(y0) * w + x1) * 3;
    const float* p01 = src + (size_t(y1) * w + x0) * 3;
    const float* p11 = src + (size_t(y1) * w + x1) * 3;
    for (int c = 0; c < 3; ++c) {
        const float a = p00[c] * (1.0f - tx) + p10[c] * tx;
        const float b = p01[c] * (1.0f - tx) + p11[c] * tx;
        out[c] = a * (1.0f - ty) + b * ty;
    }
}

inline float sample_ch_bilinear(const float* src, uint32_t w, uint32_t h,
                                double x, double y, int c) {
    const double cx = std::clamp(x, 0.0, double(w - 1));
    const double cy = std::clamp(y, 0.0, double(h - 1));
    const uint32_t x0 = uint32_t(std::floor(cx));
    const uint32_t y0 = uint32_t(std::floor(cy));
    const uint32_t x1 = std::min(x0 + 1, w - 1);
    const uint32_t y1 = std::min(y0 + 1, h - 1);
    const float tx = float(cx - x0);
    const float ty = float(cy - y0);
    const float a = src[(size_t(y0) * w + x0) * 3 + c] * (1.0f - tx) +
                    src[(size_t(y0) * w + x1) * 3 + c] * tx;
    const float b = src[(size_t(y1) * w + x0) * 3 + c] * (1.0f - tx) +
                    src[(size_t(y1) * w + x1) * 3 + c] * tx;
    return a * (1.0f - ty) + b * ty;
}

}  // namespace

bool parse_dng_file(const char* path, DngMetadata& out) {
    if (!path || !*path) return false;
    FileReader r(path);
    if (!r.fp || r.len < 16) return false;
    return parse_reader(r, out);
}

bool parse_dng_buffer(const uint8_t* data, size_t size, DngMetadata& out) {
    if (!data || size < 16) return false;
    MemReader r(data, size);
    return parse_reader(r, out);
}

void apply_gain_maps(float* rgb, uint32_t width, uint32_t height,
                     int raw_flip, const DngMetadata& meta) {
    if (!rgb || width < 2 || height < 2 || meta.gain_maps.empty()) return;

    // Android Camera2 DNG writers often emit 4 separate 1-plane GainMaps with
    // (top, left) offsets (0,0), (0,1), (1,0), (1,1) for R, Gr, Gb, B on the
    // 2x2 Bayer cell, OR a single 3/4-plane GainMap. Group Bayer-phase maps so
    // each RGB channel receives its proper color-shading correction.
    const bool has_four_bayer_single =
            meta.gain_maps.size() == 4 &&
            meta.gain_maps[0].valid() && meta.gain_maps[1].valid() &&
            meta.gain_maps[2].valid() && meta.gain_maps[3].valid() &&
            meta.gain_maps[0].map_planes == 1 && meta.gain_maps[1].map_planes == 1 &&
            meta.gain_maps[2].map_planes == 1 && meta.gain_maps[3].map_planes == 1 &&
            meta.gain_maps[0].row_pitch == 2 && meta.gain_maps[0].col_pitch == 2;

    const double inv_w = 1.0 / double(width - 1);
    const double inv_h = 1.0 / double(height - 1);

    if (has_four_bayer_single) {
        // Compute center gain normalization to preserve scene exposure level.
        float c_gain[3] = {
            sample_gain_grid(meta.gain_maps[0], 0.5, 0.5, 0),
            0.5f * (sample_gain_grid(meta.gain_maps[1], 0.5, 0.5, 0) +
                    sample_gain_grid(meta.gain_maps[2], 0.5, 0.5, 0)),
            sample_gain_grid(meta.gain_maps[3], 0.5, 0.5, 0)
        };
        const float norm = std::max(0.25f, c_gain[1]);
        for (uint32_t y = 0; y < height; ++y) {
            const double v = y * inv_h;
            for (uint32_t x = 0; x < width; ++x) {
                double su = 0.0, sv = 0.0;
                display_to_sensor_uv(x * inv_w, v, raw_flip, su, sv);
                const float gr = sample_gain_grid(meta.gain_maps[0], sv, su, 0) / norm;
                const float gg = 0.5f * (sample_gain_grid(meta.gain_maps[1], sv, su, 0) +
                                         sample_gain_grid(meta.gain_maps[2], sv, su, 0)) / norm;
                const float gb = sample_gain_grid(meta.gain_maps[3], sv, su, 0) / norm;
                float* px = rgb + (size_t(y) * width + x) * 3;
                px[0] *= gr;
                px[1] *= gg;
                px[2] *= gb;
            }
        }
        return;
    }

    for (const auto& gm : meta.gain_maps) {
        if (!gm.valid()) continue;
        // Center green reference keeps overall EV stable.
        float center_ref = 1.0f;
        if (gm.map_planes == 1) {
            center_ref = sample_gain_grid(gm, 0.5, 0.5, 0);
        } else if (gm.map_planes == 3) {
            center_ref = sample_gain_grid(gm, 0.5, 0.5, 1);
        } else if (gm.map_planes >= 4) {
            center_ref = 0.5f * (sample_gain_grid(gm, 0.5, 0.5, 1) +
                                 sample_gain_grid(gm, 0.5, 0.5, 2));
        }
        const float norm = std::max(0.25f, center_ref);
        for (uint32_t y = 0; y < height; ++y) {
            const double v = y * inv_h;
            for (uint32_t x = 0; x < width; ++x) {
                double su = 0.0, sv = 0.0;
                display_to_sensor_uv(x * inv_w, v, raw_flip, su, sv);
                float* px = rgb + (size_t(y) * width + x) * 3;
                if (gm.map_planes == 1) {
                    const float g = sample_gain_grid(gm, sv, su, 0) / norm;
                    if (gm.planes == 1 && gm.plane < 3) {
                        px[gm.plane] *= g;
                    } else {
                        px[0] *= g; px[1] *= g; px[2] *= g;
                    }
                } else if (gm.map_planes == 3) {
                    px[0] *= sample_gain_grid(gm, sv, su, 0) / norm;
                    px[1] *= sample_gain_grid(gm, sv, su, 1) / norm;
                    px[2] *= sample_gain_grid(gm, sv, su, 2) / norm;
                } else {
                    px[0] *= sample_gain_grid(gm, sv, su, 0) / norm;
                    px[1] *= 0.5f * (sample_gain_grid(gm, sv, su, 1) +
                                     sample_gain_grid(gm, sv, su, 2)) / norm;
                    px[2] *= sample_gain_grid(gm, sv, su, 3) / norm;
                }
            }
        }
    }
}

void apply_bad_pixel_fix(float* rgb, uint32_t width, uint32_t height,
                         int raw_flip, const DngMetadata& meta) {
    if (!rgb || width < 3 || height < 3) return;
    auto repair_at = [&](int x, int y) {
        if (x <= 0 || y <= 0 || x >= int(width) - 1 || y >= int(height) - 1) return;
        float* dst = rgb + (size_t(y) * width + x) * 3;
        for (int c = 0; c < 3; ++c) {
            float nb[8];
            int k = 0;
            for (int dy = -1; dy <= 1; ++dy) {
                for (int dx = -1; dx <= 1; ++dx) {
                    if (dx == 0 && dy == 0) continue;
                    nb[k++] = rgb[(size_t(y + dy) * width + (x + dx)) * 3 + c];
                }
            }
            std::nth_element(nb, nb + 4, nb + 8);
            dst[c] = nb[4];
        }
    };

    const double sw = meta.sensor_width > 0 ? double(meta.sensor_width) : double(width);
    const double sh = meta.sensor_height > 0 ? double(meta.sensor_height) : double(height);
    auto sensor_to_display = [&](uint32_t srow, uint32_t scol, int& dx, int& dy) {
        const double su = std::clamp(double(scol) / std::max(1.0, sw - 1.0), 0.0, 1.0);
        const double sv = std::clamp(double(srow) / std::max(1.0, sh - 1.0), 0.0, 1.0);
        double u = su, v = sv;
        switch (raw_flip) {
            case 3: u = 1.0 - su; v = 1.0 - sv; break;
            case 5: u = sv; v = 1.0 - su; break;
            case 6: u = 1.0 - sv; v = su; break;
            default: break;
        }
        dx = int(std::lround(u * double(width - 1)));
        dy = int(std::lround(v * double(height - 1)));
    };

    for (const auto& pt : meta.bad_points) {
        int x = 0, y = 0;
        sensor_to_display(pt.row, pt.col, x, y);
        repair_at(x, y);
    }
    for (const auto& rc : meta.bad_rects) {
        int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
        sensor_to_display(rc.top, rc.left, x0, y0);
        sensor_to_display(rc.bottom, rc.right, x1, y1);
        if (x0 > x1) std::swap(x0, x1);
        if (y0 > y1) std::swap(y0, y1);
        x0 = std::max(1, x0); y0 = std::max(1, y0);
        x1 = std::min(int(width) - 2, x1); y1 = std::min(int(height) - 2, y1);
        if ((x1 - x0) * (y1 - y0) <= 4096) {
            for (int y = y0; y <= y1; ++y)
                for (int x = x0; x <= x1; ++x) repair_at(x, y);
        }
    }

    // Isolated impulse hot-pixel filter (only triggers on single-pixel spikes
    // >6x local max neighbor AND above read-noise floor, so real speculars/stars
    // spanning >=2 pixels are never touched).
    if (meta.has_bad_pixel_constant) {
        for (uint32_t y = 1; y + 1 < height; ++y) {
            for (uint32_t x = 1; x + 1 < width; ++x) {
                float* p = rgb + (size_t(y) * width + x) * 3;
                for (int c = 0; c < 3; ++c) {
                    const float v = p[c];
                    if (v <= 0.02f) continue;
                    float hi = 0.0f, sum = 0.0f;
                    for (int dy = -1; dy <= 1; ++dy) {
                        for (int dx = -1; dx <= 1; ++dx) {
                            if (dx == 0 && dy == 0) continue;
                            const float nv = rgb[(size_t(y + dy) * width + (x + dx)) * 3 + c];
                            if (nv > hi) hi = nv;
                            sum += nv;
                        }
                    }
                    if (v > hi * 6.0f + 0.05f) {
                        p[c] = sum * 0.125f;
                    }
                }
            }
        }
    }
}

void apply_lateral_ca(float* rgb, uint32_t width, uint32_t height,
                      const WarpRectilinear& warp,
                      float manual_ca_red, float manual_ca_blue) {
    if (!rgb || width < 4 || height < 4) return;
    double dr1 = double(manual_ca_red) * 0.008;
    double db1 = double(manual_ca_blue) * 0.008;
    double dr2 = 0.0, db2 = 0.0;
    double cx = 0.5, cy = 0.5;
    if (warp.present && warp.planes == 3) {
        // Relative radial scale of R and B planes vs G plane.
        dr1 += (warp.plane[0].kr[0] - warp.plane[1].kr[0]) +
               (warp.plane[0].kr[1] - warp.plane[1].kr[1]);
        db1 += (warp.plane[2].kr[0] - warp.plane[1].kr[0]) +
               (warp.plane[2].kr[1] - warp.plane[1].kr[1]);
        dr2 = warp.plane[0].kr[2] - warp.plane[1].kr[2];
        db2 = warp.plane[2].kr[2] - warp.plane[1].kr[2];
        cx = warp.cx;
        cy = warp.cy;
    }
    if (std::fabs(dr1) < 1e-6 && std::fabs(db1) < 1e-6 &&
        std::fabs(dr2) < 1e-6 && std::fabs(db2) < 1e-6) {
        return;
    }

    std::vector<float> src(rgb, rgb + size_t(width) * height * 3);
    const double ox = cx * double(width - 1);
    const double oy = cy * double(height - 1);
    const double rx = std::max(ox, double(width - 1) - ox);
    const double ry = std::max(oy, double(height - 1) - oy);
    const double inv_r2 = 1.0 / std::max(1.0, rx * rx + ry * ry);

    for (uint32_t y = 0; y < height; ++y) {
        const double dy = double(y) - oy;
        for (uint32_t x = 0; x < width; ++x) {
            const double dx = double(x) - ox;
            const double r2 = (dx * dx + dy * dy) * inv_r2;
            const double sr = 1.0 + dr1 * r2 + dr2 * r2 * r2;
            const double sb = 1.0 + db1 * r2 + db2 * r2 * r2;
            float* dst = rgb + (size_t(y) * width + x) * 3;
            dst[0] = sample_ch_bilinear(src.data(), width, height, ox + dx * sr, oy + dy * sr, 0);
            dst[2] = sample_ch_bilinear(src.data(), width, height, ox + dx * sb, oy + dy * sb, 2);
        }
    }
}

void apply_keystone_and_vignette(float* rgb, uint32_t width, uint32_t height,
                                 float keystone_v, float keystone_h,
                                 float lens_vignette) {
    if (!rgb || width < 4 || height < 4) return;
    const bool do_ks = std::fabs(keystone_v) > 1e-4f || std::fabs(keystone_h) > 1e-4f;
    const bool do_vg = std::fabs(lens_vignette) > 1e-4f;
    if (!do_ks && !do_vg) return;

    if (do_ks) {
        // Projective perspective homography around frame center, auto-zoomed so
        // no black wedges appear at the corners.
        const double kv = std::clamp(double(keystone_v), -1.0, 1.0) * 0.28;
        const double kh = std::clamp(double(keystone_h), -1.0, 1.0) * 0.28;
        // Scale factor keeping all 4 destination corners inside [-1, 1]^2.
        const double zoom = 1.0 / (1.0 + std::fabs(kv) + std::fabs(kh));
        std::vector<float> src(rgb, rgb + size_t(width) * height * 3);
        const double hw = 0.5 * double(width - 1);
        const double hh = 0.5 * double(height - 1);
        for (uint32_t y = 0; y < height; ++y) {
            const double ny = (double(y) - hh) / hh;
            for (uint32_t x = 0; x < width; ++x) {
                const double nx = (double(x) - hw) / hw;
                const double denom = 1.0 + kv * ny + kh * nx;
                const double inv_d = (std::fabs(denom) > 0.2) ? (zoom / denom) : zoom;
                const double sx = hw + (nx * inv_d) * hw;
                const double sy = hh + (ny * inv_d) * hh;
                sample_rgb_bilinear(src.data(), width, height, sx, sy,
                                    rgb + (size_t(y) * width + x) * 3);
            }
        }
    }

    if (do_vg) {
        // Cosine-fourth optical lens vignette correction/creative falloff in linear light.
        // Positive values lift dark corners (optical correction); negative darken corners.
        const double vg = std::clamp(double(lens_vignette), -1.0, 1.0);
        const double hw = 0.5 * double(width - 1);
        const double hh = 0.5 * double(height - 1);
        const double inv_r2 = 1.0 / std::max(1.0, hw * hw + hh * hh);
        for (uint32_t y = 0; y < height; ++y) {
            const double dy = double(y) - hh;
            for (uint32_t x = 0; x < width; ++x) {
                const double dx = double(x) - hw;
                const double r2 = (dx * dx + dy * dy) * inv_r2;
                const double gain = vg >= 0.0
                        ? (1.0 + vg * (0.9 * r2 + 0.6 * r2 * r2))
                        : std::max(0.15, 1.0 + vg * 0.85 * r2);
                float* px = rgb + (size_t(y) * width + x) * 3;
                px[0] *= float(gain);
                px[1] *= float(gain);
                px[2] *= float(gain);
            }
        }
    }
}

void sanitize_linear_headroom(float* rgb, size_t pixel_count) {
    if (!rgb) return;
    const size_t n = pixel_count * 3;
    for (size_t i = 0; i < n; ++i) {
        float v = rgb[i];
        if (!std::isfinite(v) || v < 0.0f) rgb[i] = 0.0f;
        // Preserve >1.0 HDR / DCG16 highlight headroom (up to 64.0 linear stops),
        // only capping pathological inf/overflow spikes.
        else if (v > 64.0f) rgb[i] = 64.0f;
    }
}

}  // namespace spk_dng
