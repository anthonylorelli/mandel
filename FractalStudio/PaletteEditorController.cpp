#include "pch.h"
#include "PaletteEditorController.h"
#include "MainWindow.xaml.h"
#include "PaletteTools.h"
#include "ViewportInteractionHelper.h"

#include <winrt/Microsoft.UI.Xaml.Automation.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <random>
#include <sstream>

using namespace winrt;
using namespace Microsoft::UI::Xaml;
using namespace Microsoft::UI::Xaml::Controls;
using namespace Microsoft::UI::Xaml::Media::Imaging;

namespace winrt::FractalStudio::implementation
{
    namespace
    {
        ComboBoxItem MakeSwatchComboItem(WriteableBitmap const& swatchBitmap, std::wstring const& label)
        {
            Image img;
            img.Source(swatchBitmap);
            img.Width(44.0);
            img.Height(14.0);
            img.Stretch(Media::Stretch::Fill);

            Border swatchBorder;
            swatchBorder.Width(44.0);
            swatchBorder.Height(14.0);
            swatchBorder.CornerRadius(CornerRadius{ 3, 3, 3, 3 });
            swatchBorder.BorderThickness(Thickness{ 1, 1, 1, 1 });
            swatchBorder.VerticalAlignment(VerticalAlignment::Center);
            if (const auto app = Application::Current())
            {
                if (const auto resources = app.Resources())
                {
                    if (const auto obj = resources.TryLookup(box_value(L"CardStrokeColorDefaultBrush")))
                    {
                        if (const auto brush = obj.try_as<Media::Brush>())
                        {
                            swatchBorder.BorderBrush(brush);
                        }
                    }
                }
            }
            swatchBorder.Child(img);

            TextBlock text;
            text.Text(label);
            text.VerticalAlignment(VerticalAlignment::Center);

            StackPanel row;
            row.Orientation(Orientation::Horizontal);
            row.Spacing(8);
            row.Children().Append(swatchBorder);
            row.Children().Append(text);

            ComboBoxItem item;
            item.Content(row);
            Automation::AutomationProperties::SetName(item, label);
            return item;
        }

        ComboBoxItem MakeSwatchComboItem(const Fractal::ColorTheme& swatchTheme, std::wstring const& label)
        {
            return MakeSwatchComboItem(CreatePaletteSwatchBitmap(swatchTheme, 44), label);
        }
    }

    PaletteEditorController::PaletteEditorController(MainWindow& window) noexcept
        : m_window(window)
    {
    }

    void PaletteEditorController::Initialize()
    {
        try
        {
            std::random_device rd;
            m_randomSeedCounter = (static_cast<uint64_t>(rd()) << 32) ^ static_cast<uint64_t>(rd());
        }
        catch (...)
        {
            m_randomSeedCounter = static_cast<uint64_t>(
                std::chrono::steady_clock::now().time_since_epoch().count());
        }

        {
            ScopedEventSuppress suppress(m_window.SuppressEventDepth());

            // Initialize preview bitmap (256 x 1)
            m_previewBitmap = WriteableBitmap(256, 1);
            m_window.PalettePreviewImage().Source(m_previewBitmap);

            // Populate Gradient Interpolation modes
            if (auto interpCombo = m_window.GradientInterpolationComboBox())
            {
                interpCombo.Items().Clear();
                for (const auto mode : Fractal::GetAllGradientInterpolations())
                {
                    interpCombo.Items().Append(box_value(Fractal::GetGradientInterpolationName(mode)));
                }
                interpCombo.SelectedIndex(0);
            }

            // Populate Cosine Palette Presets
            if (auto cosineCombo = m_window.CosinePresetComboBox())
            {
                cosineCombo.Items().Clear();
                for (const auto& preset : Fractal::GetCosinePalettePresets())
                {
                    cosineCombo.Items().Append(box_value(preset.name));
                }
                if (cosineCombo.Items().Size() > 0)
                {
                    cosineCombo.SelectedIndex(0);
                }
            }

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

        RebuildPresetComboBox();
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
        m_window.SyncInspectorStatusIndicators();
    }

    bool PaletteEditorController::IsAnimationRunning() const
    {
        return m_animateTimer && m_animateTimer.IsEnabled();
    }

    Fractal::PaletteSettings PaletteEditorController::SnapshotSettings() const
    {
        Fractal::PaletteSettings settings;
        settings.theme = m_theme;
        settings.frequency = m_frequency;
        settings.phaseOffset = m_phaseOffset;
        settings.invert = m_invertColors;
        settings.interiorColor = m_interiorColor;
        settings.lighting = m_lighting;
        settings.histogramEqualize = m_histogramEqualize;
        return settings;
    }

    void PaletteEditorController::ApplySettings(const Fractal::PaletteSettings& settings, bool recolorNow)
    {
        StopAnimationAndUncheck();

        m_theme = settings.theme;
        m_theme.RebuildLut();
        m_activeUserPaletteId.clear();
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
                Fractal::DirectionalLightingParams::MinElevationDeg,
                Fractal::DirectionalLightingParams::MaxElevationDeg);
        }
        if (!std::isfinite(m_lighting.strength))
        {
            m_lighting.strength = 1.0f;
        }
        else
        {
            m_lighting.strength = std::clamp(
                m_lighting.strength,
                Fractal::DirectionalLightingParams::MinStrength,
                Fractal::DirectionalLightingParams::MaxStrength);
        }

