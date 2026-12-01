# Mandelbrot Set & Fractal Explorer (WinUI 3 + C++/WinRT)

A high-performance Windows desktop application built with native **C++/WinRT** and **WinUI 3** (Windows App SDK) designed for interactive exploration and custom visualization of fractals.

---

## Features

### 1. Multi-Fractal Computation Engine
- **Supported Fractal Formulas**:
  - **Mandelbrot Set**: $z_{n+1} = z_n^2 + c$ with fast cardioid and period-2 bulb checks.
  - **Burning Ship**: $z_{n+1} = (|\text{Re}(z_n)| + i|\text{Im}(z_n)|)^2 + c$, oriented upright with masts and rigging rising into view.
  - **Tricorn (Mandelbar)**: $z_{n+1} = (\bar{z}_n)^2 + c$, anti-holomorphic 3-cornered fractal.
  - **Celtic Mandelbrot**: $z_{n+1} = |\text{Re}(z_n^2)| + i\,\text{Im}(z_n^2) + c$, folded quadratic knotwork and shield structures.
  - **Buffalo Fractal**: $z_{n+1} = |\text{Re}(z_n^2)| - i\,|\text{Im}(z_n^2)| + c$, folded real and imaginary components producing horned silhouettes and arches.
  - **Cubic Multibrot**: $z_{n+1} = z_n^3 + c$, degree-3 holomorphic fractal with twin-lobed symmetry and multi-armed spirals.
  - **Phoenix Fractal**: $z_{n+1} = z_n^2 + 0.5667 - 0.5\,z_{n-1}$, Ushiki's two-step recurrence fractal with feathered wing plumage.
  - **Newton's Fractal ($z^3 - 1 = 0$)**: Multi-basin Newton-Raphson iteration with smooth quadratic convergence rate potential.
- **Native C++ with OpenMP**: Multithreaded row-by-row scanning using dynamic scheduling.
- **Continuous (Smooth) Potential Coloring**: Eliminates discrete step color banding across all fractals.
- **Arbitrary-Precision Deep Zoom**: Supports deep zooming up to $10^{300}\times$ using 1088-bit `BigFloat` reference orbits, perturbation theory, guarded BLA iteration skipping, and DirectCompute GPU acceleration.

### Animation Rendering
- A single background worker calculates fresh detail while Windows Composition animates the displayed image between completed frames.
- Animation requests replace the pending view; resizing, formula changes, and manual navigation cancel obsolete work.
- Animated renders include an 8% margin on each edge at the viewport's pixel spacing, allowing panning and zooming out without exposing blank borders.
- Image enlargement is limited to 12%. Zoom progression slows for expensive frames, preserving refinement instead of falling back to coarse blocks.
- Spatial sampling stays fixed during animation. Boundaries and detailed regions receive four exact quarter-pixel samples, colored separately and averaged in linear light to reduce fine-detail shimmer. Flat regions skip the extra evaluations, and refinement fades in smoothly with local variation.
- Subpixel samples are retained for live palette edits and final still frames. Extra detail work can slow zoom progression in expensive views; camera speed adapts while the compositor continues animating.
- Stopping zoom requests a full-resolution, per-pixel frame. PNG exports crop and sample the visible viewport, excluding the rendering margin.

### 2. Live Modifiable Color Theme Engine
- **Decoupled Iteration & Coloring Pipeline**:
  - The escape computation caches fractional iteration values in a dedicated 2D buffer.
  - Color palette adjustments (frequency, phase, presets, custom gradient stops) run as a separate $O(1)$ lookup table recoloring pass in **~1 to 2 milliseconds**, achieving a silky-smooth **60+ FPS** live interactive experience without recalculating the fractal math.
- **Multi-Basin Newton Coloring**:
  - Automatically maps each of the three root attraction basins to distinct palette partitions, modulated by iteration ripple contours and boundary depth shading.
