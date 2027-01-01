# SpektraLab Custom (Vulkan-Only Fork)

Personal custom fork of [SAINTTaiYi/SpektraLab-Android](https://github.com/SAINTTaiYi/SpektraLab-Android)
tailored for a **Rawr -> SpektraLab** RAW editing workflow (single-frame Bayer DNG, 48/50/200 MP, stacked/linear DNG, and 16-bit DCG16 DNG).

Licensed under **GPL-3.0-or-later** (see [LICENSE](LICENSE), [LICENSE-SPEKTRAFILM.txt](LICENSE-SPEKTRAFILM.txt), and [AI-NOTICE.md](AI-NOTICE.md)).

## Key Changes vs. Upstream

1. **Vulkan-Only Engine (Engine 2 `fotufilm` Stripped) & Side-by-Side Install**
   - Removed CPU Halide `fotufilm` engine sources, JNI, 3 native libraries, 48 MB asset pack, and background unpacker (`print_frame` border helper extracted into `app/src/main/cpp/print_frame/` so Engine 1 print frames keep working).
   - Configured side-by-side Android package ID `app.spektralab.custom` (`SpektraLab Custom`) and `app.spektralab.custom.fileprovider` authority so it installs alongside official SpektraLab without conflicts.

2. **Smartphone DNG Opcodes & Linear RAW Headroom**
   - `app/src/main/cpp/dng_opcodes.{hpp,cpp}`: full TIFF IFD0 + SubIFD parser & evaluator for DNG `OpcodeList2` / `OpcodeList3`:
     - **Opcode 9 (`GainMap`)**: 1-plane, 3-plane RGB, and 4-plane Bayer RGGB lens shading & corner color-cast removal.
     - **Opcodes 4/5 (`FixBadPixelsConstant` / `FixBadPixelsList`)**: explicit bad-pixel/rect repair + impulse hot-pixel filter.
     - **Opcode 1 (`WarpRectilinear`)**: extended `LensProfile.java` + native lateral chromatic aberration (3-plane R/G/B radial scale) and SubIFD traversal.
     - **DNG `NoiseProfile` (51041) & `BaselineExposure` (50730)** parsing + linear >1.0 DCG16 highlight headroom preservation.

3. **Dual-Tier Anti-Plastic Denoise & Linear Lens/Geometry Controls**
   - All manual sliders default to `0` / off until used:
   - **Tier 1 (`app/src/main/cpp/vst_denoise.{hpp,cpp}`)**: Generalized Anscombe Transform (VST) + 5-scale luma-guided à-trous wavelet **Chroma Denoise** (luma 100% preserved when Luma = 0) + 3-scale edge-preserving **Luma Denoise** + **Detail Retention** micro-texture mix-back.
   - **Tier 2 (`app/src/main/cpp/ai_denoise.{hpp,cpp}` + `AiDenoiseManager.java`)**: On-demand **Darktable RawNIND ONNX** tiled inference (512x512 Hann-feathered overlap tiles via ONNX Runtime Android with NNAPI FP16 / CPU fallback). Weights are downloaded on demand (~31 MB) or imported from a local `.onnx` file. Cached per photo with instant **AI Chroma Blend**, **AI Luma Blend**, and **Detail Retention** sliders so output never turns plastic.
   - **Lens & Geometry**: Manual **CA Red / CA Blue**, **Lens Vignette**, and auto-zoomed **Keystone V / Keystone H** perspective controls in the Detail panel.

4. **Effortless Film Simulation & "Steal Famous Film Photographers' Looks"**
   - **1-Tap Auto-Develop (`AutoDevelop.java`)**: Reads linear RAW histogram & scene dynamic range (including 13–14 stop DCG16 scenes) and auto-sets Exposure EV, gentle WB nudge, and RFC-024 Contrast Masking (paper latitude + highlight/shadow room) for the active film stock.
   - **Famous Film Photographers Library (`tools/recipes/photographers.json`)**: 12 curated spectral recipes mapped to Engine 1 Vulkan stocks & papers (Saul Leiter, Fan Ho, Todd Hido, Daido Moriyama, William Eggleston, Wong Kar-wai / Christopher Doyle, Greg Girard, Masashi Wakui, Vivian Maier, Alec Soth, Nan Goldin, Ernst Haas).
   - **Reference-Photo Look Matcher (`LookMatcher.java`)**: Pick any reference photograph from your gallery to extract its luminance tone curve, OKLab shadow/midtone/highlight split-tone grading, 8-band HSL delta, grain/halation feel, and nearest Engine 1 film+paper stock — generating a fully editable & saveable `Recipe`.

## Building the APK via GitHub Actions CI

1. Create a public GitHub fork (required by GPL-3.0-or-later if you redistribute builds) and push `~/SpektraLab-custom`:
   ```bash
   cd ~/SpektraLab-custom
   git add -A
   git commit -m "feat: Vulkan-only custom fork with DNG opcodes, dual-tier denoise, Auto-Develop, and Look Matcher"
   git remote set-url origin https://github.com/<your-user>/SpektraLab-Android-Custom.git
   git push -u origin master
   ```
2. GitHub Actions (`.github/workflows/build-apk.yml`) automatically:
   - Runs C++ unit tests (`tests/test_custom_pipeline.cpp`), Java contract tests (`tools/contract-tests/run.sh`), and `tests/validate_fork.py`.
   - Checks out upstream `JamesQiu2005/SpektraLab` (`445e314`), applies `patches/engine-android.patch`, fetches ONNX Runtime Android arm64-v8a, cross-compiles deps, builds `libspektrafilm_engine.so` + DEX, and uploads **`SpektraLab-custom-arm64-apk`**.
3. Optional release signing: add `SPK_KEYSTORE_BASE64`, `SPK_KS_PASS`, `SPK_KEY_PASS`, and `SPK_KEY_ALIAS` to your repository Secrets; otherwise CI signs with a generated debug keystore.
