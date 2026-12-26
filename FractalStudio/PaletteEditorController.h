#pragma once

#include "AudioReactivity.h"
#include "BackgroundRenderer.h"
#include "ColorTheme.h"
#include "FractalEngine.h"
#include "PaletteSettings.h"

#include <winrt/Microsoft.UI.Xaml.h>
#include <winrt/Microsoft.UI.Xaml.Controls.Primitives.h>
#include <winrt/Microsoft.UI.Xaml.Media.Imaging.h>

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace winrt::FractalStudio::implementation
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
        Fractal::PaletteSettings SnapshotSettings() const;
        void ApplySettings(const Fractal::PaletteSettings& settings, bool recolorNow = false);
        void ApplyCustomPalette(
            const std::vector<Fractal::GradientStop>& stops,
            Fractal::GradientInterpolation interpolation,
            std::string activeUserPaletteId = {});
        void RebuildPresetComboBox(std::string_view selectUserPaletteId = {});
        std::shared_ptr<const Fractal::RenderColorRequest> GetLiveColorRequest();

        // Non-destructive live audio modulation overlay (never alters SnapshotSettings or base sliders)
        void SetAudioModulation(const Fractal::AudioModulationState& mod);
        void ClearAudioModulation();

        void SyncPhaseSliderFromOffset();
        void UpdateGradientPreview();
        void RecolorBuffers(bool includeJulia = true);
        void RecolorBitmap(
            winrt::Microsoft::UI::Xaml::Media::Imaging::WriteableBitmap const& bitmap,
            const Fractal::FractalConfig& config,
            const std::vector<float>& iterations,
            const std::vector<Fractal::SubpixelSamples>& samples);

        // Timer & XAML event handlers
        void OnAnimateTick();
        void OnThemePresetSelectionChanged();
        void OnGradientInterpolationSelectionChanged();
        void OnRandomizePaletteClick();
        void OnApplyCosinePresetClick();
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
        struct PresetComboEntry
        {
            enum class Kind { BuiltIn, UserPalette, Custom };
            Kind kind{ Kind::BuiltIn };
            Fractal::PresetTheme preset{ Fractal::PresetTheme::ElectricBlue };
            std::string userPaletteId;
        };

        void PopulateStopSelector();
        void UpdateStopControlsFromSelected();
        void SyncPresetComboToCurrentPreset();
        void SyncInterpolationCombo();

        MainWindow& m_window;
        Fractal::ColorTheme m_theme;
        winrt::Microsoft::UI::Xaml::Media::Imaging::WriteableBitmap m_previewBitmap{ nullptr };
        winrt::Microsoft::UI::Xaml::Media::Imaging::WriteableBitmap m_customSwatchBitmap{ nullptr };
        winrt::Microsoft::UI::Xaml::DispatcherTimer m_animateTimer{ nullptr };
        std::vector<PresetComboEntry> m_presetEntries;
        std::string m_activeUserPaletteId;
        uint64_t m_randomSeedCounter{ 0 };
        uint64_t m_paletteVersion{ 1 };
        std::shared_ptr<const Fractal::RenderColorRequest> m_cachedLiveColorRequest;
        uint64_t m_cachedLiveColorVersion{ 0 };
        float m_frequency{ 1.0f };
        float m_phaseOffset{ 0.0f };
        bool m_invertColors{ false };
        uint32_t m_interiorColor{ 0xFF000000 };
        bool m_histogramEqualize{ false };
        Fractal::DirectionalLightingParams m_lighting{};
        bool m_audioModActive{ false };
        Fractal::AudioModulationState m_audioMod{};
    };
}