- **Preset Palettes**:
  - **Electric Blue**: Deep space blue, cyan, and electric white.
  - **Inferno / Fire**: Dark violet, hot red, vivid orange, and golden yellow.
  - **Psychedelic Rainbow**: Full spectrum vibrant cycling.
  - **Cyberpunk Neon**: Void black, neon violet, hot pink, and cyber cyan.
  - **Viridis**: Perceptually uniform scientific colormap.
  - **Twilight Ocean**: Deep marine blue, aqua teal, seafoam, and glacial white.
  - **Sunset Glow**: Midnight purple, amethyst, coral orange, and golden sky.
  - **Monochrome**: Elegant grayscale shading.
- **Live Tuning Controls**:
  - **Cycle Frequency Slider**: Tune the wavelength of the color bands from $0.05\times$ to $5.0\times$.
  - **Phase Offset Slider**: Continuous shift of palette phases ($0.00$ to $1.00$).
  - **Cycle Colors (Live Animation)**: Continuous 40 FPS animated palette flow.
  - **Invert Palette**: Instantly invert gradient direction.
- **Custom Gradient Stop Editor**:
  - Add and remove gradient stops.
  - Live position slider ($0\%$ to $100\%$).
  - Full RGB color controls with live color preview swatch.
  - Visual horizontal gradient preview bar.

### 3. Interactive Viewport & Fluent UI
- **Window Modes**:
  - **Collapsible Controls Panel**: Close panel to give visualization 100% of window space (`Esc` or top toggle button).
  - **Chrome-Free Full Screen**: Press `F11` to hide all window chrome, title bars, and borders.
- **Mouse Navigation**:
  - **Mouse Wheel**: Cursor-centered zoom in / zoom out.
  - **Click & Drag**: Smooth panning across the complex plane.
  - **Double-Click**: Re-center and 2x zoom on cursor location.
- **Curated Landmark Bookmarks**:
  - Over 50 curated, validated landmarks across all 8 fractal sets (Mandelbrot, Burning Ship, Tricorn, Celtic, Buffalo, Cubic Multibrot, Phoenix, and Newton).
- **Optional Julia Companion**:
  - With Mandelbrot selected, enable **Julia Companion** for a side-by-side quadratic Julia view.
  - Click the Mandelbrot image to select its fixed parameter `c`, or choose **Use Mandelbrot Center**. A marker follows that point as the Mandelbrot camera moves.
  - Pan, scroll, double-click, or use the Julia pane's zoom/reset buttons to explore independently. Its parameter stays pinned during Mandelbrot animation.
  - **Start Random Tour** (or the play button in the Julia pane) moves continuously around the main cardioid and adjoining period-two bulb, animating Julia while marking the current point in Mandelbrot. The tour starts from your selection in or near these regions, otherwise from their shared point at -0.75. Starting a tour fits both views to an overview, expands Julia to fill the viewport, and floats the Mandelbrot reference in a small rectangle at the lower left. Stopping the tour restores the side-by-side layout.
  - Tours favor longer runs just outside the main cardioid and adjoining period-two bulb. Groups of three to five exterior destinations vary their outward depth and angle near detailed edges, revealing disconnected Julia shapes. An escaping critical orbit confirms each exterior destination, avoiding stops inside adjoining bulbs.
  - Occasional boundary stops and shorter inward visits add broader connected shapes for contrast. Component transfers remain continuous through the shared point at -0.75. Restarting at a nearby exterior selection preserves that point and continues exploring outward.
  - Adjust **Tour Speed** from 0.2x to 2.0x. Each parameter step waits for its rendered frame, so expensive views slow the travel without skipping points. The Julia camera stays steady and can still be panned or zoomed. Stop the tour to hold the displayed parameter; selecting another point or hiding Julia also stops it.
  - Both views share palette, smooth coloring, iteration settings, and adaptive subpixel sampling. Julia scales its automatic iteration budget to its own zoom.
  - Export Julia PNGs with its save button; **Copy Julia Coordinates & Config** includes the exact parameter. Switching to another formula hides the companion.
- **Telemetry HUD**:
  - Displays active formula, center coordinates $(Re, Im)$, zoom factor, and separate calculation vs. recoloring timings in milliseconds.
