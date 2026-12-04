#pragma once

#include "BackgroundRenderer.h"
#include "ColorTheme.h"
#include "MandelbrotEngine.h"
#include "PaletteSettings.h"

#include <winrt/Microsoft.UI.Xaml.h>
#include <winrt/Microsoft.UI.Xaml.Controls.Primitives.h>
#include <winrt/Microsoft.UI.Xaml.Media.Imaging.h>

#include <cstdint>
#include <memory>
#include <vector>

namespace winrt::MandelbrotViewer::implementation
{
    struct MainWindow;

    class PaletteEditorController
    {
    public:
        explicit PaletteEditorController(MainWindow& window) noexcept;

        void Initialize();
        void Shutdown();
        void StopAnimationAndUncheck();

        bool IsAnimationRunning() const;
        uint64_t PaletteVersion() const noexcept { return m_paletteVersion; }
        Mandelbrot::PaletteSettings SnapshotSettings() const;
        void ApplySettings(const Mandelbrot::PaletteSettings& settings, bool recolorNow = false);
        std::shared_ptr<const Mandelbrot::RenderColorRequest> GetLiveColorRequest();

        void SyncPhaseSliderFromOffset();
        void UpdateGradientPreview();
        void RecolorBuffers(bool includeJulia = true);
        void RecolorBitmap(
            winrt::Microsoft::UI::Xaml::Media::Imaging::WriteableBitmap const& bitmap,
            const Mandelbrot::MandelbrotConfig& config,
            const std::vector<float>& iterations,
            const std::vector<Mandelbrot::SubpixelSamples>& samples);

        // Timer & XAML event handlers
        void OnAnimateTick();
        void OnThemePresetSelectionChanged();
        void OnFrequencySliderChanged(double newValue);
        void OnPhaseSliderChanged(double newValue);
        void OnAnimateToggleClick();
        void OnInvertChanged(bool inverted);
        void OnHistogramToggleChanged();
        void OnLightingToggleChanged();
        void OnLightAzimuthSliderChanged(double newValue);
        void OnLightElevationSliderChanged(double newValue);
        void OnLightStrengthSliderChanged(double newValue);
        void OnStopSelectionChanged();
        void OnAddStopClick();
        void OnRemoveStopClick();
        void OnStopPositionSliderChanged(double newValue);
        void OnStopColorChanged();

    private:
        void PopulateStopSelector();
        void UpdateStopControlsFromSelected();
        void SyncPresetComboToCurrentPreset();

        MainWindow& m_window;
        Mandelbrot::ColorTheme m_theme;
        winrt::Microsoft::UI::Xaml::Media::Imaging::WriteableBitmap m_previewBitmap{ nullptr };
        winrt::Microsoft::UI::Xaml::DispatcherTimer m_animateTimer{ nullptr };
        uint64_t m_paletteVersion{ 1 };
        std::shared_ptr<const Mandelbrot::RenderColorRequest> m_cachedLiveColorRequest;
        uint64_t m_cachedLiveColorVersion{ 0 };
        float m_frequency{ 1.0f };
        float m_phaseOffset{ 0.0f };
        bool m_invertColors{ false };
        uint32_t m_interiorColor{ 0xFF000000 };
        bool m_histogramEqualize{ false };
        Mandelbrot::DirectionalLightingParams m_lighting{};
    };
}
