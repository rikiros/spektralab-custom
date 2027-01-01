/*
 * SpektraLab Android Custom (Vulkan-only fork)
 * Based on https://github.com/SAINTTaiYi/SpektraLab-Android
 * Copyright (C) 2026 SAINTTaiYi and contributors.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
package app.spektralab;

import java.util.Arrays;
import java.util.Locale;

/**
 * Reference-Photo Look Matcher ("Steal Any Film Photographer's Look").
 *
 * <p>Analyzes any reference image (ARGB pixel array) on-device to extract:
 * <ol>
 *   <li>B&amp;W vs. Color classification and overall saturation/vibrance.</li>
 *   <li>Percentile luminance tone curve (black fade, shadow lift, contrast slope, highlight rolloff).</li>
 *   <li>OKLab shadow / midtone / highlight chromaticity vectors mapped to SpektraLab's
 *       4-zone color grading wheels ({@code cbHue}, {@code cbSat}).</li>
 *   <li>8-band HSL saturation &amp; luminance deltas matching {@code ViewAdjust::kHslCentre}.</li>
 *   <li>High-frequency midtone texture energy (grain estimate) and highlight red-bleed (halation).</li>
 *   <li>Nearest Engine 1 Vulkan spectral film stock + print paper match.</li>
 * </ol>
 *
 * <p>Pure Java (zero Android imports) so contract tests verify every stage on desktop JVM.
 */
public final class LookMatcher {

    public static final class MatchedLook {
        public String filmId = "kodak_portra_400";
        public String printId = "kodak_portra_endura";
        public String filmDisplay = "KODAK PORTRA 400";
        public boolean monochrome;
        public float cameraEv;
        public float printExposure;
        public int printLatitude = 1;
        public float grainAmount = 0.35f;
        public float halationAmount = 0.25f;
        public float viewTemperature;
        public float viewTint;
        public float viewContrast;
        public float viewSaturation;
        public float viewVibrance;
        public float viewHighlights;
        public float viewShadows;
        public float viewBlack;
        public float viewWhite;
        // 4-zone color grading wheels: 0=master, 1=shadows, 2=midtones, 3=highlights
        public final float[] cbHue = new float[4];
        public final float[] cbSat = new float[4];
        public final float[] cbLum = new float[4];
        // 8-band HSL deltas (R, O, Y, G, A, B, P, M)
        public final float[] hslHue = new float[8];
        public final float[] hslSat = new float[8];
        public final float[] hslLum = new float[8];
        // 5-point RGB tone curve [x0,y0, x1,y1, ...]
        public final float[] rgbCurve = new float[10];
        // 4 dominant palette swatches (ARGB)
        public final int[] swatches = {0xFF2B2D31, 0xFF6B5D54, 0xFFA88F7B, 0xFFE2D5C5};
        public String summary = "";

        /** Serialize into the exact {@code Look} JSON schema that {@code MainActivity.lookFromJson} reads. */
        public String toLookJsonString() {
            final StringBuilder sb = new StringBuilder(1024);
            sb.append("{");
            sb.append("\"film\":\"").append(filmId).append("\",");
            sb.append("\"print\":\"").append(printId).append("\",");
            sb.append(String.format(Locale.US, "\"cEv\":%.3f,\"exp\":%.3f,\"lat\":%d,", cameraEv, printExposure, printLatitude));
            sb.append(String.format(Locale.US, "\"grain\":%.3f,\"halation\":%.3f,\"glare\":0.35,\"fs\":1.0,", grainAmount, halationAmount));
            sb.append(String.format(Locale.US, "\"vT\":%.2f,\"vTn\":%.2f,\"vC\":%.2f,\"vS\":%.2f,\"vVb\":%.2f,",
                    viewTemperature, viewTint, viewContrast, viewSaturation, viewVibrance));
            sb.append(String.format(Locale.US, "\"vHi\":%.2f,\"vSh\":%.2f,\"vBk\":%.2f,\"vWh\":%.2f,",
                    viewHighlights, viewShadows, viewBlack, viewWhite));
            appendArray(sb, "cbH", cbHue); sb.append(",");
            appendArray(sb, "cbS", cbSat); sb.append(",");
            appendArray(sb, "cbL", cbLum); sb.append(",");
            appendArray(sb, "hH", hslHue); sb.append(",");
            appendArray(sb, "hS", hslSat); sb.append(",");
            appendArray(sb, "hL", hslLum); sb.append(",");
            appendArray(sb, "c0", rgbCurve);
            sb.append("}");
            return sb.toString();
        }

