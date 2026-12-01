# Phase 2 Execution Plan — Media Pipeline, Deep-Zoom Numerical Robustness & CI Hardening

> [!NOTE]
> **Standalone Reference Document** — This plan is self-contained for use in any future session or branch.
> - **Repository**: `anthonylorelli/mandel` (WinUI 3 / C++/WinRT / DirectCompute D3D11 / OpenMP / Media Foundation)
> - **Baseline**: Audited on `fix/audit-phase1` (`c7c7f0a`). Assumes **Phase 1** (PR #61) is merged into `dev`.
> - **Workflow Rules (`AGENTS.md`)**: Never commit/push directly to `main`. Branch off `dev`, build and run `MandelbrotViewer.Tests.exe` with 0 failures on CI before merging via PR.

---

## Goal Description

Phase 2 eliminates the remaining high-severity reliability, numerical, memory, and CI blind spots identified in the repository audit:
1. **Media, Codec, Bitstream & 8K Memory Safety (`B7`, `B8`, `M11`, `M12`, `CTRL_CLOSE_EVENT`)**: Fixes async Media Foundation MFT deadlocks and protocol violations (`GetEvent(0)` infinite hang, `MF_E_TRANSFORM_STREAM_CHANGE` attribute loss, `MFT_OUTPUT_DATA_BUFFER_INCOMPLETE` drops, `rejectCandidate` state corruption, H.264→HEVC premature fallback), fixes `PatchHevcSps` scaling-list abort & VUI stripping, fixes `Mp4Muxer` `hvcC`/`avcC`/`ctts`+`elst` conformance, enforces even 4:2:0 dimensions for encoding, cuts 8K resampler transient RAM by **~65×** (`1,330 MiB → 20.4 MiB`), propagates encoder failures immediately to cancel rendering, and adds graceful `CTRL_CLOSE_EVENT` cleanup.
2. **Deep-Zoom Numerical Robustness, GPU Pipeline & Newton Precision (`B10`, `B11`, `M1`–`M4`)**: Eliminates asymmetric Newton basin precision loss (`ULP = 0.125f` on Root 2), hardens GPU FP32→DeepExp transitions and NaN/Inf/FTZ edge cases, fixes GPU buffer cache-key invalidation (`M1`), aligns GPU/CPU interactive palette AA & lighting (`M2`), persists Brent cycle detection across multi-pass stages within D3D11's 128 MiB buffer cap (`M3`), adds `IDXGIFactory6` high-performance GPU selection and device-lost recovery, removes duplicate GPU fallback calls (`M4`), fixes CPU Newton/perturbation/Julia underflows past `1e35`–`1e162`, and enables pure-scalar interior strip certification on x64 as well as ARM64.
3. **Build, CI, Packaging & Test Suite Hardening**: Compiles `MandelbrotViewer.Tests` on ARM64 in CI, ships `MandelbrotViewer.com` in CI/MSIX + adds `uap5:AppExecutionAlias`, aligns `.vcxproj` optimization/PCH/LTCG flags across all 4 projects, fixes `release.yml` NuGet cache & changelog overwrite bugs, hardens `TestHarness.h` and `MoviePlayback.h`, and closes major unit-test blind spots.

```mermaid
flowchart TD
    subgraph "2A: Media, Bitstream, 8K RAM & CLI"
        M1["MovieWriter Async MFT + Cancel + Fallback Order"]
        M2["VideoBitstream H.264/HEVC Scaling Lists + VUI"]
        M3["Mp4Muxer avcC/hvcC + RLE ctts v0 + elst"]
        M4["MovieZoomResampler 64-Row Strips (1.33 GiB -> 20 MiB)"]
        M5["MovieExport Abort + Long Paths + CLI Ctrl-Close"]
    end

    subgraph "2B: Deep-Zoom Math, GPU & Newton Precision"
        G1["Newton Low-2-Bit Mantissa Encoding (20 prod + 11 test sites)"]
        G2["GPU DeepExp Threshold, rExp>10, Renorm2 NaN/Inf, isfinite"]
        G3["GPU M1 Cache Keys, M2 AA/Lighting Parity, M3 activeCycleBuf"]
        G4["IDXGIFactory6 High-Perf Adapter + Device-Lost Recovery"]
        G5["CPU Newton FloatExp + ShouldRebaseScaled + Portable Strip Certifiers"]
    end

    subgraph "2C: Build, CI, Packaging & Test Hardening"
        C1["ARM64 Test Compilation + MandelbrotViewer.com + AppExecutionAlias"]
        C2["Align .vcxproj Flags (NOMINMAX/MaxSpeed/PCH) + release.yml Fixes"]
        C3["TestHarness.h + MoviePlayback.h + WARP BackgroundRenderer + Coverage"]
    end

    M1 --> C3
    M2 --> M3
    M3 --> C3
    G1 --> G3
    G2 --> G3
    G5 --> C1
    C1 --> C2
    C2 --> C3
```

---

## User Review Required

> [!IMPORTANT]
> **Recommended PR Strategy (3 Sequential PRs off `dev`)**:
> Execute Phase 2 as **3 focused PRs (`2A → 2B → 2C`)**:
> - **PR 2A (`fix/phase2a-media-pipeline`)**: Media Foundation, bitstream/MP4, 8K strip resampler, MovieExport/CLI fixes + media unit tests.
> - **PR 2B (`fix/phase2b-deep-zoom-gpu`)**: Newton basin precision, GPU DeepExp/BLA/M1–M4/adapter/recovery, CPU deep-zoom/strip certifiers + math/GPU unit tests.
> - **PR 2C (`chore/phase2c-ci-tests-packaging`)**: CI/release workflows, `.vcxproj`/`Package.appxmanifest` alignment, `TestHarness.h`/`MoviePlayback.h`, and coverage gap tests.

> [!WARNING]
> **Key Design Decisions to Review Before Execution**:
> 1. **Newton Basin Encoding (`B11`) — Low-2-Bit Mantissa Packing (Recommended) vs. Log-Compressed Stride**:
>    - **Option A (Recommended)**: Pack basin `0..2` into the lowest 2 mantissa bits of `iter + 1.0f`:
>      ```cpp
>      inline float EncodeNewtonIteration(int root, float iter) noexcept {
>          const uint32_t bits = std::bit_cast<uint32_t>(std::max(0.0f, iter) + 1.0f);
>          return std::bit_cast<float>((bits & ~3u) | (static_cast<uint32_t>(root) & 3u));
>      }
>      inline void DecodeNewtonIteration(float encoded, int& outRoot, float& outIter) noexcept {
>          const uint32_t bits = std::bit_cast<uint32_t>(encoded);
>          outRoot = static_cast<int>(bits & 3u);
>          outIter = std::max(0.0f, std::bit_cast<float>(bits & ~3u) - 1.0f);
>      }
>      ```
>      Gives identical **21-bit (`~5e-7`) fractional precision across all 3 roots**, zero overflow for any `maxIterations`, guaranteed `exp >= 127` (immune to D3D11 FTZ), preserves `< 0.0f` interior sentinel, and matches HLSL `asuint`/`asfloat` bit-for-bit. Requires decoding/re-encoding during Newton coarse-grid interpolation in `RenderPass.h:253-313`.
>    - **Option B (Alternative)**: `root * 64.0f + std::log2(1.0f + std::max(0.0f, iter))` (`ULP ≈ 1.5e-5` at Root 2; keeps naive linear interpolation in `RenderPass.h` at the cost of `log2`/`exp2`).
> 2. **Odd Dimensions for Movie Encoding (`B8`)**: `GpuTests.cpp` (`:352, 421, 450, 1541`) intentionally tests odd dimensions (`97×65`, `81×57`, `4096×4097`) on `RenderMovieFrame` (raw frame renderer, not `MovieWriter`). Keep `MoviePlan::Validate()` supporting raw rendering or introduce `ValidateForEncoding()` enforced by `MovieWriter`, `MovieExporter`, and `--export-movie` CLI so 4:2:0 H.264/HEVC never receives odd dimensions without losing odd-width GPU band test coverage.
> 3. **H.264 → HEVC Fallback Ordering (`M12`)**: Reordering `MovieWriter` from `req HW → alt HW → req SW → alt SW` to `req HW → req SW → alt HW → alt SW` means requesting H.264 at ≤4K now prefers H.264 SW over silently switching to HEVC HW (while 8K still falls through to HEVC HW/SW because H.264 rejects 8K).
> 4. **MSIX `AppExecutionAlias`**: MSIX `<uap5:AppExecutionAlias>` supports `.exe` aliases only (not `.com`). Packaging `MandelbrotViewer.com` alongside `MandelbrotViewer.exe` + registering `MandelbrotViewer.exe` as an alias gives clean CLI access; confirm if you also want a shorter alias like `mandel.exe`.

---

## Open Questions

> [!IMPORTANT]
> Please confirm before executing Phase 2:
> 1. **Newton Encoding**: Proceed with **Option A (Low-2-bit mantissa packing with `+1.0f` bias)**? *(Recommended)*
> 2. **MSIX Alias Name**: Register `MandelbrotViewer.exe` only, or also add a short alias (e.g., `mandel.exe`)?
> 3. **HEVC Test Strictness on CI**: On headless Windows CI runners where an HEVC MFT may not be installed, should HEVC tests assert `ActiveCodec() == MovieCodec::Hevc` when an HEVC MFT is present and explicitly log/skip (rather than silently asserting H.264) when absent? *(Recommended)*
> 4. **CI Debug Build Leg**: Add a lightweight `Debug | x64` compile-only check in `ci.yml` (to verify `_DEBUG` assertions/code paths don't bit-rot), or keep CI to `Release` x64 + ARM64?

---

## Proposed Changes

### Workstream 2A — Media Pipeline, Bitstream/MP4 Conformance, 8K Strip Resampler & CLI

---

#### [MODIFY] `MovieWriter.h`, `MovieWriter.cpp`
- **Add cancellation & watchdog support (`B7`)**:
  - Update constructor: `MovieWriter(const std::wstring& path, int width, int height, int fps, MovieCodec codec = MovieCodec::H264, const std::atomic<bool>* cancelToken = nullptr);`.
  - Replace infinite blocking `eventGen->GetEvent(0, &ev)` (`MovieWriter.cpp:525, 658`) with a cancelable `GetNextAsyncEvent(IMFMediaEvent** outEvent, std::chrono::milliseconds timeout)` helper using `BeginGetEvent`/`EndGetEvent` + `IMFAsyncCallback` signaling a Win32 manual-reset event, polling `*cancelToken` every 50 ms with a 30-second progress watchdog timeout.
- **Fix async MFT contract & `MF_E_TRANSFORM_STREAM_CHANGE` (`B7`, `MovieWriter.cpp:446-506`)**:
  - Check `odb.dwStatus & MFT_OUTPUT_DATA_BUFFER_INCOMPLETE` in a loop when pulling outputs; handle `MFT_OUTPUT_DATA_BUFFER_NO_SAMPLE` cleanly.
  - On `MF_E_TRANSFORM_STREAM_CHANGE` (`:473-494`): require an exact `wantSubtype` match (remove the silent `if (!chosenOut) chosenOut = avail;` fallback at `:487`), preserve previously configured color/frame-size/profile attributes onto the new output media type, re-query `UpdateOutputStreamInfo()`, and in async mode return without calling `ProcessOutput` a second time on the same `METransformHaveOutput` event.
  - Handle `MF_E_BUFFERTOOSMALL` / `ERROR_INSUFFICIENT_BUFFER` by re-querying `GetOutputStreamInfo`, resizing `outBufSize`, and retrying once.
  - In `Finish()` (`:651`): pass `0` (not `inId`) to `mft->ProcessMessage(MFT_MESSAGE_NOTIFY_END_OF_STREAM, 0)`.
  - In `Write()` (`:623-629`): increment `submittedFrames` *after* `ProcessInput()` succeeds.
- **Extract `ConfigureAsyncMft` & fix `rejectCandidate` (`MovieWriter.cpp:251-340`)**:
  - Check HRESULT of `MF_TRANSFORM_ASYNC_UNLOCK` (`:256`); re-apply `ICodecAPI` settings (`CODECAPI_AVEncMPVDefaultBPictureCount = 0`, `CODECAPI_AVLowLatencyMode`) after `ConfigureMftTypes` as well so HW encoders don't reset them.
  - In `rejectCandidate` (`:288-299`): send `MFT_MESSAGE_NOTIFY_END_STREAMING` if streaming started, detach D3D manager (`ProcessMessage(MFT_MESSAGE_SET_D3D_MANAGER, 0)`), restore `outBufSize = 4 * 1024 * 1024` (not `0`!), and reset `codedW`, `codedH`, `isAsync`, `inId`, `outId`, `providesSamples`.
- **Fix COM apartment lifecycle & HW/SW fallback order (`M12`, `MovieWriter.cpp:117-118, 550, 567-576, 604-605`)**:
  - Check `comInit.Ok()` *before* invoking `MFStartup` (move `MediaFoundationSession` init into constructor body after validating `comInit`).
  - Remove per-frame `ScopedComInit writeCom` (`:604-605`); initialize COM MTA once on `encoderThread` entry in `MovieExport.cpp` (and keep a defensive thread-local or one-time check in `MovieWriter`).
  - Reorder encoder selection (`:567-576`) to:
    1. `TryInitEncoder(requested, true)` (requested HW)
    2. `TryInitEncoder(requested, false)` (requested SW)
    3. `TryInitEncoder(alternate, true)` (alternate HW)
    4. `TryInitEncoder(alternate, false)` (alternate SW)

---

#### [MODIFY] `VideoBitstream.cpp` & `Mp4Muxer.cpp`
- **`VideoBitstream.cpp` (`B8`)**:
  - In [`PatchHevcSps`](../../MandelbrotViewer/VideoBitstream.cpp#L286-L470): replace `if (scalingData) return fallback();` (`:379`) with `CopyHevcScalingListData(BitReader& r, BitWriter& w)` per H.265 §7.3.4:
    ```cpp
    bool CopyHevcScalingListData(BitReader& r, BitWriter& w)
    {
        for (int sizeId = 0; sizeId < 4; ++sizeId)
        {
            const int step = (sizeId == 3) ? 3 : 1;
            for (int matrixId = 0; matrixId < 6; matrixId += step)
            {
                const uint32_t predMode = r.ReadBit();
                w.WriteBit(predMode);
                if (!predMode)
                {
                    w.WriteUE(r.ReadUE()); // scaling_list_pred_matrix_id_delta
                }
                else
                {
                    const int coefNum = std::min(64, 1 << (4 + (sizeId << 1)));
                    if (sizeId > 1) w.WriteSE(r.ReadSE()); // dc_coef_minus8
                    for (int i = 0; i < coefNum; ++i) w.WriteSE(r.ReadSE());
                }
                if (r.overflow) return false;
            }
        }
        return true;
    }
    ```
  - In both [`PatchH264Sps`](../../MandelbrotViewer/VideoBitstream.cpp#L148-L284) and `PatchHevcSps`:
    - Verify `(codedW - targetW) % cropUnitX == 0 && (codedH - targetH) % cropUnitY == 0` (reject/fallback safely instead of silently truncating 1 px).
    - Parse input VUI if present: replace ONLY `aspect_ratio` (1:1) and `video_signal_type` (full-range BT.709/sRGB), while copying original `timing_info`, `hrd_parameters`, `pic_struct_present_flag`, and `bitstream_restriction` verbatim.
    - In `PatchHevcSps`, copy `sps_extension_present_flag` and trailing extension RBSP bits instead of overwriting `0` (`:466`).
    - In `PatchH264Sps`, add missing high profile `135` (`:168-170`) and track `separate_colour_plane_flag` (`:175`).
- **`Mp4Muxer.cpp` (`M12`)**:
  - `ftyp` (`:245-248`): include `iso2`, `mp41`, and `iso6` alongside `isom`, `mp42`, `avc1`/`hvc1`.
  - `avcC` (`:304-326`): read profile/level from unescaped SPS RBSP; emit the 4-byte High-Profile extension ONLY for `profile_idc` in `{100, 110, 122, 144}` (per ISO/IEC 14496-15 §5.3.3.1.2); validate `nal.size() <= 65535`.
  - `hvcC` (`:330-356`): parse actual `sps_max_sub_layers_minus1`, `sps_temporal_id_nesting_flag`, `chroma_format_idc`, `bit_depth_luma_minus8`, `bit_depth_chroma_minus8` from unescaped SPS RBSP instead of hardcoding `0x0F` / `0xFD` / `0xF8` (`:337-341`); validate `nal.size() <= 65535`.
  - `ctts` + `edts`/`elst` (`:286-288, 365-378`): compute `minCts = min(e.ctsOffset)`, shift offsets to non-negative `uOffset = static_cast<uint32_t>(e.ctsOffset - minCts)`, run-length-encode `ctts` **version 0**, and emit an `edts`/`elst` box with `media_time = (m_entries[0].ctsOffset - minCts) * sampleDuration` whenever `hasCts`.

---

#### [MODIFY] `MoviePlan.h`, `MoviePlan.cpp`, `MovieCliParser.cpp`, `MovieZoomResampler.cpp`, `MovieExport.cpp`, `ImageExport.cpp`, `MovieCli.cpp`, `MandelbrotViewer.Cli/Main.cpp`
1. **Even 4:2:0 validation (`B8`)**: Add `MoviePlan::ValidateForEncoding()` enforcing `width >= 2 && height >= 2 && (width & 1) == 0 && (height & 1) == 0`; call from `MovieWriter`, `MovieExporter`, and `--export-movie` CLI parsing (`MovieCliParser.cpp:842`), while keeping `MoviePlan::Validate()` compatible with odd-dimension raw frame-render tests in `GpuTests.cpp`.
2. **CLI parser bug fixes (`M11`, `MovieCliParser.cpp`)**:
   - Fix `fractalImpliedJulia` sticky state (`:362`): set `fractalImpliedJulia = impJulia.value_or(false);` on every `--fractal` flag so `--fractal julia --fractal mandelbrot` or `--config julia.json --fractal newton` cleanly resets `juliaSet`.
   - Reject conflicting motion/target flags with `--once` (`--end-zoom`, `--auto-target`, `--zoom-speed`, `--direction`, `--target-x/y`) and `--auto-zoom` with `--frames 1`; require `*endZoom > start.zoom` for `--auto-target` (`:1171`); add and call `consoleOpts.Validate()` at `:1218`.
   - Reject combining `--cols` with `--width` (or `--rows` with `--height`) in `--ascii` mode, and apply deterministic last-flag-wins (or reject conflict) between `--resolution` and `--width`/`--height`.
   - In [`MoviePlan::PrepareAutoTargets`](../../MandelbrotViewer/MoviePlan.cpp#L7-L71): honor `this->useGpu` (`engine.SetExecutionMode(useGpu ? ExecutionMode::Gpu : ExecutionMode::Automatic);`).
3. **8K Strip-Based Resampling (`M11`, [`MovieZoomResampler.cpp`](../../MandelbrotViewer/MovieZoomResampler.cpp#L110-L458,L573-L654))**:
   - Process non-shutter `ResampleKeyframeFrame` and `CompositeInnerKeyframe` in horizontal output strips of `kBandRows = 64` rows, reusing strip-sized `linA`, `linB`, and `horiz` scratch buffers across strips and checking `cancel` between strips:
     - **Before (8K crossfade)**: `linA` (379.7 MiB) + `linB` (379.7 MiB) + `horiz` (570.6 MiB) = **1,330 MiB transient float RAM**.
     - **After (64-row strips)**: `linA` (5.63 MiB) + `linB` (5.63 MiB) + `horiz` (9.14 MiB) = **~20.4 MiB (~65× reduction)** with bit-identical output.
   - Check `kMaxTaps1D` (`22-69`): raise `kMaxTaps1D` from `8` to `16` (or dynamically cap `rho`) so >2× downscale ratios in `CompositeInnerKeyframe` don't silently truncate Mitchell-Netravali filter tails.
4. **`MovieExport.cpp` & `ImageExport.cpp` (`M11`)**:
   - Separate `std::atomic<bool> renderAbort{ false }` tripped by BOTH `MovieExporter::Cancel()` and `encoderThread` exceptions, passed into `MovieWriter`, frame renderers, and resampler; check `checkWriterError()` **before** `ThrowIfCanceled(m_cancel)` at every checkpoint so encoder failures are never masked as cancellations; break cleanly on `m_cancel` inside `encoderThread` instead of throwing into `writerException`.
   - Use short sibling staging names (`.mandel-<pid>-<seq>.tmp` in `destination.parent_path()`) + shared `ToExtendedWin32Path(const std::wstring&)` (`\\?\` / `\\?\UNC\` for paths ≥ 248 chars) in both `MovieExport.cpp` and `ImageExport.cpp`.
5. **Graceful `CTRL_CLOSE_EVENT` cleanup (`B12`)**:
   - In [`MovieCli.cpp:83-95`](../../MandelbrotViewer/MovieCli.cpp#L83-L95): add a manual-reset Win32 event `g_cliCleanupDoneEvent` signaled by a RAII scope guard on CLI exit; on `CTRL_CLOSE_EVENT`, set `g_consoleCancelRequested = true` and `WaitForSingleObject(g_cliCleanupDoneEvent, 4500)` before returning `TRUE`.
   - In [`MandelbrotViewer.Cli/Main.cpp:40-45`](../../MandelbrotViewer.Cli/Main.cpp#L40-L45): store the child `HANDLE` safely and wait up to `4500 ms` on `CTRL_CLOSE_EVENT` before returning `TRUE`.

---

### Workstream 2B — Deep-Zoom Numerical Robustness, GPU Hardening & Newton Precision

---

#### [MODIFY] Newton Basin Precision (`B11`) — 9 Production Files (20 Sites) + 3 Test Files (11 Sites)
Replace `NewtonRootStride = 1000000.0f` with centralized `EncodeNewtonIteration` / `DecodeNewtonIteration` / `NewtonBasin` in [`FractalConfig.h`](../../MandelbrotViewer/FractalConfig.h#L12) and matching HLSL helpers in [`GpuFractalShaders.h`](../../MandelbrotViewer/GpuFractalShaders.h):
- **CPU sites**: `FractalFormulas.h:360`, `DeepZoomSolver.cpp:253`, `ColorTheme.cpp:22-23,320-321,407-408`, `AutoExplore.cpp:37-38`, `RenderPass.h:26,253-275,299-313,430,441` (crucially: in `RenderPass.h` coarse-grid bilinear interpolation, decode corner `iter` values when `fractalType == FractalType::Newton`, interpolate `iter`, and re-encode with the shared basin!).
- **HLSL sites**: `GpuShallowShader.cpp:197`, `GpuMovieShaders.cpp:90,101,106,250-251,305-306` (remove all 5 hardcoded `1000000.0f` literals).
- **Test sites**: Update `ColorThemeTests.cpp:130-132,354,362,504`, `SubpixelSamplingTests.cpp:120`, and `MandelbrotEngineTests.cpp:225,235,245,394,755-760` to use `EncodeNewtonIteration` / `DecodeNewtonIteration`, and add an explicit **Root 0 vs. Root 1 vs. Root 2 fractional-precision symmetry test** (`ULP < 1e-4` on Root 2!).

---

#### [MODIFY] GPU Deep-Zoom, Shader Guards, Cache Keys, Parity & Recovery (`B10`, `M1`–`M3`)
1. **FP32→DeepExp & BLA transitions (`B10`)**:
   - [`GpuSolverTypes.h:9`](../../MandelbrotViewer/GpuSolverTypes.h#L9): lower `kGpuDeepExpThreshold` from `1e30` to `1e22`, and also route to `PerturbDeepExp` in `GpuComputeContext.cpp` / `GpuSolverPrep.cpp` whenever `step < 1e-26`. Update `GpuTests.cpp:1039` straddling-zoom test to match the new threshold (e.g., `5e21`).
   - [`GpuMandelbrotBla.cpp:386-433`](../../MandelbrotViewer/GpuMandelbrotBla.cpp#L386-L433): track `allValidBlocksFitF32` across all non-zero `BlockExpD` entries and require `localMaxRadF32 > 0.0 && allValidBlocksFitF32` so partially zeroed FP32 BLA tables cannot masquerade as valid.
   - [`GpuSolverPrep.cpp:481`](../../MandelbrotViewer/GpuSolverPrep.cpp#L481): trigger `needScaleCheck` on `step < 1e-16 || config.zoom >= 1e13` (resolution-aware for 8K/16K).
2. **HLSL DeepExp & finiteness fixes (`B10`)**:
   - [`GpuDeepExpShader.cpp:258-273`](../../MandelbrotViewer/GpuDeepExpShader.cpp#L258-L273): when `dExp > 10 || rExp > 10`, compute full `FloatExpAdd(rmx, rmy, rExp, dmx, dmy, dExp, zmx, zmy, zExp)` instead of zeroing `rScale`, and test escape directly in FloatExp space.
   - [`GpuDeepExpShader.cpp:83-111`](../../MandelbrotViewer/GpuDeepExpShader.cpp#L83-L111) (`Renorm2`): check `if (!isfinite(mx) || !isfinite(my))` BEFORE `max(abs(mx), abs(my))` (avoids HLSL `max(NaN, finite)` masking), and return an overflow/escape sentinel (`e = 1073741824` / `bool overflowed`) instead of zeroing `+Inf` into fake interior.
   - Guard escape loops and smooth-escape helpers with `!isfinite(mod2)` across `GpuShallowShader.cpp:89-93,121,179,211,249`, `GpuPerturbLdsShaders.cpp:94,136,157,195,212,228,249,432,450,495-497,543`, `GpuDeepExpShader.cpp:202,272,388`, and `GpuFractalShaders.h:56`.
3. **Cache-key invalidation (`M1`, [`GpuSolverPrep.cpp:22-72,133-163,225-389`](../../MandelbrotViewer/GpuSolverPrep.cpp#L22-L72))**:
   - Invalidate `uploadedCachePtr`, `uploadedRefLen`, `uploadedHasDeepExpOrbit` (and BLA keys / `hasUploadedCols`) **before** calling `Ensure*SrvBuffer` so a reallocation followed by a failed upload can never leave stale keys pointing to uninitialized VRAM.
4. **GPU/CPU coloring & lighting parity (`M2`, `GpuMovieShaders.cpp`, `GpuMoviePipeline.cpp`, `GpuSolverTypes.h`)**:
   - Add `uint32_t filterPaletteFlag` to `PostProcessCb` (`GpuSolverTypes.h:132-145`, fits within 128 B); set `1` in interactive GPU frames (`TryRenderInteractiveFrame`) and `0` in movie frames; compute 2D neighbor `deltaU` in `CSResolveAndBlend` (`GpuMovieShaders.cpp:346`) mirroring `ColorTheme.cpp:568-595`.
   - Align interior-subpixel lighting weight (`GpuMovieShaders.cpp:363-368` vs `ColorTheme.cpp:778-780`), guard degenerate `normalize(halfVec)` (`:480`), and sanitize/clamp `lightStrength` to `[0.0f, 2.5f]` in both `GpuMoviePipeline.cpp:231,547` and `GpuMovieShaders.cpp:472`.
5. **Multi-pass Brent cycle persistence (`M3`, `GpuSolverTypes.h`, `GpuFractalSolverImpl.h`, `GpuSolverPrep.cpp`, `GpuPerturbLdsShaders.cpp`, `GpuDeepExpShader.cpp`)**:
   - Keep `GpuPerturbState` at 20 B (`4M * 20 B = 80 MiB <= 128 MiB` D3D11 cap) and add a **companion 16-byte/element UAV buffer `activeCycleBuf`** (`struct GpuPerturbCycleState { float chkX, chkY; int32_t chkExp; uint32_t periodAndSince; };` — `4M * 16 B = 64 MiB <= 128 MiB`) to persist Brent cycle state across resume stages without exceeding `kD3D11SafeMaxBufferBytes`.
   - Fix `flushEveryStage` (`GpuSolverPrep.cpp:675, 818`) to flush safely on long subpixel dispatches without flushing empty batches.
6. **High-performance adapter selection & device-lost recovery (`GpuComputeContext.cpp:116-143, 482-488`)**:
   - QI `IDXGIFactory6` (already included via `<dxgi1_6.h>`) and use `EnumAdapterByGpuPreference(..., DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, ...)` with fallback to `EnumAdapters1`.
   - Factor `InitializeDeviceLocked()` + `ReleaseDeviceResourcesLocked()` (releasing all COM interfaces, zeroing buffer capacities, clearing all upload cache keys and movie frame state). On `CheckDeviceLost()`, call `ReleaseDeviceResourcesLocked()` and allow rate-limited recovery (`TryRecoverDeviceLocked`, 2s → 30s backoff) on subsequent entry calls.

---

#### [MODIFY] `DeepZoomSolver.cpp`, `MandelbrotEngine.cpp`, `JuliaSolver.cpp`, `MandelbrotBla.h`, `MandelbrotSimd.h`, `DeepReferenceCache.cpp`
1. **CPU Newton deep-zoom underflow/overflow fixes (`B10`, [`DeepZoomSolver.cpp:14-273`](../../MandelbrotViewer/DeepZoomSolver.cpp#L14-L273))**:
   - Replace `centerMod2 < spanX * spanX * 0.25` (`:38-39`) with `std::hypot(cx, cy) < spanX * 0.5`.
   - Normalize complex divisions by `max(|re|, |im|)` and factor `invR2 = 1.0 / r2` to eliminate `|z|^8` collapse (`:170-180`, currently breaking at `zoom >= 1e35` near origin) and `r2 < 1e-140` / `r2*r2` underflows (`:126,159,197,226`, breaking at `zoom >= 1e70`).
   - Add `FloatExp` Newton reference & perturbation fallback when `|Z_m|` overflows/underflows `double` (`zoom >= 1e150` near origin).
2. **CPU Perturbation & Deep Julia scaling (`B10`)**:
   - Add `ShouldRebaseScaled(double zx, double zy, double dx, double dy)` (scaling by `ldexp(..., 512)` when `max(|dx|,|dy|) < 1e-150`, plus `!std::isfinite(mod2)` escape guard) across `MandelbrotBla.h:388-389,405-408,468-470,600-604`, `DeepZoomSolver.cpp:483-484`, `DeepReferenceCache.cpp:488-489,538-539`, and `JuliaSolver.cpp:231-235`.
   - Add CPU `FloatExp` perturbation fallback in `DeepZoomSolver.cpp` when `step < 1e-280` (subnormal double deltas near `MaxZoom = 1e300`), and compute scaled/FloatExp pixel deltas in `JuliaSolver.cpp:29` for `zoom >= 1e290`.
3. **Eliminate duplicate GPU fallback (`M4`, [`MandelbrotEngine.cpp:114`](../../MandelbrotViewer/MandelbrotEngine.cpp#L109-L115))**:
   - Call `ComputeDeepZoomFrame(...)` directly inside `MandelbrotEngine::Compute()` after GPU already declined at `:93-98`, keeping GPU dispatch in `ComputeDeepZoom()` for direct callers.
4. **Promote pure-scalar interior strip certifiers out of `#if defined(_M_ARM64)`**:
   - Move `CertifyMandelbrotStandardInteriorStrip` outside `#if defined(_M_ARM64)` in [`MandelbrotSimd.h:13-62`](../../MandelbrotViewer/MandelbrotSimd.h#L13-L62).
   - Wire both `CertifyMandelbrotStandardInteriorStrip` (`MandelbrotEngine.cpp:150-210`) and `CertifyMandelbrotDeepInteriorStrip` (`DeepZoomSolver.cpp:523-694`) for x64 as well as ARM64 so x64 CPU gains strip-skipping speedups and x64 CI tests cover both certifiers.

---

### Workstream 2C — Build, CI, Packaging & Test Suite Hardening

---

#### [MODIFY] `.github/workflows/ci.yml`, `.github/workflows/release.yml`
1. **Compile `MandelbrotViewer.Tests` on ARM64**:
   - In [`ci.yml:153-156`](../../.github/workflows/ci.yml#L153-L156) and [`release.yml:165-166, 224-225`](../../.github/workflows/release.yml#L165-L166): include `MandelbrotViewer_Tests` in the ARM64 MSBuild targets so all `#if defined(_M_ARM64)` NEON/BLA/SIMD code and tests are syntax- and link-verified on every PR (and run on `windows-11-arm` if enabled).
2. **Ship `MandelbrotViewer.com` everywhere**:
   - Add `MandelbrotViewer.com` to `ci.yml:195-200` artifact upload paths.
   - Build `MandelbrotViewer_Cli` in `release.yml:316`, stage `MandelbrotViewer.com` into the MSIX package layout, and assert its presence in `release.yml:395-406`.
3. **Fix `release.yml` workflow bugs**:
   - Expand `pull_request.paths` (`:7-16`) to include `MandelbrotViewer.Cli/**`, `MandelbrotViewer/packages.config`, `MandelbrotViewer/app.manifest`, and `MandelbrotViewer.sln`.
   - Add `id: nuget-cache` (`:175`) and `if: steps.nuget-cache.outputs.cache-hit != 'true'` on `Setup NuGet` (`:182`) & `Restore NuGet packages` (`:186`); replace `/t:Rebuild` (`:317`) with `/t:Build` so `MandelbrotCore` isn't compiled twice on x64.
   - Fix `gh release edit` (`:745-765`): guard `gh release view` with `$ErrorActionPreference = 'Continue'`, do NOT overwrite `--generate-notes` on re-runs (or pass `--generate-notes` / update only when notes are empty), and pass `--prerelease` consistently on edits.
4. **Close CI vs. Release PCH/LTCG drift**:
   - Add a fast PCH/LTCG validation check (or keep PCH enabled when `UseCompilerCache=false` on at least one build leg) so missing `#include "pch.h"` or LTCG/ODR mismatches are caught on PRs instead of release tags.

---

#### [MODIFY] `MandelbrotViewer.vcxproj`, `MandelbrotViewer.Tests.vcxproj`, `Package.appxmanifest`
- [`MandelbrotViewer/MandelbrotViewer.vcxproj`](../../MandelbrotViewer/MandelbrotViewer.vcxproj):
  - Add `NOMINMAX;` to `<PreprocessorDefinitions>` (`:119`).
  - Add `<Optimization>MaxSpeed</Optimization>`, `<FunctionLevelLinking>true</FunctionLevelLinking>`, and `<IntrinsicFunctions>true</IntrinsicFunctions>` to Release `<ClCompile>` (`:137-140`, fixing broken COMDAT folding / `/OPT:REF`).
- [`MandelbrotViewer.Tests/MandelbrotViewer.Tests.vcxproj:145-148`](../../MandelbrotViewer.Tests/MandelbrotViewer.Tests.vcxproj#L145-L148):
  - Remove the 4 contradictory `<PrecompiledHeader>NotUsing</PrecompiledHeader>` overrides on `MovieTests.cpp`, `ImageExportTests.cpp`, `MovieCliTests.cpp`, and `ConsoleAsciiTests.cpp` (all 4 already begin with `#include "pch.h"`).
- [`MandelbrotViewer/Package.appxmanifest`](../../MandelbrotViewer/Package.appxmanifest#L1-L49):
  - Add `xmlns:uap5="http://schemas.microsoft.com/appx/manifest/uap/windows10/5"`, add `uap5` to `IgnorableNamespaces`, and declare `<uap5:Extension Category="windows.appExecutionAlias"><uap5:AppExecutionAlias><uap5:ExecutionAlias Alias="MandelbrotViewer.exe" /></uap5:AppExecutionAlias></uap5:Extension>`.

---

#### [MODIFY] `TestHarness.h`, `MoviePlayback.h`, `BackgroundRendererTests.cpp`, `MovieTests.cpp`, `ConsoleAsciiTests.cpp`, `MandelbrotEngineTests.cpp`, `GpuTests.cpp`, `BlaTests.cpp`
1. **[`TestHarness.h`](../../MandelbrotViewer.Tests/TestHarness.h)**:
   - Reject unknown CLI flags and dangling `--filter` with non-zero exit code (`:60-81`); return non-zero when `--filter` matches `0` tests (`:93-191`).
   - Flush stdout right after printing `[ RUN      ]` (`:122`); guard `hOut != nullptr && hOut != INVALID_HANDLE_VALUE` (`:52`); disable ANSI colors when stdout is redirected (not a TTY).
   - Prefix all assertion-macro local variables (`_th_exp`, `_th_act`, `_th_v1`, `_th_v2`, `_th_diff`, `_th_ss`) to eliminate variable-shadowing UB (`:233-313`), raise `ASSERT_NEAR` failure precision to `std::setprecision(15)`, add `ASSERT_THROWS(expr, exType)`, and reprint failed test names in the final summary (`:186-187`).
2. **[`MoviePlayback.h`](../../MandelbrotViewer.Tests/MoviePlayback.h)**:
   - Accept `RPC_E_CHANGED_MODE` on COM init (`:25, 29`); create WARP D3D11 device with `D3D11_CREATE_DEVICE_VIDEO_SUPPORT` and call `ID3D10Multithread::SetMultithreadProtected(TRUE)` (`:34-37`).
   - Handle `MF_MEDIA_ENGINE_EVENT_ERROR` in `MovieNotify::EventNotify` (`:15-18`) to fail fast instead of burning timeout; raise timeout from 8s to 25s for 8K WARP decode; compute stride with `static_cast<size_t>(width) * 4` (`:65`).
3. **Fix existing test blind spots & flakes**:
   - [`BackgroundRendererTests.cpp:326,376,462`](../../MandelbrotViewer.Tests/BackgroundRendererTests.cpp#L326-L481): allow WARP software GPU in GPU background-renderer tests so headless CI actually executes DirectCompute; replace 5 ms `sleep_for` (`:476-477`) with deterministic condition/state sync.
   - [`MovieTests.cpp:35-61,377,424`](../../MandelbrotViewer.Tests/MovieTests.cpp#L35-L61): clean up sibling `.mandel-*.tmp` files in `~File()`, bump 10s `WaitFor` timeout for 180-frame pyramid export on slow CI runners, and assert `ActiveCodec() == MovieCodec::Hevc` when HEVC encoder is present.
   - [`ConsoleAsciiTests.cpp:55-69,96-97,197,517`](../../MandelbrotViewer.Tests/ConsoleAsciiTests.cpp#L55-L69): include PID + counter in `TempJsonFile`, write UTF-8 instead of `static_cast<char>(wc)`, fix misplaced assertions at `:96-97`, and loosen locale-brittle zoom format check at `:517`.
4. **Add targeted unit tests closing coverage gaps**:
   - `Mp4Muxer` & `VideoBitstream`: unit tests for `UnescapeRbsp`/`EscapeRbsp`/`SplitAnnexB`, `PatchHevcSps` with `sps_scaling_list_data_present_flag == 1` + VUI/extension preservation, `PatchH264Sps` VUI preservation, `hvcC` temporal-layer parsing, `avcC` profile filtering, `ctts` v0 + `elst` box emission, and odd-dimension rejection.
   - `MovieZoomResampler`: 8K strip-vs-full equivalence test (exact pixel equality), `ConvertBgraToNv12FullRangeBT709` numeric accuracy test.
   - `GpuTests.cpp` & `BlaTests.cpp`: `BuildGpuMandelbrotBla` `fitsFloat32` partial-underflow test, `CanSupportConfig` matrix across all branches, `DeepExp` `rExp > 10` & `Renorm2` Inf/NaN test, interactive GPU `deltaU` AA parity vs. CPU (`filterPalette = true`), multi-pass Brent cycle persistence test, `MandelbrotEngine` Newton Root 0/1/2 symmetric precision test (`B11`), CPU Newton deep zoom at `zoom = 1e40, 1e80, 1e165` near `(0, 0)`, CPU `ShouldRebaseScaled` at `zoom = 1e170`, and deep-zoom tests for **Celtic, Buffalo, CubicMultibrot, and Phoenix** in `MandelbrotEngineTests.cpp`.

---

## Verification Plan

### Automated Tests
Run after **every** workstream PR via Windows CI (and locally on Windows when available):
```powershell
# Build x64 and ARM64 (including MandelbrotViewer.Tests on BOTH architectures after PR 2C)
msbuild MandelbrotViewer.sln /p:Configuration=Release /p:Platform=x64 /m
msbuild MandelbrotViewer.sln /p:Configuration=Release /p:Platform=ARM64 /m

# Execute full unit test suite (0 failures required)
.\x64\Release\MandelbrotViewer.Tests.exe

# Verify TestHarness.h strictness (PR 2C)
.\x64\Release\MandelbrotViewer.Tests.exe --filter NonExistentTest   # must exit non-zero
.\x64\Release\MandelbrotViewer.Tests.exe --unknown-flag             # must exit non-zero
```

**Peak RAM & Media Verification (PR 2A)**:
- Run `MandelbrotViewer.Tests.exe --filter Movie` and confirm 8K movie export & playback pass while working-set peak during `ResampleKeyframeFrame` stays bounded (strip buffers ~20.4 MiB vs. prior 1.33 GiB).
- Verify `ffprobe` / Media Foundation playback on an exported H.264 and HEVC MP4 confirms matching container/SPS dimensions, `color_range=pc`, `color_space=bt709`, valid `elst`/`ctts` v0, and non-zero `hvcC` temporal flags matching SPS.

### Manual Verification (Windows Desktop)
1. **Hardware GPU & Hybrid Laptop (PR 2B)**: Launch on a hybrid iGPU+dGPU machine and confirm discrete high-performance GPU is selected; trigger a simulated driver reset (`Win+Ctrl+Shift+B`) and verify GPU rendering recovers automatically after cooldown instead of staying permanently stuck on CPU.
2. **Newton 3D Lighting Visual Check (PR 2B)**: Open Newton fractal with 3D directional lighting enabled; inspect all 3 root basins side-by-side and confirm Root 1 and Root 2 are as smooth as Root 0 with zero terrace banding.
3. **CLI `Ctrl+C` and Console Window Close (`X`) (PR 2A)**: Start an 8K `--export-movie` run via `MandelbrotViewer.com` and close the console window mid-export; confirm no orphaned `.mandel-*.tmp` file remains on disk.
4. **MSIX Install & `AppExecutionAlias` (PR 2C)**: Install the built MSIX package, open a fresh PowerShell prompt, and run `MandelbrotViewer.exe --help` and `MandelbrotViewer.com --ascii --once` to confirm CLI integration works cleanly out of the box.
