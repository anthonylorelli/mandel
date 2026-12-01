# Feature Ideas — `anthonylorelli/mandel`

Backlog of candidate features and architectural enhancements for `MandelbrotViewer`, grounded in the current WinUI 3 / DirectCompute / C++20 codebase as of `dev` (post PR #60: high-resolution still PNG export up to 16K UHD and `--export-image` CLI mode).

---

## Current Architecture Baseline

- **Core Library (`MandelbrotCore`)**: C++20 static library shared by the GUI app, CLI launcher, and unit tests (`207` tests in `MandelbrotViewer.Tests`).
- **Supported Fractals (8)**: Mandelbrot, Burning Ship, Tricorn, Celtic, Buffalo, Cubic Multibrot, Phoenix, Newton ($z^3 - 1 = 0$).
- **Compute Backends**: DirectCompute HLSL shaders (`GpuShallowShader`, `GpuPerturbLdsShaders`, `GpuDeepExpShader`, `GpuMandelbrotBla`, fused `GpuMoviePipeline`), x64 AVX2/AVX-512 & ARM64 NEON SIMD, CPU deep perturbation + guarded BLA (`MandelbrotBla.h`, `DeepZoomSolver.cpp`), arbitrary-precision `BigFloat` (`HighPrecision.h`).
- **Coloring & Effects**: Continuous smooth potential, Orbit Traps (`Point`, `Cross`, `Ring`), Stripe Average, Auto-Contrast Histogram Equalization (`HistogramCdf`), 3D Directional Relief Lighting (Sobel), 8 preset themes, custom gradient stop editor, live 40 FPS palette cycling.
- **Exploration & Export**: Side-by-side Julia companion + random Julia tour (`JuliaTour.h`), VSync-paced live zoom animation + auto-pick target (`AutoExplore.cpp`), offline MP4 zoom movies up to 8K (`MovieExport.cpp`, `MovieZoomPyramid.cpp`), streaming banded PNG stills up to 16K (`ImageExport.cpp`), headless CLI (`--export-image`, `--export-movie`, `--ascii`), and `SerializeViewState` JSON copy (`ViewStateJson.cpp`).

---

## 1. Import, Persistence & Shareability

### 1.1 GUI Config Import & PNG Embedded Metadata Round-Trip
- **Idea**: Add **Import / Paste Coordinates & Config** (from clipboard or `.json` file) directly in the GUI, embed the `SerializeViewState` JSON payload inside exported PNGs via standard `iTXt`/`tEXt` chunks, and support **drag-and-drop** of `.json` or previously exported `.png` files onto the window to instantly restore exact coordinates, zoom, formula, palette, lighting, and histogram state.
- **Why it fits**: `ViewStateJson.cpp` and `ApplyViewStateJson()` already serialize/deserialize high-precision `BigFloat` state for CLI `--config`; bringing this to the GUI closes the copy/share loop.
- **Touchpoints**: `MandelbrotViewer/ImageExport.cpp` (`IWICMetadataQueryWriter` in `StreamingPngWriter`), `MandelbrotViewer/ViewStateJson.h/.cpp`, `MandelbrotViewer/MainWindow.Export.cpp`, `MandelbrotViewer/MainWindow.xaml` (`AllowDrop="True"`).
- **Scope**: Small–Medium.

### 1.2 Persistent User Bookmarks & Custom Palette Library
- **Idea**: Let users save, rename, reorder, delete, and import/export their own named **bookmarks** and **custom color palettes** (persisted as JSON in `%LOCALAPPDATA%\MandelbrotViewer\`), displayed alongside the built-in curated landmarks and preset palettes with thumbnail swatches.
- **Why it fits**: Right now custom gradient stops and discovered deep locations are lost when the app closes unless manually copied to JSON.
- **Touchpoints**: `MandelbrotViewer/FractalCatalog.h/.cpp`, `MandelbrotViewer/ColorTheme.h/.cpp`, `MandelbrotViewer/ViewStateJson.cpp`, `MandelbrotViewer/MainWindow.Palette.cpp`, `MandelbrotViewer/MainWindow.xaml`.
- **Scope**: Medium.

### 1.3 Viewport Navigation History (Back / Forward)
- **Idea**: Maintain a bounded navigation stack of visited `(fractal, center, zoom, julia)` snapshots so users can step **Back / Forward** with toolbar buttons, `Alt+Left` / `Alt+Right`, or mouse side buttons (`XButton1` / `XButton2`).
- **Why it fits**: Deep manual exploration frequently overshoots a spiral or mini-brot; instant undo/redo navigation makes hunting much faster.
- **Touchpoints**: `MandelbrotViewer/ViewportNavigation.h/.cpp`, `MandelbrotViewer/MainWindow.Navigation.cpp`, `MandelbrotViewer/MainWindow.xaml`.
- **Scope**: Small.

---

## 2. Fractals, Math & Deep-Zoom Engine

### 2.1 Distance Estimation (DEM) & Interior Coloring Modes
- **Idea**:
  - **Exterior Distance Estimator (DEM)**: Compute analytic derivative $dz_n/dc$ alongside the orbit so thin filaments remain razor-sharp at arbitrary zoom without aliasing or turning noisy, and offer DEM shading as an `Orbit Coloring Style` (plus optional relief height input for 3D lighting).
  - **Interior Coloring**: Replace flat solid interiors with optional **Period / Atom-Domain**, **Interior Distance Estimate**, or **Min-|z| / Orbit-Trap Interior** shading so interior bulbs reveal rich mathematical structure.
- **Why it fits**: Extends the existing `ColoringMode` enum and decoupled iteration/post-process pipeline cleanly.
- **Touchpoints**: `MandelbrotViewer/FractalConfig.h`, `MandelbrotViewer/FractalFormulas.h`, `MandelbrotViewer/GpuShallowShader.cpp`, `MandelbrotViewer/GpuPerturbLdsShaders.cpp`, `MandelbrotViewer/ColorTheme.cpp`.
- **Scope**: Medium–Large.

### 2.2 Viewport Rotation (Camera Angle & Rotational Movies)
- **Idea**: Add a continuous camera rotation angle (`0°–360°`, `Q`/`E` or `Ctrl+Wheel` or slider) for framing compositions, plus optional smooth rotation interpolation during zoom movies and `--rotation <deg>` CLI support.
- **Why it fits**: Many Burning Ship, Seahorse, and spiral compositions look far better rotated (e.g., portrait/diagonal posters at 4K/8K/16K).
- **Touchpoints**: `MandelbrotViewer/FractalConfig.h`, `MandelbrotViewer/ViewportNavigation.cpp`, `MandelbrotViewer/PixelSampling.h`, `MandelbrotViewer/MandelbrotEngine.cpp`, `MandelbrotViewer/GpuSolverPrep.cpp` (2D basis vectors `dx, dy` instead of axis-aligned `coordX`/`coordY`), `MandelbrotViewer/MoviePlan.h`, `MandelbrotViewer/MovieCliParser.cpp`.
- **Scope**: Medium–Large.

### 2.3 Expanded Fractal Families & Parameterized Formulas
- **Idea**:
  - **Generalized Multibrot** ($z^d + c$) with an interactive exponent slider ($d \in [1.5, 8.0]$, including fractional powers).
  - **Nova Fractal** ($z_{n+1} = z_n - R \frac{z_n^p - 1}{p z_n^{p-1}} + c$) with relaxation $R$ and degree $p$.
  - **Generalized Newton** ($z^p - 1 = 0$ for configurable $p \in [3, 8]$).
  - **Magnet Type I / II** or **Spider / Manowar** formulas, plus expanding **Julia Companion** support to Tricorn, Celtic, Buffalo, and Cubic Multibrot.
- **Why it fits**: `FractalFormulas.h`, `FractalCatalog.cpp`, `GpuShallowShader.cpp`, and `JuliaView.h` already abstract formulas cleanly via `FractalType`.
- **Touchpoints**: `MandelbrotViewer/FractalConfig.h`, `MandelbrotViewer/FractalFormulas.h`, `MandelbrotViewer/FractalCatalog.cpp`, `MandelbrotViewer/JuliaView.h`, `MandelbrotViewer/GpuShallowShader.cpp`, `MandelbrotViewer/MainWindow.xaml`.
- **Scope**: Medium.

### 2.4 Ultra-Deep GPU Perturbation + BLA Expansion
- **Idea**: Extend `GpuDeepExpShader` and `GpuMandelbrotBla` beyond escape-time Mandelbrot to support:
  - **Orbit Trap & Stripe Average** at `zoom >= 1e35` (currently gated at `kGpuDeepExpThreshold` in `GpuComputeContext.cpp`),
  - **Deep Julia Sets** (high-precision $c$ + deep zoom perturbation on GPU), and
  - **Deep Burning Ship / Tricorn** (`FloatExp` perturbation + abs-folding BLA).
- **Why it fits**: Eliminates slow CPU fallback when exporting 4K/8K/16K stills or movies of ultra-deep non-Mandelbrot or orbit-trap views.
- **Touchpoints**: `MandelbrotViewer/GpuComputeContext.cpp`, `MandelbrotViewer/GpuDeepExpShader.cpp`, `MandelbrotViewer/GpuMandelbrotBla.cpp`, `MandelbrotViewer/GpuSolverPrep.cpp`, `MandelbrotViewer/DeepZoomSolver.cpp`.
- **Scope**: Large.

---

## 3. Export, Video & Rendering Pipeline

### 3.1 16-bit PNG / HDR Still Export
- **Idea**: Add an optional **16-bit per channel PNG** (`GUID_WICPixelFormat48bppRGB` / `64bppBGRA`) output mode for high-res still exports (GUI checkbox + `--bit-depth 16` CLI flag) using high-precision floating-point/16-bit palette evaluation before quantization.
- **Why it fits**: Eliminates subtle 8-bit gradient banding on large smooth skies and dark ramps in 8K/16K print posters.
- **Touchpoints**: `MandelbrotViewer/ColorTheme.h/.cpp`, `MandelbrotViewer/ImageExport.h/.cpp` (`StreamingPngWriter`), `MandelbrotViewer/MainWindow.Export.cpp`, `MandelbrotViewer/MovieCliParser.cpp`.
- **Scope**: Medium.

### 3.2 Julia Tour & Multi-Keyframe Camera Path Movie Export
- **Idea**:
  - **Export Julia Morph Movie**: Render a `JuliaTour` parameter sweep (or user-defined start $c_0 \to$ end $c_1$ curve) directly to MP4 (GUI + `--export-movie --julia-tour` CLI).
  - **Multi-Keyframe Camera Timeline**: Let users drop 2+ waypoints (with different centers, zooms, palettes, or Julia parameters) and export a smooth Catmull-Rom / log-zoom interpolated fly-through movie.
- **Why it fits**: Reuses `MovieExporter`, `MovieWriter`, `GpuMoviePipeline`, and `JuliaTour.h` with a new camera/parameter path evaluator.
- **Touchpoints**: `MandelbrotViewer/MoviePlan.h/.cpp`, `MandelbrotViewer/MovieFrameRenderer.cpp`, `MandelbrotViewer/JuliaTour.h`, `MandelbrotViewer/MainWindow.Movie.cpp`, `MandelbrotViewer/MovieCliParser.cpp`.
- **Scope**: Medium–Large.

### 3.3 Hardware-Accelerated Interframe Video Encoding (Media Foundation H.264 / HEVC)
- **Idea**: Complement the current intra-frame Photo-JPEG MP4 writer with an optional **Windows Media Foundation Sink Writer** backend (`H.264` / `HEVC` hardware/software encoding with configurable bitrate/CRF) so long 4K/60fps movies are 10–30× smaller and directly uploadable/shareable while keeping the high-bitrate archival mode.
- **Why it fits**: `MoviePlan` and CLI already define `MovieCodec` (`h264`/`hevc`); wiring real interframe compression drastically cuts disk usage on long exports.
- **Touchpoints**: `MandelbrotViewer/MovieWriter.h/.cpp`, `MandelbrotViewer/MovieExport.cpp`, `MandelbrotViewer/Mp4Muxer.cpp`, `MandelbrotViewer/MainWindow.Movie.cpp`.
- **Scope**: Large.

### 3.4 Batch Render Queue (CLI Manifest & GUI Queue)
- **Idea**: Add `--export-batch <jobs.json>` CLI mode (and optionally a lightweight GUI render queue) to render a sequence of still images or movies unattended (e.g., render the same view across 5 palettes, or export an entire bookmark gallery at 4K/8K overnight) with resumable skip-if-exists support.
- **Why it fits**: Builds directly on `ImageExporter`, `MovieExporter`, and `ViewStateJson` with minimal new rendering code.
- **Touchpoints**: `MandelbrotViewer/MovieCli.h/.cpp`, `MandelbrotViewer/MovieCliParser.cpp`, `MandelbrotViewer/ImageExport.h`, `MandelbrotViewer/MovieExport.h`.
- **Scope**: Small–Medium.

---

## 4. Interactive Exploration & Visualization

### 4.1 Live Orbit & Period Inspector Overlay
- **Idea**: Optional toggleable overlay that traces the complex iteration path $z_0 \to z_1 \to z_2 \dots$ live under the mouse cursor (with vector lines/dots), displays detected **cycle period** for interior points, and highlights escape behavior.
- **Why it fits**: High educational and visual appeal; leverages WinUI 3 canvas/overlay compositing on top of the existing viewport without touching the main fractal compute loop.
- **Touchpoints**: `MandelbrotViewer/FractalFormulas.h`, `MandelbrotViewer/MainWindow.xaml`, `MandelbrotViewer/MainWindow.Navigation.cpp`.
- **Scope**: Small–Medium.

### 4.2 Deep-Zoom Minimap / Overview Inset
- **Idea**: Show a small, toggleable picture-in-picture overview map in a corner when zoomed past e.g. $10\times$, marking the current viewport location/reticle (and optionally a log-zoom breadcrumb trail) so users never lose orientation inside deep spirals.
- **Why it fits**: Reuses the floating picture-in-picture layout pattern already built for the Julia tour reference inset in `MainWindow.Julia.cpp`.
- **Touchpoints**: `MandelbrotViewer/MainWindow.xaml`, `MandelbrotViewer/MainWindow.xaml.cpp`, `MandelbrotViewer/ViewportNavigation.cpp`.
- **Scope**: Small–Medium.

### 4.3 Palette Editor & Coloring Polish
- **Idea**:
  - **Perceptual Interpolation (OKLab / CIE LCh)** toggle alongside sRGB gradient interpolation to avoid muddy midtones between complementary colors.
  - **External Palette Import**: Load `.map` (Fractint), `.ugr` (Ultra Fractal), and `.kfr` (Kalles Fraktaler) palettes.
  - **Procedural Palette Generator**: Cosine palette presets (Inigo Quilez formula) and one-click harmonious palette randomizer.
- **Why it fits**: `ColorTheme` already builds a 4096-entry LUT shared identically across CPU and GPU (`paletteLutSrv`), so any new gradient interpolation or importer automatically works everywhere (live GUI, 16K stills, 8K movies, and CLI).
- **Touchpoints**: `MandelbrotViewer/ColorTheme.h/.cpp`, `MandelbrotViewer/MainWindow.Palette.cpp`, `MandelbrotViewer/ViewStateJson.cpp`.
- **Scope**: Small–Medium.

### 4.4 Side-by-Side Comparison Split View
- **Idea**: Add a draggable vertical wipe divider to compare two coloring modes, palettes, smooth vs. 3D lighting, or auto-contrast on/off live over the exact same cached iteration buffer.
- **Why it fits**: Because iteration calculation is already decoupled from 1–2 ms LUT recoloring, a split-view comparison costs almost zero extra compute.
- **Touchpoints**: `MandelbrotViewer/ColorTheme.cpp`, `MandelbrotViewer/MainWindow.xaml`, `MandelbrotViewer/MainWindow.Palette.cpp`.
- **Scope**: Small–Medium.

---

## 5. Desktop Integration, CLI & Power-User Ergonomics

### 5.1 One-Click "Set as Desktop Wallpaper"
- **Idea**: Render the current view at the primary monitor's exact physical resolution (or multi-monitor virtual desktop span) via `ImageExporter`, save to `%LOCALAPPDATA%\MandelbrotViewer\wallpaper.png`, and apply via `SystemParametersInfoW(SPI_SETDESKWALLPAPER, ...)`.
- **Why it fits**: Directly leverages the banded `ImageExporter` and native Win32 desktop integration.
- **Touchpoints**: `MandelbrotViewer/MainWindow.Export.cpp`, `MandelbrotViewer/MainWindow.xaml`, `MandelbrotViewer/ImageExport.h`.
- **Scope**: Small.

### 5.2 High-Resolution Terminal Modes (Half-Block Unicode & Sixel)
- **Idea**: Extend `--ascii` console mode with:
  - **Unicode Half-Block (`▀`/`▄`) TrueColor mode** (`--charset halfblock`), doubling vertical resolution in Windows Terminal with crisp 24-bit foreground + background pixels, and
  - **Sixel pixel output** (`--sixel`) for native crisp bitmap rendering right inside Sixel-capable terminals (including Windows Terminal).
- **Why it fits**: Drops cleanly into `ConsoleAscii.cpp` alongside the existing TrueColor/256-color/monochrome renderers.
- **Touchpoints**: `MandelbrotViewer/ConsoleAscii.h/.cpp`, `MandelbrotViewer/MovieCliParser.cpp`.
- **Scope**: Small–Medium.

### 5.3 Command Palette (`Ctrl+K`) & Direct Coordinate Jump
- **Idea**: Add a lightweight keyboard-first `Ctrl+K` quick-search overlay to jump to any bookmark, switch fractals/themes/coloring modes, paste coordinates, or trigger exports without opening the sidebar.
- **Why it fits**: Complements the chrome-free `F11` full-screen and `Esc` collapsed-sidebar exploration modes.
- **Touchpoints**: `MandelbrotViewer/MainWindow.xaml`, `MandelbrotViewer/MainWindow.Navigation.cpp`, `MandelbrotViewer/FractalCatalog.h`.
- **Scope**: Small–Medium.