        private static void appendArray(StringBuilder sb, String key, float[] arr) {
            sb.append("\"").append(key).append("\":[");
            for (int i = 0; i < arr.length; ++i) {
                if (i > 0) sb.append(",");
                sb.append(String.format(Locale.US, "%.4f", arr[i]));
            }
            sb.append("]");
        }
    }

    private static final float[] HSL_CENTRES = {0f, 30f, 60f, 120f, 180f, 240f, 280f, 320f};

    private LookMatcher() { }

    /** Analyze an ARGB_8888 pixel buffer and synthesize a matched Engine 1 spectral film look. */
    public static MatchedLook analyze(int[] argb, int width, int height) {
        final MatchedLook out = new MatchedLook();
        if (argb == null || width < 4 || height < 4 || argb.length < width * height) {
            out.summary = "invalid reference image";
            return out;
        }

        final int n = width * height;
        final float[] lum = new float[n];
        double chromaSum = 0.0;
        double satSum = 0.0;
        double shA = 0, shB = 0, mdA = 0, mdB = 0, hiA = 0, hiB = 0;
        int shN = 0, mdN = 0, hiN = 0;
        double rSumSh = 0, gSumSh = 0, bSumSh = 0;
        double rSumMd = 0, gSumMd = 0, bSumMd = 0;
        double rSumHi = 0, gSumHi = 0, bSumHi = 0;
        double rSumBright = 0, gSumBright = 0, bSumBright = 0;
        int brightN = 0;

        final double[] bandSat = new double[8];
        final double[] bandLum = new double[8];
        final int[] bandCnt = new int[8];
        double redHaloEnergy = 0.0;
        int haloCnt = 0;

        for (int i = 0; i < n; ++i) {
            final int px = argb[i];
            final float sr = ((px >>> 16) & 0xFF) / 255f;
            final float sg = ((px >>> 8) & 0xFF) / 255f;
            final float sb = (px & 0xFF) / 255f;
            final float lr = srgbToLin(sr);
            final float lg = srgbToLin(sg);
            final float lb = srgbToLin(sb);

            // OKLab conversion (Bjorn Ottosson) for perceptually uniform split-toning.
            final double l_ = Math.cbrt(Math.max(0.0, 0.4122214708 * lr + 0.5363325363 * lg + 0.0514459929 * lb));
            final double m_ = Math.cbrt(Math.max(0.0, 0.2119034982 * lr + 0.6806995451 * lg + 0.1073969566 * lb));
            final double s_ = Math.cbrt(Math.max(0.0, 0.0883024619 * lr + 0.2817188376 * lg + 0.6299787005 * lb));
            final double L = 0.2104542553 * l_ + 0.7936177850 * m_ - 0.0040720468 * s_;
            final double a = 1.9779984951 * l_ - 2.4285922050 * m_ + 0.4505937099 * s_;
            final double b = 0.0259040371 * l_ + 0.7827717662 * m_ - 0.8086757660 * s_;

            final float ySrgb = 0.2126f * sr + 0.7152f * sg + 0.0722f * sb;
            lum[i] = ySrgb;
            final double c = Math.hypot(a, b);
            chromaSum += c;

            // HSV for 8-band HSL saturation profiling.
            final float mx = Math.max(sr, Math.max(sg, sb));
            final float mn = Math.min(sr, Math.min(sg, sb));
            final float d = mx - mn;
            final float sat = mx > 1e-4f ? (d / mx) : 0f;
            satSum += sat;

            if (d > 0.05f && mx > 0.08f) {
                float hue;
                if (mx == sr) hue = 60f * (((sg - sb) / d) % 6f);
                else if (mx == sg) hue = 60f * (((sb - sr) / d) + 2f);
                else hue = 60f * (((sr - sg) / d) + 4f);
                if (hue < 0f) hue += 360f;
                final int band = nearestBand(hue);
                bandSat[band] += sat;
                bandLum[band] += ySrgb;
                bandCnt[band]++;
            }

            if (L < 0.38) {
                shA += a; shB += b; shN++;
                rSumSh += sr; gSumSh += sg; bSumSh += sb;
            } else if (L < 0.68) {
                mdA += a; mdB += b; mdN++;
                rSumMd += sr; gSumMd += sg; bSumMd += sb;
            } else {
                hiA += a; hiB += b; hiN++;
                rSumHi += sr; gSumHi += sg; bSumHi += sb;
            }
            if (ySrgb > 0.82f) {
                rSumBright += sr; gSumBright += sg; bSumBright += sb; brightN++;
                if (sr > sg + 0.04f && sr > sb + 0.06f) {
                    redHaloEnergy += (sr - 0.5f * (sg + sb));
                }
                haloCnt++;
            }
        }

        // Measure midtone high-frequency grain energy via 2D Laplacian MAD.
        double hfSum = 0.0;
        int hfCnt = 0;
        for (int y = 1; y + 1 < height; y += 2) {
            for (int x = 1; x + 1 < width; x += 2) {
                final float c = lum[y * width + x];
                if (c < 0.15f || c > 0.85f) continue;
                final float lap = Math.abs(4f * c - lum[y * width + x - 1] - lum[y * width + x + 1]
                        - lum[(y - 1) * width + x] - lum[(y + 1) * width + x]) * 0.25f;
                hfSum += lap;
                hfCnt++;
            }
        }
        final float grainMetric = hfCnt > 0 ? (float) (hfSum / hfCnt) : 0.02f;

        // Percentiles for tone curve & fade/contrast.
        final float[] sorted = lum.clone();
        Arrays.sort(sorted);
        final float p01 = pct(sorted, 0.01f);
        final float p05 = pct(sorted, 0.05f);
        final float p25 = pct(sorted, 0.25f);
        final float p50 = pct(sorted, 0.50f);
        final float p75 = pct(sorted, 0.75f);
        final float p95 = pct(sorted, 0.95f);
        final float p99 = pct(sorted, 0.99f);

        final float meanChroma = (float) (chromaSum / n);
        final float meanSat = (float) (satSum / n);
        out.monochrome = meanChroma < 0.018f && meanSat < 0.075f;

        // Tone curve & fade extraction.
        final float blackLift = clamp(p01 * 0.85f, 0f, 0.14f);
        final float whiteCeiling = clamp(p99, 0.84f, 1.0f);
        final float midSlope = (p75 - p25);  // ~0.35 neutral, >0.45 punchy, <0.25 flat/soft
        out.viewContrast = clamp((midSlope - 0.34f) * 115f, -32f, 42f);
        out.viewHighlights = clamp((whiteCeiling - 0.95f) * 180f, -35f, 20f);
        out.viewShadows = clamp((p05 - 0.08f) * 140f, -25f, 35f);
        out.viewBlack = blackLift < 0.015f ? clamp((0.02f - p01) * 350f, 0f, 14f) : 0f;
        out.viewWhite = whiteCeiling > 0.985f ? 4f : 0f;

        // Build monotone 5-point RGB tone curve encoding subtle film fade / shoulder.
        out.rgbCurve[0] = 0.00f; out.rgbCurve[1] = blackLift;
        out.rgbCurve[2] = 0.25f; out.rgbCurve[3] = clamp(0.25f + (p25 - 0.26f) * 0.35f + blackLift * 0.35f, 0.05f, 0.45f);
        out.rgbCurve[4] = 0.50f; out.rgbCurve[5] = clamp(0.50f + (p50 - 0.48f) * 0.30f, 0.35f, 0.65f);
        out.rgbCurve[6] = 0.75f; out.rgbCurve[7] = clamp(0.75f + (p75 - 0.72f) * 0.30f, 0.58f, 0.90f);
        out.rgbCurve[8] = 1.00f; out.rgbCurve[9] = whiteCeiling;
        // Enforce strict monotonicity.
        for (int k = 3; k <= 9; k += 2) {
            if (out.rgbCurve[k] < out.rgbCurve[k - 2] + 0.02f) {
                out.rgbCurve[k] = Math.min(1f, out.rgbCurve[k - 2] + 0.02f);
            }
        }

        // Grain & halation estimates.
        out.grainAmount = clamp(0.18f + (grainMetric - 0.012f) * 16f, 0.15f, 1.35f);
        final float haloRatio = haloCnt > 0 ? (float) (redHaloEnergy / haloCnt) : 0f;
        out.halationAmount = out.monochrome
                ? clamp(0.15f + (p99 > 0.94f ? 0.30f : 0.0f), 0.1f, 0.6f)
                : clamp(0.15f + haloRatio * 5.0f, 0.15f, 1.55f);

        // Extract split-tone grading (OKLab -> wheel hue/sat) + overall warmth/tint.
        final double sA = shN > 0 ? shA / shN : 0, sB = shN > 0 ? shB / shN : 0;
        final double mA = mdN > 0 ? mdA / mdN : 0, mB = mdN > 0 ? mdB / mdN : 0;
        final double hA = hiN > 0 ? hiA / hiN : 0, hB = hiN > 0 ? hiB / hiN : 0;

        if (!out.monochrome) {
            assignWheel(out, 1, sA, sB, 0.75f);  // shadows
            assignWheel(out, 2, mA, mB, 0.45f);  // midtones
            assignWheel(out, 3, hA, hB, 0.65f);  // highlights

            out.viewTemperature = clamp((float) ((mB + 0.5 * hB) * 320.0), -28f, 28f);
            out.viewTint = clamp((float) ((mA + 0.4 * sA) * 240.0), -20f, 20f);
            out.viewSaturation = clamp((meanSat - 0.30f) * 70f, -30f, 28f);
            out.viewVibrance = clamp((meanChroma - 0.055f) * 220f, -20f, 25f);

            // 8-band HSL saturation deltas relative to reference's own mean saturation.
            for (int b = 0; b < 8; ++b) {
                if (bandCnt[b] < Math.max(12, n / 250)) continue;
                final float bSat = (float) (bandSat[b] / bandCnt[b]);
                final float bLum = (float) (bandLum[b] / bandCnt[b]);
                out.hslSat[b] = clamp((bSat - meanSat) * 48f, -28f, 28f);
                out.hslLum[b] = clamp((bLum - p50) * 25f, -18f, 18f);
            }
        }

        // Select closest Engine 1 Vulkan spectral stock & print paper.
        chooseSpectralStock(out, meanChroma, midSlope, blackLift, p50,
                (float) sA, (float) sB, (float) hA, (float) hB, haloRatio);

        // Extract 4 representative swatches (Shadow, Midtone, Highlight, Bright/Accent).
        out.swatches[0] = packRgb(shN > 0 ? rSumSh / shN : 0.14, shN > 0 ? gSumSh / shN : 0.14, shN > 0 ? bSumSh / shN : 0.15);
        out.swatches[1] = packRgb(mdN > 0 ? rSumMd / mdN : 0.42, mdN > 0 ? gSumMd / mdN : 0.40, mdN > 0 ? bSumMd / mdN : 0.38);
        out.swatches[2] = packRgb(hiN > 0 ? rSumHi / hiN : 0.72, hiN > 0 ? gSumHi / hiN : 0.68, hiN > 0 ? bSumHi / hiN : 0.62);
        out.swatches[3] = packRgb(brightN > 0 ? rSumBright / brightN : 0.88, brightN > 0 ? gSumBright / brightN : 0.85, brightN > 0 ? bSumBright / brightN : 0.80);

        out.summary = String.format(Locale.US,
                "%s · %s · Contrast %+.0f · Grain %.2f · Halation %.2f",
                out.filmDisplay, out.monochrome ? "B&W" : "Color",
                out.viewContrast, out.grainAmount, out.halationAmount);
        return out;
    }

