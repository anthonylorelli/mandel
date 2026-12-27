# Feature Ideas — Fractal Studio

Backlog of candidate features and architectural enhancements for `FractalStudio`, grounded in the current WinUI 3 / DirectCompute / C++20 codebase (including PR #73 config round-trip & navigation history, PR #77 persistent user library & perceptual/external palette tooling, and PR #78 Distance Estimation & Interior Coloring).

---

## Current Architecture Baseline

- **Core Library (`FractalCore`)**: C++20 static library shared by the GUI app (`FractalStudio`), CLI console launcher (`FractalStudio.Cli` → `FractalStudio.com`), and unit tests (`265` tests in `FractalStudio.Tests`).
- **Supported Fractals (8)**: Mandelbrot, Burning Ship, Tricorn, Celtic, Buffalo, Cubic Multibrot, Phoenix, Newton ($z^3 - 1 = 0$), driven by unified descriptor tables (`FractalCore/FractalCatalog.h/.cpp`).
- **Compute Backends**:
  - **DirectCompute HLSL (`FractalCore/Shaders/*.hlsl`, `*.hlsli`)**: Build-time FXC-precompiled shaders (`Shallow*`, `Lds*`, `LdsBla*` + multi-pass `Stage0`/`Resume`, `DeepExp*` + multi-pass `Stage0`/`Resume`, and fused `Post*` / `GpuMoviePipeline`), orchestrated by `GpuComputeContext.cpp`, `GpuFractalSolver.cpp`, `GpuSolverPrep.cpp`, and `GpuMandelbrotBla.cpp` with automatic device-lost recovery.
  - **CPU & High Precision**: x64 AVX2/AVX-512 & ARM64 NEON SIMD (`MandelbrotSimd.h`), CPU deep perturbation + guarded BLA (`MandelbrotBla.h`, `DeepZoomSolver.cpp`, `DeepReferenceCache.cpp`), and arbitrary-precision 1088-bit `BigFloat` (`HighPrecision.h`).
- **Coloring & Effects**: Continuous smooth potential, **Exterior Distance Estimation (DEM)** (holomorphic derivative + exact 2×2 real Jacobian for Burning Ship/Tricorn/Celtic/Buffalo with canonical-1024px resolution-independent scale), **Orthogonal Interior Coloring** (`Solid`, `Atom-Domain (Period)`, `Orbit Trap (Min |z|)`, and conformal `Interior Distance` + Julia Koenigs/Böttcher distance), Orbit Traps (`Point`, `Cross`, `Ring`), Stripe Average, Auto-Contrast Histogram Equalization (`HistogramCdf`), domain-isolated 3D Directional Relief Lighting (Sobel), 8 preset themes with swatch previews, **sRGB / OKLab / OKLCh** gradient interpolation, IQ cosine presets & OKLCh harmonious palette randomizer (`PaletteTools.h/.cpp`), external `.map`/`.ugr`/`.kfr` palette import, custom gradient stop editor (`PaletteEditorController`), live 40 FPS palette cycling, and unified `PaletteSettings`.
- **UI & Exploration**: Modular WinUI 3 controllers (`PaletteEditorController`, `ZoomAnimationController`, `JuliaCompanionController`, `ExportDialogController`, `UserLibraryController`, `ViewportInteractionHelper`, `MainWindow.Navigation.cpp`), persistent `%LOCALAPPDATA%\FractalStudio\` bookmarks & custom palette library (`UserLibrary.h/.cpp`), Back/Forward viewport navigation history (`NavigationHistory.h/.cpp`), PNG embedded metadata & JSON config import/drag-and-drop (`PngMetadata.h/.cpp`), unified `ViewportTransform` & `FramePresentation`, side-by-side Julia companion (Mandelbrot & Burning Ship) + random Julia tour (`JuliaTour.h`), and VSync-paced live zoom animation + auto-pick target (`AutoExplore.cpp`).
- **Export, Video & CLI**: Hardware-accelerated (with software fallback) Media Foundation **H.264 / HEVC** MP4 zoom movies up to 8K (`MfEncoderSession.cpp`, `MovieWriter.cpp`, `Mp4Muxer.cpp`, `VideoBitstream.cpp`, `MovieExport.cpp`, `MovieZoomPyramid.cpp`, `MovieZoomResampler.cpp`) with BT.709 color metadata and `co64` offsets; streaming banded PNG stills up to 16K UHD with embedded `iTXt` ViewState metadata (`ImageExport.cpp`, `BandRenderer.h`, `PngMetadata.cpp`); headless CLI (`--export-image`, `--export-movie`, `--ascii`, `--config <json|png>`, `--palette-file`, `--interpolation`, `--coloring dem`, `--interior <style>`) with modular console renderer (`ConsoleAscii.cpp`, `ConsoleAsciiSession.cpp`, `AsciiRasterizer.cpp`, `ConsoleTerminal.cpp`); and `SerializeViewState` / `ApplyViewStateJson` JSON support (`ViewState.h`, `ViewStateJson.cpp`, `SimpleJson.h`).

---

## 1. Import, Persistence & Shareability

### 1.1 GUI Config Import & PNG Embedded Metadata Round-Trip — ✅ Implemented
- **Shipped (PR #73)**: Exported PNGs embed `ViewState` JSON via standard PNG `iTXt` chunks (`FractalCore/PngMetadata.h/.cpp`), GUI supports Paste Config (`Ctrl+V`), Import File (`Ctrl+O`), and drag-and-drop for `.json` and exported `.png` files (`ExportDialogController`, `MainWindow::ApplyImportedViewState`), and CLI `--config` accepts exported `.png` files directly.

### 1.2 Persistent User Bookmarks & Custom Palette Library — ✅ Implemented
- **Shipped (PR #77)**: Users can save (`Ctrl+D`), rename, reorder, delete, and import/export portable JSON bundles of named **bookmarks** (with optional palette/lighting capture) and **custom color palettes**, atomically persisted in `%LOCALAPPDATA%\FractalStudio\` (`FractalCore/UserLibrary.h/.cpp`, `FractalStudio/UserLibraryController.h/.cpp`). Saved bookmarks appear above built-in landmarks for the active fractal (`★ Name`), and saved palettes appear with gradient thumbnail swatches inside `ThemePresetComboBox`.

### 1.3 Viewport Navigation History (Back / Forward) — ✅ Implemented
- **Shipped (PR #73)**: Bounded navigation stack (`FractalCore/NavigationHistory.h/.cpp`) of `(fractal, center, zoom, julia)` snapshots with zoom coalescing, HUD toolbar Back/Forward buttons, `Alt+Left` / `Alt+Right` shortcuts, and mouse `XButton1` / `XButton2` support.

### 1.4 `fractalstudio://` Deep Links, QR Cards & `.fractal` File Association
- **Idea**: Register a custom `fractalstudio://view?...` URI protocol and `.fractal` file association in `Package.appxmanifest` encoding a compact base64url `ViewState` payload (with optional QR code stamp on exported prints), so a single link or file launches Fractal Studio straight into exact arbitrary-precision coordinates and palette settings.
- **Why it fits**: Reuses `SerializeViewState` / `ApplyViewStateJson` and `MainWindow::ApplyImportedViewState` while making deep-zoom discoveries effortlessly shareable across chats, docs, and physical prints.
- **Touchpoints**: `FractalStudio/Package.appxmanifest`, `FractalStudio/App.xaml.cpp`, `FractalStudio/MainWindow.xaml.cpp`, `FractalCore/ViewStateJson.h/.cpp`, `FractalCore/ImageExport.cpp`.
- **Scope**: Small–Medium.

---

## 2. Fractals, Math & Deep-Zoom Engine

### 2.1 Distance Estimation (DEM) & Interior Coloring Modes — ✅ Implemented
- **Shipped**:
  - **Exterior Distance Estimator (DEM)**: Overflow-free analytic complex derivative (Mandelbrot, Cubic Multibrot, Phoenix, Mandelbrot Julia) and exact 2×2 real Jacobian directional gradient (Burning Ship, Tricorn, Celtic, Buffalo, Burning Ship Julia) across CPU shallow, CPU deep/extended-exponent perturbation, and DirectCompute HLSL (`Shallow` + `PerturbLds`), with canonical-1024px resolution-independent scale (`ComputeDemLogRefStep`, propagated by `MakeSubRectCamera` for seam-free 16K/8K bands) and automatic 3D relief height coupling.
  - **Orthogonal Interior Coloring (`InteriorColoringMode`)**: Single-float three-zone encoding (`v <= -2.0f`) supporting `Solid`, `Atom-Domain (Period)`, `Orbit Trap (Min |z|)`, and conformal `Interior Distance` ($1 - |\mu|$ cycle multiplier + Julia Koenigs/Böttcher smooth distance), with full-vibrancy palette mapping, domain-isolated Sobel 3D lighting (zero coastline cliff halo), 4× AA interior edge refinement, JSON/PNG/bookmark persistence, CLI `--coloring dem` / `--interior <style>`, and GUI `Exterior Coloring Style` / `Interior Coloring Style` selectors (synced with Julia companion).

### 2.2 Viewport Rotation (Camera Angle & Rotational Movies)
- **Idea**: Add a continuous camera rotation angle (`0°–360°`, `Q`/`E` or `Ctrl+Wheel` or slider) for framing compositions, plus optional smooth rotation interpolation during zoom movies and `--rotation <deg>` CLI support.
- **Why it fits**: Many Burning Ship, Seahorse, and spiral compositions look far better rotated (e.g., portrait/diagonal posters at 4K/8K/16K). `ViewportTransform.h` now centralizes screen↔complex coordinate mapping, though GPU and SIMD paths still use separable axis-aligned `ColCoords`/`RowCoords` buffers and will need 2D affine basis vectors `(dx, dy)`.
- **Touchpoints**: `FractalCore/FractalConfig.h`, `FractalCore/ViewportTransform.h`, `FractalCore/ViewportNavigation.cpp`, `FractalCore/PixelSampling.h`, `FractalCore/FractalEngine.cpp`, `FractalCore/MandelbrotSimd.h`, `FractalCore/GpuSolverPrep.cpp`, `FractalCore/Shaders/ShallowCommon.hlsli`, `FractalCore/MoviePlan.h/.cpp`, `FractalCore/MovieCliParser.cpp`, `FractalStudio/MainWindow.Navigation.cpp`.
- **Scope**: Medium–Large.

### 2.3 Expanded Fractal Families & Parameterized Formulas
- **Idea**:
  - **Generalized Multibrot** ($z^d + c$) with an interactive exponent slider ($d \in [1.5, 8.0]$, including fractional powers).
  - **Nova Fractal** ($z_{n+1} = z_n - R \frac{z_n^p - 1}{p z_n^{p-1}} + c$) with relaxation $R$ and degree $p$.
  - **Generalized Newton** ($z^p - 1 = 0$ for configurable $p \in [3, 8]$).
  - **Magnet Type I / II** or **Spider / Manowar** formulas, plus expanding **Julia Companion** support (`supportsJulia`) beyond Mandelbrot and Burning Ship to Tricorn, Celtic, Buffalo, and Cubic Multibrot.
- **Why it fits**: `FractalDescriptor` in `FractalCatalog.h/.cpp`, `FractalFormulas.h`, `JuliaView.h`, and `Shaders/ShallowCommon.hlsli` already abstract formula capabilities cleanly via `FractalType`.
- **Touchpoints**: `FractalCore/FractalCatalog.h/.cpp`, `FractalCore/FractalConfig.h`, `FractalCore/FractalFormulas.h`, `FractalCore/JuliaView.h`, `FractalCore/JuliaSolver.cpp`, `FractalCore/Shaders/ShallowCommon.hlsli`, `FractalStudio/MainWindow.xaml`.
- **Scope**: Medium.

### 2.4 Ultra-Deep GPU Perturbation + BLA Expansion
- **Idea**: Extend `PerturbDeepExp` / `PerturbLds` shaders and `GpuMandelbrotBla` beyond escape-time Mandelbrot to support:
  - **Orbit Trap & Stripe Average** in `DeepExp` mode (currently gated by `!NeedsGpuDeepExp(zoom, width)` in `GpuComputeContext.cpp`, i.e. `zoom >= 1e22` or pixel step `< 1e-26`),
  - **Deep Julia Sets** on GPU (currently fall back to CPU for `zoom >= GpuPerturbationThreshold` (`16.0`)), and
  - **Deep Non-Mandelbrot GPU Perturbation & Abs-Folding BLA**: extend Tricorn past `kGpuTricornMaxZoom` (`1e20`), Burning Ship & Buffalo past `DeepZoomThreshold` (`1e11`), and add GPU perturbation for Celtic / Cubic Multibrot / Phoenix.
- **Why it fits**: Eliminates slow CPU fallback when exporting 4K/8K/16K stills or movies of ultra-deep non-Mandelbrot, Julia, or orbit-trap views.
- **Touchpoints**: `FractalCore/GpuComputeContext.cpp`, `FractalCore/GpuSolverTypes.h`, `FractalCore/GpuSolverPrep.cpp`, `FractalCore/GpuMandelbrotBla.h/.cpp`, `FractalCore/Shaders/PerturbDeepExpCommon.hlsli`, `FractalCore/Shaders/DeepExp*.hlsl`, `FractalCore/DeepZoomSolver.cpp`, `FractalCore/FractalCatalog.cpp`.
- **Scope**: Large.

### 2.5 Buddhabrot / Nebulabrot Progressive Density Renderer
- **Idea**: Add a GPU-accelerated orbit-density rendering mode that samples millions of escaping trajectories and accumulates where their orbits *visit* into atomic 2D histogram buffers across three iteration-depth bands (mapped to R/G/B for Nebulabrot), refining progressively over time like a path tracer with log/tone-mapped exposure controls.
- **Why it fits**: Produces ethereal, nebula-like visuals totally distinct from escape-time renders, fits naturally into DirectCompute `RWStructuredBuffer<uint>` / `InterlockedAdd` shaders, and reuses the existing PNG export and camera coordinate pipeline.
- **Touchpoints**: `FractalCore/FractalConfig.h`, `FractalCore/GpuComputeContext.cpp`, `FractalCore/GpuFractalSolver.h/.cpp`, `FractalCore/Shaders/` (new Buddhabrot compute + tone-map shaders), `FractalCore/ImageExport.cpp`, `FractalStudio/MainWindow.xaml`.
- **Scope**: Medium–Large.

### 2.6 3D Raymarched Fractals & 3D DEM Heightfield Mode
- **Idea**:
  - **3D Raymarched Fractals**: GPU-raymarched distance-estimated 3D fractals (**Mandelbulb** with configurable power $p$, **Mandelbox**, and **4D Quaternion Julia** with a live $w$-slice slider) featuring an interactive orbit camera, soft shadows, ambient occlusion, and fly-through MP4 export.
  - **3D DEM Heightfield Mode** (lighter stepping stone): Tilt the existing 2D fractal's DEM or smooth-potential buffer into a real-time 3D perspective terrain with cast shadows, specular highlights, and atmospheric depth fog.
- **Why it fits**: Capitalizes on the `FractalStudio` identity, existing FXC DirectCompute infrastructure, and hardware Media Foundation movie export pipeline.
- **Touchpoints**: `FractalCore/FractalConfig.h`, `FractalCore/GpuComputeContext.cpp`, `FractalCore/Shaders/` (new raymarch / heightfield shaders), `FractalCore/MovieExport.cpp`, `FractalStudio/MainWindow.xaml`, `FractalStudio/MainWindow.Navigation.cpp`.
- **Scope**: Medium (Heightfield) – Large (Full 3D Raymarcher).

### 2.7 Custom Formula Sandbox (Live Expression Editor)
- **Idea**: Allow users to type arbitrary complex iteration formulas (e.g., `z^4 - z^2 + c`, `sin(z) + c`, `exp(z) + c`, or arbitrary Newton polynomials $P(z)$) compiled into a safe expression bytecode VM with two live parameter sliders (`a`, `b`) and instant viewport preview, persisted cleanly in `ViewState` JSON and bookmarks.
- **Why it fits**: Breaks beyond the 8 hardcoded `FractalType` formulas for open-ended mathematical experimentation while keeping `FractalCore` self-contained without requiring a runtime shader compiler (`d3dcompiler`).
- **Touchpoints**: `FractalCore/FractalConfig.h`, `FractalCore/FractalFormulas.h`, `FractalCore/FractalEngine.cpp`, `FractalCore/ViewState.h`, `FractalCore/ViewStateJson.cpp`, `FractalStudio/MainWindow.xaml`.
- **Scope**: Medium–Large.

### 2.8 Snap to Nearest Minibrot / Spiral Center (Parameter-Space Newton Finder)
- **Idea**: Add a right-click / toolbar action that runs parameter-space Newton's method ($f^p(0; c) = 0$) from a clicked point or visible neighborhood to lock onto the exact 1088-bit center of the nearest hidden minibrot nucleus or Misiurewicz spiral center, reporting its detected period $p$.
- **Why it fits**: Eliminates tedious manual hunting when framing symmetrical deep-zoom stills or zoom movies, reusing `HighPrecision.h` (`BigFloat`), `FractalFormulas.h`, and `AutoExplore.cpp` / `MoviePlan`.
- **Touchpoints**: `FractalCore/AutoExplore.h/.cpp`, `FractalCore/HighPrecision.h`, `FractalCore/FractalFormulas.h`, `FractalStudio/MainWindow.Navigation.cpp`, `FractalStudio/MainWindow.xaml`.
- **Scope**: Medium.

---

## 3. Export, Video & Rendering Pipeline

### 3.1 16-bit PNG / HDR Still Export
- **Idea**: Add an optional **16-bit per channel PNG** (`GUID_WICPixelFormat48bppRGB` / `64bppBGRA`) output mode for high-res still exports (GUI checkbox + `--bit-depth 16` CLI flag) using high-precision floating-point/16-bit palette evaluation before quantization.
- **Why it fits**: Eliminates subtle 8-bit gradient banding on large smooth skies and dark ramps in 8K/16K print posters.
- **Touchpoints**: `FractalCore/ColorTheme.h/.cpp`, `FractalCore/ImageExport.h/.cpp` (`StreamingPngWriter`), `FractalCore/BandRenderer.h`, `FractalStudio/ExportDialogController.cpp`, `FractalCore/MovieCliParser.cpp`.
- **Scope**: Medium.

### 3.2 Julia Tour & Multi-Keyframe Camera Path Movie Export
- **Idea**:
  - **Export Julia Morph Movie**: Render a `JuliaTour` parameter sweep (or user-defined start $c_0 \to$ end $c_1$ curve) directly to MP4 (GUI + `--export-movie --julia-tour` CLI).
  - **Multi-Keyframe Camera Timeline**: Let users drop 2+ waypoints (with different centers, zooms, palettes, or Julia parameters) and export a smooth Catmull-Rom / log-zoom interpolated fly-through movie.
- **Why it fits**: Reuses `MovieExporter`, `MovieWriter`, `GpuMoviePipeline`, and `JuliaTour.h` with a new camera/parameter path evaluator.
- **Touchpoints**: `FractalCore/MoviePlan.h/.cpp`, `FractalCore/MovieFrameRenderer.cpp`, `FractalCore/JuliaTour.h`, `FractalStudio/ExportDialogController.cpp`, `FractalStudio/JuliaCompanionController.cpp`, `FractalCore/MovieCliParser.cpp`.
- **Scope**: Medium–Large.

### 3.3 Batch Render Queue (CLI Manifest & GUI Queue)
- **Idea**: Add `--export-batch <jobs.json>` CLI mode (and optionally a lightweight GUI render queue) to render a sequence of still images or movies unattended (e.g., render the same view across 5 palettes, or export an entire bookmark gallery at 4K/8K overnight) with resumable skip-if-exists support.
- **Why it fits**: Builds directly on `ImageExporter`, `MovieExporter`, and `ViewStateJson` with minimal new rendering code.
- **Touchpoints**: `FractalCore/MovieCli.h/.cpp`, `FractalCore/MovieCliParser.cpp`, `FractalCore/ImageExport.h`, `FractalCore/MovieExport.h`, `FractalCore/ViewStateJson.h`.
- **Scope**: Small–Medium.

### 3.4 Video Encoding Quality Controls, 10-bit HEVC / AV1 & Image Sequence Export
- **Idea**: Expose configurable **bitrate / quality presets** (e.g., Web / High / Archival or custom Mbps/QP), optional **10-bit HEVC (Main10)** or **AV1** Media Foundation encoding where supported by hardware, and a lossless **PNG frame-sequence export** mode for external compositors / FFmpeg mastering.
- **Why it fits**: `MfEncoderSession` already negotiates H.264 and HEVC Media Foundation MFTs with descriptor-driven bitstream muxing (`Mp4Muxer.cpp`, `VideoBitstream.cpp`), but bitrates are currently auto-selected with no user-facing quality control or 10-bit/sequence option.
- **Touchpoints**: `FractalCore/MoviePlan.h/.cpp`, `FractalCore/MfEncoderSession.h/.cpp`, `FractalCore/Mp4Muxer.h/.cpp`, `FractalCore/VideoBitstream.h/.cpp`, `FractalCore/MovieCliParser.cpp`, `FractalStudio/ExportDialogController.cpp`.
- **Scope**: Medium.

### 3.5 Photographic Finishing, Surface Materials & Gallery Print Cards
- **Idea**:
  - **Surface Material Presets**: Extend Sobel 3D directional lighting with specular/Blinn-Phong, metallic, and thin-film iridescent shading (e.g., Matte Clay, Glossy Porcelain, Brushed Gold, Pearlescent).
  - **DEM Filament Bloom & Blue-Noise Dithering**: Add optional soft HDR-style glow driven by DEM proximity plus triangular/blue-noise dithering to eliminate subtle 8-bit gradient banding on-screen and in 8-bit exports.
  - **Gallery Print Card Export**: Optional minimalist museum mat/border framing on PNG exports with formula name, coordinates, and zoom level cleanly typeset in the margin.
- **Why it fits**: Layers cleanly onto the existing post-processing pass in `PostResolveAndBlend.hlsl`, `ColorTheme.cpp`, and `ImageExport.cpp` without touching fractal iteration solvers.
- **Touchpoints**: `FractalCore/ColorTheme.h/.cpp`, `FractalCore/PaletteSettings.h`, `FractalCore/Shaders/PostResolveAndBlend.hlsl`, `FractalCore/ImageExport.cpp`, `FractalCore/ViewState.h`, `FractalStudio/ExportDialogController.cpp`.
- **Scope**: Medium.

### 3.6 Zero-Readback `SwapChainPanel` & True Windows HDR (scRGB FP16)
- **Idea**: Replace the live viewport's GPU-to-CPU readback and `WriteableBitmap` upload path with direct Direct3D 11 presentation into a WinUI `SwapChainPanel`, adding optional `DXGI_FORMAT_R16G16B16A16_FLOAT` **HDR / Wide-Color (Display P3 / scRGB)** output on HDR displays.
- **Why it fits**: Eliminates CPU readback/upload stalls in `MainWindow.xaml.cpp`, enables 120+ FPS GPU-native palette cycling and post-FX, and lets OKLCh palettes and DEM highlights render beyond the 8-bit sRGB gamut on HDR/OLED Windows 11 monitors.
- **Touchpoints**: `FractalCore/GpuComputeContext.cpp`, `FractalCore/GpuFractalSolver.h/.cpp`, `FractalCore/Shaders/PostResolveAndBlend.hlsl`, `FractalStudio/MainWindow.xaml`, `FractalStudio/MainWindow.xaml.cpp`, `FractalStudio/ViewportInteractionHelper.h/.cpp`.
- **Scope**: Large.

---

## 4. Interactive Exploration & Visualization

### 4.1 Live Orbit & Period Inspector Overlay
- **Idea**: Optional toggleable overlay that traces the complex iteration path $z_0 \to z_1 \to z_2 \dots$ live under the mouse cursor (with vector lines/dots), displays detected **cycle period** for interior points, and highlights escape behavior.
- **Why it fits**: High educational and visual appeal; leverages WinUI 3 canvas/overlay compositing and `ViewportTransform` on top of the existing viewport without touching the main fractal compute loop.
- **Touchpoints**: `FractalCore/FractalFormulas.h`, `FractalCore/ViewportTransform.h`, `FractalStudio/MainWindow.xaml`, `FractalStudio/MainWindow.Navigation.cpp`.
- **Scope**: Small–Medium.

### 4.2 Deep-Zoom Minimap / Overview Inset
- **Idea**: Show a small, toggleable picture-in-picture overview map in a corner when zoomed past e.g. $10\times$, marking the current viewport location/reticle (and optionally a log-zoom breadcrumb trail) so users never lose orientation inside deep spirals.
- **Why it fits**: Reuses the floating picture-in-picture layout pattern already built for the Julia tour reference inset in `JuliaCompanionController.cpp`.
- **Touchpoints**: `FractalStudio/MainWindow.xaml`, `FractalStudio/MainWindow.xaml.cpp`, `FractalStudio/JuliaCompanionController.cpp`, `FractalCore/ViewportTransform.h`.
- **Scope**: Small–Medium.

### 4.3 Palette Editor & Coloring Polish — ✅ Implemented
- **Shipped**:
  - **Perceptual Interpolation (`sRGB`, `OKLab`, `OKLCh`)** selector in `ColorTheme` and `PaletteEditorController` (with JSON/PNG/CLI `--interpolation` persistence and gamut-preserving OKLab chroma clamping), sharing the 4096-entry LUT across CPU, GPU, stills, movies, and ASCII.
  - **External Palette Import**: Parses `.map` (Fractint), `.ugr`/`.upr` (Ultra Fractal, including multi-gradient collections), and `.kfr`/`.kfp` (Kalles Fraktaler) via toolbar button, drag-and-drop, palette manager, and CLI `--palette-file`.
  - **Procedural Palette Generator**: 8 curated Inigo Quilez cosine palette presets (in the Custom Gradient Stops expander) and a one-click harmonious OKLCh palette randomizer.

### 4.4 Side-by-Side Comparison Split View
- **Idea**: Add a draggable vertical wipe divider to compare two coloring modes, palettes, smooth vs. 3D lighting, or auto-contrast on/off live over the exact same cached iteration buffer.
- **Why it fits**: Because iteration calculation is already decoupled from 1–2 ms LUT recoloring, a split-view comparison costs almost zero extra compute.
- **Touchpoints**: `FractalCore/ColorTheme.cpp`, `FractalStudio/MainWindow.xaml`, `FractalStudio/PaletteEditorController.h/.cpp`, `FractalStudio/MainWindow.xaml.cpp`.
- **Scope**: Small–Medium.

### 4.5 Drop-a-Photo Palette Extractor & Image-Mapped Orbit Traps
- **Idea**:
  - **Palette Extraction from Any Image**: Drag any photograph, painting, or movie still onto the palette editor to extract a balanced 5–8 stop palette in OKLab space (via k-means or median-cut quantization, sorted by luminance or hue).
  - **Image-Mapped Orbit Traps**: Extend Orbit Traps beyond geometric `Point`/`Cross`/`Ring` shapes to sample an arbitrary user-loaded PNG/logo texture at each orbit coordinate $z_n$, producing tiled Escher-like fractal artwork.
- **Why it fits**: Builds directly on the OKLab/OKLCh pipeline in `PaletteTools.cpp` and the existing `OrbitColorAccumulator` / `OrbitColor.hlsli` orbit-trap architecture.
- **Touchpoints**: `FractalCore/PaletteTools.h/.cpp`, `FractalCore/FractalFormulas.h`, `FractalCore/Shaders/OrbitColor.hlsli`, `FractalCore/GpuComputeContext.cpp`, `FractalStudio/PaletteEditorController.h/.cpp`.
- **Scope**: Medium.

### 4.6 Audio-Reactive Visualizer (WASAPI Loopback) & Movie Soundtracks — ✅ Implemented
- **Idea**:
  - **Live Audio-Reactive Mode**: Capture Windows system audio via WASAPI loopback (no microphone or external hardware needed) and map real-time FFT bass/mid/treble energy to palette phase velocity, 3D lighting strength/azimuth, or gentle Julia parameter `c` modulation along the cardioid.
  - **Movie Audio Muxing**: Allow attaching an `.mp3`/`.wav`/`.aac` soundtrack during Zoom Movie Export (muxed directly into the MP4 container with optional audio-driven palette or zoom-speed curves).
- **Shipped**:
  - **Portable DSP & Modulation Engine (`FractalCore/AudioReactivity.h/.cpp`)**: 2048-pt Hann-windowed Radix-2 FFT with 32-bar logarithmic spectrum, bass/mid/treble energy bands, `-65 dBFS` silence gate, adaptive AGC, spectral-flux beat detector (140 ms cooldown), 5 presets (`Beat Pulse`, `Ambient`, `Relief Sculpt`, `Julia Dance`, `Custom`), bounded non-destructive palette/lighting/zoom/Julia modulation, and palette-matched premultiplied-BGRA spectrum meter renderer.
  - **Live WASAPI Capture (`FractalCore/AudioCapture.h/.cpp`, `FractalStudio/AudioVisualizerController.h/.cpp`)**: Lock-free SPSC ring buffer supporting default system loopback (with automatic default-device hot-swap), selectable output loopback endpoints, and optional microphone/line-in capture, paired with sidebar & toggleable full-screen-friendly viewport spectrum overlays and `Ctrl+Shift+A` quick toggle.
  - **Offline Movie Soundtracks & AAC-LC MP4 Muxing (`FractalCore/AudioTrack.h/.cpp`, `Mp4Muxer.h/.cpp`, `MoviePlan.h/.cpp`, `MovieExport.cpp`, `ExportDialogController.cpp`, `MovieCliParser.cpp`)**: Media Foundation audio decoding + deterministic per-frame reactivity timeline preserving exact zoom endpoints, AAC-LC 192 kbps MP4 Track 2 muxing (`soun` / `smhd` / `mp4a` / `esds`), GUI movie soundtrack picker (`Match Track Duration`, offset, preset, react/mux toggles), and full headless CLI flags (`--audio`, `--audio-offset`, `--audio-preset`, `--audio-sensitivity`, `--audio-smoothing`, `--audio-no-react`, `--audio-no-mux`, `--match-audio-duration`).

### 4.7 Ambient Gallery / Screensaver Mode
- **Idea**: Add a one-click zero-chrome ambient loop mode that smoothly journeys through curated or saved user bookmarks, cross-fading palettes and drifting through Julia tours with configurable dwell and transition pacing—ideal for secondary monitors or living-room displays.
- **Why it fits**: Orchestrates existing `UserLibrary` bookmarks, `FractalCatalog` landmarks, `ZoomAnimationController`, `JuliaTour.h`, and `ColorTheme` interpolation with minimal engine changes.
- **Touchpoints**: `FractalCore/UserLibrary.h`, `FractalCore/JuliaTour.h`, `FractalStudio/ZoomAnimationController.h/.cpp`, `FractalStudio/JuliaCompanionController.cpp`, `FractalStudio/MainWindow.xaml.cpp`.
- **Scope**: Small–Medium.

---

## 5. Desktop Integration, CLI & Power-User Ergonomics

### 5.1 One-Click "Set as Desktop Wallpaper"
- **Idea**: Render the current view at the primary monitor's exact physical resolution (or multi-monitor virtual desktop span) via `ImageExporter`, save to `%LOCALAPPDATA%\FractalStudio\wallpaper.png`, and apply via `SystemParametersInfoW(SPI_SETDESKWALLPAPER, ...)`.
- **Why it fits**: Directly leverages the banded `ImageExporter` and native Win32 desktop integration.
- **Touchpoints**: `FractalStudio/ExportDialogController.h/.cpp`, `FractalStudio/MainWindow.xaml`, `FractalCore/ImageExport.h`.
- **Scope**: Small.

### 5.2 High-Resolution Terminal Modes (Half-Block Unicode & Sixel)
- **Idea**: Extend `--ascii` console mode with:
  - **Unicode Half-Block (`▀`/`▄`) TrueColor mode** (`--charset halfblock`), doubling vertical resolution in Windows Terminal with crisp 24-bit foreground + background pixels, and
  - **Sixel pixel output** (`--sixel`) for native crisp bitmap rendering right inside Sixel-capable terminals (including Windows Terminal).
- **Why it fits**: Drops cleanly into the modular `AsciiRasterizer` / `ConsoleAsciiSession` / `ConsoleTerminal` pipeline alongside the existing TrueColor/256-color/monochrome renderers.
- **Touchpoints**: `FractalCore/AsciiRasterizer.h/.cpp`, `FractalCore/ConsoleAscii.h/.cpp`, `FractalCore/ConsoleAsciiSession.cpp`, `FractalCore/ConsoleTerminal.h/.cpp`, `FractalCore/MovieCliParser.cpp`.
- **Scope**: Small–Medium.

### 5.3 Command Palette (`Ctrl+K`) & Direct Coordinate Jump
- **Idea**: Add a lightweight keyboard-first `Ctrl+K` quick-search overlay to jump to any bookmark, switch fractals/themes/coloring modes, paste coordinates, or trigger exports without opening the sidebar.
- **Why it fits**: Complements the chrome-free `F11` full-screen and `Esc` collapsed-sidebar exploration modes.
- **Touchpoints**: `FractalStudio/MainWindow.xaml`, `FractalStudio/MainWindow.xaml.cpp`, `FractalStudio/MainWindow.Navigation.cpp`, `FractalCore/FractalCatalog.h`.
- **Scope**: Small–Medium.

### 5.4 Precision Touchpad Pinch-Zoom, Multi-Touch & Gamepad "Flight Mode"
- **Idea**: Add native WinUI `ManipulationDelta` two-finger pan and cursor-centered pinch-to-zoom for laptops and touchscreens, plus an optional Xbox/controller analog flight mode (left stick pan, triggers zoom in/out, right stick morph Julia `c` or sweep 3D light azimuth, bumpers cycle presets/bookmarks) tailored for `F11` full-screen exploration.
- **Why it fits**: `MainWindow.Navigation.cpp` currently handles mouse and keyboard input only; continuous analog velocity maps directly onto `ZoomAnimationController` and `ViewportNavigation`.
- **Touchpoints**: `FractalStudio/MainWindow.Navigation.cpp`, `FractalStudio/MainWindow.xaml`, `FractalStudio/ZoomAnimationController.h/.cpp`, `FractalStudio/JuliaCompanionController.cpp`, `FractalCore/ViewportNavigation.cpp`.
- **Scope**: Small–Medium.

---

## Suggested Next Sequence

1. **Flagship Rendering or Presentation Upgrade (`2.2`, `2.5`, `2.6`, or `3.6`)**: Viewport Rotation & Rotational Movies, Buddhabrot / Nebulabrot Progressive Density Renderer, 3D Raymarched Fractals / 3D DEM Heightfield, or Zero-Readback `SwapChainPanel` + Windows HDR (scRGB FP16).
2. **Artistic Craft & Interactive Exploration (`3.5`, `4.1`, `4.2`, or `4.5`)**: Photographic Materials / DEM Bloom / Gallery Print Cards, Live Orbit & Period Inspector, Deep-Zoom Minimap, or Drop-a-Photo Palette Extractor & Image Orbit Traps.
3. **Deep-Zoom Discovery, Export & Power-User Workflows (`1.4`, `2.8`, `3.1`, `3.3`, or `5.3`)**: `fractalstudio://` Deep Links, Snap-to-Minibrot Newton Finder, 16-bit PNG Export, Batch Render Queue (`--export-batch`), or `Ctrl+K` Command Palette.