        ++m_paletteVersion;
        m_cachedLiveColorRequest.reset();

        {
            ScopedEventSuppress suppress(m_window.SuppressEventDepth());

            SyncPresetComboToCurrentPreset();
            SyncInterpolationCombo();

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

    std::shared_ptr<const Fractal::RenderColorRequest> PaletteEditorController::GetLiveColorRequest()
    {
        if (!m_cachedLiveColorRequest || m_cachedLiveColorVersion != m_paletteVersion)
        {
            auto req = std::make_shared<Fractal::RenderColorRequest>();
            const auto base = SnapshotSettings();
            req->palette = m_audioModActive
                ? Fractal::ApplyAudioModulationToPalette(base, m_audioMod)
                : base;
            req->fastLiveSubpixels = true;
            req->paletteVersion = m_paletteVersion;
            m_cachedLiveColorRequest = std::move(req);
            m_cachedLiveColorVersion = m_paletteVersion;
        }
        return m_cachedLiveColorRequest;
    }

    void PaletteEditorController::SetAudioModulation(const Fractal::AudioModulationState& mod)
    {
        if (m_window.IsClosed()) return;
        m_audioModActive = true;
        m_audioMod = mod;
        m_cachedLiveColorRequest.reset();

        if (m_window.Zoom().IsAnimating())
        {
            // Keep VSync smooth during live zoom: off-thread GPU renders pick up the updated
            // live color request without invalidating in-flight paletteVersion checks, and
            // perform a fast in-place recolor on the cached iteration buffer when cheap (< 6 ms).
            if (m_window.HasCurrentFrame() && m_window.LastColorTimeMs() < 6.0)
            {
                RecolorBitmap(
                    m_window.MainBitmap(),
                    m_window.DisplayedConfig(),
                    m_window.Iterations(),
                    m_window.SubpixelSamples());
            }
            m_window.Julia().RecolorIfVisible();
            return;
        }

        RecolorBuffers();
    }

    void PaletteEditorController::ClearAudioModulation()
    {
        if (!m_audioModActive) return;
        m_audioModActive = false;
        m_audioMod = {};
        if (!m_window.IsClosed())
        {
            RecolorBuffers();
        }
        else
        {
            m_cachedLiveColorRequest.reset();
        }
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
        if (m_previewBitmap)
        {
            WriteWriteableBitmapPixels(m_previewBitmap, [this](uint32_t* pPixels, size_t totalPixels)
            {
                m_theme.GeneratePreview(pPixels, totalPixels);
            });
        }
        if (m_customSwatchBitmap)
        {
            WriteWriteableBitmapPixels(m_customSwatchBitmap, [this](uint32_t* pPixels, size_t totalPixels)
            {
                m_theme.GeneratePreview(pPixels, totalPixels);
            });
        }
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
        const Fractal::FractalConfig& config,
        const std::vector<float>& iterations,
        const std::vector<Fractal::SubpixelSamples>& samples)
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
                Fractal::RecolorContext{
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

    void PaletteEditorController::RebuildPresetComboBox(std::string_view selectUserPaletteId)
    {
        auto combo = m_window.ThemePresetComboBox();
        if (!combo) return;

        if (!selectUserPaletteId.empty())
        {
            m_activeUserPaletteId = std::string(selectUserPaletteId);
        }

        ScopedEventSuppress suppress(m_window.SuppressEventDepth());
        combo.Items().Clear();
        m_presetEntries.clear();

        for (const auto preset : Fractal::GetAllPresets())
        {
            Fractal::ColorTheme previewTheme(preset);
            combo.Items().Append(MakeSwatchComboItem(previewTheme, Fractal::GetPresetName(preset)));
            m_presetEntries.push_back(PresetComboEntry{ PresetComboEntry::Kind::BuiltIn, preset, {} });
        }

        for (const auto& userPal : m_window.Library().Palettes())
        {
            Fractal::ColorTheme previewTheme;
            previewTheme.SetInterpolation(userPal.interpolation);
            previewTheme.SetStops(userPal.stops);
            combo.Items().Append(MakeSwatchComboItem(previewTheme, L"\u2605 " + userPal.name));
            m_presetEntries.push_back(PresetComboEntry{ PresetComboEntry::Kind::UserPalette, Fractal::PresetTheme::Custom, userPal.id });
        }

        m_customSwatchBitmap = CreatePaletteSwatchBitmap(m_theme, 44);
        combo.Items().Append(MakeSwatchComboItem(m_customSwatchBitmap, Fractal::GetPresetName(Fractal::PresetTheme::Custom)));
        m_presetEntries.push_back(PresetComboEntry{ PresetComboEntry::Kind::Custom, Fractal::PresetTheme::Custom, {} });

        SyncPresetComboToCurrentPreset();
    }

    void PaletteEditorController::ApplyCustomPalette(
        const std::vector<Fractal::GradientStop>& stops,
        Fractal::GradientInterpolation interpolation,
        std::string activeUserPaletteId)
    {
        if (stops.size() < 2) return;
        m_theme.SetInterpolation(interpolation);
        m_theme.SetStops(stops);
        m_activeUserPaletteId = std::move(activeUserPaletteId);
        ++m_paletteVersion;
        m_cachedLiveColorRequest.reset();

        SyncPresetComboToCurrentPreset();
        SyncInterpolationCombo();
        PopulateStopSelector();
        UpdateGradientPreview();
        RecolorBuffers();
    }

    void PaletteEditorController::SyncInterpolationCombo()
    {
        auto combo = m_window.GradientInterpolationComboBox();
        if (!combo) return;
        const auto& modes = Fractal::GetAllGradientInterpolations();
        int desired = 0;
        for (size_t i = 0; i < modes.size(); ++i)
        {
            if (modes[i] == m_theme.Interpolation())
            {
                desired = static_cast<int>(i);
                break;
            }
        }
        if (combo.SelectedIndex() != desired)
        {
            ScopedEventSuppress suppress(m_window.SuppressEventDepth());
            combo.SelectedIndex(desired);
        }
    }

    void PaletteEditorController::SyncPresetComboToCurrentPreset()
    {
        auto combo = m_window.ThemePresetComboBox();
        if (!combo || m_presetEntries.empty()) return;

        int desiredIndex = static_cast<int>(m_presetEntries.size()) - 1;
        const auto current = m_theme.CurrentPreset();
        if (current != Fractal::PresetTheme::Custom)
        {
            for (size_t i = 0; i < m_presetEntries.size(); ++i)
            {
                if (m_presetEntries[i].kind == PresetComboEntry::Kind::BuiltIn &&
                    m_presetEntries[i].preset == current)
                {
                    desiredIndex = static_cast<int>(i);
                    break;
                }
            }
        }
        else if (!m_activeUserPaletteId.empty())
        {
            bool found = false;
            for (size_t i = 0; i < m_presetEntries.size(); ++i)
            {
                if (m_presetEntries[i].kind == PresetComboEntry::Kind::UserPalette &&
                    m_presetEntries[i].userPaletteId == m_activeUserPaletteId)
                {
                    desiredIndex = static_cast<int>(i);
                    found = true;
                    break;
                }
            }
            if (!found) m_activeUserPaletteId.clear();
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
        if (index < 0 || index >= static_cast<int>(m_presetEntries.size())) return;

        const auto entry = m_presetEntries[static_cast<size_t>(index)];
        if (entry.kind == PresetComboEntry::Kind::BuiltIn)
        {
            m_activeUserPaletteId.clear();
            m_theme.SetPreset(entry.preset);
            ++m_paletteVersion;
            m_cachedLiveColorRequest.reset();
            UpdateGradientPreview();
            PopulateStopSelector();
            RecolorBuffers();
        }
        else if (entry.kind == PresetComboEntry::Kind::UserPalette)
        {
            if (const auto* pal = m_window.Library().Store().FindPalette(entry.userPaletteId))
            {
                const auto stops = pal->stops;
                const auto interp = pal->interpolation;
                const auto id = pal->id;
                ApplyCustomPalette(stops, interp, id);
            }
        }
        else
        {
            // Keep existing stops intact when the user switches directly to "Custom Palette".
            m_activeUserPaletteId.clear();
            if (m_theme.CurrentPreset() != Fractal::PresetTheme::Custom)
            {
                const auto stops = m_theme.Stops();
                m_theme.SetStops(stops);
                m_cachedLiveColorRequest.reset();
            }
        }
    }

    void PaletteEditorController::OnGradientInterpolationSelectionChanged()
    {
        if (m_window.IsSuppressingEvents() || !m_window.GradientInterpolationComboBox()) return;
        const int index = m_window.GradientInterpolationComboBox().SelectedIndex();
        const auto& modes = Fractal::GetAllGradientInterpolations();
        if (index < 0 || index >= static_cast<int>(modes.size())) return;
        if (m_theme.Interpolation() == modes[static_cast<size_t>(index)]) return;

        m_theme.SetInterpolation(modes[static_cast<size_t>(index)]);
        if (m_theme.CurrentPreset() == Fractal::PresetTheme::Custom && !m_activeUserPaletteId.empty())
        {
            m_activeUserPaletteId.clear();
            SyncPresetComboToCurrentPreset();
        }
        ++m_paletteVersion;
        m_cachedLiveColorRequest.reset();
        UpdateGradientPreview();
        RecolorBuffers();
    }

    void PaletteEditorController::OnRandomizePaletteClick()
    {
        const uint64_t seed = ++m_randomSeedCounter;
        const auto generated = Fractal::GenerateHarmoniousPalette(seed);
        ApplyCustomPalette(generated.stops, generated.interpolation);
        if (m_window.HudTimingText())
        {
            m_window.HudTimingText().Text(winrt::hstring(L"Generated palette: " + generated.name));
        }
    }

    void PaletteEditorController::OnApplyCosinePresetClick()
    {
        if (!m_window.CosinePresetComboBox()) return;
        const int index = m_window.CosinePresetComboBox().SelectedIndex();
        const auto presets = Fractal::GetCosinePalettePresets();
        if (index < 0 || index >= static_cast<int>(presets.size())) return;

        const auto& preset = presets[static_cast<size_t>(index)];
        const auto stops = Fractal::SampleCosinePalette(preset.params, 17);
        ApplyCustomPalette(stops, m_theme.Interpolation());
        if (m_window.HudTimingText())
        {
            m_window.HudTimingText().Text(winrt::hstring(L"Applied cosine preset: ") + preset.name);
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
        m_window.SyncInspectorStatusIndicators();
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
        m_activeUserPaletteId.clear();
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
            m_activeUserPaletteId.clear();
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
            m_activeUserPaletteId.clear();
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
            m_activeUserPaletteId.clear();
            m_theme.UpdateStop(static_cast<size_t>(index), pos, r, g, b);
            SyncPresetComboToCurrentPreset();
            UpdateGradientPreview();
            RecolorBuffers();
        }
    }
}
