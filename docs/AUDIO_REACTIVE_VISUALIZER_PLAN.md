# Feature 4.6: Audio-Reactive Visualizer & Movie Soundtracks — Implementation Plan

## Goal Description

Add a full end-to-end **Audio-Reactive Visualizer** and **Audio-Driven Movie Export** system to `FractalStudio`:

1. **Live Audio-Reactive Visualizer (WASAPI Loopback & Optional Input)**:
   - Captures Windows system audio via WASAPI render loopback (`AUDCLNT_STREAMFLAGS_LOOPBACK`) out of the box—plus a device selector supporting specific output endpoints and optional microphone/line-in capture devices—with automatic default-device hot-swap (`IMMNotificationClient`) and lock-free SPSC ring-buffer streaming.
   - Runs a zero-dependency C++20 DSP pipeline (`AudioSpectrumAnalyzer`): 2048-point Hann-windowed Radix-2 FFT, 32 log-spaced spectrum bars, bass/mid/treble/RMS extraction, adaptive AGC with silence noise gate, and spectral-flux beat/onset detection with frame-rate-independent smoothing.
   - Modulates fractal visuals **non-destructively** (preserving the user's base sliders, bookmarks, and saved palettes): **Palette Phase Flow**, **Color Frequency Pulse**, **3D Relief Strength**, **3D Light Angle Sweep**, **Animated Zoom Speed Surge**, and **Julia Parameter `c` Orbit Pulse / Tour Speed**, controlled via curated presets (`Beat Pulse`, `Ambient`, `Relief Sculpt`, `Julia Dance`, `Custom`) plus expandable per-target sliders.
   - Renders palette-matched 32-bar live spectrum meters in both the sidebar and an optional sleek floating bottom-left viewport overlay (plus a quick overlay toggle button and `Ctrl+Shift+A` shortcut for `F11` full-screen mode).
2. **Offline Audio-Reactive Movie Export & MP4 Audio Muxing (GUI + CLI)**:
   - Decodes `.mp3`, `.wav`, `.m4a`, `.aac`, `.flac`, and `.wma` tracks via Windows Media Foundation `IMFSourceReader` (with a portable WAV PCM reader for deterministic cross-platform unit tests).
   - Pre-computes a deterministic per-frame `MovieAudioTimeline` using the exact same `AudioSpectrumAnalyzer` and `AudioModulationEvaluator`, warping zoom progress smoothly (while preserving exact `start.zoom` → `endZoom` endpoints) and modulating palette phase, frequency, 3D lighting, and Julia `c` per frame.
   - Encodes trimmed/faded stereo PCM to raw AAC-LC via Windows Media Foundation (`MFAudioFormat_AAC`, 48 kHz, 192 kbps) and muxes a compliant ISO BMFF `soun` (`mp4a` + `esds` + `smhd` + `co64`) track alongside the existing H.264/HEVC video track in `Mp4FileWriter`.
   - Exposes soundtrack selection, track-duration matching, start offset, reactivity presets, and muxing controls in both the **Export Zoom Movie** dialog and the headless CLI (`--audio`, `--audio-offset`, `--audio-preset`, `--audio-sensitivity`, `--audio-smoothing`, `--audio-no-react`, `--audio-no-mux`, `--match-audio-duration`).

---

## Architecture Overview

```mermaid
flowchart LR
    subgraph Live ["Live Mode (WinUI 3)"]
        WASAPI["WASAPI Capture Thread<br/>(Loopback / Mic + Hot-Swap)"] --> Ring["Lock-Free SPSC Ring Buffer<br/>(16384 mono floats)"]
        Ring --> DSP["AudioSpectrumAnalyzer<br/>(2048-pt FFT, AGC, Beat Flux)"]
        DSP --> Eval["AudioModulationEvaluator<br/>(Presets + Per-Target Sliders)"]
        Eval --> Pal["PaletteEditorController<br/>(Non-Destructive Overlay)"]
        Eval --> Zoom["ZoomAnimationController<br/>(Paced Zoom Speed Mult)"]
        Eval --> Julia["JuliaCompanionController<br/>(c Orbit Pulse / Tour Boost)"]
        DSP --> Meters["Sidebar & Viewport<br/>32-Bar Spectrum Bitmaps"]
    end

    subgraph Offline ["Offline Movie Export (GUI & CLI)"]
        File["Audio File<br/>(.mp3/.wav/.m4a/.aac/.flac)"] --> Decode["IMFSourceReader / WAV<br/>(48 kHz Stereo Float PCM)"]
        Decode --> Timeline["MovieAudioTimeline<br/>(Shared DSP -> Per-Frame Curves)"]
        Timeline --> Render["MovieFrameRenderer<br/>(CameraAt + EffectivePaletteAt)"]
        Decode --> AacEnc["MF AAC-LC Encoder MFT<br/>(Raw AAC + AudioSpecificConfig)"]
        Render --> Mux["Mp4FileWriter<br/>(Track 1: H.264/HEVC + Track 2: mp4a)"]
        AacEnc --> Mux
    end
```

---

## Key Design Decisions

> [!IMPORTANT]
> **MSIX Microphone Capability**: Supporting optional Microphone / Line-In capture alongside System Audio Loopback requires adding `<DeviceCapability Name="microphone" />` to [Package.appxmanifest](../FractalStudio/Package.appxmanifest).
> - **Default behavior**: `Default System Audio (Loopback)` uses WASAPI render loopback (`eRender`), which **does not activate the microphone** and triggers **no microphone privacy prompt**.
> - **Optional mic selection**: Only when the user explicitly picks a `[Mic]` device does the capture thread open an `eCapture` stream; if Windows Privacy denies access (`E_ACCESSDENIED`), the UI displays a clear non-fatal status message and remains responsive.

> [!NOTE]
> **Non-Destructive Live Modulation & ViewState Compatibility**:
> - Live audio modulation applies via an overlay (`AudioPaletteModulation`, zoom speed multiplier, and temporary Julia `c` anchor offset) rather than overwriting base sliders. Turning off Audio-Reactive cleanly restores exact base values, and Save Bookmark / Copy Config / PNG Metadata remain unaffected and 100% schema-compatible.
> - **Zoom Pyramid Interaction**: When exporting a movie with an audio track, `PlanZoomKeyframes` in [MovieZoomPyramid.cpp](../FractalCore/MovieZoomPyramid.cpp) disables keyframe resampling whenever per-frame audio palette, lighting, or Julia modulation is active (preventing baked-color mismatches), while keeping zoom-pyramid acceleration enabled for soundtrack-only or zoom-surge-only exports.

---

## Proposed Changes

### Layer 1 — Portable Audio DSP, Reactivity Mapping & Spectrum Rasterizer

Pure C++20 with zero Windows dependencies (fully testable on both Windows MSVC and headless Linux `g++`).

#### [NEW] `FractalCore/AudioReactivity.h`
#### [NEW] `FractalCore/AudioReactivity.cpp`

- **Types & Presets**:
  ```cpp
  enum class AudioReactivityPreset
  {
      BeatPulse = 0,
      Ambient = 1,
      ReliefSculpt = 2,
      JuliaDance = 3,
      Custom = 4
  };

  struct AudioReactivitySettings
  {
      AudioReactivityPreset preset{ AudioReactivityPreset::BeatPulse };
      float sensitivity{ 1.0f };            // [0.1, 3.0]
      float smoothing{ 0.45f };             // [0.0, 0.92]
      float phaseAmount{ 0.85f };           // [0.0, 1.0]
      float frequencyAmount{ 0.35f };       // [0.0, 1.0]
      float lightingStrengthAmount{ 0.70f };// [0.0, 1.0]
      float lightingAzimuthAmount{ 0.30f }; // [0.0, 1.0]
      float zoomSurgeAmount{ 0.75f };       // [0.0, 1.0]
      float juliaAmount{ 0.35f };           // [0.0, 1.0]
      bool showViewportSpectrum{ true };

      static AudioReactivitySettings FromPreset(AudioReactivityPreset preset) noexcept;
      void Sanitize() noexcept;
  };
  ```
  - Preset defaults:
    | Preset | Smoothing | Phase | Freq | Light Str | Light Angle | Zoom Surge | Julia `c` |
    |---|---|---|---|---|---|---|---|
    | **Beat Pulse** | `0.30` | `0.85` | `0.35` | `0.70` | `0.30` | `0.75` | `0.35` |
    | **Ambient** | `0.68` | `0.55` | `0.12` | `0.25` | `0.35` | `0.25` | `0.15` |
    | **Relief Sculpt** | `0.45` | `0.25` | `0.10` | `1.00` | `0.85` | `0.20` | `0.15` |
    | **Julia Dance** | `0.40` | `0.50` | `0.20` | `0.35` | `0.25` | `0.35` | `0.90` |
  - Token/name helpers (`GetAudioPresetName`, `GetAudioPresetToken`, `TryParseAudioPreset`) shared across GUI and CLI.

- **`AudioSpectrumAnalyzer` (2048-point FFT + AGC + Beat Flux)**:
  - Rolling 2048-sample mono ring (`PushSamples(const float* samples, size_t count, uint32_t sampleRate)`).
  - `Analyze(double dtSeconds, float smoothing) -> AudioFrameMetrics`:
    - Applies precomputed Hann window and in-place iterative Cooley-Tukey Radix-2 FFT (`N = 2048`, `< 0.08 ms`).
    - Aggregates magnitude spectrum into **32 log-spaced bars** (`32 Hz` – `min(16 kHz, 0.45 * sr)`) and 3 musical bands: **Bass** (`20–250 Hz`), **Mid** (`250–2000 Hz`), **Treble** (`2000–12000 Hz`), with gentle high-frequency perceptual tilt (`clamp(sqrt(f / 250), 1.0, 3.2)`).
    - **Adaptive AGC + Noise Gate**: Tracks a slow peak envelope (attack `0.2 s`, release `3.5 s`) with `-65 dBFS` (`rms < 5.6e-4f`) silence gate so quiet music remains lively while silence cleanly decays to `0.0` without amplifying noise floor.
    - **Spectral Flux Beat Detector**: Half-wave rectified bass/low-mid spectral flux compared against a `0.75 s` rolling mean (`flux > 1.55 * avg + floor`) with `140 ms` refractory cooldown, producing both a crisp `beatTriggered` flag and an exponentially decaying `beat` impulse (`tau = 0.16 s`).
    - **Frame-Rate-Independent Smoothing**: Attack/release exponential filter (`1 - exp(-dt / tau)`) scaled by `smoothing` so 30/60/120 Hz monitors and 24–60 FPS movie exports behave consistently.

- **`AudioModulationEvaluator`**:
  - Converts `(AudioFrameMetrics, AudioReactivitySettings, dtSeconds)` into bounded non-destructive `AudioModulationState`:
    - `phaseDelta` (integrated continuously, wrapped `[0, 1)`): rate `sensitivity * phaseAmount * (0.08 * rms + 0.45 * bass + 0.90 * beat)` cycles/s.
    - `frequencyScale`: `clamp(1.0 + sensitivity * frequencyAmount * (0.28 * bass + 0.22 * beat), 0.25, 2.5)`.
    - `lightStrengthScale`: `clamp(1.0 + sensitivity * lightingStrengthAmount * (0.55 * bass + 0.45 * beat), 0.25, 2.5)`.
    - `lightAzimuthDeltaDeg`: smoothly integrated `sensitivity * lightingAzimuthAmount * (45.0 * mid + 75.0 * treble) * dt` wrapped `[0, 360)`.
    - `zoomSpeedMultiplier`: `clamp(1.0 + sensitivity * zoomSurgeAmount * (0.70 * bass + 0.90 * beat - 0.18), 0.35, 2.75)`.
    - `juliaOffsetX / Y`: bounded smooth Lissajous/orbital offset of radius `sensitivity * juliaAmount * (0.015 * bass + 0.010 * mid + 0.018 * beat)` (plus `juliaTourSpeedMultiplier` for active Julia Tours).

- **Palette-Tinted Spectrum Bar Rasterizer (`RenderSpectrumBarsBgra`)**:
  - Renders the 32-bar spectrum + peak hold caps + subtle beat pulse glow into any BGRA pixel buffer using the active `ColorTheme` 4096-entry LUT (supports dark/light/high-contrast backdrops cleanly).

---

### Layer 2 — Windows WASAPI Loopback & Input Capture Engine

#### [NEW] `FractalCore/AudioCapture.h`
#### [NEW] `FractalCore/AudioCapture.cpp`

- Guarded with `#ifdef _WIN32` (clean stub on non-Windows so portable tests continue to compile seamlessly); links `mmdevapi.lib` and `ole32.lib` via `#pragma comment(lib, ...)`.
- **`EnumerateAudioSources() -> std::vector<AudioInputDevice>`**:
  - Entry 0 is always `{ id = L"", displayName = L"Default System Audio (Loopback)", isLoopback = true, isDefault = true }`.
  - Appends active `eRender` endpoints (`L"Loopback: " + friendlyName`) followed by active `eCapture` endpoints (`L"Mic / Input: " + friendlyName`) via `IMMDeviceEnumerator`.
  - Handles headless environments with zero audio endpoints gracefully without throwing.
- **`AudioCaptureEngine`**:
  - Dedicated MTA capture thread (`COINIT_MULTITHREADED`) with lock-free SPSC ring buffer (`16384` mono floats ≈ 340 ms at 48 kHz).
  - **Loopback Mode**: Activates `IAudioClient` with `AUDCLNT_STREAMFLAGS_LOOPBACK` in shared mode; polls `GetNextPacketSize` on a 10 ms waitable timer/event and feeds zero-filled silence frames whenever no packets arrive for `> 30 ms` (avoids keeping Bluetooth A2DP streams awake while ensuring spectrum meters decay smoothly on pause).
  - **Microphone / Input Mode**: Opens `eCapture` endpoint in shared event-driven mode; translates `E_ACCESSDENIED` into a clean user-facing diagnostic string (`LastError()`).
  - **Automatic Format Downmix**: Inspects `WAVEFORMATEX` / `WAVEFORMATEXTENSIBLE` subformat (`KSDATAFORMAT_SUBTYPE_IEEE_FLOAT` and 16/24/32-bit `KSDATAFORMAT_SUBTYPE_PCM`), averaging arbitrary channel counts (mono, stereo, 5.1/7.1) to mono float32 in `[-1, 1]`.
  - **Hot-Swap Resilience**: Registers an internal `IMMNotificationClient` when tracking Default System Audio; `OnDefaultDeviceChanged(eRender, eConsole, ...)` and `AUDCLNT_E_DEVICE_INVALIDATED` trigger seamless automatic re-initialization on the new endpoint.

---

### Layer 3 — Offline Audio Decoder, Movie Timeline & AAC MP4 Muxer

#### [NEW] `FractalCore/AudioTrack.h`
#### [NEW] `FractalCore/AudioTrack.cpp`

- **`DecodedAudioTrack`**: `uint32_t sampleRate` (48000 Hz), `uint16_t channels` (2), `std::vector<float> interleavedPcm`, `double totalSourceDurationSeconds`.
- **`ProbeAudioTrackDuration(path)` & `LoadAudioTrack(path, startOffsetSeconds, maxDurationSeconds, cancel)`**:
  - Uses Windows Media Foundation **`IMFSourceReader`** (`mfreadwrite.lib`) configured to output `MFAudioFormat_Float`, `48000 Hz`, `2 channels`—supporting `.mp3`, `.wav`, `.m4a`, `.aac`, `.flac`, `.wma`, and audio from `.mp4`.
  - Applies a clean `50 ms` raised-cosine fade-out if the track is trimmed before its natural end (and zero-pads silence if the audio track is shorter than the movie).
  - Includes a portable PCM `.wav` reader/writer helper (`LoadWavPcm` / `WriteWavPcm`) for deterministic unit tests without external media files.
- **`BuildMovieAudioTimeline(track, fps, frameCount, settings, isJulia)`**:
  - Runs the shared `AudioSpectrumAnalyzer` + `AudioModulationEvaluator` deterministically across frames `0 .. frameCount - 1` (`dt = 1.0 / fps`) to build `std::vector<MovieAudioFrame>`:
    - `phaseOffsetDelta`, `frequencyScale`, `lightStrengthScale`, `lightAzimuthDeltaDeg`, `juliaOffsetX`, `juliaOffsetY`, and normalized monotonic `zoomProgress` in `[0, 1]` (integrating `zoomSpeedMultiplier` and normalizing so frame `0` is exact `start.zoom` and frame `N - 1` is exact `endZoom`).
- **`EncodeStereoPcmToAac(track, bitrateBps = 192000, cancel)`**:
  - Discovers the built-in Windows Media Foundation AAC Encoder MFT (`MFAudioFormat_AAC`), converts stereo float32 PCM to clamped int16 PCM (required by the Windows AAC MFT), encodes raw AAC-LC frames (`MF_MT_AAC_PAYLOAD_TYPE = 0`, 1024 samples/frame), and extracts the 2-byte ISO 14496-3 `AudioSpecificConfig` (falling back to computed `(2 << 11) | (srIdx << 7) | (ch << 3)` if `MF_MT_USER_DATA` is absent).
  - Exposes `HasAacEncoderMft()` probe helper (mirroring `HasHevcEncoderMft` in `MovieTests.cpp`).

#### [MODIFY] [Mp4Muxer.h](../FractalCore/Mp4Muxer.h) & [Mp4Muxer.cpp](../FractalCore/Mp4Muxer.cpp)
- Add `Mp4AudioConfig` (`sampleRate`, `channels`, `avgBitrate`, `maxBitrate`, `audioSpecificConfig`) and `Mp4AudioSampleEntry` (`offset`, `bytes`, `durationSamples`).
- Add `Mp4FileWriter::WriteAudioSample(const uint8_t* data, size_t size, uint32_t durationSamples)` writing raw AAC payloads into `mdat` alongside video samples.
- Update `Mp4FileWriter::Finalize(..., const Mp4AudioConfig* audioConfig = nullptr)`:
  - When no audio samples exist, emits the **exact same single-track MP4 bytes** as today (zero regression).
  - When audio samples exist:
    - Patches `mvhd` `next_track_ID` to `3`.
    - Appends Track 2 (`trak`): `tkhd` (track ID `2`, **audio volume `0x0100`**, width/height `0`), `mdhd` (timescale = `sampleRate`), `hdlr` (`"soun"`), `smhd`, `dinf`/`dref`/`url `, and `stbl` with `stsd` (`mp4a` + compliant ISO 14496-14 `esds`), run-length `stts`, `stsc`, `stsz`, and 64-bit `co64`.

#### [MODIFY] [MovieWriter.h](../FractalCore/MovieWriter.h) & [MovieWriter.cpp](../FractalCore/MovieWriter.cpp)
- Add `MovieWriter::SetAudioTrack(const EncodedAacTrack& track)`, writing all AAC frames into `Mp4FileWriter` and passing `Mp4AudioConfig` to `muxer.Finalize(...)`.

#### [MODIFY] [MoviePlan.h](../FractalCore/MoviePlan.h), [MoviePlan.cpp](../FractalCore/MoviePlan.cpp), [MovieFrameRenderer.cpp](../FractalCore/MovieFrameRenderer.cpp), [MovieZoomPyramid.cpp](../FractalCore/MovieZoomPyramid.cpp), [MovieExport.cpp](../FractalCore/MovieExport.cpp)
- Extend `MoviePlan` with:
  ```cpp
  std::wstring audioPath;
  double audioStartOffsetSeconds{ 0.0 };
  bool audioReactEnabled{ true };
  bool audioMuxEnabled{ true };
  AudioReactivitySettings audioReactivity{};
  ```
- Add `MoviePlan::PrepareAudioTimeline(const std::atomic<bool>& cancel)` (populates `m_audioFrames` + optional decoded track for muxing) and pure thread-safe lookup helpers:
  - `ZoomAt(double frameIndex)` uses interpolated `zoomProgress` when audio zoom-surge is active.
  - `PhaseAt(double frameIndex)` adds interpolated `phaseOffsetDelta`.
  - `EffectivePaletteAt(double frameIndex) -> PaletteSettings` returns modulated `phaseOffset`, `frequency`, `lighting.strength`, and `lighting.azimuthDeg`.
  - `CameraAt(double frameIndex)` adds interpolated `(juliaOffsetX, juliaOffsetY)` when `start.juliaSet` and `juliaAmount > 0`.
- Update [MovieFrameRenderer.cpp](../FractalCore/MovieFrameRenderer.cpp) so both GPU band rendering (`RenderGpuMovieBand`) and CPU band rendering (`RenderBandedRect`) read `EffectivePaletteAt(frameIndex)` (modulated frequency + phase + 3D lighting).
- Update [MovieZoomPyramid.cpp](../FractalCore/MovieZoomPyramid.cpp) (`PlanZoomKeyframes`) to return disabled when `plan.HasAudioVisualModulation()` (palette/lighting/Julia modulation active), while still allowing zoom-pyramid optimization for soundtrack-only or zoom-surge-only exports.
- Update [MovieExport.cpp](../FractalCore/MovieExport.cpp) (`MovieExporter::Run`) to load audio + build `MovieAudioTimeline`, encode AAC when `audioMuxEnabled`, and pass the encoded AAC track to `MovieWriter` before `writer.Finish()`.

---

### Layer 4 — Headless CLI Support

#### [MODIFY] [MovieCliParser.cpp](../FractalCore/MovieCliParser.cpp) & [MovieCli.cpp](../FractalCore/MovieCli.cpp)
- Add CLI flags for `--export-movie`:
  - `--audio <path>` — audio soundtrack path (`.mp3`, `.wav`, `.m4a`, `.aac`, `.flac`, `.wma`)
  - `--audio-offset <seconds>` — start offset into audio file (`>= 0`, default `0`)
  - `--audio-preset <beat-pulse|ambient|relief-sculpt|julia-dance>` — reactivity preset
  - `--audio-sensitivity <0.1..3.0>` — master reactivity sensitivity
  - `--audio-smoothing <0.0..0.92>` — temporal smoothing
  - `--audio-no-react` — mux soundtrack without audio-driven visual modulation
  - `--audio-no-mux` — modulate visuals from audio without muxing an audio track into MP4
  - `--match-audio-duration` — auto-set movie duration from remaining audio length (clamped `1..3600` s; conflicts with explicit `--duration`)
- Validate conflicting/missing combinations cleanly (e.g., `--audio-offset` without `--audio`, `--audio` with `--export-image` or `--ascii`, `--audio-no-react` combined with `--audio-no-mux`).
- Update `MovieCliUsage()` help text.

---

### Layer 5 — WinUI 3 Live Visualizer Controller & Viewport Integration

#### [NEW] `FractalStudio/AudioVisualizerController.h`
#### [NEW] `FractalStudio/AudioVisualizerController.cpp`

- Cohesive subsystem controller owned by `MainWindow` (following the exact pattern of `PaletteEditorController`, `ZoomAnimationController`, `JuliaCompanionController`, `UserLibraryController`, `ExportDialogController`).
- Owns `Fractal::AudioCaptureEngine`, `Fractal::AudioSpectrumAnalyzer`, `Fractal::AudioModulationEvaluator`, sidebar `WriteableBitmap` (`256×44`), viewport `WriteableBitmap` (`288×48`), and `CompositionTarget::Rendering` revoker (throttled to smooth 30–60 FPS with `steady_clock` `dt`).
- Coordinates cleanly with sibling controllers:
  - **Pause/Resume around blocking exports**: Automatically suspends live WASAPI capture while `ExportDialogController` runs a blocking still/movie export, and cleanly tears down on `MainWindow::~MainWindow()`.
  - **Device Management**: Populates `AudioSourceComboBox`, refreshes device list on demand, handles device hot-swap notifications, and surfaces friendly status messages (e.g., `"Listening: Speakers (Loopback)"` or `"Microphone access denied in Windows Privacy Settings"`).
  - **UI Sync**: Updates Bass / Mid / Treble / Beat live indicators and renders both spectrum `WriteableBitmap`s using `RenderSpectrumBarsBgra` with the live `ColorTheme`.

#### [MODIFY] [PaletteEditorController.h](../FractalStudio/PaletteEditorController.h) & [PaletteEditorController.cpp](../FractalStudio/PaletteEditorController.cpp)
- Add `AudioPaletteModulation` overlay (`SetAudioModulation`, `ClearAudioModulation`):
  - `SnapshotSettings()` continues returning the user's clean base settings.
  - `GetLiveColorRequest()` applies `phaseDelta`, `frequencyScale`, `lightStrengthScale`, and `lightAzimuthDelta` on top of base settings.
  - During static views, `ApplyAudioModulation` recolors `MainBitmap()` (and visible Julia bitmap) at ~60 FPS (`~1.5 ms`). During active `ZoomAnimationController` zooming, updates `GetLiveColorRequest()` without thrashing `m_paletteVersion` (avoiding VSync stalls while off-thread GPU renders carry modulated palette/lighting continuously, plus optional fast recolor when `LastColorTimeMs() < 6.0`).

#### [MODIFY] [ZoomAnimationController.h](../FractalStudio/ZoomAnimationController.h) & [ZoomAnimationController.cpp](../FractalStudio/ZoomAnimationController.cpp)
- In `OnRendering()`, query `m_window.Audio().CurrentZoomSpeedMultiplier()` and pass `std::clamp(m_zoomSpeed * mult, 0.1, Fractal::MaxMovieZoomSpeed * 1.5)` into `m_zoomPacer.AdvanceSpeed(...)`, preserving guard-band braking and smooth VSync pacing.

#### [MODIFY] [JuliaCompanionController.h](../FractalStudio/JuliaCompanionController.h) & [JuliaCompanionController.cpp](../FractalStudio/JuliaCompanionController.cpp)
- Add `ApplyAudioJuliaModulation(double offsetX, double offsetY, double tourSpeedMult)` and `ClearAudioJuliaModulation()`:
  - When `m_traveling` (Random Tour) is active: multiplies tour advance rate by `tourSpeedMult`.
  - When static Julia is visible: records base `(m_audioBaseJuliaX, m_audioBaseJuliaY)` on engage (reset whenever the user picks a new point or clicks "Use Center"), submits throttled non-clogging renders at `(baseX + offsetX, baseY + offsetY)` (~15–20 Hz), and restores exact `(baseX, baseY)` when stopped.

#### [MODIFY] [MainWindow.xaml](../FractalStudio/MainWindow.xaml), [MainWindow.xaml.h](../FractalStudio/MainWindow.xaml.h), [MainWindow.xaml.cpp](../FractalStudio/MainWindow.xaml.cpp), [MainWindow.Navigation.cpp](../FractalStudio/MainWindow.Navigation.cpp)
- **Sidebar**: Add `Audio-Reactive Visualizer` section with master `ToggleSwitch`, status text, audio source `ComboBox` + refresh button, live palette-tinted `SidebarSpectrumImage` + Bass/Mid/Treble pill indicators, preset `ComboBox`, Sensitivity & Smoothing sliders, `Show On-Canvas Spectrum Bar` toggle, and collapsible `Per-Target Modulation` `Expander` (6 target sliders).
- **Viewport Overlays**:
  - Add floating bottom-left `ViewportSpectrumOverlay` (`Border` + `Image x:Name="ViewportSpectrumImage"`, `IsHitTestVisible="False"`) that displays smoothly in both windowed and `F11` full-screen / `Esc` sidebar-hidden modes (repositioning cleanly if Julia Tour PiP occupies the main corner).
  - Add floating bottom-right `OverlayAudioToggleButton` (`\uE8D6` MusicNote icon) next to `OverlayPlayZoomButton` + `Ctrl+Shift+A` `KeyboardAccelerator`.

#### [MODIFY] [ExportDialogController.cpp](../FractalStudio/ExportDialogController.cpp)
- Extend `OnExportMovieClick` `ContentDialog` with an **Audio Soundtrack & Reactivity** section:
  - File picker (`*.mp3;*.wav;*.m4a;*.aac;*.flac;*.wma`) + Clear button + detected track duration + `Match Track Duration` button.
  - `Start offset (s)` `NumberBox`.
  - `Drive visual reactivity from soundtrack` checkbox + reactivity preset `ComboBox` (initialized from the live `AudioVisualizerController` settings).
  - `Include audio track in MP4 (AAC 192 kbps)` checkbox.

#### [MODIFY] [Package.appxmanifest](../FractalStudio/Package.appxmanifest), [FractalCore.vcxproj](../FractalCore/FractalCore.vcxproj), [FractalStudio.vcxproj](../FractalStudio/FractalStudio.vcxproj), [FractalStudio.Tests.vcxproj](../FractalStudio.Tests/FractalStudio.Tests.vcxproj), [FEATURE_IDEAS.md](FEATURE_IDEAS.md)
- Add `<DeviceCapability Name="microphone" />` to `Package.appxmanifest`.
- Register all new headers/sources across the three `.vcxproj` files.
- Mark Feature `4.6` as implemented in `docs/FEATURE_IDEAS.md` once verified.

---

## Verification Plan

### Automated Tests

1. **New Portable & Windows Test Suite (`FractalStudio.Tests/AudioReactivityTests.cpp`)**:
   - **FFT & Band Separation**: Synthetic 60 Hz (bass), 1000 Hz (mid), and 6000 Hz (treble) sine waves dominate their expected bands and log-spaced spectrum bar buckets.
   - **Silence Gate & Decay**: Zero input and `-80 dBFS` noise decay cleanly to `0.0` across all bands/bars without AGC blowup.
   - **Beat / Onset Detection**: Synthetic 120 BPM kick-drum pulse train triggers `beatTriggered` at expected intervals while honoring the 140 ms refractory cooldown.
   - **Presets & Modulation Bounds**: All presets sanitize cleanly, stay strictly finite and within documented clamp bounds even under clipped/NaN input, and `Custom` preserves manual slider settings.
   - **Offline Timeline & WAV Round-Trip**: `BuildMovieAudioTimeline` is 100% deterministic, guarantees monotonic `zoomProgress` with exact endpoints (`0.0` at frame 0, `1.0` at final frame), and produces distinct `EffectivePaletteAt(frame)` values on beat vs. quiet frames.
   - **Spectrum Rasterizer**: `RenderSpectrumBarsBgra` handles edge dimensions safely and produces palette-colored non-blank bars for active spectra.
   - **Windows WASAPI Smoke Test**: `EnumerateAudioSources()` succeeds without throwing even on headless CI runners with no hardware audio endpoints and always lists `Default System Audio (Loopback)` first.
2. **MP4 Audio Muxing & End-to-End Movie Export Tests ([MovieTests.cpp](../FractalStudio.Tests/MovieTests.cpp))**:
   - **Unconditional MP4 Box Verification**: Write synthetic raw AAC frames via `Mp4FileWriter::WriteAudioSample` + `Finalize` and parse resulting binary boxes to verify `mvhd.next_track_ID == 3`, Track 2 `tkhd` volume `0x0100`, `hdlr == "soun"`, `smhd`, `mp4a`, `esds`, `stts`, `stsz`, and `co64`.
   - **End-to-End Audio-Reactive Movie Export & Playback**: Generate a temporary 2-second 48 kHz stereo `.wav` with loud bass kicks, run `MovieExporter` with `audioPath` + `BeatPulse` reactivity + `audioMuxEnabled = true`, and verify via `IMFSourceReader` that:
     - Video stream decodes cleanly at expected dimensions/frame count and exhibits measurable visual modulation vs. a silent export of the same `MoviePlan`.
     - Audio stream (`MF_SOURCE_READER_FIRST_AUDIO_STREAM`, when `HasAacEncoderMft()`) decodes cleanly to stereo 48 kHz PCM with non-zero audio energy and matching duration.
3. **CLI Parsing & Validation Tests ([MovieCliTests.cpp](../FractalStudio.Tests/MovieCliTests.cpp))**:
   - Verify parsing of `--audio`, `--audio-offset`, `--audio-preset`, `--audio-sensitivity`, `--audio-smoothing`, `--audio-no-react`, `--audio-no-mux`, `--match-audio-duration`, plus rejection of invalid ranges and conflicting flags (`--audio` with `--export-image` / `--ascii`, `--audio-no-react` + `--audio-no-mux`, `--duration` + `--match-audio-duration`).
4. **Build & CI Verification**:
   - Local Linux portable C++20 compilation (`-std=c++20 -O2 -fopenmp -Wall -Wextra -Werror`) and test execution of all portable unit tests before committing.
   - Full Windows GitHub Actions CI (`x64 Release` + `ARM64 Release`, zero compiler/shader warnings, 100% pass rate on `FractalStudio.Tests.exe`, and `Release (MSIX)` package validation).

### Manual Verification (on Windows 11)
1. **System Audio Loopback**: Play music (Spotify/YouTube), toggle **Audio-Reactive Visualizer** on (keeping `Default System Audio (Loopback)`), and confirm 32-bar spectrum reacts immediately in both sidebar and bottom-left viewport overlay with zero mic privacy prompt. Pause music and confirm meters decay cleanly to zero.
2. **Device Hot-Swap & Optional Mic**: Switch default Windows playback device (e.g. speakers ↔ headphones) while active and verify capture resumes automatically without toggling off. Select a `[Mic]` device and verify clap/voice response (or clean permission-denied status if mic is disabled in Windows Privacy).
3. **Presets, Sliders & Non-Destructive Restore**: Cycle through `Beat Pulse`, `Ambient`, `Relief Sculpt` (with 3D Lighting on), `Julia Dance` (with Julia Companion open and during Julia Tour), and Live Animated Zoom. Turn Audio-Reactive off and verify base sliders and Julia `c` restore cleanly.
4. **Full-Screen `F11` Experience**: Enter `F11`, toggle Audio-Reactive via `Ctrl+Shift+A` or the bottom-right MusicNote overlay button, and confirm smooth 60 FPS visuals + sleek bottom-left spectrum bar.
5. **Offline Audio-Reactive Movie Export**: Export a 10–15 s movie via **Export Zoom Movie** (and via CLI `FractalStudio --export-movie out.mp4 --audio track.mp3 --audio-preset beat-pulse --duration 10`), play the resulting `.mp4` in Windows Media Player / VLC, and confirm synchronized audio playback and beat-reactive visuals.