- **Export & Share**:
  - **Export Zoom Movie** renders an offline zoom from the current view using a chosen zoom direction, zoom speed, and target center. Choose 720p, 1080p, 1440p, 4K UHD, or 8K UHD (7680 × 4320), at 24, 25, 30, 48, 50, or 60 frames per second, with a duration from 1 to 3600 seconds.
  - Enable **Auto-Pick Target (zoom in)** to use the live animation's detail detection and target selection during export. The dialog inherits the live Auto-Pick setting; fixed target coordinates become available when it is off. Automatic paths are planned on the export worker, smoothly change direction, and follow visible detail without jumping to distant bookmarks. Each export gets a fresh route that stays fixed across its frames and motion-blur samples, independently of resolution, frame rate, and render speed.
  - Progress reports the duration of completed footage and encoded frames. A recent footage frame appears after the first frame, approximately every 15 seconds while rendering, and at completion. The UI stays responsive and export can be canceled.
  - Movie frames use a fixed full-resolution sampling grid, linear-light supersampling, an optional short motion-blur shutter, a fixed iteration budget and palette, and camera coordinates evaluated directly from footage time. Band rendering keeps working memory bounded at 8K. These settings minimize sampling changes and accumulated camera error between frames.
  - On ARM64, full-resolution Mandelbrot calculations below the deep-zoom threshold (1e11) automatically use double-precision NEON SIMD alongside row parallelism. Eligible deep Mandelbrot views use guarded bivariate linear approximation (BLA) to skip blocks of iterations. It requires a useful initial skip, restarts sensitive trajectories with ordinary iteration, and keeps the same sampling and palette. Julia sets and other formulas retain their existing solvers; the scalar engine mode remains an unaccelerated reference.
  - Movies are encoded as hardware-accelerated (or software fallback) **H.264** or **HEVC (H.265)** in an MP4 container with explicit full-range BT.709 color metadata and 64-bit (`co64`) sample offsets for large files. Playback geometry and colors are verified through the Windows Media playback engine at resolutions through 8K. Output is staged and replaces the chosen destination only when the complete movie has been finalized; cancellation removes the staging file.
  - **Export Image (PNG)**: Save the current viewport instantaneously, or render full-quality 4× supersampled PNG stills at **720p, 1080p, 1440p, 4K UHD, 8K UHD, 16K UHD (15360 × 8640)**, or custom dimensions (up to 16384 per side, 151 MP) for both main and Julia views. High-resolution exports stream horizontal bands directly into Windows Imaging Component (`IWICBitmapFrameEncode::WritePixels`) with bounded memory, live progressive previews, atomic staging saves, and cancellation support.
  - **Copy Coordinates & Config**: Copies current fractal view parameters and theme as JSON to the clipboard.

### 4. Command-Line Image & Zoom Movie Export
`MandelbrotViewer` can export high-resolution PNG stills (`--export-image <output.png>`) or zoom movies (`--export-movie <output.mp4>`) headlessly without opening the GUI window. When invoked from PowerShell or `cmd.exe` without the `.exe` extension, Windows automatically runs the companion console launcher `MandelbrotViewer.com`, which waits synchronously for CLI output and exit codes without disturbing the terminal prompt (while launching `MandelbrotViewer.exe` directly for GUI mode without a console window flash):

```powershell
# Show all available command-line options
.\x64\Release\MandelbrotViewer --help

# Export a 4K (default) or 8K/16K high-resolution PNG from a bookmark
.\x64\Release\MandelbrotViewer --export-image seahorse_8k.png --bookmark "Seahorse Valley" --resolution 8k --theme inferno --lighting

# Export a 16K UHD (15360x8640) poster from saved JSON coordinates & custom palette
.\x64\Release\MandelbrotViewer --export-image poster_16k.png --config view.json --resolution 16k

# Zoom from overview into Seahorse Valley (1080p, 30 fps, 15s)
.\x64\Release\MandelbrotViewer --export-movie seahorse.mp4 --bookmark "Seahorse Valley" --start-zoom 1 --end-zoom 85000 --duration 15

# Auto-pick detailed targets in 4K @ 60 fps with Inferno theme and HEVC
.\x64\Release\MandelbrotViewer --export-movie auto_4k.mp4 --auto-target --resolution 4k --fps 60 --duration 30 --codec hevc --theme inferno

# Load coordinates & custom palette JSON saved from "Copy Coordinates & Config"
.\x64\Release\MandelbrotViewer --export-movie custom.mp4 --config view.json --direction in --zoom-speed 1.5 --duration 20
```

