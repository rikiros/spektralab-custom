/*
 * SpektraLab Android Custom (Vulkan-only fork)
 * Based on https://github.com/SAINTTaiYi/SpektraLab-Android
 * Copyright (C) 2026 SAINTTaiYi and contributors.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
package app.spektralab;

/**
 * 1-Tap "Auto-Develop for Film" solver.
 *
 * <p>Analyzes decoded linear RAW statistics (percentiles, scene dynamic range
 * in stops including 13-14 stop DCG16 DNGs, and midtone RGB balance) and computes
 * balanced exposure, gentle WB nudge, and RFC-024 contrast-masking / highlight
 * headroom tailored to the currently selected Engine 1 Vulkan film stock.
 * Pure Java (no Android imports) so contract tests verify it directly on JVM.
 */
public final class AutoDevelop {

    public static final class Result {
        public float cameraEv;
        public float printExposure;
        public int printLatitude;      // 0..4 (RFC-024 contrast mask)
        public float highlightRoom;    // stops, 0..3.5
        public float shadowRoom;       // stops, 0..1.5
        public float viewTemperature;  // -22..+22 gentle nudge
        public float viewTint;         // -15..+15 gentle nudge
        public float sceneDrStops;
        public String summary;
    }

    private AutoDevelop() { }

    /**
     * @param stats  12 floats from {@code SpektraLabEngine.rawSceneStats}:
     *               {@code [p01, p05, p50, p95, p99, p999, drStops, rMean, gMean, bMean, baselineEv, isLinearDng]}
     * @param filmId active Engine 1 film stock ID (e.g. {@code kodak_portra_400}, {@code kodak_tri_x_400})
     */
    public static Result solve(float[] stats, String filmId) {
        final Result out = new Result();
        if (stats == null || stats.length < 10) {
            out.summary = "no linear RAW stats";
            return out;
        }
        final float p05 = Math.max(1e-4f, stats[1]);
        final float p50 = Math.max(1e-4f, stats[2]);
        final float p95 = Math.max(p50, stats[3]);
        final float p99 = Math.max(p95, stats[4]);
        final float drStops = clamp(stats[6], 2f, 16f);
        final float rMean = Math.max(1e-4f, stats[7]);
        final float gMean = Math.max(1e-4f, stats[8]);
        final float bMean = Math.max(1e-4f, stats[9]);

        out.sceneDrStops = drStops;
        final String id = filmId == null ? "" : filmId.toLowerCase(java.util.Locale.US);
        final boolean isMono = id.contains("tri_x") || id.contains("tmax")
                || id.contains("double_x") || id.contains("ilford")
                || id.contains("acros") || id.contains("hp5") || id.contains("delta");
        final boolean isSlide = id.contains("velvia") || id.contains("provia")
                || id.contains("ektachrome") || id.contains("kodachrome");
        final boolean isTungsten = id.contains("800t") || id.contains("500t") || id.contains("200t");

        // 1. Target midtone exposure (linear 0.18 middle gray, adapted gently so
        //    low-key night frames stay atmospheric and snow/bright scenes don't go muddy).
        float targetMid = 0.175f;
        if (p50 < 0.045f && p99 < 0.65f) {
            // Genuine low-key / night scene: keep slightly under middle gray.
            targetMid = 0.115f;
        } else if (p50 > 0.30f && p05 > 0.06f) {
            // High-key / bright daylight scene.
            targetMid = 0.23f;
        }
        if (isSlide) targetMid *= 0.90f;  // slides prefer richer highlight protection

        float rawEv = (float) (Math.log(targetMid / p50) / Math.log(2.0));
        // Highlight-protection ceiling: don't push p99 past +2.4 stops above 1.0 unless DCG16.
        final float maxSafeEv = (float) (Math.log(2.6f / Math.max(0.05f, p99)) / Math.log(2.0));
        if (rawEv > maxSafeEv) {
            rawEv = 0.55f * maxSafeEv + 0.45f * rawEv;
        }
        // Damping keeps auto-develop tasteful and prevents extreme swings.
        out.cameraEv = clamp(rawEv * 0.85f, -2.2f, 2.2f);
        out.printExposure = 0f;

        // 2. Fit scene dynamic range onto ~7-stop photographic paper via RFC-024 contrast mask.
        if (drStops <= 7.6f) {
            out.printLatitude = 0;
            out.highlightRoom = 0f;
            out.shadowRoom = 0f;
        } else if (drStops <= 9.6f) {
            out.printLatitude = isSlide ? 0 : 1;
            out.highlightRoom = isSlide ? 0.4f : 0.7f;
            out.shadowRoom = 0f;
        } else if (drStops <= 11.6f) {
            out.printLatitude = isSlide ? 1 : 2;
            out.highlightRoom = isSlide ? 0.9f : 1.4f;
            out.shadowRoom = isMono ? 0.15f : 0.35f;
        } else if (drStops <= 13.4f) {
            out.printLatitude = isSlide ? 2 : 3;
            out.highlightRoom = isSlide ? 1.5f : 2.2f;
            out.shadowRoom = isMono ? 0.25f : 0.55f;
        } else {
            // 13.5+ stop DCG16 / stacked HDR frame.
            out.printLatitude = isSlide ? 2 : 4;
            out.highlightRoom = isSlide ? 2.0f : 3.0f;
            out.shadowRoom = isMono ? 0.35f : 0.80f;
        }

        // 3. Gentle gray-world WB nudge (skipped for B&W; reduced for tungsten cine stocks
        //    so intentional cool/warm lighting mood is preserved instead of neutralized flat).
        if (!isMono) {
            final float logRB = (float) (Math.log(rMean / bMean) / Math.log(2.0));
            final float logGm = (float) (Math.log(gMean / Math.sqrt(rMean * bMean)) / Math.log(2.0));
            final float wbWeight = isTungsten ? 0.25f : 0.45f;
            out.viewTemperature = clamp(-logRB * 24f * wbWeight, -22f, 22f);
            out.viewTint = clamp(logGm * 22f * wbWeight, -15f, 15f);
        }

        out.summary = String.format(java.util.Locale.US,
                "EV %+.2f · DR %.1f stops · Lat %d · HL %.1f",
                out.cameraEv, out.sceneDrStops, out.printLatitude, out.highlightRoom);
        return out;
    }

    private static float clamp(float v, float lo, float hi) {
        if (Float.isNaN(v) || Float.isInfinite(v)) return lo;
        return Math.max(lo, Math.min(hi, v));
    }
}