    private static void chooseSpectralStock(MatchedLook out, float meanChroma, float midSlope,
                                            float blackLift, float p50,
                                            float sA, float sB, float hA, float hB,
                                            float haloRatio) {
        if (out.monochrome) {
            out.printId = "ilford_multigrade_iv_rc";
            if (midSlope > 0.42f && out.grainAmount > 0.65f) {
                out.filmId = "kodak_double_x_5222";
                out.filmDisplay = "KODAK DOUBLE-X 5222";
                out.printLatitude = 0;
            } else if (midSlope > 0.38f) {
                out.filmId = "kodak_tri_x_400";
                out.filmDisplay = "KODAK TRI-X 400";
                out.printLatitude = 1;
            } else if (out.grainAmount < 0.30f) {
                out.filmId = "fujifilm_neopan_acros_100_ii";
                out.filmDisplay = "FUJIFILM ACROS 100 II";
                out.printLatitude = 1;
            } else {
                out.filmId = "ilford_hp5_plus_400";
                out.filmDisplay = "ILFORD HP5 PLUS 400";
                out.printLatitude = 2;
            }
            return;
        }

        // Cool cyan/teal shadows + warm highlights or night halation -> tungsten cine stock.
        final boolean coolShadowWarmHi = (sB < -0.012f || sA < -0.012f) && (hB > 0.010f || haloRatio > 0.05f);
        final boolean emeraldMid = (sA < -0.015f);
        if (coolShadowWarmHi && (p50 < 0.44f || haloRatio > 0.06f)) {
            out.filmId = haloRatio > 0.08f ? "cinestill_800t" : "kodak_vision3_500t";
            out.filmDisplay = haloRatio > 0.08f ? "CINESTILL 800T" : "KODAK VISION3 500T";
            out.printId = "kodak_2383";
            out.printLatitude = 2;
        } else if (emeraldMid && meanChroma >= 0.045f) {
            out.filmId = "fujifilm_xtra_400";
            out.filmDisplay = "FUJIFILM SUPERIA X-TRA 400";
            out.printId = "fujifilm_crystal_archive_typeii";
            out.printLatitude = 1;
        } else if (meanChroma > 0.095f && midSlope > 0.36f) {
            if (hB > 0.015f) {
                out.filmId = "kodak_ektar_100";
                out.filmDisplay = "KODAK EKTAR 100";
                out.printId = "kodak_ultra_endura";
            } else {
                out.filmId = "fujifilm_velvia_100";
                out.filmDisplay = "FUJIFILM VELVIA 100";
                out.printId = "fujifilm_crystal_archive_typeii";
            }
            out.printLatitude = 1;
        } else if (blackLift > 0.035f && meanChroma < 0.065f) {
            if (sA < -0.005f) {
                out.filmId = "fujifilm_pro_400h";
                out.filmDisplay = "FUJIFILM PRO 400H";
                out.printId = "fujifilm_crystal_archive_typeii";
            } else {
                out.filmId = "kodak_portra_400";
                out.filmDisplay = "KODAK PORTRA 400";
                out.printId = "kodak_portra_endura";
            }
            out.printLatitude = 2;
        } else if (hB > 0.025f && sB > 0.005f) {
            out.filmId = midSlope > 0.37f ? "kodak_kodachrome_64" : "kodak_gold_200";
            out.filmDisplay = midSlope > 0.37f ? "KODAK KODACHROME 64" : "KODAK GOLD 200";
            out.printId = "kodak_portra_endura";
            out.printLatitude = 1;
        } else {
            out.filmId = "kodak_portra_400";
            out.filmDisplay = "KODAK PORTRA 400";
            out.printId = "kodak_portra_endura";
            out.printLatitude = 1;
        }
    }

