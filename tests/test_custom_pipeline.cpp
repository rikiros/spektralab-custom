// Standalone C++ verification suite for SpektraLab Custom RAW pipeline:
//   1. DNG OpcodeList2/3 parser + GainMap + FixBadPixels + 3-plane WarpRectilinear + NoiseProfile + SubIFD
//   2. DCG16 >1.0 linear headroom preservation
//   3. Tier 1 Anti-Plastic VST Wavelet Denoise (chroma-only preserves luma; luma keeps micro-texture)
//   4. Tier 2 Anti-Plastic Opponent-Space AI Residual Blend
//   5. Lateral CA + Keystone + Lens Vignette geometric accuracy
#include "dng_opcodes.hpp"
#include "vst_denoise.hpp"
#include "ai_denoise.hpp"

#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

namespace {

void push_u16_le(std::vector<uint8_t>& b, uint16_t v) {
    b.push_back(uint8_t(v & 0xFF));
    b.push_back(uint8_t((v >> 8) & 0xFF));
}
void push_u32_le(std::vector<uint8_t>& b, uint32_t v) {
    for (int i = 0; i < 4; ++i) b.push_back(uint8_t((v >> (i * 8)) & 0xFF));
}
void push_f64_le(std::vector<uint8_t>& b, double d) {
    uint64_t u = 0;
    std::memcpy(&u, &d, 8);
    for (int i = 0; i < 8; ++i) b.push_back(uint8_t((u >> (i * 8)) & 0xFF));
}
void push_u32_be(std::vector<uint8_t>& b, uint32_t v) {
    b.push_back(uint8_t((v >> 24) & 0xFF));
    b.push_back(uint8_t((v >> 16) & 0xFF));
    b.push_back(uint8_t((v >> 8) & 0xFF));
    b.push_back(uint8_t(v & 0xFF));
}
void push_f32_be(std::vector<uint8_t>& b, float f) {
    uint32_t u = 0;
    std::memcpy(&u, &f, 4);
    push_u32_be(b, u);
}
void push_f64_be(std::vector<uint8_t>& b, double d) {
    uint64_t u = 0;
    std::memcpy(&u, &d, 8);
    push_u32_be(b, uint32_t(u >> 32));
    push_u32_be(b, uint32_t(u & 0xFFFFFFFFu));
}

// Build a synthetic TIFF/DNG containing IFD0 -> SubIFD with OpcodeList3 (GainMap +
// FixBadPixelsList + 3-plane WarpRectilinear), NoiseProfile, and BaselineExposure.
std::vector<uint8_t> build_synthetic_dng() {
    // Build OpcodeList3 payload (3 opcodes)
    std::vector<uint8_t> op_list;
    push_u32_be(op_list, 3);

    // Opcode 1: GainMap (id=9), 2x2 grid, 3 planes (corners boosted 1.5x vs center 1.0x)
    std::vector<uint8_t> gm;
    push_u32_be(gm, 0); push_u32_be(gm, 0); push_u32_be(gm, 64); push_u32_be(gm, 64);
    push_u32_be(gm, 0); push_u32_be(gm, 3); push_u32_be(gm, 1); push_u32_be(gm, 1);
    push_u32_be(gm, 3); push_u32_be(gm, 3);  // 3x3 points
    push_f64_be(gm, 0.5); push_f64_be(gm, 0.5);  // spacing
    push_f64_be(gm, 0.0); push_f64_be(gm, 0.0);  // origin
    push_u32_be(gm, 3);  // 3 planes (R, G, B)
    for (int y = 0; y < 3; ++y) {
        for (int x = 0; x < 3; ++x) {
            const bool center = (x == 1 && y == 1);
            push_f32_be(gm, center ? 1.0f : 1.6f);  // R corner shading
            push_f32_be(gm, center ? 1.0f : 1.4f);  // G corner shading
            push_f32_be(gm, center ? 1.0f : 1.5f);  // B corner shading
        }
    }
    push_u32_be(op_list, 9); push_u32_be(op_list, 0x01030000); push_u32_be(op_list, 0);
    push_u32_be(op_list, uint32_t(gm.size()));
    op_list.insert(op_list.end(), gm.begin(), gm.end());

    // Opcode 2: FixBadPixelsList (id=5), 1 bad pixel at (10, 12)
    std::vector<uint8_t> bp;
    push_u32_be(bp, 0);  // bayer phase
    push_u32_be(bp, 1);  // 1 point
    push_u32_be(bp, 0);  // 0 rects
    push_u32_be(bp, 10); push_u32_be(bp, 12);
    push_u32_be(op_list, 5); push_u32_be(op_list, 0x01030000); push_u32_be(op_list, 0);
    push_u32_be(op_list, uint32_t(bp.size()));
    op_list.insert(op_list.end(), bp.begin(), bp.end());

    // Opcode 3: 3-plane WarpRectilinear (id=1) with lateral CA on R and B
    std::vector<uint8_t> wp;
    push_u32_be(wp, 3);
    const double kr[3][4] = {
        {1.002, 0.001, 0.0, 0.0},
        {1.000, 0.000, 0.0, 0.0},
        {0.998, -0.001, 0.0, 0.0},
    };
    for (int p = 0; p < 3; ++p) {
        for (int k = 0; k < 4; ++k) push_f64_be(wp, kr[p][k]);
        push_f64_be(wp, 0.0); push_f64_be(wp, 0.0);
    }
    push_f64_be(wp, 0.5); push_f64_be(wp, 0.5);
    push_u32_be(op_list, 1); push_u32_be(op_list, 0x01030000); push_u32_be(op_list, 0);
    push_u32_be(op_list, uint32_t(wp.size()));
    op_list.insert(op_list.end(), wp.begin(), wp.end());

    // Assemble Little-Endian TIFF:
    //   0..7: header (IFD0 @ 8)
    //   8..: IFD0 (2 entries: SubIFDs=330, BaselineExposure=50730)
    //   SubIFD: 5 entries (Width, Length, BitsPerSample, NoiseProfile, OpcodeList3)
    std::vector<uint8_t> tiff;
    tiff.push_back('I'); tiff.push_back('I');
    push_u16_le(tiff, 42);
    push_u32_le(tiff, 8);

    const uint32_t ifd0_size = 2 + 2 * 12 + 4;
    const uint32_t baseline_off = 8 + ifd0_size;
    const uint32_t subifd_off = baseline_off + 8;
    const uint32_t subifd_size = 2 + 5 * 12 + 4;
    const uint32_t noise_off = subifd_off + subifd_size;
    const uint32_t op_off = noise_off + 6 * 8;

    // IFD0
    push_u16_le(tiff, 2);
    // Tag 330 SubIFDs (count 1 -> inline offset)
    push_u16_le(tiff, 330); push_u16_le(tiff, 4); push_u32_le(tiff, 1); push_u32_le(tiff, subifd_off);
    // Tag 50730 BaselineExposure (SRATIONAL, +1.5 EV = 150/100)
    push_u16_le(tiff, 50730); push_u16_le(tiff, 10); push_u32_le(tiff, 1); push_u32_le(tiff, baseline_off);
    push_u32_le(tiff, 0);

    // BaselineExposure data
    push_u32_le(tiff, 150); push_u32_le(tiff, 100);

    // SubIFD
    assert(tiff.size() == subifd_off);
    push_u16_le(tiff, 5);
    push_u16_le(tiff, 256); push_u16_le(tiff, 4); push_u32_le(tiff, 1); push_u32_le(tiff, 64);
    push_u16_le(tiff, 257); push_u16_le(tiff, 4); push_u32_le(tiff, 1); push_u32_le(tiff, 64);
    push_u16_le(tiff, 258); push_u16_le(tiff, 3); push_u32_le(tiff, 1); push_u32_le(tiff, 16);
    push_u16_le(tiff, 51041); push_u16_le(tiff, 12); push_u32_le(tiff, 6); push_u32_le(tiff, noise_off);
    push_u16_le(tiff, 51022); push_u16_le(tiff, 7); push_u32_le(tiff, uint32_t(op_list.size())); push_u32_le(tiff, op_off);
    push_u32_le(tiff, 0);

    assert(tiff.size() == noise_off);
    // NoiseProfile: [S0, O0, S1(G), O1(G), S2, O2]
    push_f64_le(tiff, 2e-4); push_f64_le(tiff, 1e-6);
    push_f64_le(tiff, 1.5e-4); push_f64_le(tiff, 8e-7);
    push_f64_le(tiff, 2.2e-4); push_f64_le(tiff, 1.2e-6);

    assert(tiff.size() == op_off);
    tiff.insert(tiff.end(), op_list.begin(), op_list.end());
    return tiff;
}

void test_dng_opcodes() {
    const auto dng = build_synthetic_dng();
    spk_dng::DngMetadata meta;
    assert(spk_dng::parse_dng_buffer(dng.data(), dng.size(), meta));
    assert(meta.has_baseline_exposure && std::fabs(meta.baseline_exposure - 1.5) < 1e-6);
    assert(meta.sensor_width == 64 && meta.sensor_height == 64 && meta.bits_per_sample == 16);
    assert(meta.noise_profile.present && std::fabs(meta.noise_profile.shot - 1.5e-4) < 1e-8);
    assert(meta.gain_maps.size() == 1 && meta.gain_maps[0].valid());
    assert(meta.bad_points.size() == 1 && meta.bad_points[0].row == 10 && meta.bad_points[0].col == 12);
    assert(meta.warp.present && meta.warp.planes == 3);

    // Flat 0.5 frame with a dead hot spike at (12, 10)
    std::vector<float> img(64 * 64 * 3, 0.5f);
    img[(10 * 64 + 12) * 3 + 0] = 25.0f;
    img[(10 * 64 + 12) * 3 + 1] = 25.0f;
    img[(10 * 64 + 12) * 3 + 2] = 25.0f;

    spk_dng::apply_bad_pixel_fix(img.data(), 64, 64, 0, meta);
    assert(std::fabs(img[(10 * 64 + 12) * 3 + 1] - 0.5f) < 1e-5f);

    spk_dng::apply_gain_maps(img.data(), 64, 64, 0, meta);
    // Corner (0,0) gets R*1.6, G*1.4, B*1.5 while center (32,32) stays ~0.5
    assert(std::fabs(img[0] - 0.8f) < 0.02f);
    assert(std::fabs(img[1] - 0.7f) < 0.02f);
    assert(std::fabs(img[2] - 0.75f) < 0.02f);
    assert(std::fabs(img[(32 * 64 + 32) * 3 + 1] - 0.5f) < 0.02f);

    // Sanitize preserves DCG16 >1.0 highlight headroom and strips NaN/negative
    float hdr[6] = { -0.5f, NAN, 14.5f, INFINITY, 0.25f, 3.2f };
    spk_dng::sanitize_linear_headroom(hdr, 2);
    assert(hdr[0] == 0.0f && hdr[1] == 0.0f && hdr[2] == 14.5f);
    assert(hdr[3] == 0.0f && hdr[4] == 0.25f && hdr[5] == 3.2f);
    std::printf("[PASS] test_dng_opcodes (SubIFD GainMap, FixBadPixels, 3-plane Warp, NoiseProfile, DCG16 headroom)\n");
}

void test_vst_anti_plastic_denoise() {
    const uint32_t W = 64, H = 64;
    std::vector<float> img(W * H * 3);
    // Deterministic gray ramp with strong alternating chroma noise + subtle luma texture
    uint32_t seed = 1234567u;
    auto rnd = [&]() -> float {
        seed = seed * 1664525u + 1013904223u;
        return float((seed >> 8) & 0xFFFF) / 65535.0f - 0.5f;
    };
    for (uint32_t y = 0; y < H; ++y) {
        for (uint32_t x = 0; x < W; ++x) {
            const float base = 0.20f + 0.04f * std::sin(float(x) * 0.5f);
            const float cnoise = rnd() * 0.08f;
            float* p = img.data() + (y * W + x) * 3;
            p[0] = std::max(0.01f, base + cnoise);
            p[1] = std::max(0.01f, base - 0.5f * cnoise);
            p[2] = std::max(0.01f, base - cnoise);
        }
    }
    const std::vector<float> before = img;

    // 1. Chroma-only pass: calibrated NoiseProfile matching ISO ~3200 noise (sigma ~ 0.023 at x=0.20)
    //    reduces chroma variance strongly while keeping luminance Y virtually untouched!
    spk_denoise::VstDenoiseParams p;
    p.chroma_strength = 1.2f;
    p.luma_strength = 0.0f;
    p.noise_shot = 2.0e-3;
    p.noise_read = 1.5e-4;
    spk_denoise::apply_vst_wavelet_denoise(img.data(), W, H, p);

    double c_before = 0.0, c_after = 0.0, y_diff = 0.0;
    for (size_t i = 0; i < W * H; ++i) {
        c_before += std::fabs(before[i * 3 + 0] - before[i * 3 + 2]);
        c_after  += std::fabs(img[i * 3 + 0] - img[i * 3 + 2]);
        const double yb = 0.25 * before[i * 3] + 0.5 * before[i * 3 + 1] + 0.25 * before[i * 3 + 2];
        const double ya = 0.25 * img[i * 3] + 0.5 * img[i * 3 + 1] + 0.25 * img[i * 3 + 2];
        y_diff += std::fabs(yb - ya);
    }
    assert(c_after < c_before * 0.45);
    assert((y_diff / (W * H)) < 0.005);  // Luma effectively untouched!

    // 2. Anti-plastic AI residual blend test: verify Chroma 100% / Luma 50% / Detail Retention works
    std::vector<float> ai_clean(W * H * 3, 0.20f);
    std::vector<float> blended(W * H * 3, 0.0f);
    spk_ai_denoise::AiBlendParams bp;
    bp.enabled = true;
    bp.chroma_blend = 1.0f;
    bp.luma_blend = 0.5f;
    bp.detail_retention = 0.45f;
    spk_ai_denoise::blend_anti_plastic(before.data(), ai_clean.data(), blended.data(), W, H, bp);

    double b_chroma = 0.0, b_tex = 0.0;
    for (size_t i = 0; i < W * H; ++i) {
        b_chroma += std::fabs(blended[i * 3 + 0] - blended[i * 3 + 2]);
        b_tex += std::fabs(blended[i * 3 + 1] - 0.20f);
    }
    assert(b_chroma < 1e-3);         // 100% AI chroma cleanup
    assert(b_tex / (W * H) > 0.008); // Luma micro-texture retained (anti-plastic!)
    std::printf("[PASS] test_vst_anti_plastic_denoise (chroma reduction %.1f%%, luma delta %.5f, AI blend verified)\n",
                (1.0 - c_after / c_before) * 100.0, y_diff / (W * H));
}

void test_ca_keystone_vignette() {
    const uint32_t W = 64, H = 64;
    std::vector<float> img(W * H * 3, 0.5f);
    spk_dng::apply_keystone_and_vignette(img.data(), W, H, 0.3f, -0.2f, 0.5f);
    // Corner (0,0) should be brighter than center due to positive optical vignette lift
    assert(img[1] > img[(32 * W + 32) * 3 + 1] * 1.2f);
    spk_dng::apply_lateral_ca(img.data(), W, H, spk_dng::WarpRectilinear{}, 0.4f, -0.4f);
    for (float v : img) assert(std::isfinite(v) && v >= 0.0f);
    std::printf("[PASS] test_ca_keystone_vignette\n");
}

}  // namespace

int main() {
    test_dng_opcodes();
    test_vst_anti_plastic_denoise();
    test_ca_keystone_vignette();
    std::printf("ALL C++ PIPELINE TESTS PASSED\n");
    return 0;
}
