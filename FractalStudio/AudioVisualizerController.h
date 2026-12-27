#pragma once

#include "AudioCapture.h"
#include "AudioReactivity.h"

#include <winrt/Microsoft.UI.Xaml.h>
#include <winrt/Microsoft.UI.Xaml.Media.h>
#include <winrt/Microsoft.UI.Xaml.Media.Imaging.h>

#include <chrono>
#include <string>
#include <vector>

namespace winrt::FractalStudio::implementation
{
    struct MainWindow;

    class AudioVisualizerController
    {
    public:
        explicit AudioVisualizerController(MainWindow& window) noexcept;

        void Initialize();
        void Shutdown();

        void PauseForExport();
        void ResumeAfterExport();

        bool IsActive() const noexcept { return m_active; }
        const Fractal::AudioReactivitySettings& Settings() const noexcept { return m_settings; }
        double CurrentZoomSpeedMultiplier() const noexcept
        {
            return m_active ? m_currentMod.zoomSpeedMultiplier : 1.0;
        }

        void SyncThemeVisuals();
        void UpdateViewportSpectrumVisibility();
        void RefreshSidebarMeter();

        // XAML event handlers forwarded from MainWindow
        void Toggle();
        void OnToggleChanged();
        void OnSourceSelectionChanged();
        void OnRefreshSourcesClick();
        void OnPresetSelectionChanged();
        void OnSensitivitySliderChanged(double newValue);
        void OnSmoothingSliderChanged(double newValue);
        void OnTargetSliderChanged();
        void OnViewportSpectrumToggled();

    private:
        bool StartCaptureForSelectedSource();
        void StopCapture(bool clearUiToggle, wchar_t const* statusMessage = nullptr);
        void OnRendering();
        void RefreshDevices(std::wstring const& preserveId = {});
        void SyncControlsFromSettings();
        void UpdateOverlayButtonVisual();
        void RenderSidebarSpectrum(const Fractal::AudioFrameMetrics& metrics);
        void UpdateSidebarBandsReadout(const Fractal::AudioFrameMetrics& metrics);
        void RenderMeters(const Fractal::AudioFrameMetrics& metrics);
        void ClearMeters();
        void SetStatusText(std::wstring const& message);

        MainWindow& m_window;
        Fractal::AudioCaptureEngine m_capture;
        Fractal::AudioSpectrumAnalyzer m_analyzer;
        Fractal::AudioModulationEvaluator m_evaluator;
        Fractal::AudioReactivitySettings m_settings{
            Fractal::AudioReactivitySettings::FromPreset(Fractal::AudioReactivityPreset::BeatPulse)
        };
        Fractal::AudioModulationState m_currentMod{};
        Fractal::AudioFrameMetrics m_lastMetrics{};
        std::vector<Fractal::AudioInputDevice> m_devices;
        std::vector<float> m_drainScratch;

        winrt::Microsoft::UI::Xaml::Media::Imaging::WriteableBitmap m_sidebarSpectrumBitmap{ nullptr };
        winrt::Microsoft::UI::Xaml::Media::Imaging::WriteableBitmap m_viewportSpectrumBitmap{ nullptr };
        winrt::Microsoft::UI::Xaml::Media::CompositionTarget::Rendering_revoker m_renderingRevoker{};

        bool m_active{ false };
        bool m_pausedForExport{ false };
        std::wstring m_lastDeviceLabel;
        std::chrono::steady_clock::time_point m_lastTickTime{};
        std::chrono::steady_clock::time_point m_lastUiTextTime{};
    };
}