    private static void assignWheel(MatchedLook out, int zone, double a, double b, float scale) {
        final double mag = Math.hypot(a, b);
        if (mag < 0.006) return;
        // Convert OKLab (a, b) direction to hue angle in radians [0, 2*pi).
        double hue = Math.atan2(b, a);
        if (hue < 0.0) hue += 2.0 * Math.PI;
        out.cbHue[zone] = (float) hue;
        out.cbSat[zone] = clamp((float) (mag * 5.2 * scale), 0f, 0.38f);
    }

    private static int nearestBand(float hueDeg) {
        int best = 0;
        float bestDist = 360f;
        for (int i = 0; i < 8; ++i) {
            float d = Math.abs(hueDeg - HSL_CENTRES[i]);
            if (d > 180f) d = 360f - d;
            if (d < bestDist) { bestDist = d; best = i; }
        }
        return best;
    }

    private static float srgbToLin(float c) {
        return c <= 0.04045f ? (c / 12.92f) : (float) Math.pow((c + 0.055) / 1.055, 2.4);
    }

    private static float pct(float[] sorted, float q) {
        final int idx = Math.min(sorted.length - 1, Math.max(0, Math.round(q * (sorted.length - 1))));
        return sorted[idx];
    }

    private static int packRgb(double r, double g, double b) {
        final int ir = Math.min(255, Math.max(0, (int) Math.round(r * 255.0)));
        final int ig = Math.min(255, Math.max(0, (int) Math.round(g * 255.0)));
        final int ib = Math.min(255, Math.max(0, (int) Math.round(b * 255.0)));
        return 0xFF000000 | (ir << 16) | (ig << 8) | ib;
    }

    private static float clamp(float v, float lo, float hi) {
        if (Float.isNaN(v) || Float.isInfinite(v)) return lo;
        return Math.max(lo, Math.min(hi, v));
    }
}
