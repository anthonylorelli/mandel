# Feature Ideas — `anthonylorelli/mandel`

Backlog of candidate features and architectural enhancements for `MandelbrotViewer`, grounded in the current WinUI 3 / DirectCompute / C++20 codebase (including PR #73 config round-trip & navigation history, plus Features 1.2 & 4.3 persistent user library and perceptual/external palette tooling).

---

## Current Architecture Baseline

- **Core Library (`MandelbrotCore`)**: C++20 static library shared by the GUI app (`MandelbrotViewer`), CLI console launcher (`MandelbrotViewer.Cli` → `MandelbrotViewer.com`), and unit tests (`255` tests in `MandelbrotViewer.Tests`).
- **Supported Fractals (8)**: Mandelbrot, Burning Ship, Tricorn, Celtic, Buffalo, Cubic Multibrot, Phoenix, Newton ($z^3 - 1 = 0$), driven by unified descriptor tables (`MandelbrotCore/FractalCatalog.h/.cpp`).
- **Compute Backends**:
  - **DirectCompute HLSL (`MandelbrotCore/Shaders/*.hlsl`, `*.hlsli`)**: Build-time FXC-precompiled shaders (`Shallow*`, `Lds*`, `LdsBla*` + multi-pass `Stage0`/`Resume`, `DeepExp*` + multi-pass `Stage0`/`Resume`, and fused `Post*` / `GpuMoviePipeline`), orchestrated by `GpuComputeContext.cpp`, `GpuFractalSolver.cpp`, `GpuSolverPrep.cpp`, and `GpuMandelbrotBla.cpp` with automatic device-lost recovery.
  - **CPU & High Precision**: x64 AVX2/AVX-512 & ARM64 NEON SIMD (`MandelbrotSimd.h`), CPU deep perturbation + guarded BLA (`MandelbrotBla.h`, `DeepZoomSolver.cpp`, `DeepReferenceCache.cpp`), and arbitrary-precision 1088-bit `BigFloat` (`HighPrecision.h`).
- **Coloring & Effects**: Continuous smooth potential, **Exterior Distance Estimation (DEM)** (holomorphic derivative + exact 2×2 real Jacobian for Burning Ship/Tricorn/Celtic/Buffalo with canonical-1024px resolution-independent scale), **Orthogonal Interior Coloring** (`Solid`, `Atom-Domain (Period)`, `Orbit Trap (Min |z|)`, and conformal `Interior Distance` + Julia Koenigs/Böttcher distance), Orbit Traps (`Point`, `Cross`, `Ring`), Stripe Average, Auto-Contrast Histogram Equalization (`HistogramCdf`), domain-isolated 3D Directional Relief Lighting (Sobel), 8 preset themes with swatch previews, **sRGB / OKLab / OKLCh** gradient interpolation, IQ cosine presets & OKLCh harmonious palette randomizer (`PaletteTools.h/.cpp`), external `.map`/`.ugr`/`.kfr` palette import, custom gradient stop editor (`PaletteEditorController`), live 40 FPS palette cycling, and unified `PaletteSettings`.
- **UI & Exploration**: Modular WinUI 3 controllers (`PaletteEditorController`, `ZoomAnimationController`, `JuliaCompanionController`, `ExportDialogController`, `UserLibraryController`, `ViewportInteractionHelper`, `MainWindow.Navigation.cpp`), persistent `%LOCALAPPDATA%\MandelbrotViewer\` bookmarks & custom palette library (`UserLibrary.h/.cpp`), Back/Forward viewport navigation history (`NavigationHistory.h/.cpp`), PNG embedded metadata & JSON config import/drag-and-drop (`PngMetadata.h/.cpp`), unified `ViewportTransform` & `FramePresentation`, side-by-side Julia companion (Mandelbrot & Burning Ship) + random Julia tour (`JuliaTour.h`), and VSync-paced live zoom animation + auto-pick target (`AutoExplore.cpp`).
- **Export, Video & CLI**: Hardware-accelerated (with software fallback) Media Foundation **H.264 / HEVC** MP4 zoom movies up to 8K (`MfEncoderSession.cpp`, `MovieWriter.cpp`, `Mp4Muxer.cpp`, `VideoBitstream.cpp`, `MovieExport.cpp`, `MovieZoomPyramid.cpp`, `MovieZoomResampler.cpp`) with BT.709 color metadata and `co64` offsets; streaming banded PNG stills up to 16K UHD with embedded `iTXt` ViewState metadata (`ImageExport.cpp`, `BandRenderer.h`, `PngMetadata.cpp`); headless CLI (`--export-image`, `--export-movie`, `--ascii`, `--config <json|png>`, `--palette-file`, `--interpolation`, `--coloring dem`, `--interior <style>`) with modular console renderer (`ConsoleAscii.cpp`, `ConsoleAsciiSession.cpp`, `AsciiRasterizer.cpp`, `ConsoleTerminal.cpp`); and `SerializeViewState` / `ApplyViewStateJson` JSON support (`ViewState.h`, `ViewStateJson.cpp`, `SimpleJson.h`).

---

## 1. Import, Persistence & Shareability

### 1.1 GUI Config Import & PNG Embedded Metadata Round-Trip — ✅ Implemented
- **Shipped (PR #73)**: Exported PNGs embed `ViewState` JSON via standard PNG `iTXt` chunks (`MandelbrotCore/PngMetadata.h/.cpp`), GUI supports Paste Config (`Ctrl+V`), Import File (`Ctrl+O`), and drag-and-drop for `.json` and exported `.png` files (`ExportDialogController`, `MainWindow::ApplyImportedViewState`), and CLI `--config` accepts exported `.png` files directly.

### 1.2 Persistent User Bookmarks & Custom Palette Library — ✅ Implemented
- **Shipped (PR #77)**: Users can save (`Ctrl+D`), rename, reorder, delete, and import/export portable JSON bundles of named **bookmarks** (with optional palette/lighting capture) and **custom color palettes**, atomically persisted in `%LOCALAPPDATA%\MandelbrotViewer\` (`MandelbrotCore/UserLibrary.h/.cpp`, `MandelbrotViewer/UserLibraryController.h/.cpp`). Saved bookmarks appear above built-in landmarks for the active fractal (`★ Name`), and saved palettes appear with gradient thumbnail swatches inside `ThemePresetComboBox`.

### 1.3 Viewport Navigation History (Back / Forward) — ✅ Implemented
- **Shipped (PR #73)**: Bounded navigation stack (`MandelbrotCore/NavigationHistory.h/.cpp`) of `(fractal, center, zoom, julia)` snapshots with zoom coalescing, HUD toolbar Back/Forward buttons, `Alt+Left` / `Alt+Right` shortcuts, and mouse `XButton1` / `XButton2` support.

---

## 2. Fractals, Math & Deep-Zoom Engine

### 2.1 Distance Estimation (DEM) & Interior Coloring Modes — ✅ Implemented
- **Shipped**:
  - **Exterior Distance Estimator (DEM)**: Overflow-free analytic complex derivative (Mandelbrot, Cubic Multibrot, Phoenix, Mandelbrot Julia) and exact 2×2 real Jacobian directional gradient (Burning Ship, Tricorn, Celtic, Buffalo, Burning Ship Julia) across CPU shallow, CPU deep/extended-exponent perturbation, and DirectCompute HLSL (`Shallow` + `PerturbLds`), with canonical-1024px resolution-independent scale (`ComputeDemLogRefStep`, propagated by `MakeSubRectCamera` for seam-free 16K/8K bands) and automatic 3D relief height coupling.
  - **Orthogonal Interior Coloring (`InteriorColoringMode`)**: Single-float three-zone encoding (`v <= -2.0f`) supporting `Solid`, `Atom-Domain (Period)`, `Orbit Trap (Min |z|)`, and conformal `Interior Distance` ($1 - |\mu|$ cycle multiplier + Julia Koenigs/Böttcher smooth distance), with full-vibrancy palette mapping, domain-isolated Sobel 3D lighting (zero coastline cliff halo), 4× AA interior edge refinement, JSON/PNG/bookmark persistence, CLI `--coloring dem` / `--interior <style>`, and GUI `Exterior Coloring Style` / `Interior Coloring Style` selectors (synced with Julia companion).

### 2.2 Viewport Rotation (Camera Angle & Rotational Movies)
- **Idea**: Add a continuous camera rotation angle (`0°–360°`, `Q`/`E` or `Ctrl+Wheel` or slider) for framing compositions, plus optional smooth rotation interpolation during zoom movies and `--rotation <deg>` CLI support.
- **Why it fits**: Many Burning Ship, Seahorse, and spiral compositions look far better rotated (e.g., portrait/diagonal posters at 4K/8K/16K). `ViewportTransform.h` now centralizes screen↔complex coordinate mapping, though GPU and SIMD paths still use separable axis-aligned `ColCoords`/`RowCoords` buffers and will need 2D affine basis vectors `(dx, dy)`.
- **Touchpoints**: `MandelbrotCore/FractalConfig.h`, `MandelbrotCore/ViewportTransform.h`, `MandelbrotCore/ViewportNavigation.cpp`, `MandelbrotCore/PixelSampling.h`, `MandelbrotCore/MandelbrotEngine.cpp`, `MandelbrotCore/MandelbrotSimd.h`, `MandelbrotCore/GpuSolverPrep.cpp`, `MandelbrotCore/Shaders/ShallowCommon.hlsli`, `MandelbrotCore/MoviePlan.h/.cpp`, `MandelbrotCore/MovieCliParser.cpp`, `MandelbrotViewer/MainWindow.Navigation.cpp`.
- **Scope**: Medium–Large.

### 2.3 Expanded Fractal Families & Parameterized Formulas
- **Idea**:
  - **Generalized Multibrot** ($z^d + c$) with an interactive exponent slider ($d \in [1.5, 8.0]$, including fractional powers).
  - **Nova Fractal** ($z_{n+1} = z_n - R \frac{z_n^p - 1}{p z_n^{p-1}} + c$) with relaxation $R$ and degree $p$.
  - **Generalized Newton** ($z^p - 1 = 0$ for configurable $p \in [3, 8]$).
  - **Magnet Type I / II** or **Spider / Manowar** formulas, plus expanding **Julia Companion** support (`supportsJulia`) beyond Mandelbrot and Burning Ship to Tricorn, Celtic, Buffalo, and Cubic Multibrot.
- **Why it fits**: `FractalDescriptor` in `FractalCatalog.h/.cpp`, `FractalFormulas.h`, `JuliaView.h`, and `Shaders/ShallowCommon.hlsli` already abstract formula capabilities cleanly via `FractalType`.
- **Touchpoints**: `MandelbrotCore/FractalCatalog.h/.cpp`, `MandelbrotCore/FractalConfig.h`, `MandelbrotCore/FractalFormulas.h`, `MandelbrotCore/JuliaView.h`, `MandelbrotCore/JuliaSolver.cpp`, `MandelbrotCore/Shaders/ShallowCommon.hlsli`, `MandelbrotViewer/MainWindow.xaml`.
- **Scope**: Medium.

### 2.4 Ultra-Deep GPU Perturbation + BLA Expansion
- **Idea**: Extend `PerturbDeepExp` / `PerturbLds` shaders and `GpuMandelbrotBla` beyond escape-time Mandelbrot to support:
  - **Orbit Trap & Stripe Average** in `DeepExp` mode (currently gated by `!NeedsGpuDeepExp(zoom, width)` in `GpuComputeContext.cpp`, i.e. `zoom >= 1e22` or pixel step `< 1e-26`),
  - **Deep Julia Sets** on GPU (currently fall back to CPU for `zoom >= GpuPerturbationThreshold` (`16.0`)), and
  - **Deep Non-Mandelbrot GPU Perturbation & Abs-Folding BLA**: extend Tricorn past `kGpuTricornMaxZoom` (`1e20`), Burning Ship & Buffalo past `DeepZoomThreshold` (`1e11`), and add GPU perturbation for Celtic / Cubic Multibrot / Phoenix.
- **Why it fits**: Eliminates slow CPU fallback when exporting 4K/8K/16K stills or movies of ultra-deep non-Mandelbrot, Julia, or orbit-trap views.
- **Touchpoints**: `MandelbrotCore/GpuComputeContext.cpp`, `MandelbrotCore/GpuSolverTypes.h`, `MandelbrotCore/GpuSolverPrep.cpp`, `MandelbrotCore/GpuMandelbrotBla.h/.cpp`, `MandelbrotCore/Shaders/PerturbDeepExpCommon.hlsli`, `MandelbrotCore/Shaders/DeepExp*.hlsl`, `MandelbrotCore/DeepZoomSolver.cpp`, `MandelbrotCore/FractalCatalog.cpp`.
- **Scope**: Large.

---

## 3. Export, Video & Rendering Pipeline

### 3.1 16-bit PNG / HDR Still Export
- **Idea**: Add an optional **16-bit per channel PNG** (`GUID_WICPixelFormat48bppRGB` / `64bppBGRA`) output mode for high-res still exports (GUI checkbox + `--bit-depth 16` CLI flag) using high-precision floating-point/16-bit palette evaluation before quantization.
- **Why it fits**: Eliminates subtle 8-bit gradient banding on large smooth skies and dark ramps in 8K/16K print posters.
- **Touchpoints**: `MandelbrotCore/ColorTheme.h/.cpp`, `MandelbrotCore/ImageExport.h/.cpp` (`StreamingPngWriter`), `MandelbrotCore/BandRenderer.h`, `MandelbrotViewer/ExportDialogController.cpp`, `MandelbrotCore/MovieCliParser.cpp`.
- **Scope**: Medium.

### 3.2 Julia Tour & Multi-Keyframe Camera Path Movie Export
- **Idea**:
  - **Export Julia Morph Movie**: Render a `JuliaTour` parameter sweep (or user-defined start $c_0 \to$ end $c_1$ curve) directly to MP4 (GUI + `--export-movie --julia-tour` CLI).
  - **Multi-Keyframe Camera Timeline**: Let users drop 2+ waypoints (with different centers, zooms, palettes, or Julia parameters) and export a smooth Catmull-Rom / log-zoom interpolated fly-through movie.
- **Why it fits**: Reuses `MovieExporter`, `MovieWriter`, `GpuMoviePipeline`, and `JuliaTour.h` with a new camera/parameter path evaluator.
- **Touchpoints**: `MandelbrotCore/MoviePlan.h/.cpp`, `MandelbrotCore/MovieFrameRenderer.cpp`, `MandelbrotCore/JuliaTour.h`, `MandelbrotViewer/ExportDialogController.cpp`, `MandelbrotViewer/JuliaCompanionController.cpp`, `MandelbrotCore/MovieCliParser.cpp`.
- **Scope**: Medium–Large.

### 3.3 Batch Render Queue (CLI Manifest & GUI Queue)
- **Idea**: Add `--export-batch <jobs.json>` CLI mode (and optionally a lightweight GUI render queue) to render a sequence of still images or movies unattended (e.g., render the same view across 5 palettes, or export an entire bookmark gallery at 4K/8K overnight) with resumable skip-if-exists support.
- **Why it fits**: Builds directly on `ImageExporter`, `MovieExporter`, and `ViewStateJson` with minimal new rendering code.
- **Touchpoints**: `MandelbrotCore/MovieCli.h/.cpp`, `MandelbrotCore/MovieCliParser.cpp`, `MandelbrotCore/ImageExport.h`, `MandelbrotCore/MovieExport.h`, `MandelbrotCore/ViewStateJson.h`.
- **Scope**: Small–Medium.

### 3.4 Video Encoding Quality Controls, 10-bit HEVC / AV1 & Image Sequence Export
- **Idea**: Expose configurable **bitrate / quality presets** (e.g., Web / High / Archival or custom Mbps/QP), optional **10-bit HEVC (Main10)** or **AV1** Media Foundation encoding where supported by hardware, and a lossless **PNG frame-sequence export** mode for external compositors / FFmpeg mastering.
- **Why it fits**: `MfEncoderSession` already negotiates H.264 and HEVC Media Foundation MFTs with descriptor-driven bitstream muxing (`Mp4Muxer.cpp`, `VideoBitstream.cpp`), but bitrates are currently auto-selected with no user-facing quality control or 10-bit/sequence option.
- **Touchpoints**: `MandelbrotCore/MoviePlan.h/.cpp`, `MandelbrotCore/MfEncoderSession.h/.cpp`, `MandelbrotCore/Mp4Muxer.h/.cpp`, `MandelbrotCore/VideoBitstream.h/.cpp`, `MandelbrotCore/MovieCliParser.cpp`, `MandelbrotViewer/ExportDialogController.cpp`.
- **Scope**: Medium.

---

## 4. Interactive Exploration & Visualization

### 4.1 Live Orbit & Period Inspector Overlay
- **Idea**: Optional toggleable overlay that traces the complex iteration path $z_0 \to z_1 \to z_2 \dots$ live under the mouse cursor (with vector lines/dots), displays detected **cycle period** for interior points, and highlights escape behavior.
- **Why it fits**: High educational and visual appeal; leverages WinUI 3 canvas/overlay compositing and `ViewportTransform` on top of the existing viewport without touching the main fractal compute loop.
- **Touchpoints**: `MandelbrotCore/FractalFormulas.h`, `MandelbrotCore/ViewportTransform.h`, `MandelbrotViewer/MainWindow.xaml`, `MandelbrotViewer/MainWindow.Navigation.cpp`.
- **Scope**: Small–Medium.

### 4.2 Deep-Zoom Minimap / Overview Inset
- **Idea**: Show a small, toggleable picture-in-picture overview map in a corner when zoomed past e.g. $10\times$, marking the current viewport location/reticle (and optionally a log-zoom breadcrumb trail) so users never lose orientation inside deep spirals.
- **Why it fits**: Reuses the floating picture-in-picture layout pattern already built for the Julia tour reference inset in `JuliaCompanionController.cpp`.
- **Touchpoints**: `MandelbrotViewer/MainWindow.xaml`, `MandelbrotViewer/MainWindow.xaml.cpp`, `MandelbrotViewer/JuliaCompanionController.cpp`, `MandelbrotCore/ViewportTransform.h`.
- **Scope**: Small–Medium.

### 4.3 Palette Editor & Coloring Polish — ✅ Implemented
- **Shipped**:
  - **Perceptual Interpolation (`sRGB`, `OKLab`, `OKLCh`)** selector in `ColorTheme` and `PaletteEditorController` (with JSON/PNG/CLI `--interpolation` persistence and gamut-preserving OKLab chroma clamping), sharing the 4096-entry LUT across CPU, GPU, stills, movies, and ASCII.
  - **External Palette Import**: Parses `.map` (Fractint), `.ugr`/`.upr` (Ultra Fractal, including multi-gradient collections), and `.kfr`/`.kfp` (Kalles Fraktaler) via toolbar button, drag-and-drop, palette manager, and CLI `--palette-file`.
  - **Procedural Palette Generator**: 8 curated Inigo Quilez cosine palette presets (in the Custom Gradient Stops expander) and a one-click harmonious OKLCh palette randomizer.

### 4.4 Side-by-Side Comparison Split View
- **Idea**: Add a draggable vertical wipe divider to compare two coloring modes, palettes, smooth vs. 3D lighting, or auto-contrast on/off live over the exact same cached iteration buffer.
- **Why it fits**: Because iteration calculation is already decoupled from 1–2 ms LUT recoloring, a split-view comparison costs almost zero extra compute.
- **Touchpoints**: `MandelbrotCore/ColorTheme.cpp`, `MandelbrotViewer/MainWindow.xaml`, `MandelbrotViewer/PaletteEditorController.h/.cpp`, `MandelbrotViewer/MainWindow.xaml.cpp`.
- **Scope**: Small–Medium.

---

## 5. Desktop Integration, CLI & Power-User Ergonomics

### 5.1 One-Click "Set as Desktop Wallpaper"
- **Idea**: Render the current view at the primary monitor's exact physical resolution (or multi-monitor virtual desktop span) via `ImageExporter`, save to `%LOCALAPPDATA%\MandelbrotViewer\wallpaper.png`, and apply via `SystemParametersInfoW(SPI_SETDESKWALLPAPER, ...)`.
- **Why it fits**: Directly leverages the banded `ImageExporter` and native Win32 desktop integration.
- **Touchpoints**: `MandelbrotViewer/ExportDialogController.h/.cpp`, `MandelbrotViewer/MainWindow.xaml`, `MandelbrotCore/ImageExport.h`.
- **Scope**: Small.

### 5.2 High-Resolution Terminal Modes (Half-Block Unicode & Sixel)
- **Idea**: Extend `--ascii` console mode with:
  - **Unicode Half-Block (`▀`/`▄`) TrueColor mode** (`--charset halfblock`), doubling vertical resolution in Windows Terminal with crisp 24-bit foreground + background pixels, and
  - **Sixel pixel output** (`--sixel`) for native crisp bitmap rendering right inside Sixel-capable terminals (including Windows Terminal).
- **Why it fits**: Drops cleanly into the modular `AsciiRasterizer` / `ConsoleAsciiSession` / `ConsoleTerminal` pipeline alongside the existing TrueColor/256-color/monochrome renderers.
- **Touchpoints**: `MandelbrotCore/AsciiRasterizer.h/.cpp`, `MandelbrotCore/ConsoleAscii.h/.cpp`, `MandelbrotCore/ConsoleAsciiSession.cpp`, `MandelbrotCore/ConsoleTerminal.h/.cpp`, `MandelbrotCore/MovieCliParser.cpp`.
- **Scope**: Small–Medium.

### 5.3 Command Palette (`Ctrl+K`) & Direct Coordinate Jump
- **Idea**: Add a lightweight keyboard-first `Ctrl+K` quick-search overlay to jump to any bookmark, switch fractals/themes/coloring modes, paste coordinates, or trigger exports without opening the sidebar.
- **Why it fits**: Complements the chrome-free `F11` full-screen and `Esc` collapsed-sidebar exploration modes.
- **Touchpoints**: `MandelbrotViewer/MainWindow.xaml`, `MandelbrotViewer/MainWindow.xaml.cpp`, `MandelbrotViewer/MainWindow.Navigation.cpp`, `MandelbrotCore/FractalCatalog.h`.
- **Scope**: Small–Medium.

---

## Suggested Next Sequence

1. **Flagship Rendering Upgrade (`2.1` or `2.2`)**: Distance Estimation (DEM) & Interior Coloring — or Viewport Rotation & Rotational Movies.
2. **Interactive Visualization Polish (`4.1`, `4.2`, or `4.4`)**: Live Orbit & Period Inspector Overlay, Deep-Zoom Minimap Inset, or Side-by-Side Comparison Split View.
3. **Export & Power-User Workflows (`3.1`, `3.3`, or `5.3`)**: 16-bit PNG Still Export, Batch Render Queue (`--export-batch`), or `Ctrl+K` Command Palette.
