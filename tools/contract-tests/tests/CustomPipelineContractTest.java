/*
 * SpektraLab Android Custom — Contract Tests for AutoDevelop & LookMatcher
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
package app.spektralab;

public final class CustomPipelineContractTest {
    public static void main(String[] args) {
        testAutoDevelopDcg16();
        testAutoDevelopLowKey();
        testLookMatcherBwAndNeon();
        System.out.println("[PASS] CustomPipelineContractTest (AutoDevelop + LookMatcher)");
    }

    private static void testAutoDevelopDcg16() {
        // Simulated 14-stop DCG16 backlit RAW scene
        final float[] stats = {
                0.0005f, 0.008f, 0.09f, 0.95f, 2.8f, 8.2f,
                14.0f, 0.19f, 0.18f, 0.16f, 0.0f, 0.0f
        };
        final AutoDevelop.Result r = AutoDevelop.solve(stats, "kodak_portra_400");
        if (r.printLatitude < 3) throw new AssertionError("Expected contrast mask >=3 for 14-stop DCG16, got " + r.printLatitude);
        if (r.highlightRoom < 2.0f) throw new AssertionError("Expected highlightRoom >=2.0, got " + r.highlightRoom);
        if (!(r.cameraEv > -2.5f && r.cameraEv < 2.5f)) throw new AssertionError("EV out of range: " + r.cameraEv);
    }

    private static void testAutoDevelopLowKey() {
        final float[] stats = {
                0.002f, 0.006f, 0.03f, 0.25f, 0.45f, 0.58f,
                7.0f, 0.04f, 0.04f, 0.05f, 0.0f, 0.0f
        };
        final AutoDevelop.Result r = AutoDevelop.solve(stats, "kodak_tri_x_400");
        if (r.printLatitude != 0) throw new AssertionError("Low-DR frame should keep contrast mask off");
        if (r.viewTemperature != 0f || r.viewTint != 0f) throw new AssertionError("B&W AutoDevelop must not tint WB");
    }

    private static void testLookMatcherBwAndNeon() {
        final int w = 64, h = 64;
        // 1. High-contrast B&W reference
        final int[] bw = new int[w * h];
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                int v = (y < h / 2) ? 16 : 240;
                bw[y * w + x] = 0xFF000000 | (v << 16) | (v << 8) | v;
            }
        }
        final LookMatcher.MatchedLook bwRes = LookMatcher.analyze(bw, w, h);
        if (!bwRes.monochrome) throw new AssertionError("Expected monochrome detection");
        if (!"ilford_multigrade_iv_rc".equals(bwRes.printId)) throw new AssertionError("Expected B&W paper");
        final String json = bwRes.toLookJsonString();
        if (!json.contains("\"film\":\"") || !json.contains("\"c0\":[")) throw new AssertionError("Malformed lookJson");

        // 2. Cool cyan shadows + warm amber highlights reference (night neon style)
        final int[] neon = new int[w * h];
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                if (y < (h * 2) / 3) {
                    neon[y * w + x] = 0xFF12323A;  // deep teal-cyan shadows
                } else {
                    neon[y * w + x] = 0xFFF2AA52;  // glowing amber highlights
                }
            }
        }
        final LookMatcher.MatchedLook neonRes = LookMatcher.analyze(neon, w, h);
        if (neonRes.monochrome) throw new AssertionError("Neon reference must not classify as B&W");
        if (!("cinestill_800t".equals(neonRes.filmId) || "kodak_vision3_500t".equals(neonRes.filmId)
                || "fujifilm_xtra_400".equals(neonRes.filmId))) {
            throw new AssertionError("Expected tungsten/neon stock for cyan-amber reference, got " + neonRes.filmId);
        }
    }
}