Supported flags include:
- **Output & Format**: `--export-image <path>` (PNG still, defaults to 4K), `--export-movie <path>` (MP4 zoom movie, defaults to 1080p), `-o` / `--output <path>`, `--resolution <720p|1080p|1440p|4k|8k|16k|WxH>` (up to 16384 per side / 151 MP for image, 7680×4320 for movie), `--width`, `--height`, `--fps <24|25|30|48|50|60>`, `--duration <1..3600>`, `--codec <h264|hevc>`, `--motion-smoothing` / `--no-motion-smoothing`, `--cycle-speed`, `-q` / `--quiet`.
- **View & Coordinates**: `--config <file.json>`, `--fractal <name>`, `--bookmark <name>`, `--center-x`, `--center-y`, `--start-zoom` / `--zoom`, `--julia <x,y>`, `--julia-x`, `--julia-y`.
- **Zoom Motion**: `--target-x`, `--target-y`, `--direction <in|out>`, `--zoom-speed <0.2..5.0>`, `--end-zoom`, `--auto-target` / `--no-auto-target`, `--seed <uint64>`.
- **Rendering & Theme**: `--iterations`, `--auto-iterations` / `--no-auto-iterations`, `--smooth` / `--no-smooth`, `--coloring <escape-time|stripe|trap-point|trap-cross|trap-ring>`, `--gpu` / `--no-gpu` (`--cpu`), `--theme <name>`, `--frequency`, `--phase`, `--invert` / `--no-invert`, `--interior-color <#RRGGBB|#AARRGGBB|0xAARRGGBB>`, `--histogram` / `--no-histogram`, `--lighting` / `--no-lighting`, `--light-azimuth`, `--light-elevation`, `--light-strength`.

### 5. Console ASCII Mode (Live Terminal Renderer & Auto-Zoom)
`MandelbrotViewer` can also render fractals directly in the terminal using ASCII characters (with automatic 24-bit ANSI TrueColor, 256-color, or pure monochrome ASCII) and live auto-zoom / auto-target exploration matching the GUI:

```powershell
# Launch live interactive ASCII explorer (fits terminal size automatically)
.\x64\Release\MandelbrotViewer --ascii

# Live auto-zoom with automatic interesting target picking (just like GUI Auto-Pick Target)
.\x64\Release\MandelbrotViewer --ascii --auto-zoom --auto-target --theme inferno

# Auto-zoom into a bookmark with custom speed and FPS
.\x64\Release\MandelbrotViewer --ascii --bookmark "Seahorse Valley" --start-zoom 1 --auto-zoom --zoom-speed 1.5 --fps 20

# Render a single plain-ASCII snapshot (great for piping or scripting)
.\x64\Release\MandelbrotViewer --ascii --once --cols 100 --rows 32 --no-color
```

- **Console Flags**: `--ascii` (or `--console`), `--auto-zoom` / `--no-auto-zoom`, `--once`, `--frames <count>`, `--cols <10..512>` (`--width`), `--rows <5..256>` (`--height`), `--char-aspect <0.5..4.0>` (default `2.0`), `--charset <standard|dense|detailed|simple|custom>`, `--color <auto|truecolor|256|none>`, `--no-color`, `--hud` / `--no-hud`, `--fps <1..60>` (default `15`), plus all shared view, config, bookmark, Julia, theme, and zoom-motion flags.
- **Interactive Controls**: `Space`/`P` start/pause auto-zoom, `E` toggle auto-pick target, `V` flip zoom direction (in/out), `[`/`]` adjust zoom speed, `WASD`/Arrow keys pan, `+`/`-` zoom step, `F` cycle fractal, `T` cycle theme, `C` cycle color mode, `M` cycle ASCII charset, `H` toggle HUD, `R` reset view, `Q`/`Esc`/`Ctrl+C` quit.

---

## Build & Run

### Prerequisites
- Windows 11 (ARM64 or x64)
- Visual Studio 2026 (with Desktop development with C++)
- Windows App SDK 2.0 Runtime (installed via NuGet package references)

### Running the Application
Install from GitHub Releases or run the compiled output after building from source:

