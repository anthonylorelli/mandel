#include "pch.h"
#include "PaletteEditorController.h"
#include "MainWindow.xaml.h"
#include "ViewportInteractionHelper.h"

#include <algorithm>
#include <cmath>
#include <sstream>

using namespace winrt;
using namespace Microsoft::UI::Xaml;
using namespace Microsoft::UI::Xaml::Controls;
using namespace Microsoft::UI::Xaml::Media::Imaging;

namespace winrt::MandelbrotViewer::implementation
{
    PaletteEditorController::PaletteEditorController(MainWindow& window) noexcept
        : m_window(window)
    {
    }

    void PaletteEditorController::Initialize()
    {
        {
            ScopedEventSuppress suppress(m_window.SuppressEventDepth());

            // Initialize preview bitmap (256 x 1)
            m_previewBitmap = WriteableBitmap(256, 1);
            m_window.PalettePreviewImage().Source(m_previewBitmap);

            // Populate Theme Presets plus a trailing "Custom Palette" entry so editing stops
            // switches selection away from built-in presets and allows clean re-selection.
            const auto& presets = Mandelbrot::GetAllPresets();
            for (const auto& preset : presets)
            {
                m_window.ThemePresetComboBox().Items().Append(box_value(Mandelbrot::GetPresetName(preset)));
            }
            m_window.ThemePresetComboBox().Items().Append(
                box_value(Mandelbrot::GetPresetName(Mandelbrot::PresetTheme::Custom)));
            m_window.ThemePresetComboBox().SelectedIndex(0);

            // Setup live palette phase animation timer
            auto weak = m_window.GetWeak();
            m_animateTimer = DispatcherTimer();
            m_animateTimer.Interval(std::chrono::milliseconds(25));
            m_animateTimer.Tick([weak](auto&&, auto&&)
            {
                if (auto self = weak.get(); self && !self->IsClosed())
                {
                    self->Palette().OnAnimateTick();
                }
            });

            PopulateStopSelector();
        }

        UpdateGradientPreview();
    }

    void PaletteEditorController::Shutdown()
    {
        if (m_animateTimer)
        {
            m_animateTimer.Stop();
        }
    }

    void PaletteEditorController::StopAnimationAndUncheck()
    {
        if (m_animateTimer)
        {
            m_animateTimer.Stop();
        }
        if (m_window.AnimateToggle())
        {
            m_window.AnimateToggle().IsChecked(false);
        }
    }

    bool PaletteEditorController::IsAnimationRunning() const
    {
        return m_animateTimer && m_animateTimer.IsEnabled();
    }

    Mandelbrot::PaletteSettings PaletteEditorController::SnapshotSettings() const
    {
        Mandelbrot::PaletteSettings settings;
        settings.theme = m_theme;
        settings.frequency = m_frequency;
        settings.phaseOffset = m_phaseOffset;
        settings.invert = m_invertColors;
        settings.interiorColor = m_interiorColor;
        settings.lighting = m_lighting;
        settings.histogramEqualize = m_histogramEqualize;
        return settings;
    }

