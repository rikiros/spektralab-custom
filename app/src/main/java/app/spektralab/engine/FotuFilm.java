/*
 * SpektraLab Android Custom (Vulkan-only fork)
 * Based on https://github.com/SAINTTaiYi/SpektraLab-Android
 * Copyright (C) 2026 SAINTTaiYi and contributors.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
package app.spektralab.engine;

import android.content.Context;

import java.io.File;
import java.io.IOException;
import java.util.Collections;
import java.util.List;
import java.util.Set;

/**
 * Vulkan-only fork stub: Engine 2 (fotufilm / CPU Halide) has been stripped
 * completely to reduce APK size (~48 MB of assets and 3 native libraries
 * removed) and keep builds self-contained around Engine 1 (SpektraLab Vulkan).
 */
public final class FotuFilm {

    private FotuFilm() { }

    public static final String PREFIX = "fotu:";
    public static final String SCREEN = "screen";
    public static final String NEGATIVE = "negative";
    public static final String CINEON_LOG = "cineon-log";

    public static final String[] MEDIUMS = { SCREEN };
    public static final String[] MEDIUM_LABELS = { "Vulkan GPU" };
    public static final Set<String> DIRECT_READ = Collections.emptySet();
    public static final int RESULT_STORAGE_FULL = 6;

    public static final class Stock {
        public final String id, name, subtitle, brand;
        public final boolean monochrome, reversal, reflection;

        Stock(String id, String name, String subtitle, boolean monochrome,
              boolean reversal, boolean reflection) {
            this.id = id;
            this.name = name;
            this.subtitle = subtitle;
            this.monochrome = monochrome;
            this.reversal = reversal;
            this.reflection = reflection;
            this.brand = "";
        }

        public String kindMark() { return ""; }
    }

    public interface CopyProgress {
        void onBegin(int files);
        void onFile(int done, int total);
    }

    public static boolean hasSheet(String medium) { return false; }

    /** Empty catalog: zero fotufilm stocks exist in this Vulkan-only build. */
    public static List<Stock> readCatalog(Context context) {
        return Collections.emptyList();
    }

    public static List<String> mediaFor(Stock stock) {
        return Collections.emptyList();
    }

    public static String mediumLabel(String medium) { return ""; }
    public static int indexOfMedium(String medium) { return -1; }
    public static String mediumBin(String medium) { return ""; }
    public static String defaultMedium(String stockId) { return SCREEN; }

    /** Always false in the Vulkan-only fork. */
    public static boolean isFotu(String stock) { return false; }

    public static String idOf(String stock) {
        return stock != null && stock.startsWith(PREFIX)
                ? stock.substring(PREFIX.length()) : stock;
    }

    public static File unpack(Context context, File root, String version) throws IOException {
        return root;
    }

    public static File unpack(Context context, File root, String version,
                              CopyProgress progress) throws IOException {
        return root;
    }

    public static int prewarmGrain(String recordsPath, String tableCacheDir, int threads) {
        return 1;
    }

    public static int process(String resources, String configPrefix, String photo,
                              String out, String stock, String paper,
                              int maxEdge, boolean screenMedium,
                              float ev, float highlights, float shadows,
                              float saturation, float vibrance, float quality,
                              float warmth, float tint, float flare,
                              float gradeLift, float gradeGain,
                              float expiredYears, float bleach,
                              String tableCache, String meterPrefix, float pushStops,
                              String slots) {
        return 1;
    }

    public static int[] decodeImage(String path, int maxEdge) { return null; }

    public static float[] pushStops(String resources, String stock) { return new float[0]; }

    public static String buildInfo(Context context) {
        return "Vulkan-only custom build (fotufilm removed)";
    }

    public static int[] progress() { return null; }
    public static String lastLog() { return null; }
    public static void cancel() { }
}