- **Release Build** (x64 or ARM64):
  ```powershell
  .\x64\Release\MandelbrotViewer.exe
  # or on ARM64:
  .\ARM64\Release\MandelbrotViewer.exe
  ```

- **Debug Build** (x64 or ARM64):
  ```powershell
  .\x64\Debug\MandelbrotViewer.exe
  ```

### Building from Source
Using the Visual Studio Developer Command Prompt:
```cmd
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvarsall.bat" arm64
msbuild MandelbrotViewer.sln /p:Configuration=Release /p:Platform=ARM64
```

---

## Unit Tests

A comprehensive native C++ unit test suite is included in `MandelbrotViewer.Tests`:

### Running Unit Tests
```cmd
.\ARM64\Release\MandelbrotViewer.Tests.exe
```

Or with options:
```cmd
.\ARM64\Release\MandelbrotViewer.Tests.exe --filter MandelbrotEngine
.\ARM64\Release\MandelbrotViewer.Tests.exe --list
```

### Test Coverage
- **Coordinate Transforms**: Center mapping, zoom scaling, aspect ratios, and round-trip coordinate accuracy.
- **Calculation Engines**: Escape-time calculation, fast cardioid checks, smooth vs discrete modes, and cancellation tokens.
- **SIMD Accuracy**: Bit-for-bit scalar agreement across bookmarks, randomized views, odd and tiny images, iteration limits, periodic interiors, subpixel refinement, and Julia/deep-zoom fallbacks.
- **Deep Iteration Skipping**: Conservative eligibility and step budgets, cancellation/rebuild behavior, exact replay guards, and scalar agreement across deep parameters, subpixel samples, and moving views.
- **Fractal Formulas**: Mandelbrot, Burning Ship upright masts, Tricorn conjugate symmetry, Celtic, Buffalo, Cubic Multibrot, Phoenix, and Newton root convergence.
- **Landmark Integrity**: Validates all landmark bookmarks across all 8 fractals to guarantee non-blank, non-flat rendering.
- **Color Theme & LUT**: LUT 4096-entry generation, gradient stop manipulation, interior point coloring, cyclic palette mapping, and multi-basin Newton coloring.
- **Background Rendering**: Pending-request coalescing, cancellation, stale-frame rejection, buffer reuse, error recovery, and equality with synchronous calculation.
- **Animated Presentation**: High-precision viewport transforms, compositor anchor rebasing, guard-band coverage, delayed-frame and direction-change behavior, and viewport image export.
- **Subpixel Sampling**: Exact sample positions across all formulas and deep zooms, deterministic refinement, flat-region skipping, interior coverage and Newton basin colors, and reduced camera-aligned color variation.
- **Julia Views**: Quadratic orbits, the unit disk, deep parameter and critical-point precision, subpixel sampling, point selection and projection, viewport fitting, stale-parameter rejection, and complete shared state.
- **Julia Tours**: Seeded continuous routes around Mandelbrot regions, exterior time allocation around both primary regions, rendered detail, bounded frame steps, critical-orbit escape and return checks, and safe handling of unsupported selections and long frame delays.
- **High-Resolution Image Export**: 4K/8K/16K resolution preset and limit validation, zero-seam banded rendering across lighting/histogram/orbit traps/Julia/deep zooms, GPU strip readback including 16K width strides, progressive preview accumulation, lossless streaming WIC PNG encoding, cancellation preserving existing destinations, and `--export-image` CLI parsing and headless execution.
- **Movie Export**: Exact and deep camera paths, fixed sampling and render-band agreement, 8K H.264/HEVC encoding, MP4 sample tables and timing, rendered playback geometry and colors through 8K, background progress and previews, and cancellation preserving an existing destination.
- **Command-Line Movie Export**: Argument parsing, resolution/codec/theme/bookmark/Julia options, `SerializeViewState` JSON config loading with CLI overrides, invalid/conflicting flag rejection, Windows command-line quoting, and end-to-end headless movie export and cancellation.
- **Console ASCII Mode**: CLI flag parsing and conflict validation, aspect-corrected ASCII/TrueColor/256-color rendering, deterministic seeded auto-zoom and auto-target retargeting, interactive key actions, live HUD formatting, snapshot/streaming output, and cancellation.