    void PaletteEditorController::ApplySettings(const Mandelbrot::PaletteSettings& settings, bool recolorNow)
    {
        StopAnimationAndUncheck();

        m_theme = settings.theme;
        m_theme.RebuildLut();
        m_frequency = (std::isfinite(settings.frequency) && settings.frequency > 0.0f)
            ? settings.frequency
            : 1.0f;
        if (std::isfinite(settings.phaseOffset))
        {
            const float wrapped = settings.phaseOffset - std::floor(settings.phaseOffset);
            m_phaseOffset = (wrapped >= 1.0f) ? 0.0f : wrapped;
        }
        else
        {
            m_phaseOffset = 0.0f;
        }
        m_invertColors = settings.invert;
        m_interiorColor = settings.interiorColor;
        m_histogramEqualize = settings.histogramEqualize;
        m_lighting = settings.lighting;
        if (!std::isfinite(m_lighting.azimuthDeg)) m_lighting.azimuthDeg = 135.0f;
        m_lighting.azimuthDeg = std::fmod(m_lighting.azimuthDeg, 360.0f);
        if (m_lighting.azimuthDeg < 0.0f) m_lighting.azimuthDeg += 360.0f;
        if (!std::isfinite(m_lighting.elevationDeg))
        {
            m_lighting.elevationDeg = 45.0f;
        }
        else
        {
            m_lighting.elevationDeg = std::clamp(
                m_lighting.elevationDeg,
                Mandelbrot::DirectionalLightingParams::MinElevationDeg,
                Mandelbrot::DirectionalLightingParams::MaxElevationDeg);
        }
        if (!std::isfinite(m_lighting.strength))
        {
            m_lighting.strength = 1.0f;
        }
        else
        {
            m_lighting.strength = std::clamp(
                m_lighting.strength,
                Mandelbrot::DirectionalLightingParams::MinStrength,
                Mandelbrot::DirectionalLightingParams::MaxStrength);
        }

        ++m_paletteVersion;
        m_cachedLiveColorRequest.reset();

        {
            ScopedEventSuppress suppress(m_window.SuppressEventDepth());

            SyncPresetComboToCurrentPreset();

            if (auto freqSlider = m_window.FrequencySlider())
            {
                freqSlider.Value(std::clamp(static_cast<double>(m_frequency), freqSlider.Minimum(), freqSlider.Maximum()));
            }
            if (auto freqText = m_window.FrequencyValueText())
            {
                const int decimals = (m_frequency < 0.01f) ? 4 : ((m_frequency < 0.1f) ? 3 : 2);
                freqText.Text(FormatFloat(m_frequency, decimals) + L"x");
            }

            SyncPhaseSliderFromOffset();

            if (auto invertCb = m_window.InvertCheckBox())
            {
                invertCb.IsChecked(m_invertColors);
            }
            if (auto histToggle = m_window.HistogramToggle())
            {
                histToggle.IsOn(m_histogramEqualize);
            }
            if (auto lightToggle = m_window.LightingToggle())
            {
                lightToggle.IsOn(m_lighting.enabled);
            }
            if (auto lightPanel = m_window.LightingSettingsPanel())
            {
                lightPanel.Visibility(m_lighting.enabled ? Visibility::Visible : Visibility::Collapsed);
            }
            if (auto azSlider = m_window.LightAzimuthSlider())
            {
                azSlider.Value(std::clamp(static_cast<double>(m_lighting.azimuthDeg), azSlider.Minimum(), azSlider.Maximum()));
            }
            if (auto azText = m_window.LightAzimuthValueText())
            {
                azText.Text(winrt::to_hstring(static_cast<int>(std::lround(m_lighting.azimuthDeg))) + L"\u00B0");
            }
            if (auto elSlider = m_window.LightElevationSlider())
            {
                elSlider.Value(std::clamp(static_cast<double>(m_lighting.elevationDeg), elSlider.Minimum(), elSlider.Maximum()));
            }
            if (auto elText = m_window.LightElevationValueText())
            {
                elText.Text(winrt::to_hstring(static_cast<int>(std::lround(m_lighting.elevationDeg))) + L"\u00B0");
            }
            if (auto strSlider = m_window.LightStrengthSlider())
            {
                strSlider.Value(std::clamp(static_cast<double>(m_lighting.strength), strSlider.Minimum(), strSlider.Maximum()));
            }
            if (auto strText = m_window.LightStrengthValueText())
            {
                strText.Text(FormatFloat(m_lighting.strength, 2));
            }
        }

        PopulateStopSelector();
        UpdateGradientPreview();

        if (recolorNow)
        {
            RecolorBuffers();
        }
    }

    std::shared_ptr<const Mandelbrot::RenderColorRequest> PaletteEditorController::GetLiveColorRequest()
    {
        if (!m_cachedLiveColorRequest || m_cachedLiveColorVersion != m_paletteVersion)
        {
            auto req = std::make_shared<Mandelbrot::RenderColorRequest>();
            req->palette = SnapshotSettings();
            req->fastLiveSubpixels = true;
            req->paletteVersion = m_paletteVersion;
            m_cachedLiveColorRequest = std::move(req);
            m_cachedLiveColorVersion = m_paletteVersion;
        }
        return m_cachedLiveColorRequest;
    }

    void PaletteEditorController::SyncPhaseSliderFromOffset()
    {
        ScopedEventSuppress suppress(m_window.SuppressEventDepth());
        if (m_window.PhaseSlider())
        {
            m_window.PhaseSlider().Value(m_phaseOffset);
        }
        if (m_window.PhaseValueText())
        {
            m_window.PhaseValueText().Text(FormatFloat(m_phaseOffset, 2));
        }
    }

