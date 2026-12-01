# Phase 3 Execution Plan — Structural Refactoring, Build-Time HLSL & Extensibility

> [!NOTE]
> **Standalone Reference Document** — This plan is self-contained for use in any future session or branch.
> - **Repository**: `anthonylorelli/mandel` (WinUI 3 / C++/WinRT / DirectCompute D3D11 / OpenMP / Media Foundation)
> - **Baseline**: Audited on `fix/audit-phase1` (`c7c7f0a`). Assumes **Phase 1** (PR #61) and **Phase 2** (Media, Deep-Zoom Numerical Robustness & CI Hardening) are merged into `dev` first.
> - **Workflow Rules (`AGENTS.md`)**: Never commit/push directly to `main`. Branch off `dev`, build and run `MandelbrotViewer.Tests.exe` with 0 failures on CI before merging via PR.

---

## Goal Description

Rapid feature growth across MandelbrotViewer (~39,200 LOC) has concentrated structural complexity in four areas:
1. **Scattered enums, dual-center drift, and wide argument lists**: Adding a `FractalType` currently touches 15–19 files (111 `switch`/condition checks), `ColorTheme::Recolor` takes 14 parameters, the 7-field palette/lighting bundle is duplicated across 6 structs, `FractalConfig` maintains error-prone dual `double`/`BigFloat` centers (`M8`), viewport/guard-band coordinate math is duplicated 12+ times with conflicting pixel-center vs. pixel-boundary conventions (`M7`), and `ColorTheme`/`ViewState` lack `NaN`/`Inf` and JSON-escaping guards (`M9`).
2. **~2,585 LOC of runtime-compiled raw-string HLSL**: All 21 compute kernels live inside C++ raw string literals compiled at startup via `D3DCompile` (`pInclude = nullptr`), duplicating stream compaction (9×), subpixel corner decoding (8×), and cbuffers, with zero build-time syntax checking and a 2-thread startup warmup workaround. `GpuFractalSolver::Impl` holds 80+ fields in one struct, and `TryCompute` is 510 LOC.
3. **Blurred Core/UI directory boundary & core monoliths**: All 68 pure-core `.h`/`.cpp` files physically reside inside `MandelbrotViewer/` alongside WinUI/XAML files, forcing `MandelbrotViewer.vcxproj` to duplicate 37 `<ClInclude>` entries and exposing WinUI headers to `MandelbrotCore` and `MandelbrotViewer.Tests`. Core files (`ConsoleAscii.cpp` 1,782 LOC, `MovieCliParser.cpp` 1,275 LOC, `MovieFrameRenderer.cpp` 843 LOC with 5 duplicated band loops, `DeepReferenceCache.cpp` 685 LOC, `MovieWriter.cpp` 687 LOC, `MovieExport.cpp` 456 LOC) mix unrelated layers.
4. **3,213-LOC `MainWindow` god class & UI state bugs (`M10`)**: 83 fields and 120 methods share mutable state across 6 `.cpp` files, alongside custom-palette combobox desync, HiDPI `RasterizationScale` omission, High Contrast overrides, stop `%` truncation, and `PrimaryButtonClick` token leaks on exception.

Phase 3 resolves all four systematically while preserving full numerical/visual parity and keeping every intermediate commit green in CI.

```mermaid
flowchart LR
    subgraph "3A: Core Types & Registries"
        A1["PaletteSettings + ViewState"]
        A2["FractalDescriptor + PresetThemeDescriptor"]
        A3["Unified ViewportTransform + Single BigFloat Center"]
        A4["Shared Phase Constants + NaN/Inf/JSON Guards"]
    end

    subgraph "3B: Build-Time HLSL & GPU Split"
        B1["21 .hlsl + 6 .hlsli via FxCompile (/O3)"]
        B2["Drop d3dcompiler.lib + Startup Warmup"]
        B3["Split GpuFractalSolver::Impl (4 structs) + TryCompute"]
    end

    subgraph "3C: Physical Core Boundary & Monolith Split"
        C1["git mv 68 Core Files -> MandelbrotCore/"]
        C2["Split ConsoleAscii, MovieCliParser, MovieFrameRenderer"]
        C3["Split DeepReferenceCache, MovieWriter, MovieExport"]
    end

    subgraph "3D: MainWindow Controllers & M10 Fixes"
        D1["Zoom / Julia / Palette / Export Controllers"]
        D2["Shared ViewportInteractionHelper"]
        D3["HiDPI, HighContrast, Custom Preset, Auto-Revoke Fixes"]
    end

    A1 --> B1
    A2 --> B1
    A3 --> C2
    A4 --> C2
    B1 --> C1
    B3 --> C1
    C1 --> D1
    A1 --> D1
    A3 --> D2
```

---

## User Review Required

> [!IMPORTANT]
> **Recommended PR Strategy (4 Sequential PRs off `dev`)**:
> Executing Phase 3 as **4 focused PRs (`3A → 3B → 3C → 3D`)** keeps every diff reviewable, isolates `git mv` rename history (PR 3C), and prevents `.vcxproj`/HLSL/WinUI changes from colliding. Each PR leaves `dev` green on both x64 and ARM64 Release builds with 0 test failures.

> [!WARNING]
> **Breaking / Behavioral Design Changes to Confirm**:
> 1. **Removing `d3dcompiler_47.dll` runtime dependency (Workstream 3B)**: Precompiling all 21 shaders at build time via MSBuild `<FxCompile>` removes `D3DCompile` calls and `d3dcompiler.lib`. Runtime shader hot-reload is not used anywhere in the app today; `MandelbrotEngine::PrecompileGpuShaders` becomes a fast no-op for API/test compatibility.
> 2. **Physical directory move of 68 files (`MandelbrotViewer/*` → `MandelbrotCore/*`) (Workstream 3C)**: Changes relative include paths for external forks/branches. Use pure `git mv` commits (separated from edits) so `git log --follow` preserves full file history.
> 3. **Retiring direct writes to `FractalConfig::centerX`/`centerY` (Workstream 3A)**: Making `hpCenterX`/`hpCenterY` the single source of truth replaces public mutable `double centerX/centerY` fields with `CenterX()`/`CenterY()` accessors and `SetCenter(...)`. Existing tests (28 direct assignments in `MandelbrotEngineTests.cpp`, plus `FramePresentationTests.cpp` and `ViewportAndExploreTests.cpp`) will be updated cleanly.
> 4. **HiDPI physical-pixel rendering (Workstream 3D / M10)**: Multiplying viewport bitmap dimensions by `XamlRoot().RasterizationScale()` makes the app crisp on 150%/200% displays, which increases rendered pixel count by `scale^2` (e.g. 2.25× at 150%, 4× at 200%). Interactive rendering already uses GPU acceleration and progressive stride refinement, so responsiveness remains high, but CPU-only high-DPI machines will compute more pixels per frame.

---

## Open Questions

> [!IMPORTANT]
> Please confirm preferences on these 4 design points before executing Phase 3:
> 1. **PR Slicing**: Proceed with 4 sequential PRs (`refactor/phase3a-core-types`, `refactor/phase3b-hlsl-gpu`, `refactor/phase3c-core-split`, `refactor/phase3d-mainwindow`)? *(Recommended)*
> 2. **`ColorTheme::Recolor` migration**: Keep a thin inline forwarding overload for the 14-arg signature temporarily, or migrate all 6 production + 40 test call sites directly to `Recolor(iters, dest, count, PaletteSettings, RecolorContext)` in PR 3A?
> 3. **`d3dcompiler.lib` removal**: Drop `d3dcompiler.lib` completely once `<FxCompile>` builds cleanly on x64 & ARM64, or retain any runtime fallback? *(Dropping is strongly recommended.)*
> 4. **HiDPI cap**: When enabling `RasterizationScale` in `MainWindow` (3D), should we render at full native physical pixels unconditionally or add an optional DPI-scale cap / setting for software/CPU fallback?

---

## Proposed Changes

### Workstream 3A — Core Value Types, Coordinate Unification & Metadata Registries

**Goal**: Eliminate duplicated parameter bundles, dual-center desync (`M8`), guard-band `MinZoom` skew (`M7`), `NaN`/`Inf`/JSON-escaping bugs (`M9`), hardcoded phase-curve constants, and scattered enum switches.

---

#### [NEW] `PaletteSettings.h` & `ViewState.h` refactor (initially in `MandelbrotViewer/`, moved to `MandelbrotCore/` in 3C)
Consolidate the 7-field appearance bundle currently duplicated across `MainWindow`, `RenderColorRequest`, `MoviePlan`, `ImagePlan`, `ConsoleAsciiOptions`, and `SerializeViewState`:

```cpp
namespace Mandelbrot
{
    // Shared logarithmic phase curve constants — single source of truth for
    // ColorTheme::MapIterationToPhase, HeightFromIter, AutoExplore, EncodeTrapPotential,
    // and HLSL PhaseCurve.hlsli (Workstream 3B).
    inline constexpr float kPhaseLogScale = 1.6f;
    inline constexpr float kPhaseInvLogScale = 1.0f / kPhaseLogScale; // 0.625f
    inline constexpr float kPhaseKnee = 10.0f;
    inline constexpr float kPhaseInvKnee = 1.0f / kPhaseKnee;         // 0.1f

    struct PaletteSettings
    {
        ColorTheme theme{ PresetTheme::ElectricBlue };
        float frequency{ 1.0f };
        float phaseOffset{ 0.0f };
        bool invert{ false };
        uint32_t interiorColor{ 0xFF000000u };
        DirectionalLightingParams lighting{};
        bool histogramEqualize{ false };
    };

    struct ViewState
    {
        FractalConfig config{};
        PaletteSettings palette{};
    };
}
```

- Update [`RenderColorRequest`](../../MandelbrotViewer/BackgroundRenderer.h#L17-L28), [`MoviePlan`](../../MandelbrotViewer/MoviePlan.h#L30-L45), [`ImagePlan`](../../MandelbrotViewer/ImageExport.h#L47-L57), and [`ConsoleAsciiOptions`](../../MandelbrotViewer/ConsoleAscii.h#L72-L79) to embed `PaletteSettings` (or expose clean accessors if incremental migration is preferred).
- Decouple [`ViewStateJson.cpp`](../../MandelbrotViewer/ViewStateJson.cpp#L593-L857) from `MovieCli.h` / `MoviePlan.h`:
  - Add `void ApplyViewStateJson(const std::string& jsonUtf8, ViewState& outState, bool& outLoadedIterations)` in [`ViewStateJson.h`](../../MandelbrotViewer/ViewStateJson.h).
  - Keep a thin 6-line `ApplyViewStateJson(..., MoviePlan& plan, ...)` adapter in `MovieCliParser.cpp` (or `MoviePlan.cpp`) that populates `plan.start` + `plan.palette` + `plan.targetX/Y` + `plan.baseIterations`.
- Fix **M9** in [`ViewState.h`](../../MandelbrotViewer/ViewState.h#L66-L126):
  - Guard [`CoordinateDecimalPlaces`](../../MandelbrotViewer/ViewState.h#L66-L71) against non-finite or `<= 0` `zoom` before `std::log10`.
  - Add `EscapeJsonString(std::string_view)` for all emitted string fields (`fractalType`, `coloringMode`, `theme`).
  - Sanitize all emitted numeric values (`zoom`, `frequency`, `phaseOffset`, `lighting.*`, `stop.position`) with `std::isfinite(...)` fallbacks so `SerializeViewState` can never emit invalid JSON `nan`/`inf`.
  - Add `std::isfinite(out.ToDouble())` check in `TryExtractJsonBigFloat` ([`ViewStateJson.cpp:565-576`](../../MandelbrotViewer/ViewStateJson.cpp#L565-L576)).

---

#### [MODIFY] `FractalCatalog.h`, `FractalCatalog.cpp`, `FractalConfig.h`, `ColorTheme.h`, `ColorTheme.cpp`, `FractalFormulas.h`
1. **Single-source `FractalDescriptor` registry** in [`FractalCatalog.h`](../../MandelbrotViewer/FractalCatalog.h) / [`FractalCatalog.cpp`](../../MandelbrotViewer/FractalCatalog.cpp):
   ```cpp
   struct FractalDescriptor
   {
       FractalType type;
       const char* displayName;
       const char* jsonKey;
       std::initializer_list<const char*> cliAliases;
       double degree;               // 2.0 or 3.0 -> invLnDegree = 1.0 / log(degree)
       bool supportsJulia;          // Mandelbrot, BurningShip
       bool supportsOrbitColoring;  // all except Newton
       bool isNewtonBasin;          // Newton
       bool hasDualMemory;          // Phoenix
       bool supportsGpuPerturb;     // Mandelbrot, Tricorn, BurningShip, Buffalo
       bool supportsBla;            // Mandelbrot
   };

   const FractalDescriptor& GetFractalDescriptor(FractalType type) noexcept;
   bool TryParseFractalType(std::string_view token, FractalType& outType, std::optional<bool>& outImpliedJulia);
   ```
   - Replace scattered capability checks in `MainWindow.xaml.cpp:969-979,1071`, `MainWindow.Julia.cpp:58`, `MainWindow.Export.cpp:335`, `GpuComputeContext.cpp`, `DeepReferenceCache.cpp:70-74`, `AutoExplore.cpp`, `ViewStateJson.cpp:176-200`, and `MovieCliParser.cpp` with `GetFractalDescriptor(type)` queries.
   - Replace silent `else` fallbacks in `FractalFormulas.h`, `DeepReferenceCache.cpp`, `DeepZoomSolver.cpp` with exhaustive `switch (type)` statements (no silent Phoenix/Buffalo fallback for new enum values).
2. **Single-source `PresetThemeDescriptor` & `ColoringModeDescriptor` tables**:
   - Consolidate `GetPresetName`, `GetAllPresets`, preset stop builders, and `TryParsePresetTheme` (`ViewStateJson.cpp:202-215`) into one table in [`ColorTheme.cpp`](../../MandelbrotViewer/ColorTheme.cpp).
   - Consolidate `GetColoringModeName`, `GetAllColoringModes`, and `TryParseColoringMode` (`ViewStateJson.cpp:217-246`) into one table in [`FractalConfig.h`](../../MandelbrotViewer/FractalConfig.h) / `FractalCatalog.cpp`.
3. **Eliminate dual-center desync (`M8`) in [`FractalConfig.h`](../../MandelbrotViewer/FractalConfig.h#L65-L121)**:
   - Make `hpCenterX` / `hpCenterY` the authoritative center coordinates; convert direct `double centerX/centerY` fields to `double CenterX() const noexcept` / `double CenterY() const noexcept` (computed or cached solely by `SetCenter`), removing the fragile `1e-14` `ResolveHpCenter` heuristic.
   - Update all 7 sites that bypassed `ResolveHpCenter` (`ViewState.h:88-89`, `GpuSolverPrep.cpp:214-215`, `AutoExplore.cpp:268-269,568-583`, `JuliaView.h:13-14,20-21`, `MoviePlan.h:145-156`, `MovieZoomPyramid.cpp:77-78`, `MandelbrotEngine.cpp:145-146,167,173-176`) and the 3 test files (`MandelbrotEngineTests.cpp`, `FramePresentationTests.cpp`, `ViewportAndExploreTests.cpp`).
4. **Fix `NaN`/`Inf` UB guards (`M9`) & simplify [`ColorTheme::Recolor`](../../MandelbrotViewer/ColorTheme.cpp#L475-L834)**:
   - Guard `HeightFromIter` (`:16-26`), `MapIterationToPhase` (`:293-302`), `ColorIteration` (`:400-437`), `ColorAtPhase` (`:439-473`), and `Recolor` (`:475-834`) with `!std::isfinite(...)` before LUT/Newton integer casts.
   - Replace hardcoded `1.6f`/`0.1f`/`0.625` in `ColorTheme.cpp:25,299-301`, `AutoExplore.cpp:107`, and `FractalFormulas.h:188-192` with `kPhaseLogScale`, `kPhaseInvLogScale`, `kPhaseKnee`, `kPhaseInvKnee`.
   - Introduce `struct RecolorContext { FractalType fractalType; int width; const std::vector<SubpixelSamples>* subpixelSamples; bool filterPalette; const HistogramCdf* precomputedHist; };` and `Recolor(iters, dest, count, const PaletteSettings&, const RecolorContext&)`.

---

#### [NEW] `ViewportTransform.h` + [MODIFY] `ViewportNavigation.cpp`, `FramePresentation.h`, `AutoExplore.cpp`, `JuliaView.h`, `ConsoleAscii.cpp`
Create a single, explicitly typed coordinate transform module separating **pixel-center indices** (`PixelIndex`) from **canvas/boundary coordinates** (`CanvasPoint`) and separating **user zoom floor (`MinZoom = 0.15`)** from **internal render zoom floor (`kMinRenderZoom = 1e-12`)** (`M7`):

```cpp
namespace Mandelbrot
{
    inline constexpr double kMinRenderZoom = 1e-12;

    struct ViewportTransform
    {
        int width{ 0 };
        int height{ 0 };
        double zoom{ 1.0 };     // unclamped above kMinRenderZoom (supports guard-band frames < MinZoom)
        double spanX{ 3.0 };
        double spanY{ 3.0 };
        double step{ 1.0 };     // spanX / width == spanY / height
        BigFloat centerX{};
        BigFloat centerY{};

        static ViewportTransform FromRenderConfig(const FractalConfig& cfg) noexcept;
        void PixelCenterToOffset(double px, double py, double& outDx, double& outDy) const noexcept;
        void CanvasPointToOffset(double x, double y, double& outDx, double& outDy) const noexcept;
        void OffsetToPixelCenter(double dx, double dy, double& outPx, double& outPy) const noexcept;
        void OffsetToCanvasPoint(double dx, double dy, double& outX, double& outY) const noexcept;
    };
}
```

- Fix **M7**:
  - `AnimationRenderConfig` (`FramePresentation.h:21-34`) and `MakeKeyframeCamera` (`MovieZoomPyramid.cpp:54-58`) preserve exact pixel spacing when guard-band expansion drops effective zoom below `MinZoom` (`0.15`); all internal solvers (`GpuSolverPrep.cpp:209,278,923`, `DeepZoomSolver.cpp:311`, `DeepReferenceCache.cpp:89,116`, `AutoExplore.cpp:264,358`) clamp against `kMinRenderZoom` instead of `MinZoom`, while user navigation/CLI/plan validation still enforce `[MinZoom, MaxZoom]`.
  - Fix `PickInterestingTarget` (`AutoExplore.cpp:566-615`) to respect `juliaSet` and compute offsets cleanly via `ViewportTransform`.
  - Fix pixel-center bugs in `ConsoleAscii.cpp:1302-1303,1314-1315` (`(width - 1) * 0.5`) and `AutoExplore.cpp:284-285` (`normX * width - 0.5`).

---

### Workstream 3B — Build-Time HLSL Precompilation (`<FxCompile>`) & GPU Solver Decomposition

**Goal**: Eliminate 2,585 LOC of duplicated raw-string HLSL, catch HLSL syntax/type errors at build time in CI (x64 & ARM64), remove `d3dcompiler_47.dll` and startup shader compilation stutter, and break up `GpuFractalSolver::Impl` and `TryCompute`.

---

#### [NEW] `Shaders/` (6 shared `.hlsli` headers + 21 thin `.hlsl` entry files)
Place under `MandelbrotViewer/Shaders/` (moved to `MandelbrotCore/Shaders/` in Workstream 3C, or directly under `MandelbrotCore/Shaders/` if 3C runs first):

| Shared `.hlsli` Header | Consolidates | Replaces Duplication |
|---|---|---|
| `PhaseCurve.hlsli` | `kPhaseLogScale`, `kPhaseInvLogScale`, `kPhaseKnee`, `kPhaseInvKnee`, `MapIterToPhase`, `HeightFromIterGpu` | Hardcoded `1.6`/`0.1` across `GpuFractalShaders.h` & `GpuMovieShaders.cpp` |
| `OrbitColor.hlsli` | `EncodeTrapPotential`, stripe/trap accumulators | `MANDEL_HLSL_ORBIT_COLOR_HELPERS` (61-LOC C macro) |
| `Srgb.hlsli` | `SrgbToLinear`, `LinearToSrgb`, BGRA pack/unpack | `MANDEL_HLSL_SRGB_HELPERS` (duplicated in PostResolve & PostShutter) |
| `WorkgroupCompact.hlsli` | `CompactWaveOrGroup(...)` shared-memory stream compaction + `DecodeSubpixelCorner(...)` | Compaction copied **9×**; corner decode copied **8×** |
| `PerturbCommon.hlsli` | `GpuPerturbState`, `PerturbLdsCb`, `PerturbLdsBlaCb`, `PerturbDeepExpCb`, cardioid/bulb check, 3-step smooth escape | Duplicated structs & escape tails across LDS/BLA/DeepExp |
| `MoviePostCommon.hlsli` | `PostParams` (112B), `ShutterParams` (128B), `GpuPixelSubInfo` | Duplicated `PostParams` & `GpuPixelSubInfo` in `GpuMovieShaders.cpp` |

The 21 thin `.hlsl` entry files map 1-to-1 to `GpuShaderId` (`0..20`):
- Shallow (2): `ShallowPrimary.hlsl`, `ShallowSubpixels.hlsl` (include `ShallowCommon.hlsli`)
- Perturb LDS (2): `LdsPrimary.hlsl`, `LdsSubpixels.hlsl` (include `PerturbLdsCommon.hlsli`)
- Perturb LDS+BLA (6): `LdsBlaPrimary.hlsl`, `LdsBlaSubpixels.hlsl`, `LdsBlaStage0.hlsl`, `LdsBlaResume.hlsl`, `LdsBlaSubStage0.hlsl`, `LdsBlaSubResume.hlsl` (include `PerturbLdsBlaCommon.hlsli`)
- Perturb DeepExp (6): `DeepExpPrimary.hlsl`, `DeepExpSubpixels.hlsl`, `DeepExpStage0.hlsl`, `DeepExpResume.hlsl`, `DeepExpSubStage0.hlsl`, `DeepExpSubResume.hlsl` (include `PerturbDeepExpCommon.hlsli`)
- Movie Post (5): `PostDetectBoundaries.hlsl`, `PostBuildIndirect.hlsl`, `PostBuildActiveIndirect.hlsl`, `PostResolveAndBlend.hlsl`, `PostShutterMotionBlur.hlsl`

---

#### [MODIFY] `MandelbrotCore/MandelbrotCore.vcxproj`, `GpuComputeContext.cpp`, `MainWindow.xaml.h`, `MainWindow.xaml.cpp`, `MainWindow.Navigation.cpp`
#### [DELETE] `GpuShallowShader.cpp`, `GpuPerturbLdsShaders.cpp`, `GpuDeepExpShader.cpp`, `GpuMovieShaders.cpp`, `GpuFractalShaders.h`

- Add `<FxCompile>` defaults in `MandelbrotCore/MandelbrotCore.vcxproj` for all configurations (`Debug`/`Release`, `x64`/`ARM64`):
  ```xml
  <FxCompile>
    <ShaderType>Compute</ShaderType>
    <ShaderModel>5.0</ShaderModel>
    <HeaderFileOutput>$(IntDir)Shaders\%(Filename).h</HeaderFileOutput>
    <VariableName>g_%(Filename)</VariableName>
    <ObjectFileOutput></ObjectFileOutput>
    <AdditionalIncludeDirectories>$(ProjectDir)Shaders;%(AdditionalIncludeDirectories)</AdditionalIncludeDirectories>
    <AdditionalOptions>/O3 %(AdditionalOptions)</AdditionalOptions>
  </FxCompile>
  ```
  - Note: Explicitly passing `/O3` preserves current `D3DCOMPILE_OPTIMIZATION_LEVEL3` behavior (MSBuild Release default is `/O1`).
  - Add `$(IntDir)Shaders;` to `<ClCompile><AdditionalIncludeDirectories>`.
  - Confirmed `ccache` safe: `FxCompile` runs before `ClCompile`, `CLToolPath` only wraps `cl.exe`, and `ci.yml:144` already sets `CCACHE_SLOPPINESS=time_macros,include_file_mtime,include_file_ctime`.
- Update [`GpuComputeContext.cpp`](../../MandelbrotViewer/GpuComputeContext.cpp#L39-L100):
  - Remove `#include <d3dcompiler.h>`, `#pragma comment(lib, "d3dcompiler.lib")`, and `D3DCompile` bytecode cache.
  - Replace `GetShaderSpec` with a static `constexpr ShaderBytecodeSpan kPrebuiltShaders[21]` table referencing `g_ShallowPrimary`, ..., `g_PostShutterMotionBlur`.
  - `EnsureShader(id)` simply calls `device->CreateComputeShader(span.data, span.size, nullptr, &shaders[idx])` (<0.1 ms, zero runtime HLSL compilation!).
  - Make `GpuFractalSolver::PrecompileShaders` a clean no-op (keeps `GpuTests.cpp:1891,1978` passing without breaking API).
  - Remove `MainWindow::StartShaderWarmup()` / `m_shaderWarmupThread` / `m_shaderWarmupCancel` (`MainWindow.xaml.h:277-279`, `MainWindow.xaml.cpp:360,371,374-396,646`, `MainWindow.Navigation.cpp:92`).

---

#### [MODIFY] `GpuFractalSolverImpl.h`, `GpuComputeContext.cpp`, `GpuSolverPrep.cpp`, `GpuFractalSolver.cpp`, `GpuMoviePipeline.cpp`
- Decompose 80+-field [`GpuFractalSolver::Impl`](../../MandelbrotViewer/GpuFractalSolverImpl.h#L51-L374) into 4 cohesive sub-structs:
  1. `GpuDeviceContext` (device/context/mutex/atomic `available`/21 shader handles/shared `constantBuffer`/`indirectArgs`/`blaMeta` + `CheckDeviceLost`, `EnsureShader`, `UploadBufferDiscard`, `ReadbackBuffer`, `UnbindComputeResources`)
  2. `GpuBufferPool` (all per-frame/per-band UAV/SRV/staging buffers + 8 host staging vectors + `EnsureBufferImpl` typed wrappers)
  3. `GpuPerturbResources` (orbit/BLA/column-coord buffers + cache keys + `blaBuilder` + `SyncReferenceAndBla` + `PrepareModeAndCoords`)
  4. `GpuMovieFrameState` (LUT/CDF buffers + FNV hash caches, `accumPixels`, `movieFullFrameAccum`, `movieShutterBlur`, `movieFrameWidth/Height`, batch-limit settings)
- Split 510-LOC [`GpuFractalSolver::TryCompute`](../../MandelbrotViewer/GpuFractalSolver.cpp#L192-L701) into:
  - `TryCompute(...)` (63 LOC: entry validation, `maxIter == 0`, `PrepareModeAndCoords`, dispatch router)
  - `TryComputeSingleSyncInteractive(...)` (203 LOC: `<= 4M` pixels single-sync path)
  - `TryComputeChunkedLargeFrame(...)` (239 LOC: `> 4M` pixels chunked primary + tiled subpixel path)

---

### Workstream 3C — Physical `MandelbrotCore/` Separation & Core Monolith Decomposition

**Goal**: Physically isolate pure C++ core from WinUI/XAML, eliminate 37 duplicate `<ClInclude>` entries, and break up the 6 largest core monoliths (including remaining `M13` Console ASCII edge-case bugs).

---

#### [MOVE] 68 Pure Core Files (`MandelbrotViewer/*` → `MandelbrotCore/*`)
Execute as a dedicated **pure `git mv` commit** (before any edits in PR 3C) to preserve `git log --follow`:
- Move all 37 core `.h` and 31 core `.cpp` files (minus any deleted shader `.cpp`/`.h` from 3B, plus `Shaders/` directory).
- Delete dead [`FrameTiming.h`](../../MandelbrotViewer/FrameTiming.h) if still unreferenced.
- Update project files:
  - [`MandelbrotCore/MandelbrotCore.vcxproj`](../../MandelbrotCore/MandelbrotCore.vcxproj):
    - Line 83 `<AdditionalIncludeDirectories>`: `$(ProjectDir);$(IntDir)Shaders;%(AdditionalIncludeDirectories)` (remove `..\MandelbrotViewer`).
    - Lines 107-176: drop `..\MandelbrotViewer\` prefix from all `<ClInclude>` / `<ClCompile>` entries.
    - Add `MandelbrotCore/MandelbrotCore.vcxproj.filters` grouped by subsystem (`Core/`, `Solvers/`, `Gpu/`, `Shaders/`, `Movie/`, `Cli/`, `Ascii/`).
  - [`MandelbrotViewer/MandelbrotViewer.vcxproj`](../../MandelbrotViewer/MandelbrotViewer.vcxproj):
    - Line 118 `<AdditionalIncludeDirectories>`: add `$(ProjectDir)..\MandelbrotCore;`.
    - Lines 182-218: delete all 37 duplicated `<ClInclude>` core headers (WinUI project now contains ONLY its 4 WinUI headers + 8 authored `.cpp` + XAML/IDL/resources).
  - [`MandelbrotViewer.Tests/MandelbrotViewer.Tests.vcxproj`](../../MandelbrotViewer.Tests/MandelbrotViewer.Tests.vcxproj):
    - Line 84 `<AdditionalIncludeDirectories>`: replace `$(ProjectDir)..\MandelbrotViewer` with `$(ProjectDir)..\MandelbrotCore` (guarantees tests can never accidentally depend on WinUI headers!).
  - [`.github/workflows/release.yml`](../../.github/workflows/release.yml#L9-L16): ensure `MandelbrotCore/**` is included in `pull_request.paths` if appropriate.

---

#### [SPLIT] `ConsoleAscii.cpp` (1,782 LOC) → 4 Focused Modules + M13 Fixes
| New File | Extracted From | Responsibility |
|---|---|---|
| `ConsoleTerminal.h` / `.cpp` | `ConsoleAscii.cpp:123-445` | `QueryRealTerminalSize`, `ScopedTerminalSession` (Win32 + POSIX), `MapAsciiCharToKeyAction`, `ComputeHudRowCount`, `ResolveColorMode` |
| `AsciiRasterizer.h` / `.cpp` | `ConsoleAscii.cpp:33-121, 448-947` | Charsets, `RgbToAnsi256`, tent-filter downsampling, `RenderAsciiFrameStabilized`, `RenderAsciiFrame` (reuse `detail::WideToAsciiLossy` from `ViewStateJson.h` instead of duplicating!) |
| `ConsoleAsciiSession.cpp` | `ConsoleAscii.cpp:949-1456` | HUD formatters + `ConsoleAsciiSession` navigation/auto-zoom state machine |
| `ConsoleAscii.cpp` (~330 LOC) | `ConsoleAscii.cpp:1458-1781` | Thin `RunConsoleAsciiCli` event loop |

**M13 Fixes Folded Into This Split**:
- Add `temporalState->config.coloringMode == currentConfig.coloringMode` to temporal reprojection compatibility check (`:715-727`).
- Widen `AsciiCellHistory::rampIdx` (`ConsoleAscii.h:150`) from `uint8_t` to `uint16_t` (or cap `IsValidAsciiCharset` length to `<= 256` with explicit validation).
- Fix tent-filter mixed up/downsample axes (`:604-674`) so every output cell samples at least 1 input pixel even when one axis upsamples and the other downsamples.
- Emit `\x1b[J` (clear to end of screen) after interactive frame redraw (`:1602-1658`) so shrinking HUD/terminal never leaves stale bottom lines.
- Fix `ConsoleAsciiSession::ResetView` (`:1435-1451`) to clear `m_autoTarget` and sync iterations on `NextFractal` (`:1364-1374`).
- Fix POSIX `PollKey` (`:383-402`) to buffer multi-byte reads and recognize SS3 arrow sequences (`\x1bOA`–`D`) instead of mapping them to `Quit`.
- Use `detail::Utf8ToWide` (from `ViewStateJson.h`) for exception error reporting (`:1753-1760`) instead of lossy `char -> wchar_t`.

---

#### [SPLIT] `MovieCliParser.cpp` (1,275 LOC), `MovieFrameRenderer.cpp` (843 LOC), `DeepReferenceCache.cpp` (685 LOC), `MovieWriter.cpp` (687 LOC), `MovieExport.cpp` (456 LOC)
1. **`MovieCliParser.cpp`**:
   - Extract `struct ParsedCliFlags` replacing the 46 local `std::optional`s (`lines 208-263`).
   - Extract reusable `CliArgReader` helpers (`ReadBoundDouble`, `ReadBoundInt`, `ReadRequiredString`) and decompose `ParseMovieCli` (1,084 LOC) into 5 clean functions: `TokenizeFlags`, `ValidateFlagCombinations`, `ResolveSharedViewState`, `BuildImageOptions`, `BuildConsoleAsciiOptions`, `BuildMovieOptions`.
   - Convert `CliParseResult` mode payloads to `std::variant<std::monostate, MovieCliOptions, ImageCliOptions, ConsoleAsciiOptions>` (or retain thin compatibility accessors if test churn is too large).
2. **`MovieFrameRenderer.cpp` + `ImageExport.cpp` (7 duplicated band loops → 1 helper)**:
   - Extract `HorizontalBandSlice` + `MakeBandCamera(const FractalConfig& fullCam, const BigFloat& step, int fullH, int globalY, int visibleRows, int topHalo, int bottomHalo)` and `RenderBandedRect(...)`.
   - Eliminates 5 near-identical loops in `MovieFrameRenderer.cpp` (`:285-333`, `:419-464`, `:503-541`, `:613-639`, `:672-703`) and 2 in `ImageExport.cpp` (`:489-522`, `:551-587`), plus unifies pyramid pixel-cost estimation between `MovieZoomPyramid.cpp:371-383` and `MovieExport.cpp:258-267`.
3. **`DeepReferenceCache.cpp`**:
   - Decompose 587-LOC `Ensure()` (`:98-684`) into private methods: `StepBigFloatOrbit`, `TryReuseOrExtendOrbit`, `ComputeInitialReferenceOrbit`, `SearchBestCandidate8x8`, and `EnsureBlaTable`.
4. **`MovieWriter.cpp` & `MovieExport.cpp`**:
   - Split `MovieWriter.cpp` into `MfEncoderSession` (MFT discovery/negotiation/event-loop) + `MovieWriter` (NV12 conversion + Annex-B→MP4 bridge) + codec descriptor table replacing binary `codec == MovieCodec::Hevc ? ... : ...` checks.
   - Split `MovieExport.cpp` `Run()` (`:58-455`) by extracting `AsyncFrameEncoderQueue` (`:94-191`), `RenderZoomPyramidMovie` (`:193-388`), and `ScopedStagingFile` (shared with `ImageExport.cpp`), and reuse `detail::Utf8ToWide` for exception text.

---

### Workstream 3D — `MainWindow` Controller Extraction & UI Hardening (`M10`)

**Goal**: Break up the 3,213-LOC `MainWindow` god class (83 fields, 120 methods) into cohesive controllers and fix all 6 remaining UI correctness/accessibility bugs (`M10`).

---

#### [NEW] UI Controller Modules (`MandelbrotViewer/`) & [MODIFY] `MainWindow.xaml.h` / `MainWindow.*.cpp`

| New Controller / Helper | Owns Fields (`MainWindow.xaml.h`) | Replaces / Absorbs |
|---|---|---|
| `ViewportInteractionHelper.h` / `.cpp` | Drag state (`:281-286`) | Deduplicates Main (`MainWindow.Navigation.cpp:275-362`) & Julia (`MainWindow.Julia.cpp:367-428`) drag, wheel, double-tap, center-zoom, and DIP↔physical-pixel scaling; centralizes `UploadPixelsToWriteableBitmap` (currently duplicated 5× via raw `IBufferByteAccess`). |
| `ZoomAnimationController.h` / `.cpp` | `:232-239, 246, 256, 258, 263-275, 302-303` | `OnZoomRendering`, `StartZoomAnimation`, `StopZoomAnimation`, `PickAndApplyRandomTarget`, `SyncTargetInputsFromCenter`, `SetZoomDirection` |
| `JuliaCompanionController.h` / `.cpp` | `:209-229` | Entire `MainWindow.Julia.cpp` (449 LOC: companion panel, tour timer, marker projection, export/copy) |
| `PaletteEditorController.h` / `.cpp` | `:230, 254-255, 259-261, 304-309` | Entire `MainWindow.Palette.cpp` (278 LOC) + `GetLiveColorRequest` |
| `ExportDialogController.h` / `.cpp` | `:153-163, 301` | Unifies `MainWindow.Export.cpp` (566 LOC) & `MainWindow.Movie.cpp` (349 LOC): shared `IFileSaveDialog` COM picker helper, shared `FormatTenthsTimecode`, shared `ContentDialog` theme-sync revoker, shared progress overlay & preview upload |

#### Concrete `M10` UI Fixes Included in Workstream 3D
1. **`ThemePresetComboBox` custom-state sync** (`MainWindow.Palette.cpp:203-277`, `MainWindow.xaml.cpp:424-430`): Add a `"Custom Palette"` entry (or select it whenever stops are added/removed/edited) so re-selecting the previous built-in preset fires `SelectionChanged` and reverts properly.
2. **Stop `%` & RGB rounding** (`MainWindow.Palette.cpp:154, 242, 254-256`): Replace `static_cast<int>(pos * 100.0f)` and `static_cast<uint8_t>(slider.Value())` with `static_cast<int>(std::lround(pos * 100.0f))` and `static_cast<uint8_t>(std::lround(...))`.
3. **High Contrast compliance** (`MainWindow.xaml.cpp:75-80, 113-135, 153`): When `m_accessibilitySettings.HighContrast()` is true, always use `ElementTheme::Default` regardless of `AppTheme::Light`/`Dark`; update `UpdatePlayStopVisual` to resolve existing `{ThemeResource PlayActionForegroundBrush}` / `StopActionForegroundBrush` (`MainWindow.xaml:369,376`) instead of hardcoded RGB `SolidColorBrush`es.
4. **HiDPI `RasterizationScale`** (`MainWindow.xaml.cpp:501-502`, `MainWindow.Julia.cpp:284-285`): Subscribe to `XamlRoot().Changed` and compute physical bitmap dimensions `std::lround(dipWidth * scale)` × `std::lround(dipHeight * scale)` while converting pointer coordinates cleanly inside `ViewportInteractionHelper`.
5. **Exception-safe export state guards** (`MainWindow.Export.cpp:81-84, 442-452`, `MainWindow.Movie.cpp:39-41, 271-278`): Wrap `m_imageExporting` and `m_movieSetup` flags in a RAII `ScopeExit` guard and add `catch (const std::exception&)` / `catch (...)` inside `IAsyncAction` handlers so UI buttons never lock up or crash on unexpected exceptions.
6. **`PrimaryButtonClick` auto-revoke** (`MainWindow.Export.cpp:273, 318-319`, `MainWindow.Movie.cpp:179, 225-226`): Replace manual token registration/unregistration with `auto clickRevoker = dialog.PrimaryButtonClick(winrt::auto_revoke, ...);` so throwing/canceled `co_await dialog.ShowAsync()` cannot leave dangling `[&]` lambdas subscribed.

---

## Verification Plan

### Automated Tests
Run after **every** workstream PR (both x64 and ARM64 via Windows CI; local VS Developer Command Prompt if on Windows):
```powershell
# Build full solution (Release + Debug sanity check)
msbuild MandelbrotViewer.sln /p:Configuration=Release /p:Platform=x64 /m
msbuild MandelbrotViewer.sln /p:Configuration=Release /p:Platform=ARM64 /m

# Execute full unit test suite (must report 0 failures)
.\x64\Release\MandelbrotViewer.Tests.exe
```

**New & Updated Unit Tests Required per Workstream**:
- **PR 3A**:
  - `ColorThemeTests.cpp`: `NaN`/`+Inf`/`-Inf` inputs to `HeightFromIter`, `MapIterationToPhase`, `ColorIteration`, `ColorAtPhase`, and `Recolor` produce finite BGRA output without UB; `EncodeTrapPotential` round-trips `MapIterationToPhase` via shared `kPhaseLogScale`/`kPhaseInvKnee`.
  - `MovieCliTests.cpp`: `SerializeViewState` escapes quotes/backslashes/control chars, rejects/sanitizes non-finite inputs, and round-trips through `ApplyViewStateJson(ViewState&)`.
  - `ViewportAndExploreTests.cpp` / `FramePresentationTests.cpp`: `ViewportTransform` pixel-center vs. canvas-point round-trips; guard-band frames at `zoom == MinZoom` (`frame.zoom < MinZoom`) match exact unclipped coordinates without 20% scale distortion (`M7`); `PickInterestingTarget` handles `juliaSet == true`.
  - `FractalCatalogTests` (in `MandelbrotEngineTests.cpp`): verify every `FractalType` has a valid `FractalDescriptor`, aliases parse uniquely, and `PresetThemeDescriptor` covers all non-Custom presets.
- **PR 3B**:
  - Zero-regression bit/pixel parity across all existing `GpuTests.cpp` (Shallow, PerturbLds, PerturbLdsBla, DeepExp, MovieFused, SinglePassSkipRect, Interactive, AbortedMovieFrame) comparing precompiled `.hlsl` DXBC output against CPU reference tolerances.
  - Verify `MandelbrotViewer.exe` / `MandelbrotViewer.Tests.exe` import table no longer imports `d3dcompiler_47.dll` (`dumpbin /imports`).
  - Verify ARM64 Release CI build compiles all 21 `<FxCompile>` shaders cleanly without `ccache` or SDK path failures.
- **PR 3C**:
  - Verify `MandelbrotViewer.Tests` compiles cleanly with ONLY `MandelbrotCore` on its include path (no `MandelbrotViewer/` include dir).
  - `ConsoleAsciiTests.cpp`: add tests for `coloringMode` change invalidating temporal history, custom charset >256 chars without `uint8_t` truncation, mixed up/downsample tent filter (no blank rows/cols), `ZoomInStep`/`ZoomOutStep` zero-drift center preservation, and POSIX SS3 arrow-key parsing (`\x1bOA`–`D`).
  - `MovieTests.cpp` / `ImageExportTests.cpp`: verify unified `HorizontalBandSlice` / `RenderBandedRect` produces bit-identical output to single-band rendering across 1-band, multi-band, sub-rect, and halo-clamped cases.
- **PR 3D**:
  - Full CI build of `MandelbrotViewer.vcxproj` (WinUI 3 XAML + C++/WinRT) on x64 and ARM64 + MSIX packaging check (`release.yml` PR validation).

### Manual Verification (Windows Desktop — Workstream 3D)
1. **HiDPI (150% / 200% display scaling)**: Resize window, drag-pan, mouse-wheel zoom, double-click zoom, and Julia companion marker click; confirm sharp native-DPI rendering and exact cursor lock under zoom/pan.
2. **Windows High Contrast mode**: Toggle High Contrast theme on/off while app is set to Light, Dark, and System; confirm UI respects High Contrast and Play/Stop icons stay legible.
3. **Custom Palette editor**: Pick a preset (e.g., `Electric Blue`), drag/add/edit a stop (confirm `%` matches rounded slider value and dropdown switches to `Custom Palette`), then re-select `Electric Blue` and verify stops revert cleanly.
4. **Startup & Export dialogs**: Confirm instant GPU first-frame without startup shader compile stutter; open Image Export and Movie Export dialogs, test Cancel/Esc and invalid inputs, confirm buttons remain responsive afterward.
