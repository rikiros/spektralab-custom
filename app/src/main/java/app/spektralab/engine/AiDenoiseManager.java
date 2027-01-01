/*
 * SpektraLab Android Custom (Vulkan-only fork)
 * Based on https://github.com/SAINTTaiYi/SpektraLab-Android
 * Copyright (C) 2026 SAINTTaiYi and contributors.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
package app.spektralab.engine;

import android.content.Context;
import android.net.Uri;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.net.HttpURLConnection;
import java.net.URL;
import java.security.MessageDigest;

/**
 * On-demand weight manager for Tier 2 Pro AI RAW Denoise (Darktable RawNIND / NIND ONNX).
 *
 * <p>Keeps the base APK compact by downloading the open-source ONNX weights into
 * {@code filesDir/models/} on first use, or allowing the user to import any local
 * {@code .onnx} denoising model (e.g., updated RawNIND / NAFNet weights) without
 * rebuilding the APK.
 */
public final class AiDenoiseManager {

    public static final String MODEL_FILENAME = "rawnind_denoise.onnx";

    /**
     * Default open-source Darktable-AI RawNIND model URL (can be overridden by
     * importing a local .onnx file via SAF).
     */
    public static final String DEFAULT_MODEL_URL =
            "https://huggingface.co/darktable/darktable-ai-models/resolve/main/denoise-nind.onnx";

    public interface DownloadProgress {
        void onProgress(long downloadedBytes, long totalBytes);
        void onComplete(File modelFile);
        void onError(String message);
    }

    private AiDenoiseManager() { }

    public static File modelDir(Context context) {
        final File dir = new File(context.getFilesDir(), "models");
        if (!dir.isDirectory()) {
            //noinspection ResultOfMethodCallIgnored
            dir.mkdirs();
        }
        return dir;
    }

    public static File modelFile(Context context) {
        return new File(modelDir(context), MODEL_FILENAME);
    }

    public static boolean isModelInstalled(Context context) {
        final File f = modelFile(context);
        return f.isFile() && f.length() > (1L << 20);  // >1 MiB sanity check
    }

    public static void deleteModel(Context context) {
        final File f = modelFile(context);
        if (f.exists()) {
            //noinspection ResultOfMethodCallIgnored
            f.delete();
        }
    }

    /** Copy a user-selected local .onnx model into app storage for offline AI denoise. */
    public static File importLocalModel(Context context, Uri uri) throws IOException {
        if (uri == null) throw new IOException("No model URI provided");
        final File dst = modelFile(context);
        final File tmp = new File(modelDir(context), MODEL_FILENAME + ".tmp");
        try (InputStream in = context.getContentResolver().openInputStream(uri);
             FileOutputStream out = new FileOutputStream(tmp)) {
            if (in == null) throw new IOException("Cannot open selected model file");
            final byte[] buf = new byte[1 << 16];
            long total = 0;
            int n;
            while ((n = in.read(buf)) > 0) {
                out.write(buf, 0, n);
                total += n;
            }
            if (total < (1L << 18)) {
                throw new IOException("Selected file is too small to be a valid ONNX denoise model");
            }
        } catch (IOException e) {
            //noinspection ResultOfMethodCallIgnored
            tmp.delete();
            throw e;
        }
        if (dst.exists()) {
            //noinspection ResultOfMethodCallIgnored
            dst.delete();
        }
        if (!tmp.renameTo(dst)) {
            //noinspection ResultOfMethodCallIgnored
            tmp.delete();
            throw new IOException("Failed to install imported ONNX model");
        }
        return dst;
    }

    /** Download the open-source RawNIND ONNX weights asynchronously on a background thread. */
    public static void downloadDefaultModel(final Context context, final DownloadProgress cb) {
        downloadFromUrl(context, DEFAULT_MODEL_URL, cb);
    }

    public static void downloadFromUrl(final Context context, final String urlString,
                                       final DownloadProgress cb) {
        new Thread(() -> {
            final File dst = modelFile(context);
            final File tmp = new File(modelDir(context), MODEL_FILENAME + ".download");
            HttpURLConnection conn = null;
            try {
                final URL url = new URL(urlString);
                conn = (HttpURLConnection) url.openConnection();
                conn.setInstanceFollowRedirects(true);
                conn.setConnectTimeout(20_000);
                conn.setReadTimeout(60_000);
                conn.setRequestProperty("User-Agent", "SpektraLab-Custom/1.7.8gn");
                final int code = conn.getResponseCode();
                if (code < 200 || code >= 300) {
                    throw new IOException("HTTP " + code + " downloading AI model");
                }
                final long total = conn.getContentLengthLong();
                long done = 0;
                try (InputStream in = conn.getInputStream();
                     FileOutputStream out = new FileOutputStream(tmp)) {
                    final byte[] buf = new byte[1 << 16];
                    int n;
                    while ((n = in.read(buf)) > 0) {
                        out.write(buf, 0, n);
                        done += n;
                        if (cb != null) cb.onProgress(done, total);
                    }
                }
                if (done < (1L << 20)) {
                    throw new IOException("Downloaded model unexpectedly small (" + done + " bytes)");
                }
                if (dst.exists()) {
                    //noinspection ResultOfMethodCallIgnored
                    dst.delete();
                }
                if (!tmp.renameTo(dst)) {
                    throw new IOException("Failed to finalize model file");
                }
                if (cb != null) cb.onComplete(dst);
            } catch (Throwable t) {
                //noinspection ResultOfMethodCallIgnored
                tmp.delete();
                if (cb != null) cb.onError(t.getMessage() != null ? t.getMessage() : String.valueOf(t));
            } finally {
                if (conn != null) conn.disconnect();
            }
        }, "ai-model-dl").start();
    }

    /** Compute SHA-256 hex digest of an installed model for diagnostics. */
    public static String sha256Hex(File file) {
        if (file == null || !file.isFile()) return "";
        try (InputStream in = new java.io.FileInputStream(file)) {
            final MessageDigest md = MessageDigest.getInstance("SHA-256");
            final byte[] buf = new byte[1 << 16];
            int n;
            while ((n = in.read(buf)) > 0) md.update(buf, 0, n);
            final byte[] dig = md.digest();
            final StringBuilder sb = new StringBuilder(dig.length * 2);
            for (byte b : dig) sb.append(String.format("%02x", b & 0xFF));
            return sb.toString();
        } catch (Throwable t) {
            return "";
        }
    }
}