    void PaletteEditorController::UpdateGradientPreview()
    {
        if (!m_previewBitmap) return;
        WriteWriteableBitmapPixels(m_previewBitmap, [this](uint32_t* pPixels, size_t totalPixels)
        {
            m_theme.GeneratePreview(pPixels, totalPixels);
        });
    }

    void PaletteEditorController::RecolorBuffers(bool includeJulia)
    {
        ++m_paletteVersion;
        m_cachedLiveColorRequest.reset();
        RecolorBitmap(
            m_window.MainBitmap(),
            m_window.DisplayedConfig(),
            m_window.Iterations(),
            m_window.SubpixelSamples());
        if (includeJulia)
        {
            m_window.Julia().RecolorIfVisible();
        }
    }

    void PaletteEditorController::RecolorBitmap(
        WriteableBitmap const& bitmap,
        const Mandelbrot::MandelbrotConfig& config,
        const std::vector<float>& iterations,
        const std::vector<Mandelbrot::SubpixelSamples>& samples)
    {
        if (!bitmap || iterations.empty()) return;
        const int width = bitmap.PixelWidth();
        const int height = bitmap.PixelHeight();
        if (width <= 0 || height <= 0) return;
        const size_t expectedPixels = static_cast<size_t>(width) * static_cast<size_t>(height);
        if (iterations.size() < expectedPixels) return;

        const auto colorReq = GetLiveColorRequest();
        WriteWriteableBitmapPixels(bitmap, [&](uint32_t* pPixels, size_t totalPixels)
        {
            colorReq->palette.theme.Recolor(
                iterations,
                pPixels,
                totalPixels,
                colorReq->palette,
                Mandelbrot::RecolorContext{
                    config.fractalType,
                    config.width,
                    &samples,
                    true
                });
        });
    }

    void PaletteEditorController::OnAnimateTick()
    {
        if (m_window.IsClosed()) return;
        m_phaseOffset = std::fmod(m_phaseOffset + 0.005f, 1.0f);

        if (m_window.Zoom().IsAnimating())
        {
            // Let off-thread GPU/worker live zoom renders carry continuous phase updates
            // with full 4x AA instead of invalidating m_paletteVersion and stalling VSync.
            m_cachedLiveColorRequest.reset();
            m_window.Julia().RecolorIfVisible();
            return;
        }

        SyncPhaseSliderFromOffset();
        RecolorBuffers();
    }

    void PaletteEditorController::SyncPresetComboToCurrentPreset()
    {
        auto combo = m_window.ThemePresetComboBox();
        if (!combo) return;

        const auto& presets = Mandelbrot::GetAllPresets();
        int desiredIndex = static_cast<int>(presets.size());
        const auto current = m_theme.CurrentPreset();
        if (current != Mandelbrot::PresetTheme::Custom)
        {
            for (size_t i = 0; i < presets.size(); ++i)
            {
                if (presets[i] == current)
                {
                    desiredIndex = static_cast<int>(i);
                    break;
                }
            }
        }

        if (combo.SelectedIndex() != desiredIndex)
        {
            ScopedEventSuppress suppress(m_window.SuppressEventDepth());
            combo.SelectedIndex(desiredIndex);
        }
    }

    void PaletteEditorController::OnThemePresetSelectionChanged()
    {
        if (m_window.IsSuppressingEvents()) return;

        const int index = m_window.ThemePresetComboBox().SelectedIndex();
        const auto& presets = Mandelbrot::GetAllPresets();
        if (index >= 0 && index < static_cast<int>(presets.size()))
        {
            m_theme.SetPreset(presets[static_cast<size_t>(index)]);
            UpdateGradientPreview();
            PopulateStopSelector();
            RecolorBuffers();
        }
        else if (index == static_cast<int>(presets.size()))
        {
            // Keep existing stops intact when the user switches directly to "Custom Palette".
            if (m_theme.CurrentPreset() != Mandelbrot::PresetTheme::Custom)
            {
                const auto stops = m_theme.Stops();
                m_theme.SetStops(stops);
                m_cachedLiveColorRequest.reset();
            }
        }
    }

    void PaletteEditorController::OnFrequencySliderChanged(double newValue)
    {
        if (m_window.IsSuppressingEvents()) return;
        m_frequency = static_cast<float>(newValue);
        if (m_window.FrequencyValueText())
        {
            const int decimals = (m_frequency < 0.01f) ? 4 : ((m_frequency < 0.1f) ? 3 : 2);
            m_window.FrequencyValueText().Text(FormatFloat(m_frequency, decimals) + L"x");
        }
        RecolorBuffers();
    }

    void PaletteEditorController::OnPhaseSliderChanged(double newValue)
    {
        if (m_window.IsSuppressingEvents()) return;
        m_phaseOffset = static_cast<float>(newValue);
        if (m_window.PhaseValueText())
        {
            m_window.PhaseValueText().Text(FormatFloat(m_phaseOffset, 2));
        }
        RecolorBuffers();
    }

    void PaletteEditorController::OnAnimateToggleClick()
    {
        if (!m_animateTimer) return;
        if (m_window.AnimateToggle().IsChecked().GetBoolean())
        {
            m_animateTimer.Start();
        }
        else
        {
            m_animateTimer.Stop();
        }
    }

    void PaletteEditorController::OnInvertChanged(bool inverted)
    {
        if (m_window.IsSuppressingEvents()) return;
        m_invertColors = inverted;
        RecolorBuffers();
    }

    void PaletteEditorController::OnHistogramToggleChanged()
    {
        if (m_window.IsSuppressingEvents()) return;
        m_histogramEqualize = m_window.HistogramToggle().IsOn();
        RecolorBuffers();
    }

    void PaletteEditorController::OnLightingToggleChanged()
    {
        if (m_window.IsSuppressingEvents()) return;
        m_lighting.enabled = m_window.LightingToggle().IsOn();
        if (m_window.LightingSettingsPanel())
        {
            m_window.LightingSettingsPanel().Visibility(m_lighting.enabled ? Visibility::Visible : Visibility::Collapsed);
        }
        RecolorBuffers();
    }

    void PaletteEditorController::OnLightAzimuthSliderChanged(double newValue)
    {
        if (m_window.IsSuppressingEvents()) return;
        m_lighting.azimuthDeg = static_cast<float>(newValue);
        if (m_window.LightAzimuthValueText())
        {
            m_window.LightAzimuthValueText().Text(
                winrt::to_hstring(static_cast<int>(std::lround(m_lighting.azimuthDeg))) + L"\u00B0");
        }
        if (m_lighting.enabled) RecolorBuffers();
    }

    void PaletteEditorController::OnLightElevationSliderChanged(double newValue)
    {
        if (m_window.IsSuppressingEvents()) return;
        m_lighting.elevationDeg = static_cast<float>(newValue);
        if (m_window.LightElevationValueText())
        {
            m_window.LightElevationValueText().Text(
                winrt::to_hstring(static_cast<int>(std::lround(m_lighting.elevationDeg))) + L"\u00B0");
        }
        if (m_lighting.enabled) RecolorBuffers();
    }

    void PaletteEditorController::OnLightStrengthSliderChanged(double newValue)
    {
        if (m_window.IsSuppressingEvents()) return;
        m_lighting.strength = static_cast<float>(newValue);
        if (m_window.LightStrengthValueText())
        {
            m_window.LightStrengthValueText().Text(FormatFloat(m_lighting.strength, 2));
        }
        if (m_lighting.enabled) RecolorBuffers();
    }

    void PaletteEditorController::PopulateStopSelector()
    {
        {
            ScopedEventSuppress suppress(m_window.SuppressEventDepth());

            m_window.StopSelectorComboBox().Items().Clear();
            const auto& stops = m_theme.Stops();
            for (size_t i = 0; i < stops.size(); ++i)
            {
                std::wostringstream ss;
                ss << L"Stop " << (i + 1) << L" (" << static_cast<int>(std::lround(stops[i].position * 100.0f)) << L"%)";
                m_window.StopSelectorComboBox().Items().Append(box_value(ss.str()));
            }

            if (!stops.empty())
            {
                m_window.StopSelectorComboBox().SelectedIndex(0);
            }
        }

        UpdateStopControlsFromSelected();
    }

    void PaletteEditorController::UpdateStopControlsFromSelected()
    {
        const int index = m_window.StopSelectorComboBox().SelectedIndex();
        const auto& stops = m_theme.Stops();
        if (index < 0 || index >= static_cast<int>(stops.size())) return;

        const auto& stop = stops[static_cast<size_t>(index)];

        ScopedEventSuppress suppress(m_window.SuppressEventDepth());
        m_window.StopPositionSlider().Value(stop.position);
        m_window.StopPositionText().Text(FormatFloat(stop.position, 2));

        m_window.StopRedSlider().Value(stop.r);
        m_window.StopRedText().Text(winrt::to_hstring(stop.r));

        m_window.StopGreenSlider().Value(stop.g);
        m_window.StopGreenText().Text(winrt::to_hstring(stop.g));

        m_window.StopBlueSlider().Value(stop.b);
        m_window.StopBlueText().Text(winrt::to_hstring(stop.b));

        winrt::Windows::UI::Color color;
        color.A = 255;
        color.R = stop.r;
        color.G = stop.g;
        color.B = stop.b;
        m_window.StopColorSwatch().Fill(Media::SolidColorBrush(color));
    }

    void PaletteEditorController::OnStopSelectionChanged()
    {
        if (m_window.IsSuppressingEvents()) return;
        UpdateStopControlsFromSelected();
    }

    void PaletteEditorController::OnAddStopClick()
    {
        // Add a warm gold accent stop at the midpoint.
        m_theme.AddStop(0.5f, 255, 180, 0);
        SyncPresetComboToCurrentPreset();
        UpdateGradientPreview();
        PopulateStopSelector();
        m_window.StopSelectorComboBox().SelectedIndex(static_cast<int>(m_theme.Stops().size() - 1));
        RecolorBuffers();
    }

    void PaletteEditorController::OnRemoveStopClick()
    {
        const int index = m_window.StopSelectorComboBox().SelectedIndex();
        if (index >= 0 && m_theme.Stops().size() > 2)
        {
            m_theme.RemoveStop(static_cast<size_t>(index));
            SyncPresetComboToCurrentPreset();
            UpdateGradientPreview();
            PopulateStopSelector();
            RecolorBuffers();
        }
    }

    void PaletteEditorController::OnStopPositionSliderChanged(double newValue)
    {
        if (m_window.IsSuppressingEvents()) return;
        const float pos = static_cast<float>(newValue);
        if (m_window.StopPositionText())
        {
            m_window.StopPositionText().Text(FormatFloat(pos, 2));
        }

        const int index = m_window.StopSelectorComboBox().SelectedIndex();
        if (index >= 0 && index < static_cast<int>(m_theme.Stops().size()))
        {
            const auto stop = m_theme.Stops()[static_cast<size_t>(index)];
            m_theme.UpdateStop(static_cast<size_t>(index), pos, stop.r, stop.g, stop.b);
            {
                ScopedEventSuppress suppress(m_window.SuppressEventDepth());
                std::wostringstream ss;
                ss << L"Stop " << (index + 1) << L" (" << static_cast<int>(std::lround(pos * 100.0f)) << L"%)";
                m_window.StopSelectorComboBox().Items().SetAt(static_cast<uint32_t>(index), box_value(ss.str()));
                m_window.StopSelectorComboBox().SelectedIndex(index);
            }
            SyncPresetComboToCurrentPreset();
            UpdateGradientPreview();
            RecolorBuffers();
        }
    }

    void PaletteEditorController::OnStopColorChanged()
    {
        if (m_window.IsSuppressingEvents()) return;
        const uint8_t r = static_cast<uint8_t>(std::clamp(std::lround(m_window.StopRedSlider().Value()), 0L, 255L));
        const uint8_t g = static_cast<uint8_t>(std::clamp(std::lround(m_window.StopGreenSlider().Value()), 0L, 255L));
        const uint8_t b = static_cast<uint8_t>(std::clamp(std::lround(m_window.StopBlueSlider().Value()), 0L, 255L));

        m_window.StopRedText().Text(winrt::to_hstring(r));
        m_window.StopGreenText().Text(winrt::to_hstring(g));
        m_window.StopBlueText().Text(winrt::to_hstring(b));

        winrt::Windows::UI::Color color;
        color.A = 255;
        color.R = r;
        color.G = g;
        color.B = b;
        m_window.StopColorSwatch().Fill(Media::SolidColorBrush(color));

        const int index = m_window.StopSelectorComboBox().SelectedIndex();
        if (index >= 0 && index < static_cast<int>(m_theme.Stops().size()))
        {
            const float pos = m_theme.Stops()[static_cast<size_t>(index)].position;
            m_theme.UpdateStop(static_cast<size_t>(index), pos, r, g, b);
            SyncPresetComboToCurrentPreset();
            UpdateGradientPreview();
            RecolorBuffers();
        }
    }
}
